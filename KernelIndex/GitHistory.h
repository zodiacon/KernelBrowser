#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

//
// A file's history in a kernel git repository, read through libgit2. Each call opens the repository itself (the path
// GitSourceProvider::Location gives), so it can run on any thread.
//

// The file's blob in each version (as given, e.g. newest first); "" where the version doesn't have it
std::vector<std::string> GitFileKeys(std::string const& repository, std::vector<std::string> const& versions,
	std::string const& path);

// The releases a file changed in, from its keys in the versions (newest first): each version whose blob differs from
// the next older one's
struct FileChange {
	enum class Kind { Added, Changed, Removed, Renamed };
	std::string Version;
	std::string Previous;       // the older version it's compared with ("" for the oldest)
	Kind Type;
	std::string Path, PreviousPath;     // the file's path in each (they differ for a rename; "" when not known)
};
std::vector<FileChange> FileChanges(std::vector<std::string> const& versions, std::vector<std::string> const& keys);
// the same with each version's path (from GitFileVersions): a version whose path differs from the one before is a
// rename (when renames is true; else only a change of the keys counts)
std::vector<FileChange> FileChanges(std::vector<std::string> const& versions, std::vector<std::string> const& keys,
	std::vector<std::string> const& paths, bool renames);

// The file's path and blob in each version, followed back through renames: where it isn't at its path in a version,
// the files the next newer version doesn't have any more are looked at (the same name, or the same folder) for one
// with much the same content. "" for both where the version doesn't have it.
struct FileVersions {
	std::vector<std::string> Paths, Keys;
};
FileVersions GitFileVersions(std::string const& repository, std::vector<std::string> const& versions, std::string const& path);

struct BlameHunk {
	uint32_t FirstLine{ 0 };    // 0-based, in the blamed version
	uint32_t Lines{ 0 };
	std::string Commit;         // the full id
	std::string Author;
	int64_t Time{ 0 };          // seconds since 1970 (the author's)
	std::string Summary;        // the message's first line
	bool Boundary{ false };     // older than the oldest version looked at: the commit is that version's
	std::string Path;           // the file's path in that commit (another one if it was renamed since)
};

struct BlameResult {
	std::vector<BlameHunk> Hunks;
	std::string Error;
	double Seconds{ 0 };
};

// The commits the file's lines (as of version) come from, going back to oldestVersion ("" for the whole history)
BlameResult GitBlame(std::string const& repository, std::string const& version, std::string const& path,
	std::string const& oldestVersion);

// The files that differ between two versions, under a folder ("" for the whole tree), by path; renames are found
// (similar content too)
struct TreeChange {
	enum class Kind { Added, Changed, Removed, Renamed };
	Kind Type{ Kind::Changed };
	std::string Path;           // in the newer version (the older one's for a removed file)
	std::string OldPath;        // a renamed file's in the older version
};
struct TreeDiffResult {
	std::vector<TreeChange> Changes;
	std::string Error;
	double Seconds{ 0 };
};
TreeDiffResult GitTreeDiff(std::string const& repository, std::string const& olderVersion, std::string const& newerVersion,
	std::string const& folder);

// A commit's whole message, with its author and date first
std::optional<std::string> GitCommitText(std::string const& repository, std::string const& commit);

// The releases a function changed in: its definitions' text in each version's file (the parser's, every one of that
// name: #ifdef variants), compared like the file's blobs (FileChanges); "added" where it first appears
std::vector<FileChange> FunctionChanges(std::string const& repository, std::vector<std::string> const& versions,
	std::string const& path, std::string const& function);
