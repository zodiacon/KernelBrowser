#pragma once

#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>

struct IndexStats {
	size_t Files{ 0 };          // in the version
	size_t Parsed{ 0 };         // new contents parsed (the rest were indexed with another version)
	size_t Definitions{ 0 };
	double Seconds{ 0 };
	bool Cancelled{ false };
	std::string Error;
};

//
// Indexes one version of a source tree into the database. Runs on the calling thread (a background one) and
// parses on a pool of workers. Opens its own source provider and database connection, so it shares nothing
// with the UI thread. In the background, the workers (and the calling thread) run at a lower CPU priority, so an
// app stays responsive while it indexes. threads 0 is one per logical processor.
//
class Indexer {
public:
	using ProgressCallback = std::function<void(size_t done, size_t total)>;

	static IndexStats IndexVersion(std::filesystem::path const& sourceLocation, std::string const& version,
		std::filesystem::path const& dbPath, std::stop_token stop, ProgressCallback const& progress = {},
		unsigned threads = 0, bool background = false);
};
