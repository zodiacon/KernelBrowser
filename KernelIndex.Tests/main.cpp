#include "pch.h"
#include <Indexer.h>
#include <SourceProvider.h>
#include <SymbolDb.h>
#include <Resolver.h>
#include <TextSearch.h>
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

int main(int argc, char** argv) {
	if (argc >= 3 && std::string_view(argv[1]) == "--index")
		return IndexTree(argv[2], argc > 3 ? argv[3] : "", argc > 4 ? argv[4] : "");

	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
