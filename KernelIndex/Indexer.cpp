#include "pch.h"
#include "Indexer.h"
#include "CParser.h"
#include "SourceProvider.h"
#include "SymbolDb.h"

using namespace std::chrono_literals;

IndexStats Indexer::IndexVersion(std::filesystem::path const& sourceLocation, std::string const& version,
	std::filesystem::path const& dbPath, std::stop_token stop, ProgressCallback const& progress, unsigned threads) {
	auto start = std::chrono::steady_clock::now();
	IndexStats stats;

	auto source = OpenSource(sourceLocation);
	if (!source || !source->SetVersion(version)) {
		stats.Error = "Failed to open the source version";
		return stats;
	}
	SymbolDb db;
	if (!db.Open(dbPath)) {
		stats.Error = "Failed to open the index database";
		return stats;
	}

	auto files = source->EnumerateFiles();
	stats.Files = files.size();

	// register the version's files; contents seen with another version are already indexed
	std::vector<PendingBlob> work;
	db.BeginTransaction();
	auto versionId = db.GetOrCreateVersion(version);
	db.SetVersionIndexed(versionId, false);
	for (auto& blob : db.RegisterFiles(versionId, files)) {
		if (LanguageFromPath(blob.File.Path) == SourceLanguage::C)
			work.push_back(std::move(blob));
		else
			db.StoreDefinitions(blob.BlobId, {});
	}
	db.Commit();
	files.clear();

	if (threads == 0)
		threads = std::max(1u, std::thread::hardware_concurrency());

	std::mutex lock;
	std::condition_variable ready;
	std::deque<std::pair<int64_t, std::vector<SymbolDef>>> results;
	std::atomic<size_t> next{ 0 };
	std::atomic<unsigned> running{ threads };

	std::vector<std::jthread> workers;
	workers.reserve(threads);
	for (unsigned t = 0; t < threads; t++) {
		workers.emplace_back([&] {
			auto reader = source->CreateReader();
			CParser parser;
			while (!stop.stop_requested()) {
				auto i = next++;
				if (i >= work.size())
					break;
				std::vector<SymbolDef> definitions;
				if (auto text = reader->Read(work[i].File))
					definitions = parser.Parse(*text);
				{
					std::lock_guard guard(lock);
					results.emplace_back(work[i].BlobId, std::move(definitions));
				}
				ready.notify_one();
			}
			if (--running == 0)
				ready.notify_one();
			});
	}

	// this thread writes: SQLite takes one writer
	size_t done = 0, uncommitted = 0;
	db.BeginTransaction();
	for (;;) {
		decltype(results) batch;
		bool finished;
		{
			std::unique_lock guard(lock);
			ready.wait_for(guard, 100ms, [&] { return !results.empty() || running == 0; });
			finished = running == 0;
			batch.swap(results);
		}
		for (auto& [blobId, definitions] : batch) {
			if (!stop.stop_requested())
				db.StoreDefinitions(blobId, definitions);
			stats.Definitions += definitions.size();
			done++;
			uncommitted++;
		}
		if (uncommitted >= 2000) {
			db.Commit();
			db.BeginTransaction();
			uncommitted = 0;
		}
		if (progress && !batch.empty())
			progress(done, work.size());
		if (finished)
			break;
	}
	workers.clear();
	stats.Parsed = done;
	stats.Cancelled = stop.stop_requested();
	if (!stats.Cancelled)
		db.SetVersionIndexed(versionId, true);
	db.Commit();

	stats.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	return stats;
}
