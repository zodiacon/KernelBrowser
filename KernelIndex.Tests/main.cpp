#include "pch.h"
#include <Indexer.h>
#include <SourceProvider.h>
#include <SymbolDb.h>
#include <Resolver.h>
#include <TextSearch.h>
#include <MemberUses.h>
#include <CTypes.h>
#include <CParser.h>
#include <FlowGraph.h>
#include <fstream>
#include <iostream>

namespace {
	//
	// KernelIndex.Tests --index <tree or repo> [version] [db]: indexes a real tree and prints timings,
	// then looks up a few well-known symbols.
	//
	int IndexTree(std::string const& location, std::string version, std::string dbPath) {
		auto source = OpenSource(location);
		if (!source) {
			std::cerr << "Cannot open " << location << "\n";
			return 1;
		}
		if (version.empty())
			version = source->Versions().front();
		if (dbPath.empty())
			dbPath = SymbolDb::DefaultPathFor(source->Location()).string();
		std::cout << "Indexing " << source->Location() << " @ " << version << " into " << dbPath << "\n";

		size_t lastPercent = 101;
		auto stats = Indexer::IndexVersion(location, version, dbPath, {}, [&](size_t done, size_t total) {
			auto percent = total ? done * 100 / total : 100;
			if (percent / 10 != lastPercent / 10) {
				lastPercent = percent;
				std::cout << "  " << percent << "% (" << done << "/" << total << ")\n";
			}
			});
		if (!stats.Error.empty()) {
			std::cerr << stats.Error << "\n";
			return 1;
		}
		std::cout << std::format("{} files, {} parsed, {} definitions in {:.1f} s\n", stats.Files, stats.Parsed, stats.Definitions, stats.Seconds);

		SymbolDb db;
		db.Open(dbPath);
		for (auto name : { "task_struct", "schedule", "sys_openat", "kmalloc", "list_head", "PAGE_SHIFT", "jiffies", "runqueues" }) {
			LookupContext context{ name, "kernel/sched/core.c" };
			auto ranked = RankDefinitions(db.FindDefinitions(version, name), context);
			std::cout << std::format("{}: {} definition(s){}\n", name, ranked.size(), IsConfident(ranked) ? " (confident)" : "");
			for (size_t i = 0; i < std::min<size_t>(ranked.size(), 3); i++) {
				auto const& d = ranked[i].Location;
				std::cout << std::format("    {:4} {}:{} {}\n", ranked[i].Score, d.Path, d.Line + 1, SymbolKindName(d.Kind));
			}
		}

		// references: the files from the index, then the lines by searching them
		auto threads = std::max(1u, std::thread::hardware_concurrency());
		auto readers = [&] {
			std::vector<std::unique_ptr<IContentReader>> list;
			for (unsigned i = 0; i < threads; i++)
				list.push_back(source->CreateReader());
			return list;
		};
		source->SetVersion(version);
		for (auto name : { "schedule", "task_struct", "kmalloc", "sched_submit_work" }) {
			auto start = std::chrono::steady_clock::now();
			auto files = db.FindReferenceFiles(version, name);
			auto lookup = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
			SearchOptions options{ name, true, true, false, true };
			auto stats = TextSearch::Run(readers(), files, options, {}, [](auto&&) {});
			std::cout << std::format("references of {}: {} files ({:.0f} ms), {} hits ({:.2f} s)\n", name, files.size(),
				lookup * 1000, stats.Hits, stats.Seconds);
		}
		for (auto text : { "for_each_possible_cpu", "TODO" }) {
			SearchOptions options{ text };
			auto stats = TextSearch::Run(readers(), source->EnumerateFiles(), options, {}, [](auto&&) {});
			std::cout << std::format("search {}: {} files, {} hits in {:.2f} s\n", text, stats.Searched, stats.Hits, stats.Seconds);
		}
		for (auto text : { "sched", "kmal", "pfifo" }) {
			auto start = std::chrono::steady_clock::now();
			auto found = db.SearchSymbols(version, text, 200);
			std::cout << std::format("symbols {}: {} in {:.0f} ms\n", text, found.size(),
				std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() * 1000);
		}
		return 0;
	}
}

