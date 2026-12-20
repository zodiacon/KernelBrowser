#include "pch.h"
#include <StructLayout.h>
#include <CodeText.h>
#include <Kconfig.h>
#include <Syscalls.h>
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
	auto selects = KconfigSelects(text);
	ASSERT_GE(selects.size(), 1u);
	EXPECT_EQ(selects[0].Target, "LIB");
	EXPECT_EQ(selects[0].Condition, "BAR");
	EXPECT_TRUE(selects[1].Condition.empty());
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
	// a conjunction needing a debugging option on is false with them off, whatever the rest is
	EXPECT_EQ(DebugOnlyCondition("if defined(CONFIG_LOCKDEP) && defined(CONFIG_SMP)"), std::optional<bool>(true));
	EXPECT_EQ(DebugOnlyCondition("if defined(CONFIG_TRACE_BRANCH_PROFILING) && !defined(DISABLE_BRANCH_PROFILING) && !defined(__CHECKER__)"),
		std::optional<bool>(true));
	EXPECT_FALSE(DebugOnlyCondition("if !defined(CONFIG_LOCKDEP) && defined(CONFIG_SMP)").has_value());
	EXPECT_FALSE(DebugOnlyCondition("if defined(CONFIG_LOCKDEP) || defined(CONFIG_SMP)").has_value());
	// struct mutex's shape, without a .config: the debugging fields out, the spinning one in
	LayoutOracle none;
	auto mutex = LayOut("\tlong owner;\n#ifdef CONFIG_MUTEX_SPIN_ON_OWNER\n\tint osq;\n#endif\n#ifdef CONFIG_DEBUG_MUTEXES\n\tvoid *magic;\n#endif\n"
		"#ifndef CONFIG_PREEMPT_RT\n\tint wait;\n#else\n\tlong rt[4];\n#endif\n", false, none);
	EXPECT_EQ(mutex.Size, 16u);
}

TEST(Kconfig, EnclosingAndEvaluate) {
	std::string_view text =
		"menu \"Networking\"\n"           // 0
		"\tdepends on NET\n"                 // 1
		"\n"                                  // 2
		"if INET\n"                           // 3
		"choice\n"                            // 4
		"\tprompt \"Congestion\"\n"       // 5
		"\tdepends on TCP\n"                 // 6
		"config CUBIC\n"                      // 7
		"\tbool \"Cubic\"\n"             // 8
		"\tdefault y if X86\n"               // 9
		"endchoice\n"                         // 10
		"endif\n"                             // 11
		"config AFTER\n"                      // 12
		"endmenu\n"                           // 13
		"config OUTSIDE\n";                   // 14
	auto scope = KconfigEnclosing(text, 7);
	EXPECT_EQ(scope.Conditions, (std::vector<std::string>{ "NET", "INET", "TCP" }));
	ASSERT_EQ(scope.Blocks.size(), 3u);
	EXPECT_EQ(scope.Blocks[0], "menu \"Networking\" (depends on NET)");
	EXPECT_EQ(scope.Blocks[1], "if INET");
	EXPECT_EQ(scope.Choice, "choice \"Congestion\"");
	EXPECT_EQ(KconfigEnclosing(text, 12).Conditions, std::vector<std::string>{ "NET" });
	EXPECT_TRUE(KconfigEnclosing(text, 14).Conditions.empty());
	auto entry = ParseKconfigEntry("config CUBIC\n\tbool \"Cubic\"\n\tdefault y if X86\n\tdefault m\n");
	EXPECT_EQ(entry.Type, "bool");
	EXPECT_EQ(entry.Defaults, (std::vector<std::string>{ "y if X86", "m" }));

	std::unordered_map<std::string, std::string> values{ { "A", "y" }, { "B", "m" }, { "HZ", "250" }, { "ARCH", "x86" } };
	auto value = [&](std::string const& s) { auto it = values.find(s); return it == values.end() ? std::string() : it->second; };
	EXPECT_EQ(EvaluateKconfig("A && B", value), std::optional<int>(1));
	EXPECT_EQ(EvaluateKconfig("A && !C", value), std::optional<int>(2));
	EXPECT_EQ(EvaluateKconfig("C || (B && A)", value), std::optional<int>(1));
	EXPECT_EQ(EvaluateKconfig("HZ >= 100 && ARCH = \"x86\"", value), std::optional<int>(2));
	EXPECT_EQ(EvaluateKconfig("C != n", value), std::optional<int>(0));
	EXPECT_FALSE(EvaluateKconfig("A &&", value).has_value());
}

