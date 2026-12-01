#include "pch.h"
#include <Indexer.h>
#include <SourceProvider.h>
#include <SymbolDb.h>
#include <Resolver.h>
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
		return 0;
	}
}

int main(int argc, char** argv) {
	if (argc >= 3 && std::string_view(argv[1]) == "--index")
		return IndexTree(argv[2], argc > 3 ? argv[3] : "", argc > 4 ? argv[4] : "");

	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