namespace {
	//
	// KernelIndex.Tests --layout <tree or repo> <db> <type> [arch]: a struct's layout from an index made by --index
	// (each member, where it stops and why)
	//
	int ShowLayout(std::string const& location, std::string const& dbPath, std::string const& type, std::string arch) {
		// <tree>@<version> picks a version of a git tree
		auto at = location.rfind('@');
		auto source = OpenSource(at == std::string::npos ? location : location.substr(0, at));
		SymbolDb db;
		if (!source || !db.Open(dbPath) || (at != std::string::npos && !source->SetVersion(location.substr(at + 1)))) {
			std::cerr << "Cannot open " << location << " or " << dbPath << "\n";
			return 1;
		}
		if (arch.empty())
			arch = "x86";
		auto version = source->Version();
		MemberResolver resolver(db, version, [&](std::string const& path) { return source->ReadFile(path); }, arch);
		if (arch != "x86" && arch != "arm64")
			resolver.Model = { 4, 4, 8, arch + " 32-bit" };
		// a constant expression's value (--layout ... value:EXPR), as the ioctl tab works out a type or number
		if (type.starts_with("value:")) {
			auto value = EvaluateConstant(type.substr(6), resolver.Constants());
			std::cout << type.substr(6) << " = " << (value ? std::to_string(*value) : std::string("(not known)")) << "\n";
			for (auto const& d : db.FindDefinitions(version, type.substr(6)))
				std::cout << std::format("  {}:{} kind {}\n", d.Path, d.Line + 1, SymbolKindName(d.Kind));
			return 0;
		}
		// the macros a layout expands (--layout ... MACRO=args): their definitions and expansions
		if (auto eq = type.find('='); eq != std::string::npos) {
			auto name = type.substr(0, eq);
			for (auto const& d : db.FindDefinitions(version, name)) {
				auto text = source->ReadFile(d.Path);
				std::cout << std::format("{} {}:{} kind {}\n", name, d.Path, d.Line + 1, SymbolKindName(d.Kind));
				if (!text)
					continue;
				std::vector<std::string_view> lines;
				std::string_view all = *text;
				for (size_t s = 0; s <= all.size();) {
					auto e = all.find('\n', s);
					if (e == std::string_view::npos)
						e = all.size();
					lines.push_back(all.substr(s, e - s));
					s = e + 1;
				}
				std::string macro;
				for (auto i = d.Line; i < lines.size(); i++) {
					macro += std::string(lines[i]) + "\n";
					if (lines[i].empty() || lines[i].back() != '\\')
						break;
				}
				auto expansion = ExpandMacro(macro, type.substr(eq + 1));
				std::cout << "  -> " << (expansion ? *expansion : std::string("(no expansion)")) << "\n";
			}
			return 0;
		}
		// several (a,b): one after the other with the same resolver (its caches kept), the last one listed
		std::optional<StructLayout> layout;
		std::string name;
		for (size_t from = 0; from <= type.size();) {
			auto comma = type.find(',', from);
			name = type.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
			from = comma == std::string::npos ? type.size() + 1 : comma + 1;
			if (name.starts_with("size:") || name.starts_with("tsize:")) {
				// size:NAME: a tag's size the way a member's is asked; tsize:NAME a typedef's
				bool tag = name.starts_with("size:");
				auto size = resolver.TypeSizeOf({ name.substr(tag ? 5 : 6), tag });
				std::cout << std::format("{}: {}\n", name, size ? std::to_string(size->Size) : std::string("unknown"));
				continue;
			}
			layout = resolver.TypeLayout({ name, true });
			if (!layout)
				layout = resolver.TypeLayout({ name, false });
			if (layout)
				std::cout << std::format("{}: {} bytes, complete {}, unknown '{}'\n", name, layout->Size, layout->Complete, layout->Unknown);
		}
		if (!layout) {
			std::cout << type << ": no layout\n";
			return 1;
		}
		std::cout << std::format("{} ({}): {} bytes, complete {}, unknown '{}', {} fields\n", type, layout->Path, layout->Size,
			layout->Complete, layout->Unknown, layout->Fields.size());
		for (auto const& f : layout->Fields)
			std::cout << std::format("  {:5} {:4} {}{} : {}\n", f.Offset, f.Size, std::string(f.Depth * 2, ' '),
				f.Hole ? std::string("(hole)") : f.Name, f.Type);
		return 0;
	}
}

