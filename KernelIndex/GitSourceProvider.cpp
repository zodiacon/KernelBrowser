#include "pch.h"
#include "GitSourceProvider.h"
#include <git2.h>

namespace {
	struct LibGit2 {
		LibGit2() { git_libgit2_init(); }
	};

	void EnsureLibGit2() {
		static LibGit2 instance;
	}

	template<typename T, void(*Free)(T*)>
	struct GitPtr {
		T* p{ nullptr };
		GitPtr() = default;
		GitPtr(GitPtr const&) = delete;
		GitPtr& operator=(GitPtr const&) = delete;
		~GitPtr() { if (p) Free(p); }
		T** operator&() { return &p; }
		T* get() const { return p; }
		explicit operator bool() const { return p != nullptr; }
	};

	using TreeEntryPtr = GitPtr<git_tree_entry, git_tree_entry_free>;
	using TreePtr = GitPtr<git_tree, git_tree_free>;
	using BlobPtr = GitPtr<git_blob, git_blob_free>;
	using ObjectPtr = GitPtr<git_object, git_object_free>;

	std::string OidToString(git_oid const* oid) {
		char buffer[GIT_OID_MAX_HEXSIZE + 1];
		git_oid_tostr(buffer, sizeof(buffer), oid);
		return buffer;
	}

	std::optional<std::string> ReadBlob(git_repository* repo, git_oid const* oid) {
		BlobPtr blob;
		if (git_blob_lookup(&blob, repo, oid) != 0)
			return std::nullopt;
		auto data = static_cast<char const*>(git_blob_rawcontent(blob.get()));
		return std::string(data, static_cast<size_t>(git_blob_rawsize(blob.get())));
	}

	class GitReader final : public IContentReader {
	public:
		explicit GitReader(std::string const& repoPath) {
			git_repository_open(&m_Repo, repoPath.c_str());
		}
		~GitReader() override {
			if (m_Repo)
				git_repository_free(m_Repo);
		}
		std::optional<std::string> Read(SourceFile const& file) override {
			git_oid oid;
			if (!m_Repo || git_oid_fromstrn(&oid, file.Key.data(), file.Key.size()) != 0)
				return std::nullopt;
			return ReadBlob(m_Repo, &oid);
		}
	private:
		git_repository* m_Repo{ nullptr };
	};
}

std::unique_ptr<ISourceProvider> GitSourceProvider::Open(std::filesystem::path const& path) {
	EnsureLibGit2();
	auto u8 = path.generic_u8string();
	std::string utf8(reinterpret_cast<char const*>(u8.data()), u8.size());
	git_repository* repo = nullptr;
	if (git_repository_open_ext(&repo, utf8.c_str(), GIT_REPOSITORY_OPEN_NO_SEARCH, nullptr) != 0)
		return nullptr;
	return std::unique_ptr<ISourceProvider>(new GitSourceProvider(repo, git_repository_path(repo)));
}

GitSourceProvider::GitSourceProvider(git_repository* repo, std::string location)
	: m_Repo(repo), m_Location(std::move(location)) {
}

GitSourceProvider::~GitSourceProvider() {
	if (m_Tree)
		git_tree_free(m_Tree);
	git_repository_free(m_Repo);
}

std::vector<std::string> GitSourceProvider::Versions() const {
	std::vector<std::string> versions;
	git_strarray tags{};
	if (git_tag_list(&tags, m_Repo) == 0) {
		for (size_t i = 0; i < tags.count; i++)
			versions.emplace_back(tags.strings[i]);
		git_strarray_dispose(&tags);
	}
	std::ranges::sort(versions, [](auto const& a, auto const& b) { return KernelVersionLess(b, a); });

	ObjectPtr head;
	if (git_revparse_single(&head, m_Repo, "HEAD^{tree}") == 0)
		versions.insert(versions.begin(), "HEAD");
	return versions;
}

bool GitSourceProvider::SetVersion(std::string const& version) {
	git_object* tree = nullptr;
	if (git_revparse_single(&tree, m_Repo, (version + "^{tree}").c_str()) != 0)
		return false;
	if (m_Tree)
		git_tree_free(m_Tree);
	m_Tree = reinterpret_cast<git_tree*>(tree);
	m_Version = version;
	return true;
}

std::vector<SourceEntry> GitSourceProvider::ListDirectory(std::string_view dir) const {
	std::vector<SourceEntry> entries;
	if (!m_Tree)
		return entries;

	TreePtr subtree;
	git_tree const* tree = m_Tree;
	if (!dir.empty()) {
		TreeEntryPtr entry;
		if (git_tree_entry_bypath(&entry, m_Tree, std::string(dir).c_str()) != 0
			|| git_tree_entry_type(entry.get()) != GIT_OBJECT_TREE
			|| git_tree_lookup(&subtree, m_Repo, git_tree_entry_id(entry.get())) != 0)
			return entries;
		tree = subtree.get();
	}

	auto count = git_tree_entrycount(tree);
	entries.reserve(count);
	for (size_t i = 0; i < count; i++) {
		auto entry = git_tree_entry_byindex(tree, i);
		auto type = git_tree_entry_type(entry);
		if (type != GIT_OBJECT_TREE && type != GIT_OBJECT_BLOB)
			continue;   // submodules
		entries.push_back({ git_tree_entry_name(entry), type == GIT_OBJECT_TREE });
	}
	std::ranges::stable_sort(entries, [](auto const& a, auto const& b) { return a.IsDirectory > b.IsDirectory; });
	return entries;
}

std::optional<std::string> GitSourceProvider::ReadFile(std::string_view path) const {
	if (!m_Tree)
		return std::nullopt;
	TreeEntryPtr entry;
	if (git_tree_entry_bypath(&entry, m_Tree, std::string(path).c_str()) != 0
		|| git_tree_entry_type(entry.get()) != GIT_OBJECT_BLOB)
		return std::nullopt;
	return ReadBlob(m_Repo, git_tree_entry_id(entry.get()));
}

std::vector<SourceFile> GitSourceProvider::EnumerateFiles() const {
	std::vector<SourceFile> files;
	if (!m_Tree)
		return files;
	files.reserve(100000);
	git_tree_walk(m_Tree, GIT_TREEWALK_PRE, [](char const* root, git_tree_entry const* entry, void* payload) -> int {
		if (git_tree_entry_type(entry) == GIT_OBJECT_BLOB) {
			auto& files = *static_cast<std::vector<SourceFile>*>(payload);
			files.push_back({ std::string(root) + git_tree_entry_name(entry), OidToString(git_tree_entry_id(entry)) });
		}
		return 0;
		}, &files);
	return files;
}

std::optional<std::string> GitSourceProvider::ReadFileAt(std::string_view version, std::string_view path) const {
	// tag:path
	ObjectPtr object;
	auto spec = std::format("{}:{}", version, path);
	if (git_revparse_single(&object, m_Repo, spec.c_str()) != 0 || git_object_type(object.get()) != GIT_OBJECT_BLOB)
		return std::nullopt;
	return ReadBlob(m_Repo, git_object_id(object.get()));
}

std::unique_ptr<IContentReader> GitSourceProvider::CreateReader() const {
	return std::make_unique<GitReader>(m_Location);
}