TEST(Syscalls, TableAndIoctls) {
	auto entries = ParseSyscallTable(
		"# comment\n"
		"0\tcommon\tread\t\t\tsys_read\n"
		"\n"
		"13\t64\trt_sigaction\t\tsys_rt_sigaction\n"
		"15\t64\trt_sigreturn\t\tsys_rt_sigreturn/ptregs\n"
		"335\tcommon\treserved\n"
		"512\tx32\trt_sigaction\t\tcompat_sys_rt_sigaction\tcompat_sys_x\n");
	ASSERT_EQ(entries.size(), 5u);
	EXPECT_EQ(entries[0].Number, 0u);
	EXPECT_EQ(entries[0].Name, "read");
	EXPECT_EQ(entries[0].Entry, "sys_read");
	EXPECT_EQ(entries[0].Line, 1u);
	EXPECT_EQ(entries[2].Entry, "sys_rt_sigreturn");
	EXPECT_TRUE(entries[3].Entry.empty());
	EXPECT_EQ(entries[4].Abi, "x32");
	EXPECT_EQ(entries[4].Compat, "compat_sys_x");
	EXPECT_EQ(SyscallTablePaths("x86").front(), "arch/x86/entry/syscalls/syscall_64.tbl");

	auto ioctl = ParseIoctlDefine("#define KVM_GET_REGS              _IOR(KVMIO,  0x81, struct kvm_regs)");
	ASSERT_TRUE(ioctl.has_value());
	EXPECT_EQ(ioctl->Name, "KVM_GET_REGS");
	EXPECT_EQ(ioctl->Direction, "read");
	EXPECT_EQ(ioctl->Type, "KVMIO");
	EXPECT_EQ(ioctl->Number, "0x81");
	EXPECT_EQ(ioctl->Argument, "struct kvm_regs");
	EXPECT_EQ(ParseIoctlDefine("# define FOO _IOWR('f', 2, int)")->Direction, "read/write");
	EXPECT_EQ(ParseIoctlDefine("#define BAR _IO(0xAE, 0x01)")->Direction, "none");
	EXPECT_EQ(ParseIoctlDefine("#define BAZ _IOW(X, sizeof(int), __u32)")->Number, "sizeof(int)");
	EXPECT_FALSE(ParseIoctlDefine("#define QUX 5").has_value());
	// continued over lines
	ioctl = ParseIoctlDefine("#define BTRFS_IOC_SNAP_CREATE _IOW(BTRFS_IOCTL_MAGIC, 1, \\\r\n\t\t\t\t   struct btrfs_ioctl_vol_args)");
	ASSERT_TRUE(ioctl.has_value());
	EXPECT_EQ(ioctl->Type, "BTRFS_IOCTL_MAGIC");
	EXPECT_EQ(ioctl->Number, "1");
	EXPECT_EQ(ioctl->Argument, "struct btrfs_ioctl_vol_args");
	ioctl = ParseIoctlDefine("#define KVM_SET_USER_MEMORY_REGION \\\n\t_IOW(KVMIO, 0x46, \\ \n\tstruct kvm_userspace_memory_region)");
	ASSERT_TRUE(ioctl.has_value());
	EXPECT_EQ(ioctl->Number, "0x46");
	EXPECT_EQ(ioctl->Argument, "struct kvm_userspace_memory_region");
}

