#include "pch.h"
#include <StructLayout.h>
#include <CodeText.h>
#include <Kconfig.h>
#include <TextSearch.h>
#include <SymbolDb.h>
#include <set>

namespace {
	std::vector<SearchHit> Search(std::string_view text, SearchOptions options) {
		TextMatcher matcher;
		std::string error;
		EXPECT_TRUE(matcher.Compile(options, error)) << error;
		return TextSearch::SearchText(matcher, options, "a.c", text);
	}

	SearchOptions Literal(std::string pattern) {
		SearchOptions o;
		o.Pattern = std::move(pattern);
		return o;
	}
}

TEST(CodeText, BlanksCommentsStringsAndIncludePaths) {
	std::string_view text =
		"#include <linux/sched.h>\n"
		"/* a comment\n spanning */ int x; // tail\n"
		"char *s = \"str\\\"ing\"; char c = '\\'';\n";
	auto blanked = BlankCommentsAndStrings(text);
	ASSERT_EQ(blanked.size(), text.size());
	EXPECT_EQ(std::ranges::count(blanked, '\n'), std::ranges::count(text, '\n'));
	EXPECT_EQ(blanked.find("sched"), std::string::npos);
	EXPECT_EQ(blanked.find("comment"), std::string::npos);
	EXPECT_EQ(blanked.find("tail"), std::string::npos);
	EXPECT_EQ(blanked.find("ing"), std::string::npos);
	EXPECT_EQ(blanked.find("int x;"), text.find("int x;"));
	EXPECT_NE(blanked.find("char c ="), std::string::npos);
}

TEST(CodeText, CollectsIdentifiers) {
	auto blanked = BlankCommentsAndStrings("static int foo(struct bar *b) { return b->baz + 0x10UL + foo2; } /* qux */");
	auto ids = CollectIdentifiers(blanked);
	std::set<std::string_view> set(ids.begin(), ids.end());
	EXPECT_EQ(set, (std::set<std::string_view>{ "foo", "bar", "baz", "foo2" }));   // no keywords, 'b', numbers, comments
}

TEST(Kconfig, Symbols) {
	std::string_view text =
		"# SPDX\n"
		"menu \"Scheduler\"\n"
		"\n"
		"config SCHED_CORE\n"
		"\tbool \"Core scheduling\"\n"
		"\tdepends on SCHED_SMT\n"
		"\thelp\n"
		"\t  Text.\n"
		"\n"
		"menuconfig CGROUPS\n"
		"\tbool\n"
		"endmenu\n"
		"source \"kernel/Kconfig.hz\"\n";
	auto defs = ParseKconfig(text);
	ASSERT_EQ(defs.size(), 2u);
	EXPECT_EQ(defs[0].Name, "CONFIG_SCHED_CORE");
	EXPECT_EQ(defs[0].Kind, SymbolKind::Config);
	EXPECT_EQ(defs[0].Line, 3u);
	EXPECT_EQ(defs[0].Column, 7u);
	EXPECT_EQ(defs[0].EndLine, 7u);    // the help, not the blank line after it
	EXPECT_EQ(defs[1].Name, "CONFIG_CGROUPS");
	EXPECT_EQ(defs[1].EndLine, 10u);

	auto make = BlankMakefileComments("obj-$(CONFIG_SCHED_CORE) += core.o # CONFIG_NOT\n");
	auto ids = CollectIdentifiers(make);
	EXPECT_NE(std::ranges::find(ids, "CONFIG_SCHED_CORE"), ids.end());
	EXPECT_EQ(std::ranges::find(ids, "CONFIG_NOT"), ids.end());
}

TEST(Search, LiteralCaseAndWords) {
	std::string_view text = "int Count;\nint count_all = count + 1;\n\tcount++;\n";
	auto hits = Search(text, Literal("count"));
	ASSERT_EQ(hits.size(), 4u);
	EXPECT_EQ(hits[0].Line, 0u);
	EXPECT_EQ(hits[0].Column, 4u);
	EXPECT_EQ(hits[3].Line, 2u);
	EXPECT_EQ(hits[3].Column, 1u);
	EXPECT_EQ(hits[3].Text, "\tcount++;");

	auto o = Literal("count");
	o.MatchCase = true;
	EXPECT_EQ(Search(text, o).size(), 3u);
	o.WholeWord = true;
	EXPECT_EQ(Search(text, o).size(), 2u);
}

