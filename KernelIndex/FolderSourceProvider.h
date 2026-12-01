#pragma once

#include "SourceProvider.h"

//
// A kernel tree in a plain folder (an extracted tarball, a checkout). It has one version, named from its
// top-level Makefile (VERSION, PATCHLEVEL, SUBLEVEL, EXTRAVERSION), "working tree" if that can't be read.
//
class FolderSourceProvider final : public ISourceProvider {
public:
	static std::unique_ptr<ISourceProvider> Open(std::filesystem::path const& root);

	std::string const& Location() const override { return m_Location; }
	bool IsVersioned() const override { return false; }
	std::vector<std::string> Versions() const override { return { m_Version }; }
	bool SetVersion(std::string const& version) override { return version == m_Version; }
	std::string const& Version() const override { return m_Version; }

	std::vector<SourceEntry> ListDirectory(std::string_view dir) const override;
	std::optional<std::string> ReadFile(std::string_view path) const override;
	std::vector<SourceFile> EnumerateFiles() const override;
	std::unique_ptr<IContentReader> CreateReader() const override;

	static std::optional<std::string> ReadWholeFile(std::filesystem::path const& path);

private:
	explicit FolderSourceProvider(std::filesystem::path root);
	std::filesystem::path FullPath(std::string_view relative) const;

	std::filesystem::path m_Root;
	std::string m_Location;
	std::string m_Version;
};