TEST(Syscalls, Parameters) {
	EXPECT_EQ(SyscallParameters("SYSCALL_DEFINE3(read, unsigned int, fd, char __user *, buf, size_t, count)"),
		std::optional<std::string>("unsigned int fd, char __user *buf, size_t count"));
	EXPECT_EQ(SyscallParameters("SYSCALL_DEFINE0(getpid)"), std::optional<std::string>("void"));
	EXPECT_EQ(SyscallParameters("SYSCALL32_DEFINE0(sigreturn)"), std::optional<std::string>("void"));
	EXPECT_EQ(SyscallParameters("COMPAT_SYSCALL_DEFINE2(foo, int, a,\n\t\tcompat_uptr_t, b)\n{"),
		std::optional<std::string>("int a, compat_uptr_t b"));
	EXPECT_EQ(SyscallParameters("asmlinkage long sys_ni_syscall(void)"), std::optional<std::string>("void"));
	EXPECT_FALSE(SyscallParameters("SYSCALL_DEFINE2(broken, int").has_value());
}

TEST(Syscalls, IoctlEncoding) {
	// KVM_GET_REGS = _IOR(KVMIO, 0x81, struct kvm_regs): 0x8090ae81 with the 144-byte struct (x86)
	auto generic = IoctlEncodingFor("x86");
	EXPECT_EQ(EncodeIoctl(generic, "read", 0xae, 0x81, 144), 0x8090ae81u);
	// FIONBIO-like _IOW('f', 126, int) = 0x4004667e
	EXPECT_EQ(EncodeIoctl(generic, "write", 'f', 126, 4), 0x4004667eu);
	EXPECT_EQ(EncodeIoctl(generic, "none", 0xae, 0x01, 0), 0xae01u);
	EXPECT_EQ(EncodeIoctl(generic, "read/write", 'T', 1, 8), 0xc0085401u);
	// powerpc: 3 direction bits from bit 29, read 2: _IOR('t', 18, int) = 0x40047412
	EXPECT_EQ(EncodeIoctl(IoctlEncodingFor("powerpc"), "read", 't', 18, 4), 0x40047412u);
	// a character constant in an expression
	EXPECT_EQ(EvaluateConstant("'f'", [](std::string const&) { return std::optional<int64_t>(); }), std::optional<int64_t>(0x66));
	EXPECT_EQ(EvaluateConstant("'\\x12' + 1", [](std::string const&) { return std::optional<int64_t>(); }), std::optional<int64_t>(0x13));
}

TEST(Syscalls, UnpackIoctl) {
	auto x86 = IoctlEncodingFor("x86");
	auto fields = UnpackIoctl(x86, 0x40104D00);       // MTRRIOC_ADD_ENTRY: _IOW('M', 0, struct mtrr_sentry)
	EXPECT_EQ(fields.Direction, "write");
	EXPECT_EQ(fields.Type, 'M');
	EXPECT_EQ(fields.Number, 0u);
	EXPECT_EQ(fields.Size, 16u);
	EXPECT_EQ(UnpackIoctl(x86, 0x8090ae81).Direction, "read");
	EXPECT_EQ(UnpackIoctl(x86, 0xC0186201).Direction, "read/write");
	EXPECT_EQ(UnpackIoctl(x86, 0x5401).Direction, "none");
	// the round trip, powerpc's way too
	auto ppc = IoctlEncodingFor("powerpc");
	auto value = EncodeIoctl(ppc, "read/write", 'f', 3, 200);
	fields = UnpackIoctl(ppc, value);
	EXPECT_EQ(fields.Direction, "read/write");
	EXPECT_EQ(fields.Size, 200u);
	EXPECT_EQ(fields.Type, 'f');
	EXPECT_EQ(fields.Number, 3u);

	EXPECT_EQ(ParseIoctlNumber("0x40104d00"), 0x40104D00u);
	EXPECT_EQ(ParseIoctlNumber(" 0X5401 "), 0x5401u);
	EXPECT_EQ(ParseIoctlNumber("21505"), 21505u);
	EXPECT_EQ(ParseIoctlNumber("0x40104d00UL"), 0x40104D00u);
	EXPECT_FALSE(ParseIoctlNumber("KVM_RUN"));
	EXPECT_FALSE(ParseIoctlNumber("0x"));
	EXPECT_FALSE(ParseIoctlNumber("0x1234567890"));
}