int main(int argc, char** argv) {
	if (argc >= 3 && std::string_view(argv[1]) == "--index")
		return IndexTree(argv[2], argc > 3 ? argv[3] : "", argc > 4 ? argv[4] : "");
	if (argc >= 3 && std::string_view(argv[1]) == "--parse") {
		// KernelIndex.Tests --parse <file>: the parser's definitions in a file
		std::ifstream in(argv[2], std::ios::binary);
		std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		CParser parser;
		for (auto const& d : parser.Parse(text))
			std::cout << std::format("{:5} {:12} {}\n", d.Line + 1, SymbolKindName(d.Kind), d.Name);
		return 0;
	}
	if (argc >= 3 && std::string_view(argv[1]) == "--flow") {
		// KernelIndex.Tests --flow <file> [function]: a function's flow graph (every function's counts without a name)
		std::ifstream in(argv[2], std::ios::binary);
		std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		std::vector<size_t> starts{ 0 };
		for (size_t i = 0; i < text.size(); i++)
			if (text[i] == '\n')
				starts.push_back(i + 1);
		CParser parser;
		auto kinds = [](FlowEdgeKind k) {
			switch (k) {
				case FlowEdgeKind::True: return "true";
				case FlowEdgeKind::False: return "false";
				case FlowEdgeKind::Case: return "case";
				case FlowEdgeKind::Back: return "back";
				case FlowEdgeKind::Goto: return "goto";
				default: return "";
			}
		};
		for (auto const& d : parser.Parse(text)) {
			if (d.Kind != SymbolKind::Function || (argc >= 4 && d.Name != argv[3]))
				continue;
			auto end = d.EndLine + 1 < starts.size() ? starts[d.EndLine + 1] : text.size();
			auto start = std::chrono::steady_clock::now();
			auto g = BuildFlowGraph(std::string_view(text).substr(starts[d.Line], end - starts[d.Line]), d.Line);
			auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			std::cout << std::format("{} (line {}): {} blocks, {} edges, complexity {}{}, {:.1f} ms\n", d.Name, d.Line + 1,
				g.Blocks.size(), g.Edges.size(), g.Decisions + 1, g.Truncated ? " (truncated)" : "", ms);
			if (argc < 4)
				continue;
			for (size_t i = 0; i < g.Blocks.size(); i++) {
				auto const& b = g.Blocks[i];
				std::cout << std::format("[{}] lines {}-{}\n", i, b.Line + 1, b.EndLine + 1);
				for (auto const& line : b.Lines)
					std::cout << "      " << line << "\n";
				for (auto const& e : g.Edges)
					if (e.From == i)
						std::cout << std::format("   -> [{}] {} {}\n", e.To, kinds(e.Kind), e.Label);
			}
		}
		return 0;
	}
	if (argc >= 4 && std::string_view(argv[1]) == "--padding") {
		// KernelIndex.Tests --padding <tree> <db>: every struct laid out, timed; the most wasteful
		auto source = OpenSource(argv[2]);
		SymbolDb db;
		if (!source || !db.Open(argv[3]))
			return 1;
		auto start = std::chrono::steady_clock::now();
		SymbolKind kinds[] = { SymbolKind::Struct, SymbolKind::Union };
		auto all = db.DefinitionsOfKinds(source->Version(), kinds);
		auto queried = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		std::cout << std::format("{} structs and unions in {:.1f} s\n", all.size(), queried);
		std::erase_if(all, [](DefinitionLocation const& d) { return !IsPaddingCandidate(d.Path, "x86", d.Name); });
		MemberResolver resolver(db, source->Version(), [&](std::string const& path) { return source->ReadFile(path); }, "x86");
		size_t complete = 0, n = 0;
		std::vector<std::pair<uint64_t, std::string>> wasted;
		std::map<std::string, std::vector<std::string>> blockers;   // what stopped the incomplete ones
		for (auto const& d : all) {
			auto layout = resolver.Layout(d);
			if (layout && layout->Complete) {
				complete++;
				wasted.emplace_back(layout->HoleBytes + layout->Padding, d.Name + " " + d.Path);
			}
			else
				blockers[layout ? layout->Unknown : std::string("(no layout)")].push_back(d.Name + " " + d.Path);
			if (++n % 2000 == 0)
				resolver.TrimCaches();
		}
		auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		std::cout << std::format("{} candidates, {} complete, {:.1f} s\n", all.size(), complete, seconds);
		std::ranges::sort(wasted, std::greater<>());
		for (size_t i = 0; i < 15 && i < wasted.size(); i++)
			std::cout << std::format("  {:6} {}\n", wasted[i].first, wasted[i].second);
		std::vector<std::pair<size_t, std::string>> ranked;
		for (auto const& [unknown, structs] : blockers)
			ranked.emplace_back(structs.size(), unknown);
		std::ranges::sort(ranked, std::greater<>());
		std::cout << std::format("{} distinct blockers\n", ranked.size());
		for (size_t i = 0; i < ranked.size(); i++)
			std::cout << std::format("  {:5} '{}' e.g. {}\n", ranked[i].first, ranked[i].second, blockers[ranked[i].second].front());
		// those with no layout at all, a sample
		auto const& none = blockers["(no layout)"];
		for (size_t i = 0; i < none.size(); i += std::max<size_t>(1, none.size() / 40))
			std::cout << "  no layout: " << none[i] << "\n";
		return 0;
	}
	if (argc >= 5 && std::string_view(argv[1]) == "--layout")
		return ShowLayout(argv[2], argv[3], argv[4], argc > 5 ? argv[5] : "");

	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
