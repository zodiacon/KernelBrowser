#include "pch.h"
#include <GitHistory.h>
#include <git2.h>
#include <SourceProvider.h>
#include <SymbolDb.h>
#include <Resolver.h>
#include <Indexer.h>

namespace fs = std::filesystem;

TEST(Versions, KernelOrder) {
	EXPECT_TRUE(KernelVersionLess("v6.9", "v6.10"));
	EXPECT_TRUE(KernelVersionLess("v6.10-rc1", "v6.10"));
	EXPECT_TRUE(KernelVersionLess("v6.10-rc2", "v6.10-rc10"));
	EXPECT_TRUE(KernelVersionLess("v2.6.39", "v3.0"));
	EXPECT_TRUE(KernelVersionLess("v6.1", "v6.1.5"));
	EXPECT_FALSE(KernelVersionLess("v6.10", "v6.9"));
	EXPECT_TRUE(KernelVersionLess("v6.0", "v2.6.11-tree")) << "names that aren't versions come last";
}

TEST(History, FileChanges) {
	// newest first, as Versions() gives them; "" where the version doesn't have the file
	std::vector<std::string> versions{ "v6.4", "v6.3", "v6.2", "v6.1", "v6.0" };
	std::vector<std::string> keys{ "", "b", "b", "a", "" };
	auto changes = FileChanges(versions, keys);
	ASSERT_EQ(changes.size(), 3u);
	EXPECT_EQ(changes[0].Version, "v6.4");
	EXPECT_EQ(changes[0].Type, FileChange::Kind::Removed);
	EXPECT_EQ(changes[0].Previous, "v6.3");
	EXPECT_EQ(changes[1].Version, "v6.2");
	EXPECT_EQ(changes[1].Type, FileChange::Kind::Changed);
	EXPECT_EQ(changes[1].Previous, "v6.1");
	EXPECT_EQ(changes[2].Version, "v6.1");
	EXPECT_EQ(changes[2].Type, FileChange::Kind::Added);

	// with each version's path: a rename (same content, another path) counts, unless only the keys are to
	std::vector<std::string> moved{ "b", "b", "a" };
	std::vector<std::string> paths{ "new.c", "old.c", "old.c" };
	std::vector<std::string> three{ "v3", "v2", "v1" };
	auto renamed = FileChanges(three, moved, paths, true);
	ASSERT_EQ(renamed.size(), 3u);
	EXPECT_EQ(renamed[0].Type, FileChange::Kind::Renamed);
	EXPECT_EQ(renamed[0].Path, "new.c");
	EXPECT_EQ(renamed[0].PreviousPath, "old.c");
	EXPECT_EQ(renamed[1].Type, FileChange::Kind::Changed);
	EXPECT_EQ(renamed[1].Path, "old.c");
	EXPECT_EQ(FileChanges(three, moved, paths, false).size(), 2u);   // the rename alone isn't a change
}

TEST(History, RenameSource) {
	std::string body;
	for (int i = 0; i < 20; i++)
		body += "line " + std::to_string(i) + "\n";
	std::unordered_map<std::string, std::string> texts{ { "k1", body + "old\n" }, { "k2", "unrelated\n" }, { "k3", "other\n" } };
	auto textOf = [&](RenameCandidate const& c) { return texts[c.Key]; };
	// moved and renamed at once: drivers/a/foo.c -> drivers/b/bar.c
	std::vector<RenameCandidate> removed{ { "drivers/a/zzz.h", "k2" }, { "drivers/a/foo.c", "k1" }, { "drivers/b/x.c", "k3" } };
	auto pick = PickRenameSource("drivers/b/bar.c", "new", body + "new\n", removed, textOf);
	ASSERT_TRUE(pick.has_value());
	EXPECT_EQ(*pick, 1u);
	// the same content anywhere wins
	removed.push_back({ "elsewhere/q.h", "same" });
	EXPECT_EQ(PickRenameSource("drivers/b/bar.c", "same", "", removed, textOf), std::optional<size_t>(3));
	// nothing like it: none
	EXPECT_FALSE(PickRenameSource("drivers/b/bar.c", "new", "completely\ndifferent\n", removed, textOf).has_value());
}

