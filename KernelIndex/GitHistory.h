#pragma once

#include "Symbols.h"
#include <cstdint>
#include <functional>
#include <stop_token>
#include <string_view>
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
	std::string Text, PreviousText;     // a definition's history (DefinitionChanges): its text in each ("" where it isn't)
};
std::vector<FileChange> FileChanges(std::vector<std::string> const& versions, std::vector<std::string> const& keys);
// the same with each version's path (from GitFileVersions): a version whose path differs from the one before is a
// rename (when renames is true; else only a change of the keys counts)
std::vector<FileChange> FileChanges(std::vector<std::string> const& versions, std::vector<std::string> const& keys,
	std::vector<std::string> const& paths, bool renames);

// The file's path and blob in each version, followed back through renames: where it isn't at its path in a version,
// the files the next newer version doesn't have any more are looked at (PickRenameSource). "" for both where the
// version doesn't have it.
struct FileVersions {
	std::vector<std::string> Paths, Keys;
};
FileVersions GitFileVersions(std::string const& repository, std::vector<std::string> const& versions, std::string const& path);

// Which of the files gone in a version the one at path (blob key, text newText) came from: the same content anywhere;
// else the most similar (half its lines) with the same name or in the same folder; else, moved and renamed at once,
// the most similar (60%) with the same extension, when there are few enough of those to compare (300).
struct RenameCandidate {
	std::string Path, Key;
};
std::optional<size_t> PickRenameSource(std::string const& path, std::string const& key, std::string_view newText,
	std::vector<RenameCandidate> const& removed, std::function<std::string(RenameCandidate const&)> const& textOf);
double TextSimilarity(std::string_view a, std::string_view b);   // the share of lines in common, 0 to 1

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
// The same for any definition of the kinds given (a struct or union, an enum, a typedef, a macro...); each change
// carries the definitions' text in both versions (Text, PreviousText), so a struct's can be laid out in each. Where it
// first appears in a version, the files changed since the version before are looked through for one defining it
// there: it moved (a Renamed change, its PreviousPath that file) and its history goes on from it
std::vector<FileChange> DefinitionChanges(std::string const& repository, std::vector<std::string> const& versions,
	std::string const& path, std::string const& name, std::vector<SymbolKind> const& kinds);

// A definition's text in another version: the file at path in currentVersion as it was in version (through a
// rename), else the file it moved from (as DefinitionChanges finds it); nullopt when neither defines it
struct DefinitionText {
	std::string Path, Text;
};
std::optional<DefinitionText> GitDefinitionAt(std::string const& repository, std::string const& version,
	std::string const& currentVersion, std::string const& path, std::string const& name, std::vector<SymbolKind> const& kinds);

// A commit: who, when, its message and the files it changed (against its first parent; a root commit's against
// nothing), with the lines added and removed in each (the first MaxStatFiles files; binary ones have none)
struct CommitFile {
	TreeChange::Kind Type{ TreeChange::Kind::Changed };
	std::string Path, OldPath;      // OldPath: a renamed file's before
	uint32_t Added{ 0 }, Removed{ 0 };
	bool Binary{ false }, Counted{ false };
};
struct CommitInfo {
	std::string Id;
	std::string Author, Email, Committer;
	int64_t Time{ 0 }, CommitTime{ 0 };     // the author's and the committer's (seconds since 1970)
	std::string Message;
	std::vector<std::string> Parents;
	std::vector<CommitFile> Files;
	std::string Error;
};
constexpr size_t MaxStatFiles = 2000;
CommitInfo GitCommitInfo(std::string const& repository, std::string const& commit);

// The commits between two versions that changed a file (in newer, not in older: "" for all of its history) at any of
// the paths given (before and after a rename), newest first; merges aren't (their changes are their branches')
struct CommitSummary {
	std::string Id;
	std::string Author;
	int64_t Time{ 0 };
	std::string Summary;
	std::string Path;           // the file's path in it
};
struct FileCommitsResult {
	std::vector<CommitSummary> Commits;
	size_t Walked{ 0 };         // the commits looked at
	std::string Error;
	double Seconds{ 0 };
};
FileCommitsResult GitFileCommits(std::string const& repository, std::string const& newer, std::string const& older,
	std::vector<std::string> const& paths, std::stop_token stop = {});
