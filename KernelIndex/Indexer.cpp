#include "pch.h"
#include "Indexer.h"
#include "CParser.h"
#include "CodeText.h"
#include "Kconfig.h"
#include "Rst.h"
#include "SourceProvider.h"
#include "SymbolDb.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>   // background mode for the threads

using namespace std::chrono_literals;

namespace {
	// a thread's lower CPU priority while it's alive (not Windows' background mode: its I/O priority makes
	// indexing several times slower)
	class BackgroundMode {
	public:
		explicit BackgroundMode(bool on) : m_On(on) {
			if (m_On)
				m_On = ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) != FALSE;
		}
		~BackgroundMode() {
			if (m_On)
				::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_NORMAL);
		}
		BackgroundMode(BackgroundMode const&) = delete;
		BackgroundMode& operator=(BackgroundMode const&) = delete;
	private:
		bool m_On;
	};
}

IndexStats Indexer::IndexVersion(std::filesystem::path const& sourceLocation, std::string const& version,
	std::filesystem::path const& dbPath, std::stop_token stop, ProgressCallback const& progress, unsigned threads,
	bool background) {
	auto start = std::chrono::steady_clock::now();
	IndexStats stats;
	BackgroundMode mode(background);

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
	// the headers that may define macros making types for other files (include/, arch/*/include/)
	std::vector<SourceFile> headers;
	for (auto const& file : files)
		if (file.Path.ends_with(".h") && (file.Path.starts_with("include/") ||
			(file.Path.starts_with("arch/") && file.Path.find("/include/") != std::string::npos)))
			headers.push_back(file);

	// register the version's files; contents seen with another version are already indexed
	std::vector<PendingBlob> work;
	db.BeginTransaction();
	auto versionId = db.GetOrCreateVersion(version);
	db.SetVersionIndexed(versionId, false);
	for (auto& blob : db.RegisterFiles(versionId, files)) {
		auto language = LanguageFromPath(blob.File.Path);
		if (language == SourceLanguage::C || language == SourceLanguage::Asm || language == SourceLanguage::Kconfig ||
			language == SourceLanguage::Makefile || language == SourceLanguage::Rst)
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
	struct Result {
		int64_t BlobId;
		std::vector<SymbolDef> Definitions;
		std::unique_ptr<char[]> Names;              // the identifiers point into it (not moved with the result)
		std::vector<std::string_view> Identifiers;
	};
	std::deque<Result> results;
	std::atomic<size_t> next{ 0 };
	std::atomic<unsigned> running{ threads };

	// the headers' type-making macros, for every file parsed (SEQCOUNT_LOCKNAME, DEFINE_CLASS...): read first, when
	// there's C to parse
	CParser::Generators generators;
	if (std::ranges::any_of(work, [](PendingBlob const& b) { return LanguageFromPath(b.File.Path) == SourceLanguage::C; })) {
		std::atomic<size_t> nextHeader{ 0 };
		std::mutex generatorsLock;
		std::vector<std::jthread> scanners;
		for (unsigned t = 0; t < threads; t++) {
			scanners.emplace_back([&] {
				BackgroundMode scannerMode(background);
				auto reader = source->CreateReader();
				CParser::Generators found;
				while (!stop.stop_requested()) {
					auto i = nextHeader++;
					if (i >= headers.size())
						break;
					if (auto text = reader->Read(headers[i]))
						CParser::FindMacros(*text, found);
				}
				std::lock_guard guard(generatorsLock);
				for (auto& [name, definitions] : found)
					std::ranges::move(definitions, std::back_inserter(generators[name]));
			});
		}
		scanners.clear();      // joined: every header's macros are in (sorted by SelectGenerators: in any order here)
		generators = CParser::SelectGenerators(std::move(generators));
	}
	headers.clear();

	std::vector<std::jthread> workers;
	workers.reserve(threads);
	for (unsigned t = 0; t < threads; t++) {
		workers.emplace_back([&] {
			BackgroundMode workerMode(background);
			auto reader = source->CreateReader();
			CParser parser;
			while (!stop.stop_requested()) {
				auto i = next++;
				if (i >= work.size())
					break;
				Result result{ work[i].BlobId };
				if (auto text = reader->Read(work[i].File)) {
					// C: definitions and the identifiers used; assembly: identifiers; Kconfig: its symbols;
					// Makefiles: identifiers (CONFIG_FOO in obj-$(CONFIG_FOO) += foo.o); documents: their labels and
					// the words in them (so Find References lists the docs that mention a function)
					auto language = LanguageFromPath(work[i].File.Path);
					std::string blanked;
					if (language == SourceLanguage::C)
						result.Definitions = parser.Parse(*text, &generators);
					if (language == SourceLanguage::Kconfig) {
						result.Definitions = ParseKconfig(*text);
						blanked = BlankMakefileComments(*text);     // its symbols are references too ('#' comments)
					}
					else if (language == SourceLanguage::Makefile)
						blanked = BlankMakefileComments(*text);
					else if (language == SourceLanguage::Rst) {
						result.Definitions = RstLabels(*text);
						blanked = *text;    // prose: its apostrophes aren't C's quotes
					}
					else
						blanked = BlankCommentsAndStrings(*text);
					// the identifiers copied out of the text: a queued result shouldn't keep the whole file
					auto identifiers = CollectIdentifiers(blanked);
					size_t size = 0;
					for (auto name : identifiers)
						size += name.size();
					result.Names = std::make_unique<char[]>(size);
					auto p = result.Names.get();
					result.Identifiers.reserve(identifiers.size());
					for (auto name : identifiers) {
						std::memcpy(p, name.data(), name.size());
						result.Identifiers.emplace_back(p, name.size());
						p += name.size();
					}
				}
				{
					std::lock_guard guard(lock);
					results.push_back(std::move(result));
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
		for (auto& result : batch) {
			if (!stop.stop_requested())
				db.StoreDefinitions(result.BlobId, result.Definitions, result.Identifiers);
			stats.Definitions += result.Definitions.size();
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
