#include "pch.h"
#include "FolderSourceProvider.h"
#include <fstream>

namespace fs = std::filesystem;

namespace {
	std::string ToUtf8(fs::path const& path) {
		auto s = path.generic_u8string();
		return std::string(reinterpret_cast<char const*>(s.data()), s.size());
	}

	fs::path FromUtf8(std::string_view s) {
		return fs::path(std::u8string_view(reinterpret_cast<char8_t const*>(s.data()), s.size()));
	}

	std::string_view Trim(std::string_view s) noexcept {
		while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
			s.remove_prefix(1);
		while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
			s.remove_suffix(1);
		return s;
	}

	// "v6.12.3-rc1" from the top-level Makefile's first lines
	std::string VersionFromMakefile(fs::path const& root) {
		auto text = FolderSourceProvider::ReadWholeFile(root / "Makefile");
		if (!text)
			return {};
		std::string_view version, patchlevel, sublevel, extra;
		std::string_view rest = *text;
		for (int lines = 0; lines < 20 && !rest.empty(); lines++) {
			auto eol = rest.find('\n');
			auto line = rest.substr(0, eol);
			rest = eol == std::string_view::npos ? std::string_view{} : rest.substr(eol + 1);
			auto eq = line.find('=');
			if (eq == std::string_view::npos)
				continue;
			auto name = Trim(line.substr(0, eq));
			auto value = Trim(line.substr(eq + 1));
			if (name == "VERSION") version = value;
			else if (name == "PATCHLEVEL") patchlevel = value;
			else if (name == "SUBLEVEL") sublevel = value;
			else if (name == "EXTRAVERSION") extra = value;
		}
		if (version.empty() || patchlevel.empty())
			return {};
		auto result = std::format("v{}.{}", version, patchlevel);
		if (!sublevel.empty() && sublevel != "0")
			result += std::format(".{}", sublevel);
		result += extra;
		return result;
	}

	class FolderReader final : public IContentReader {
	public:
		explicit FolderReader(fs::path root) : m_Root(std::move(root)) {}
		std::optional<std::string> Read(SourceFile const& file) override {
			return FolderSourceProvider::ReadWholeFile(m_Root / FromUtf8(file.Path));
		}
	private:
		fs::path m_Root;
	};
}

std::unique_ptr<ISourceProvider> FolderSourceProvider::Open(fs::path const& root) {
	std::error_code ec;
	if (!fs::is_directory(root, ec))
		return nullptr;
	return std::unique_ptr<ISourceProvider>(new FolderSourceProvider(fs::absolute(root, ec)));
}

FolderSourceProvider::FolderSourceProvider(fs::path root) : m_Root(std::move(root)) {
	m_Location = ToUtf8(m_Root);
	m_Version = VersionFromMakefile(m_Root);
	if (m_Version.empty())
		m_Version = "working tree";
}

fs::path FolderSourceProvider::FullPath(std::string_view relative) const {
	return relative.empty() ? m_Root : m_Root / FromUtf8(relative);
}

std::vector<SourceEntry> FolderSourceProvider::ListDirectory(std::string_view dir) const {
	std::vector<SourceEntry> entries;
	std::error_code ec;
	for (auto it = fs::directory_iterator(FullPath(dir), fs::directory_options::skip_permission_denied, ec);
		!ec && it != fs::directory_iterator(); it.increment(ec)) {
		auto name = ToUtf8(it->path().filename());
		if (name == ".git")
			continue;
		entries.push_back({ std::move(name), it->is_directory(ec) });
	}
	std::ranges::sort(entries, [](auto const& a, auto const& b) {
		if (a.IsDirectory != b.IsDirectory)
			return a.IsDirectory;
		return a.Name < b.Name;
		});
	return entries;
}

std::optional<std::string> FolderSourceProvider::ReadFile(std::string_view path) const {
	return ReadWholeFile(FullPath(path));
}

std::optional<std::string> FolderSourceProvider::ReadWholeFile(fs::path const& path) {
	std::ifstream in(path, std::ios::binary);
	if (!in)
		return std::nullopt;
	in.seekg(0, std::ios::end);
	auto size = static_cast<size_t>(in.tellg());
	in.seekg(0);
	std::string text(size, '\0');
	if (size && !in.read(text.data(), size))
		return std::nullopt;
	return text;
}

std::vector<SourceFile> FolderSourceProvider::EnumerateFiles() const {
	std::vector<SourceFile> files;
	files.reserve(100000);
	std::error_code ec;
	auto rootLength = m_Location.size() + 1;
	for (auto it = fs::recursive_directory_iterator(m_Root, fs::directory_options::skip_permission_denied, ec);
		!ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
		if (it->is_directory(ec)) {
			if (it->path().filename() == ".git")
				it.disable_recursion_pending();
			continue;
		}
		if (!it->is_regular_file(ec))
			continue;
		auto full = ToUtf8(it->path());
		if (full.size() <= rootLength)
			continue;
		auto size = it->file_size(ec);
		auto time = it->last_write_time(ec).time_since_epoch().count();
		auto path = full.substr(rootLength);
		auto key = std::format("{}|{}|{}", path, size, time);
		files.push_back({ std::move(path), std::move(key) });
	}
	return files;
}

std::unique_ptr<IContentReader> FolderSourceProvider::CreateReader() const {
	return std::make_unique<FolderReader>(m_Root);
}
