#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//
// A source tree in one version. Paths are relative to the tree's root, with '/' separators ("" is the root).
//
struct SourceEntry {
	std::string Name;
	bool IsDirectory{ false };
};

struct SourceFile {
	std::string Path;
	std::string Key;    // identifies the content: the blob's OID in git, path/size/time in a folder
};

//
// Reads file contents on one thread. The indexer's workers each create their own.
//
class IContentReader {
public:
	virtual ~IContentReader() = default;
	virtual std::optional<std::string> Read(SourceFile const& file) = 0;
};

class ISourceProvider {
public:
	virtual ~ISourceProvider() = default;

	// The repository or folder this was opened from
	virtual std::string const& Location() const = 0;
	virtual bool IsVersioned() const = 0;

	// Newest first. For git, the release tags (v6.12, v6.13-rc1...) and HEAD.
	virtual std::vector<std::string> Versions() const = 0;
	virtual bool SetVersion(std::string const& version) = 0;
	virtual std::string const& Version() const = 0;

	// Directories first, then files, each sorted by name
	virtual std::vector<SourceEntry> ListDirectory(std::string_view dir) const = 0;
	virtual std::optional<std::string> ReadFile(std::string_view path) const = 0;
	virtual std::vector<SourceFile> EnumerateFiles() const = 0;
	virtual std::unique_ptr<IContentReader> CreateReader() const = 0;

	// a file as it is in another version (a folder has only its own)
	virtual std::optional<std::string> ReadFileAt(std::string_view version, std::string_view path) const {
		return version == Version() ? ReadFile(path) : std::nullopt;
	}
};

// A git repository (working tree or bare) if the path is one, otherwise a plain folder
std::unique_ptr<ISourceProvider> OpenSource(std::filesystem::path const& path);

// Orders kernel release names: v6.9 < v6.10-rc1 < v6.10. Names that aren't versions come after, by name.
bool KernelVersionLess(std::string_view a, std::string_view b) noexcept;