namespace {
	// a throwaway bare repository: each commit the files given (path -> text), tagged, on the one before
	class TestRepository {
	public:
		TestRepository() {
			git_libgit2_init();
			m_Path = std::filesystem::temp_directory_path() / std::format("kb-history-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
			Remove();
			git_repository_init(&m_Repo, m_Path.string().c_str(), 1);
			git_signature_new(&m_Signature, "test", "test@example.invalid", 1700000000, 0);
		}
		~TestRepository() {
			git_signature_free(m_Signature);
			git_commit_free(m_Last);
			git_repository_free(m_Repo);
			Remove();
		}
		void Commit(std::vector<std::pair<std::string, std::string>> const& files, char const* tag) {
			git_index* index = nullptr;
			ASSERT_EQ(git_index_new(&index), 0);
			for (auto const& [path, text] : files) {
				git_index_entry entry{};
				entry.mode = GIT_FILEMODE_BLOB;
				entry.path = path.c_str();
				ASSERT_EQ(git_blob_create_from_buffer(&entry.id, m_Repo, text.data(), text.size()), 0);
				ASSERT_EQ(git_index_add(index, &entry), 0);
			}
			git_oid treeId, commitId;
			ASSERT_EQ(git_index_write_tree_to(&treeId, index, m_Repo), 0);
			git_index_free(index);
			git_tree* tree = nullptr;
			git_tree_lookup(&tree, m_Repo, &treeId);
			git_commit const* parents[] = { m_Last };
			ASSERT_EQ(git_commit_create(&commitId, m_Repo, nullptr, m_Signature, m_Signature, nullptr, tag, tree, m_Last ? 1 : 0, parents), 0);
			git_tree_free(tree);
			git_commit_free(m_Last);
			m_Last = nullptr;
			git_commit_lookup(&m_Last, m_Repo, &commitId);
			git_oid tagId;
			ASSERT_EQ(git_tag_create_lightweight(&tagId, m_Repo, tag, reinterpret_cast<git_object const*>(m_Last), 0), 0);
		}
		std::string Path() const { return m_Path.string(); }
	private:
		void Remove() {
			// git's objects are read-only
			std::error_code ec;
			if (!std::filesystem::exists(m_Path, ec))
				return;
			for (auto const& entry : std::filesystem::recursive_directory_iterator(m_Path, ec))
				std::filesystem::permissions(entry.path(), std::filesystem::perms::owner_write, std::filesystem::perm_options::add, ec);
			std::filesystem::remove_all(m_Path, ec);
		}
		std::filesystem::path m_Path;
		git_repository* m_Repo{ nullptr };
		git_signature* m_Signature{ nullptr };
		git_commit* m_Last{ nullptr };
	};
}

TEST(History, FollowsMoveAndRename) {
	std::string body;
	for (int i = 0; i < 30; i++)
		body += std::format("static int line{} = {};\n", i, i);
	TestRepository repo;
	repo.Commit({ { "drivers/a/foo.c", body + "int old;\n" }, { "drivers/a/other.c", "int other;\n" } }, "v1.0");
	repo.Commit({ { "drivers/b/bar.c", body + "int new;\n" }, { "drivers/a/other.c", "int other;\n" } }, "v1.1");
	repo.Commit({ { "drivers/b/bar.c", body + "int newer;\n" }, { "drivers/a/other.c", "int other;\n" } }, "v1.2");
	auto versions = GitFileVersions(repo.Path(), { "v1.2", "v1.1", "v1.0" }, "drivers/b/bar.c");
	ASSERT_EQ(versions.Paths.size(), 3u);
	EXPECT_EQ(versions.Paths[0], "drivers/b/bar.c");
	EXPECT_EQ(versions.Paths[1], "drivers/b/bar.c");
	EXPECT_EQ(versions.Paths[2], "drivers/a/foo.c");    // moved and renamed in v1.1
	auto changes = FileChanges({ "v1.2", "v1.1", "v1.0" }, versions.Keys, versions.Paths, true);
	ASSERT_EQ(changes.size(), 3u);
	EXPECT_EQ(changes[1].Type, FileChange::Kind::Renamed);
	EXPECT_EQ(changes[1].PreviousPath, "drivers/a/foo.c");
}

TEST(History, DefinitionChanges) {
	// a struct's history: the releases its definition changed in (not the file's other changes), with its text
	TestRepository repo;
	auto file = [](std::string const& members, std::string const& other) {
		return "struct foo {\n" + members + "};\n\nint " + other + "(void) { return 0; }\n";
	};
	repo.Commit({ { "include/foo.h", "int unrelated(void);\n" } }, "v1.0");
	repo.Commit({ { "include/foo.h", file("\tint a;\n", "f") } }, "v1.1");
	repo.Commit({ { "include/foo.h", file("\tint a;\n", "g") } }, "v1.2");          // the function, not the struct
	repo.Commit({ { "include/foo.h", file("\tint a;\n\tlong b;\n", "g") } }, "v1.3");
	auto changes = DefinitionChanges(repo.Path(), { "v1.3", "v1.2", "v1.1", "v1.0" }, "include/foo.h", "foo",
		{ SymbolKind::Struct, SymbolKind::Union });
	ASSERT_EQ(changes.size(), 2u);
	EXPECT_EQ(changes[0].Version, "v1.3");
	EXPECT_EQ(changes[0].Previous, "v1.2");
	EXPECT_NE(changes[0].Text.find("long b;"), std::string::npos);
	EXPECT_EQ(changes[0].PreviousText.find("long b;"), std::string::npos);
	EXPECT_NE(changes[0].PreviousText.find("int a;"), std::string::npos);
	EXPECT_EQ(changes[1].Version, "v1.1");
	EXPECT_EQ(changes[1].Type, FileChange::Kind::Added);
	EXPECT_TRUE(changes[1].PreviousText.empty());
	// the function's history has the other release
	auto functions = FunctionChanges(repo.Path(), { "v1.3", "v1.2", "v1.1", "v1.0" }, "include/foo.h", "g");
	ASSERT_EQ(functions.size(), 1u);
	EXPECT_EQ(functions[0].Version, "v1.2");
}

TEST(History, DefinitionMovedToAnotherFile) {
	// struct foo moves from a.h to b.h in v1.1 (a.h stays, without it): its history goes on in a.h
	TestRepository repo;
	repo.Commit({ { "include/a.h", "struct foo {\n\tint a;\n};\nint other(void);\n" }, { "include/b.h", "int b(void);\n" } }, "v1.0");
	repo.Commit({ { "include/a.h", "struct foo {\n\tint a;\n\tint more;\n};\nint other(void);\n" }, { "include/b.h", "int b(void);\n" } }, "v1.1");
	repo.Commit({ { "include/a.h", "int other(void);\n" }, { "include/b.h", "int b(void);\nstruct foo {\n\tint a;\n\tint more;\n};\n" } }, "v1.2");
	repo.Commit({ { "include/a.h", "int other(void);\n" }, { "include/b.h", "int b(void);\nstruct foo {\n\tlong a;\n\tint more;\n};\n" } }, "v1.3");
	std::vector<std::string> versions{ "v1.3", "v1.2", "v1.1", "v1.0" };
	auto changes = DefinitionChanges(repo.Path(), versions, "include/b.h", "foo", { SymbolKind::Struct, SymbolKind::Union });
	ASSERT_EQ(changes.size(), 4u);
	EXPECT_EQ(changes[0].Type, FileChange::Kind::Changed);     // v1.3: long a
	EXPECT_EQ(changes[1].Version, "v1.2");
	EXPECT_EQ(changes[1].Type, FileChange::Kind::Renamed);     // moved, the same text
	EXPECT_EQ(changes[1].PreviousPath, "include/a.h");
	EXPECT_EQ(changes[1].Path, "include/b.h");
	EXPECT_EQ(changes[2].Version, "v1.1");
	EXPECT_EQ(changes[2].Type, FileChange::Kind::Changed);     // int more, in a.h
	EXPECT_EQ(changes[3].Version, "v1.0");
	EXPECT_EQ(changes[3].Type, FileChange::Kind::Added);
	// its text in an older version, from the file it moved from
	auto at = GitDefinitionAt(repo.Path(), "v1.0", "v1.3", "include/b.h", "foo", { SymbolKind::Struct });
	ASSERT_TRUE(at.has_value());
	EXPECT_EQ(at->Path, "include/a.h");
	EXPECT_NE(at->Text.find("int a;"), std::string::npos);
	EXPECT_EQ(at->Text.find("more"), std::string::npos);
	EXPECT_FALSE(GitDefinitionAt(repo.Path(), "v1.0", "v1.3", "include/b.h", "nothing", { SymbolKind::Struct }).has_value());
}

TEST(History, CommitsAndTheirFiles) {
	std::string body;
	for (int i = 0; i < 30; i++)
		body += std::format("static int line{} = {};\n", i, i);
	TestRepository repo;
	repo.Commit({ { "drivers/a/foo.c", body + "int old;\n" }, { "drivers/a/other.c", "int other;\n" } }, "v1.0");
	repo.Commit({ { "drivers/b/bar.c", body + "int new;\n" }, { "drivers/a/other.c", "int other;\n" } }, "v1.1");
	repo.Commit({ { "drivers/b/bar.c", body + "int newer;\nint more;\n" }, { "drivers/a/other.c", "int other;\n" } }, "v1.2");
	repo.Commit({ { "drivers/b/bar.c", body + "int newer;\nint more;\n" }, { "drivers/a/other.c", "int changed;\n" } }, "v1.3");

	// what changed the file (at either path) between the versions: not v1.3, which changed another one
	auto commits = GitFileCommits(repo.Path(), "v1.3", "v1.0", { "drivers/b/bar.c", "drivers/a/foo.c" });
	EXPECT_TRUE(commits.Error.empty());
	ASSERT_EQ(commits.Commits.size(), 2u);
	EXPECT_EQ(commits.Commits[0].Summary, "v1.2");
	EXPECT_EQ(commits.Commits[1].Summary, "v1.1");
	EXPECT_EQ(commits.Walked, 3u);
	// the whole history: v1.0 added it
	EXPECT_EQ(GitFileCommits(repo.Path(), "v1.3", "", { "drivers/b/bar.c", "drivers/a/foo.c" }).Commits.size(), 3u);

	auto info = GitCommitInfo(repo.Path(), "v1.1");
	EXPECT_TRUE(info.Error.empty());
	EXPECT_EQ(info.Message, "v1.1");
	EXPECT_EQ(info.Author, "test");
	EXPECT_EQ(info.Parents.size(), 1u);
	ASSERT_EQ(info.Files.size(), 1u);
	EXPECT_EQ(info.Files[0].Type, TreeChange::Kind::Renamed);
	EXPECT_EQ(info.Files[0].Path, "drivers/b/bar.c");
	EXPECT_EQ(info.Files[0].OldPath, "drivers/a/foo.c");
	EXPECT_EQ(info.Files[0].Added, 1u);
	EXPECT_EQ(info.Files[0].Removed, 1u);
	// a root commit: everything added
	info = GitCommitInfo(repo.Path(), "v1.0");
	EXPECT_TRUE(info.Parents.empty());
	ASSERT_EQ(info.Files.size(), 2u);
	EXPECT_EQ(info.Files[0].Type, TreeChange::Kind::Added);
	EXPECT_EQ(info.Files[0].Added, 31u);
}

TEST(Language, FromPath) {
	EXPECT_EQ(LanguageFromPath("kernel/sched/core.c"), SourceLanguage::C);
	EXPECT_EQ(LanguageFromPath("include/linux/sched.h"), SourceLanguage::C);
	EXPECT_EQ(LanguageFromPath("arch/x86/entry/entry_64.S"), SourceLanguage::Asm);
	EXPECT_EQ(LanguageFromPath("init/Kconfig"), SourceLanguage::Kconfig);
	EXPECT_EQ(LanguageFromPath("drivers/net/Makefile"), SourceLanguage::Makefile);
	EXPECT_EQ(LanguageFromPath("arch/arm64/boot/dts/x.dtsi"), SourceLanguage::DeviceTree);
}

TEST(SymbolDb, StoreAndFindAcrossVersions) {
	SymbolDb db;
	ASSERT_TRUE(db.OpenInMemory());
	db.BeginTransaction();
	auto v1 = db.GetOrCreateVersion("v6.1");
	auto pending = db.RegisterFiles(v1, { { "kernel/a.c", "oid-a" }, { "kernel/b.c", "oid-b" } });
	ASSERT_EQ(pending.size(), 2u);
	db.StoreDefinitions(pending[0].BlobId, { { "foo", SymbolKind::Function, 10, 4, 20, {} } });
	db.StoreDefinitions(pending[1].BlobId, { { "bar", SymbolKind::Struct, 3, 7, 9, {} }, { "x", SymbolKind::Member, 4, 5, 4, "bar" } });
	db.SetVersionIndexed(v1, true);

	// v6.2 shares a.c's content (same key) under a new path, and changes b.c
	auto v2 = db.GetOrCreateVersion("v6.2");
	pending = db.RegisterFiles(v2, { { "kernel/moved.c", "oid-a" }, { "kernel/b.c", "oid-b2" } });
	ASSERT_EQ(pending.size(), 1u);
	EXPECT_EQ(pending[0].File.Path, "kernel/b.c");
	db.StoreDefinitions(pending[0].BlobId, {});
	db.Commit();

	EXPECT_TRUE(db.IsVersionIndexed("v6.1"));
	EXPECT_FALSE(db.IsVersionIndexed("v6.2"));

	auto foo1 = db.FindDefinitions("v6.1", "foo");
	ASSERT_EQ(foo1.size(), 1u);
	EXPECT_EQ(foo1[0].Path, "kernel/a.c");
	EXPECT_EQ(foo1[0].Line, 10u);

	auto foo2 = db.FindDefinitions("v6.2", "foo");
	ASSERT_EQ(foo2.size(), 1u);
	EXPECT_EQ(foo2[0].Path, "kernel/moved.c");

	EXPECT_EQ(db.FindDefinitions("v6.2", "bar").size(), 0u);
	auto x = db.FindDefinitions("v6.1", "x");
	ASSERT_EQ(x.size(), 1u);
	EXPECT_EQ(x[0].Scope, "bar");

	EXPECT_TRUE(db.NameExists("foo"));
	EXPECT_FALSE(db.NameExists("nothing"));
	EXPECT_EQ(db.FileDefinitions("v6.1", "kernel/b.c").size(), 2u);
}

TEST(Resolver, RanksByKindPathAndArch) {
	std::vector<DefinitionLocation> defs = {
		{ "arch/arm64/kernel/time.c", "f", SymbolKind::Function, 1 },
		{ "arch/x86/kernel/time.c", "f", SymbolKind::Function, 1 },
		{ "include/linux/f.h", "f", SymbolKind::Declaration, 1 },
		{ "tools/include/linux/f.h", "f", SymbolKind::Function, 1 },
	};
	LookupContext context{ "f", "kernel/time/timekeeping.c" };
	auto ranked = RankDefinitions(defs, context);
	ASSERT_EQ(ranked.size(), 4u);
	EXPECT_EQ(ranked[0].Location.Path, "arch/x86/kernel/time.c");
	EXPECT_EQ(ranked.back().Location.Path, "tools/include/linux/f.h");
}

TEST(Resolver, ArchitectureBeatsAsmGeneric) {
	std::vector<DefinitionLocation> defs = {
		{ "include/asm-generic/current.h", "current", SymbolKind::Macro, 8 },
		{ "arch/x86/include/asm/current.h", "current", SymbolKind::Macro, 27 },
		{ "arch/arm64/include/asm/current.h", "current", SymbolKind::Macro, 23 },
	};
	auto ranked = RankDefinitions(defs, { "current", "kernel/sched/core.c" });
	EXPECT_EQ(ranked[0].Location.Path, "arch/x86/include/asm/current.h");
	EXPECT_TRUE(IsConfident(ranked));

	// an architecture without its own: the generic one, not another architecture's
	ranked = RankDefinitions(defs, { "current", "kernel/sched/core.c", LookupHint::None, "riscv" });
	EXPECT_EQ(ranked[0].Location.Path, "include/asm-generic/current.h");
}

TEST(Resolver, HintsFilter) {
	std::vector<DefinitionLocation> defs = {
		{ "include/linux/sched.h", "task", SymbolKind::Struct, 1 },
		{ "include/linux/foo.h", "task", SymbolKind::Member, 1, 0, 0, "foo" },
		{ "kernel/task.c", "task", SymbolKind::Function, 1 },
	};
	LookupContext context{ "task", "kernel/fork.c", LookupHint::Tag };
	auto ranked = RankDefinitions(defs, context);
	ASSERT_EQ(ranked.size(), 1u);
	EXPECT_EQ(ranked[0].Location.Kind, SymbolKind::Struct);

	context.Hint = LookupHint::Member;
	ranked = RankDefinitions(defs, context);
	ASSERT_EQ(ranked.size(), 1u);
	EXPECT_EQ(ranked[0].Location.Kind, SymbolKind::Member);

	context.Hint = LookupHint::None;
	ranked = RankDefinitions(defs, context);
	EXPECT_EQ(ranked.size(), 2u);
	EXPECT_EQ(ranked[0].Location.Kind, SymbolKind::Function);
}

namespace {
	struct TempTree {
		fs::path Root;
		TempTree() {
			Root = fs::temp_directory_path() / std::format("kb-test-{}", ::testing::UnitTest::GetInstance()->random_seed());
			fs::remove_all(Root);
			Write("Makefile", "# SPDX\nVERSION = 6\nPATCHLEVEL = 12\nSUBLEVEL = 3\nEXTRAVERSION =\nNAME = Baby Opossum Posse\n");
			Write("kernel/fork.c", "SYSCALL_DEFINE0(fork)\n{\n\treturn kernel_clone(0);\n}\n");
			Write("include/linux/sched.h", "struct task_struct {\n\tint pid;\n};\n#define TASK_RUNNING 0\n");
			Write("Documentation/x.rst", "text\n");
		}
		~TempTree() {
			std::error_code ec;
			fs::remove_all(Root, ec);
		}
		void Write(std::string const& relative, std::string const& text) {
			auto path = Root / relative;
			fs::create_directories(path.parent_path());
			std::ofstream(path, std::ios::binary) << text;
		}
	};
}

TEST(FolderSource, VersionListingAndIndexing) {
	TempTree tree;
	auto source = OpenSource(tree.Root);
	ASSERT_TRUE(source);
	EXPECT_FALSE(source->IsVersioned());
	EXPECT_EQ(source->Version(), "v6.12.3");

	auto root = source->ListDirectory("");
	ASSERT_GE(root.size(), 4u);
	EXPECT_TRUE(root[0].IsDirectory);
	EXPECT_EQ(root.back().Name, "Makefile");
	EXPECT_TRUE(source->ReadFile("include/linux/sched.h").has_value());
	EXPECT_EQ(source->EnumerateFiles().size(), 4u);

	auto dbPath = tree.Root.parent_path() / (tree.Root.filename().string() + ".db");
	auto stats = Indexer::IndexVersion(tree.Root, "v6.12.3", dbPath, {}, {}, 2);
	EXPECT_TRUE(stats.Error.empty()) << stats.Error;
	EXPECT_EQ(stats.Files, 4u);
	EXPECT_EQ(stats.Parsed, 4u);   // the two C files, the Makefile and the document

	{
		SymbolDb db;
		ASSERT_TRUE(db.Open(dbPath));
		EXPECT_TRUE(db.IsVersionIndexed("v6.12.3"));
		auto fork = db.FindDefinitions("v6.12.3", "sys_fork");
		ASSERT_EQ(fork.size(), 1u);
		EXPECT_EQ(fork[0].Path, "kernel/fork.c");
		EXPECT_EQ(db.FindDefinitions("v6.12.3", "pid").size(), 1u);
		EXPECT_EQ(db.FindDefinitions("v6.12.3", "TASK_RUNNING").size(), 1u);
	}

	// nothing changed: nothing to parse again
	stats = Indexer::IndexVersion(tree.Root, "v6.12.3", dbPath, {}, {}, 2);
	EXPECT_EQ(stats.Parsed, 0u);

	std::error_code ec;
	for (auto suffix : { "", "-wal", "-shm" })
		fs::remove(dbPath.string() + suffix, ec);
}

TEST(Index, ReadInfo) {
	auto path = std::filesystem::temp_directory_path() / "kb-readinfo-test.db";
	for (auto suffix : { "", "-wal", "-shm" })
		std::filesystem::remove(path.string() + suffix);
	{
		SymbolDb db;
		ASSERT_TRUE(db.Open(path));
		db.SetLocation("C:/src/linux");
		db.SetVersionIndexed(db.GetOrCreateVersion("v6.1"), true);
		db.GetOrCreateVersion("v6.2");
	}
	auto info = SymbolDb::ReadInfo(path);
	ASSERT_TRUE(info);
	EXPECT_EQ(info->Location, "C:/src/linux");
	ASSERT_EQ(info->Versions.size(), 2u);
	EXPECT_EQ(info->Versions[0], (std::pair<std::string, bool>{ "v6.2", false }));
	EXPECT_EQ(info->Versions[1], (std::pair<std::string, bool>{ "v6.1", true }));
	EXPECT_FALSE(SymbolDb::ReadInfo(path.parent_path() / "kb-no-such-index.db"));
	for (auto suffix : { "", "-wal", "-shm" })
		std::filesystem::remove(path.string() + suffix);
}