TEST(Layout, Compare) {
	LayoutOracle oracle;
	auto before = LayOut("\tint a;\n\tvoid *p;\n\tchar name[16];\n\tunion {\n\t\tint x;\n\t\tlong y;\n\t};\n", false, oracle);
	auto after = LayOut("\tint a;\n\tint added;\n\tvoid *p;\n\tchar name[32];\n\tunion {\n\t\tint x;\n\t\tlong y;\n\t};\n", false, oracle);
	ASSERT_TRUE(before.Complete && after.Complete);
	auto diff = CompareLayouts(before, after);
	EXPECT_EQ(diff.Added, 1u);
	EXPECT_EQ(diff.Removed, 0u);
	EXPECT_EQ(diff.Resized, 1u);                          // name
	EXPECT_EQ(diff.Moved, 2u);                            // the anonymous union's x and y (p and name stay)
	EXPECT_EQ(diff.Retyped, 0u);                          // an array's type is its element's: the size says it
	// in order: a, the hole (before only), added, p, ...
	ASSERT_GE(diff.Rows.size(), 4u);
	EXPECT_TRUE(diff.Rows[0].Before && diff.Rows[0].After && !diff.Rows[0].Changed());
	EXPECT_TRUE(diff.Rows[1].Before && !diff.Rows[1].After);
	EXPECT_TRUE(before.Fields[*diff.Rows[1].Before].Hole);
	EXPECT_TRUE(!diff.Rows[2].Before && diff.Rows[2].After);
	EXPECT_EQ(after.Fields[*diff.Rows[2].After].Name, "added");
	EXPECT_EQ(after.Fields[*diff.Rows[3].After].Name, "p");
	EXPECT_FALSE(diff.Rows[3].Moved);
}

TEST(Syscalls, IoctlTables) {
	auto text =
		"static const struct drm_ioctl_desc drm_ioctls[] = {\n"
		"\tDRM_IOCTL_DEF(DRM_IOCTL_VERSION, drm_version, DRM_RENDER_ALLOW),\n"
		"\t/* DRM_IOCTL_DEF(DRM_IOCTL_VERSION, commented, 0), */\n"
		"\t{ DRM_IOCTL_VERSION_X, other },\n"
		"};\n"
		"static const struct { unsigned cmd; void *fn; } t[] = { { DRM_IOCTL_VERSION, &legacy_version } };\n"
		"int f(void) { return g(a, DRM_IOCTL_VERSION, x); }\n";
	auto entries = FindIoctlTableEntries(text, "DRM_IOCTL_VERSION");
	ASSERT_EQ(entries.size(), 2u);
	EXPECT_EQ(entries[0].Handler, "drm_version");
	EXPECT_EQ(entries[0].Line, 1u);
	EXPECT_EQ(entries[0].Column, 15u);
	EXPECT_EQ(entries[1].Handler, "legacy_version");
	EXPECT_EQ(entries[1].Line, 5u);

	// a short name: only in the macro's arguments
	auto drv =
		"\tDRM_IOCTL_DEF_DRV(VERSION, my_version_ioctl, DRM_RENDER_ALLOW),\n"
		"\tpr_info(\"version \" VERSION, timeout);\n"
		"\tFEAT_OPR(VERSION, version, false),\n";
	entries = FindIoctlTableEntries(drv, "VERSION", "DRM_IOCTL_DEF_DRV");
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].Handler, "my_version_ioctl");
	EXPECT_EQ(FindIoctlTableEntries(drv, "VERSION").size(), 3u);
}