TEST(Search, RegexAndCodeOnly) {
	std::string_view text = "void f(void) {\n\tspin_lock(&l); /* spin_lock here */\n\tspin_unlock(&l);\n}\n";
	SearchOptions o;
	o.Pattern = "spin_(un)?lock";
	o.Regex = true;
	EXPECT_EQ(Search(text, o).size(), 3u);
	o.CodeOnly = true;
	auto hits = Search(text, o);
	ASSERT_EQ(hits.size(), 2u);
	EXPECT_EQ(hits[1].Line, 2u);
	EXPECT_EQ(hits[1].Length, 11u);

	o.Pattern = "^}";
	EXPECT_EQ(Search(text, o).size(), 1u);

	TextMatcher bad;
	std::string error;
	o.Pattern = "(unclosed";
	EXPECT_FALSE(bad.Compile(o, error));
	EXPECT_FALSE(error.empty());
}

TEST(Search, FileFilter) {
	EXPECT_TRUE(MatchesFileFilter("kernel/sched/core.c", ""));
	EXPECT_TRUE(MatchesFileFilter("kernel/sched/core.c", "*.c;*.h"));
	EXPECT_FALSE(MatchesFileFilter("kernel/sched/Makefile", "*.c;*.h"));
	EXPECT_TRUE(MatchesFileFilter("kernel/sched/core.c", "kernel/sched"));
	EXPECT_FALSE(MatchesFileFilter("kernel/schedx/core.c", "kernel/sched"));
	EXPECT_TRUE(MatchesFileFilter("drivers/net/ethernet/intel/e1000/e1000_main.c", "net"));
	EXPECT_TRUE(MatchesFileFilter("arch/x86/kernel/process.c", "arch/*/kernel/*.c"));
	EXPECT_FALSE(MatchesFileFilter("Documentation/sched.rst", "!Documentation"));
	EXPECT_TRUE(MatchesFileFilter("kernel/fork.c", "!Documentation"));
	EXPECT_FALSE(MatchesFileFilter("tools/x.c", "*.c, !tools"));
	EXPECT_TRUE(WildcardMatch("abcde", "a*c?e"));
	EXPECT_FALSE(WildcardMatch("abcd", "a*c?e"));
}

TEST(SymbolDb, ReferencesAndSymbolSearch) {
	SymbolDb db;
	ASSERT_TRUE(db.OpenInMemory());
	db.BeginTransaction();
	auto v = db.GetOrCreateVersion("v1");
	auto pending = db.RegisterFiles(v, { { "a.c", "k1" }, { "b.c", "k2" } });
	ASSERT_EQ(pending.size(), 2u);
	std::vector<std::string_view> a = { "schedule", "task_struct" }, b = { "schedule" };
	db.StoreDefinitions(pending[0].BlobId, { { "schedule", SymbolKind::Function, 1, 0, 5, {} },
		{ "SCHED_FIFO", SymbolKind::Macro, 7, 8, 7, {} }, { "sched_x", SymbolKind::Member, 9, 4, 9, "s" } }, a);
	db.StoreDefinitions(pending[1].BlobId, {}, b);
	db.SetVersionIndexed(v, true);
	db.Commit();

	auto files = db.FindReferenceFiles("v1", "schedule");
	ASSERT_EQ(files.size(), 2u);
	EXPECT_EQ(files[0].Path, "a.c");
	EXPECT_EQ(files[1].Key, "k2");
	EXPECT_EQ(db.FindReferenceFiles("v1", "task_struct").size(), 1u);
	EXPECT_TRUE(db.FindReferenceFiles("v1", "nothing").empty());

	auto found = db.SearchSymbols("v1", "sched", 10);
	ASSERT_EQ(found.size(), 2u);       // the member isn't listed; SCHED_FIFO found through upper case
	EXPECT_EQ(found[0].Name, "schedule");
	EXPECT_EQ(found[1].Name, "SCHED_FIFO");
	EXPECT_EQ(db.SearchSymbols("v1", "edu", 10).size(), 1u);   // a substring
}

TEST(Text, FollowLine) {
	std::vector<std::string_view> lines{ "a", "\tint x;", "b", "", "\tint x;  ", "c" };
	EXPECT_EQ(FollowLine(lines, 1, "int x;"), 1u);       // still there
	EXPECT_EQ(FollowLine(lines, 3, "int x;"), 4u);       // the nearest: 4 is one away, 1 two
	EXPECT_EQ(FollowLine(lines, 0, "c"), 5u);
	EXPECT_EQ(FollowLine(lines, 2, "gone"), 2u);         // nowhere: it stays
	EXPECT_EQ(FollowLine(lines, 40, "gone"), 5u);        // within the file
	EXPECT_EQ(FollowLine(lines, 2, ""), 2u);
	EXPECT_EQ(TrimLine("  x y \r"), "x y");
}

