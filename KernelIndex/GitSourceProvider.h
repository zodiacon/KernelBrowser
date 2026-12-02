#pragma once

#include "SourceProvider.h"

struct git_repository;
struct git_tree;

//
// A kernel git repository, read through libgit2 without a checkout: any tag can be browsed.
// Files are keyed by their blob's OID, so a file that didn't change between versions is indexed once.
//
class GitSourceProvider final : public ISourceProvider {
public:
	static std::unique_ptr<ISourceProvider> Open(std::filesystem::path const& path);
	~GitSourceProvider() override;

	std::string const& Location() const override { return m_Location; }
	bool IsVersioned() const override { return true; }
	std::vector<std::string> Versions() const override;
	bool SetVersion(std::string const& version) override;
	std::string const& Version() const override { return m_Version; }

	std::vector<SourceEntry> ListDirectory(std::string_view dir) const override;
	std::optional<std::string> ReadFile(std::string_view path) const override;
	std::vector<SourceFile> EnumerateFiles() const override;
	std::unique_ptr<IContentReader> CreateReader() const override;
	std::optional<std::string> ReadFileAt(std::string_view version, std::string_view path) const override;

private:
	GitSourceProvider(git_repository* repo, std::string location);

	git_repository* m_Repo;
	git_tree* m_Tree{ nullptr };
	std::string m_Location;
	std::string m_Version;
};