TEST(Syscalls, DrmIoctlDefines) {
	auto define = ParseIoctlDefine("#define DRM_IOCTL_VERSION\t\tDRM_IOWR(0x00, struct drm_version)");
	ASSERT_TRUE(define);
	EXPECT_EQ(define->Name, "DRM_IOCTL_VERSION");
	EXPECT_EQ(define->Direction, "read/write");
	EXPECT_EQ(define->Type, "DRM_IOCTL_BASE");
	EXPECT_EQ(define->Number, "0x00");
	EXPECT_EQ(define->Argument, "struct drm_version");
	define = ParseIoctlDefine("#define DRM_IOCTL_AMDGPU_GEM_CREATE\tDRM_IOWR(DRM_COMMAND_BASE + DRM_AMDGPU_GEM_CREATE, union drm_amdgpu_gem_create)");
	ASSERT_TRUE(define);
	EXPECT_EQ(define->Number, "DRM_COMMAND_BASE + DRM_AMDGPU_GEM_CREATE");
	define = ParseIoctlDefine("#define DRM_IOCTL_DROP_MASTER DRM_IO(0x1f)");
	ASSERT_TRUE(define);
	EXPECT_EQ(define->Direction, "none");
	EXPECT_EQ(define->Number, "0x1f");
	EXPECT_TRUE(define->Argument.empty());
	// the wrappers themselves aren't commands
	EXPECT_FALSE(ParseIoctlDefine("#define DRM_IOWR(nr,type)\t\t_IOWR(DRM_IOCTL_BASE,nr,type)"));
}

TEST(Layout, NestedHolesCounted) {
	// an anonymous struct's hole and end padding are the outer struct's (as struct_group's are sk_buff's)
	LayoutOracle oracle;
	auto layout = LayOut("\tlong a;\n\tstruct {\n\t\tchar c;\n\t\tint i;\n\t\tchar d;\n\t};\n\tlong b;\n", false, oracle);
	ASSERT_TRUE(layout.Complete);
	EXPECT_EQ(layout.Size, 32u);
	EXPECT_EQ(layout.Holes, 3u);          // 3 bytes after c, 3 after d (the struct's end), 4 before b
	EXPECT_EQ(layout.HoleBytes, 10u);
}

TEST(Layout, MacrosInDeclarations) {
	// an object-like macro declaring members, one after a declarator (an annotation), a macro's call as the type,
	// and struct foo; (-fms-extensions)
	LayoutOracle oracle;
	oracle.ObjectMacro = [](std::string const& name) -> std::optional<std::string> {
		if (name == "COMMON_HEADER")
			return " void *next; u8 type; u8 flags";
		if (name == "NONSTRING")
			return " __attribute__((__nonstring__))";
		return std::nullopt;
	};
	oracle.Expand = [](std::string const& name, std::string const& arguments) -> std::optional<std::string> {
		if (name == "FIFO")
			return "struct { u32 in; u32 out; " + arguments + " *data; }";
		return std::nullopt;
	};
	oracle.SizeOf = [](std::string const& name, bool tag) -> std::optional<TypeSize> {
		if (tag && name == "hdr")
			return TypeSize{ 6, 2 };
		return std::nullopt;
	};
	auto layout = LayOut("\tCOMMON_HEADER;\n\tchar sig[4] NONSTRING;\n\tFIFO(u8) fifo;\n\tstruct hdr;\n", false, oracle);
	ASSERT_TRUE(layout.Complete) << layout.Unknown;
	// next 0, type 8, flags 9, sig 10, (2) fifo 16 (16 bytes), hdr 32 (6), end padding 2
	EXPECT_EQ(layout.Size, 40u);
	auto field = [&](std::string const& name) {
		auto it = std::ranges::find(layout.Fields, name, &LayoutField::Name);
		return it == layout.Fields.end() ? ~0ull : it->Offset;
	};
	EXPECT_EQ(field("flags"), 9u);
	EXPECT_EQ(field("sig"), 10u);
	EXPECT_EQ(field("fifo"), 16u);
	auto hdr = std::ranges::find(layout.Fields, std::string("struct hdr"), &LayoutField::Type);
	ASSERT_NE(hdr, layout.Fields.end());
	EXPECT_EQ(hdr->Offset, 32u);
}