TEST(Text, FindExports) {
	std::string_view text =
		"int a(void) { return 0; }\n"
		"EXPORT_SYMBOL(a);\n"
		"EXPORT_SYMBOL_GPL(b);\n"
		"EXPORT_SYMBOL_NS_GPL(c, \"CXL\");\n"
		"/* EXPORT_SYMBOL(d); */\n"
		"EXPORT_SYMBOL_FOR_MODULES(e, \"kvm,kvm-intel\");\n"
		"#define EXPORT_SYMBOL(sym) __EXPORT_SYMBOL(sym, \"\", \"\")\n";
	auto exports = FindExports(text);
	ASSERT_EQ(exports.size(), 5u);   // not the comment's; the #define's parameter is one (harmless: no such function)
	EXPECT_EQ(exports[0].Name, "a");
	EXPECT_FALSE(exports[0].Gpl);
	EXPECT_EQ(exports[0].Line, 1u);
	EXPECT_TRUE(exports[1].Gpl);
	EXPECT_EQ(exports[2].Name, "c");
	EXPECT_TRUE(exports[2].Gpl);
	EXPECT_EQ(exports[2].Namespace, "CXL");
	EXPECT_EQ(exports[3].Name, "e");
	EXPECT_EQ(exports[3].Modules, "kvm,kvm-intel");
}

TEST(Kconfig, EntryAndSelectors) {
	std::string_view text =
		"config FOO\n"
		"\tbool \"Foo\"\n"
		"\tdepends on BAR && (BAZ || !QUX)\n"
		"\tdepends on ARCH = \"x86\" || COMPILE_TEST\n"
		"\tselect LIB if BAR\n"
		"\timply OPT\n"
		"\thelp\n"
		"\t  select NOTREALLY in the help.\n"
		"\n"
		"menuconfig OTHER\n"
		"\ttristate\n"
		"\tselect LIB\n"
		"config THIRD\n"
		"\tselect LIBRARY\n";
	auto entry = ParseKconfigEntry(text.substr(0, text.find("menuconfig")));
	ASSERT_EQ(entry.DependsOn.size(), 2u);
	EXPECT_EQ(entry.DependsOn[0], "BAR && (BAZ || !QUX)");
	EXPECT_EQ(entry.Selects, std::vector<std::string>{ "LIB" });
	EXPECT_EQ(entry.Implies, std::vector<std::string>{ "OPT" });
	EXPECT_EQ(KconfigSymbols(entry.DependsOn[0]), (std::vector<std::string>{ "BAR", "BAZ", "QUX" }));
	EXPECT_EQ(KconfigSymbols(entry.DependsOn[1]), (std::vector<std::string>{ "ARCH", "COMPILE_TEST" }));
	auto lib = KconfigSelectors(text, "LIB");
	ASSERT_EQ(lib.size(), 2u);
	EXPECT_EQ(lib[0], (std::pair<std::string, bool>{ "FOO", false }));
	EXPECT_EQ(lib[1], (std::pair<std::string, bool>{ "OTHER", false }));
	EXPECT_EQ(KconfigSelectors(text, "OPT"), (std::vector<std::pair<std::string, bool>>{ { "FOO", true } }));
	EXPECT_TRUE(KconfigSelectors(text, "NOTREALLY").empty());
}

TEST(Layout, DebugOptions) {
	EXPECT_TRUE(IsDebugOption("CONFIG_DEBUG_LOCK_ALLOC"));
	EXPECT_TRUE(IsDebugOption("CONFIG_LOCKDEP"));
	EXPECT_TRUE(IsDebugOption("CONFIG_PREEMPT_RT"));
	EXPECT_FALSE(IsDebugOption("CONFIG_SLUB_DEBUG"));
	EXPECT_FALSE(IsDebugOption("CONFIG_SMP"));
	EXPECT_EQ(DebugOnlyCondition("ifdef CONFIG_DEBUG_MUTEXES"), std::optional<bool>(true));
	EXPECT_EQ(DebugOnlyCondition("ifndef CONFIG_PREEMPT_RT"), std::optional<bool>(false));
	EXPECT_EQ(DebugOnlyCondition("if !IS_ENABLED(CONFIG_KASAN)"), std::optional<bool>(false));
	EXPECT_EQ(DebugOnlyCondition("if defined(CONFIG_LOCKDEP) || defined(CONFIG_DEBUG_X)"), std::optional<bool>(true));
	EXPECT_FALSE(DebugOnlyCondition("ifdef CONFIG_SMP").has_value());
	EXPECT_FALSE(DebugOnlyCondition("if defined(CONFIG_LOCKDEP) && defined(CONFIG_SMP)").has_value());
	// struct mutex's shape, without a .config: the debugging fields out, the spinning one in
	LayoutOracle none;
	auto mutex = LayOut("\tlong owner;\n#ifdef CONFIG_MUTEX_SPIN_ON_OWNER\n\tint osq;\n#endif\n#ifdef CONFIG_DEBUG_MUTEXES\n\tvoid *magic;\n#endif\n"
		"#ifndef CONFIG_PREEMPT_RT\n\tint wait;\n#else\n\tlong rt[4];\n#endif\n", false, none);
	EXPECT_EQ(mutex.Size, 16u);
}
