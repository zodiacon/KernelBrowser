#include "pch.h"
#include <CParser.h>

namespace {
	std::vector<SymbolDef> Parse(std::string_view source) {
		CParser parser;
		return parser.Parse(source);
	}

	SymbolDef const* Find(std::vector<SymbolDef> const& defs, std::string_view name, SymbolKind kind) {
		auto it = std::ranges::find_if(defs, [&](auto const& d) { return d.Name == name && d.Kind == kind; });
		return it == defs.end() ? nullptr : &*it;
	}

	bool Has(std::vector<SymbolDef> const& defs, std::string_view name) {
		return std::ranges::any_of(defs, [&](auto const& d) { return d.Name == name; });
	}
}

TEST(Parser, FunctionWithAnnotations) {
	auto defs = Parse(
		"static int __init __must_check foo_init(struct device __user *dev)\n"
		"{\n"
		"\treturn 0;\n"
		"}\n");
	auto f = Find(defs, "foo_init", SymbolKind::Function);
	ASSERT_NE(f, nullptr);
	EXPECT_EQ(f->Line, 0u);
	EXPECT_EQ(f->EndLine, 3u);
}

TEST(Parser, LocalsAreNotDefinitions) {
	auto defs = Parse("void f(void) { int local = 1; struct s { int x; } v; }\n");
	EXPECT_NE(Find(defs, "f", SymbolKind::Function), nullptr);
	EXPECT_FALSE(Has(defs, "local"));
	EXPECT_FALSE(Has(defs, "v"));
}

TEST(Parser, PrototypeAndFunctionPointer) {
	auto defs = Parse(
		"extern int kmalloc_size(size_t n);\n"
		"static void (*handler)(int irq);\n"
		"extern unsigned long jiffies;\n"
		"int counter = 5;\n");
	EXPECT_NE(Find(defs, "kmalloc_size", SymbolKind::Declaration), nullptr);
	EXPECT_NE(Find(defs, "handler", SymbolKind::Variable), nullptr);
	EXPECT_NE(Find(defs, "jiffies", SymbolKind::Declaration), nullptr);
	EXPECT_NE(Find(defs, "counter", SymbolKind::Variable), nullptr);
}

TEST(Parser, StructMembersAndNesting) {
	auto defs = Parse(
		"struct task_struct {\n"
		"\tvolatile long state;\n"
		"\tstruct list_head __rcu *tasks;\n"
		"\tunion {\n"
		"\t\tint a;\n"
		"\t\tint b;\n"
		"\t};\n"
		"\tvoid (*fn)(void);\n"
		"} __randomize_layout;\n");
	EXPECT_NE(Find(defs, "task_struct", SymbolKind::Struct), nullptr);
	auto state = Find(defs, "state", SymbolKind::Member);
	ASSERT_NE(state, nullptr);
	EXPECT_EQ(state->Scope, "task_struct");
	EXPECT_EQ(state->Line, 1u);
	EXPECT_NE(Find(defs, "tasks", SymbolKind::Member), nullptr);
	EXPECT_NE(Find(defs, "a", SymbolKind::Member), nullptr);
	EXPECT_NE(Find(defs, "fn", SymbolKind::Member), nullptr);
	EXPECT_EQ(Find(defs, "list_head", SymbolKind::Struct), nullptr);   // a use, not a definition
}

TEST(Parser, TypedefOfAnonymousStruct) {
	auto defs = Parse("typedef struct { int counter; } atomic_t;\n");
	EXPECT_NE(Find(defs, "atomic_t", SymbolKind::Typedef), nullptr);
	auto counter = Find(defs, "counter", SymbolKind::Member);
	ASSERT_NE(counter, nullptr);
	EXPECT_EQ(counter->Scope, "atomic_t");
}

TEST(Parser, EnumsAndMacros) {
	auto defs = Parse(
		"#define PAGE_SHIFT 12\n"
		"#define min(x, y) ((x) < (y) ? (x) : (y))\n"
		"enum pid_type {\n"
		"\tPIDTYPE_PID,\n"
		"\tPIDTYPE_TGID,\n"
		"};\n");
	EXPECT_NE(Find(defs, "PAGE_SHIFT", SymbolKind::Macro), nullptr);
	EXPECT_NE(Find(defs, "min", SymbolKind::Macro), nullptr);
	EXPECT_NE(Find(defs, "pid_type", SymbolKind::Enum), nullptr);
	auto tgid = Find(defs, "PIDTYPE_TGID", SymbolKind::Enumerator);
	ASSERT_NE(tgid, nullptr);
	EXPECT_EQ(tgid->Scope, "pid_type");
	EXPECT_EQ(tgid->Line, 4u);
}

TEST(Parser, MacrosUnderConditionals) {
	auto defs = Parse(
		"#ifdef CONFIG_SMP\n"
		"void smp_setup(void) { }\n"
		"#else\n"
		"static inline void smp_setup(void) { }\n"
		"#endif\n");
	auto count = std::ranges::count_if(defs, [](auto const& d) { return d.Name == "smp_setup" && d.Kind == SymbolKind::Function; });
	EXPECT_EQ(count, 2);
}

TEST(Parser, UserSpaceShimsAreSkipped) {
	auto defs = Parse(
		"#ifdef __KERNEL__\n"
		"#include <linux/kernel.h>\n"
		"int kernel_side(void);\n"
		"#else\n"
		"# define PAGE_SHIFT 12\n"
		"#endif\n"
		"#ifndef __KERNEL__\n"
		"# define jiffies raid6_jiffies()\n"
		"#else\n"
		"# define KERNEL_ONLY 1\n"
		"#endif\n");
	EXPECT_NE(Find(defs, "kernel_side", SymbolKind::Declaration), nullptr);
	EXPECT_NE(Find(defs, "KERNEL_ONLY", SymbolKind::Macro), nullptr);
	EXPECT_FALSE(Has(defs, "PAGE_SHIFT"));
	EXPECT_FALSE(Has(defs, "jiffies"));
}

TEST(Parser, SyscallDefine) {
	auto defs = Parse(
		"SYSCALL_DEFINE4(openat, int, dfd, const char __user *, filename, int, flags,\n"
		"\t\tumode_t, mode)\n"
		"{\n"
		"\treturn do_sys_open(dfd, filename, flags, mode);\n"
		"}\n");
	auto f = Find(defs, "sys_openat", SymbolKind::Function);
	ASSERT_NE(f, nullptr);
	EXPECT_EQ(f->Line, 0u);
	EXPECT_EQ(f->Column, 16u);
	EXPECT_FALSE(Has(defs, "SYSCALL_DEFINE4"));
}

TEST(Parser, DefinerMacros) {
	auto defs = Parse(
		"static DEFINE_MUTEX(cgroup_mutex);\n"
		"DEFINE_PER_CPU(struct rq, runqueues);\n"
		"LIST_HEAD(super_blocks);\n"
		"void f(void) { DEFINE_MUTEX(local_lock); }\n"
		"#define DEFINE_MUTEX(m) struct mutex m = __MUTEX_INITIALIZER(m)\n");
	EXPECT_NE(Find(defs, "cgroup_mutex", SymbolKind::Variable), nullptr);
	EXPECT_NE(Find(defs, "runqueues", SymbolKind::Variable), nullptr);
	EXPECT_NE(Find(defs, "super_blocks", SymbolKind::Variable), nullptr);
	EXPECT_FALSE(Has(defs, "local_lock"));
	EXPECT_FALSE(Has(defs, "m"));
	EXPECT_NE(Find(defs, "DEFINE_MUTEX", SymbolKind::Macro), nullptr) << "the macro's own #define is still found";
}

TEST(Parser, ExportSymbolDoesNotConfuse) {
	auto defs = Parse(
		"int kernel_func(void)\n"
		"{\n"
		"\treturn 1;\n"
		"}\n"
		"EXPORT_SYMBOL_GPL(kernel_func);\n"
		"\n"
		"static int __init other(void) { return 0; }\n"
		"module_init(other);\n");
	EXPECT_NE(Find(defs, "kernel_func", SymbolKind::Function), nullptr);
	auto other = Find(defs, "other", SymbolKind::Function);
	ASSERT_NE(other, nullptr);
	EXPECT_EQ(other->Line, 6u);
}

TEST(Prescan, KeepsOffsetsAndLines) {
	std::string_view source = "int __attribute__((aligned(8),\n section(\".x\"))) v __aligned(16);\n";
	auto result = CParser::Prescan(source);
	ASSERT_EQ(result.Text.size(), source.size());
	EXPECT_EQ(std::ranges::count(result.Text, '\n'), 2);
	EXPECT_EQ(result.Text.find("attribute"), std::string::npos);
	EXPECT_EQ(result.Text.find("aligned"), std::string::npos);
	EXPECT_EQ(result.Text.find("v"), source.find(") v") + 2);
}

TEST(Prescan, IgnoresCommentsAndStrings) {
	auto result = CParser::Prescan(
		"/* SYSCALL_DEFINE1(fake, int, x) */\n"
		"char *s = \"DEFINE_MUTEX(nope)\";\n"
		"// LIST_HEAD(nothing)\n");
	EXPECT_TRUE(result.Definitions.empty());
}

TEST(Parser, ContextLockStruct) {
	auto defs = Parse(
		"context_lock_struct(mutex) {\n"
		"\tatomic_long_t owner;\n"
		"\tstruct list_head wait_list;\n"
		"};\n"
		"context_lock_struct(srcu_struct, __reentrant_ctx_lock);\n");
	auto s = Find(defs, "mutex", SymbolKind::Struct);
	ASSERT_NE(s, nullptr);
	EXPECT_EQ(s->Column, 20u);
	EXPECT_EQ(s->EndLine, 3u);
	auto m = Find(defs, "wait_list", SymbolKind::Member);
	ASSERT_NE(m, nullptr);
	EXPECT_EQ(m->Scope, "mutex");
}

TEST(Parser, GeneratedTypes) {
	// as include/linux/seqlock_types.h makes seqcount_spinlock_t
	auto defs = Parse(
		"#define SEQCOUNT_LOCKNAME(lockname, locktype, preemptible, lockbase)\t\\\n"
		"typedef struct seqcount_##lockname {\t\t\t\t\t\\\n"
		"\tseqcount_t\t\tseqcount;\t\t\t\t\\\n"
		"\t__SEQ_LOCK(locktype\t*lock);\t\t\t\t\t\\\n"
		"} seqcount_##lockname##_t;\n"
		"\n"
		"SEQCOUNT_LOCKNAME(raw_spinlock, raw_spinlock_t,  false,    raw_spin)\n"
		"SEQCOUNT_LOCKNAME(spinlock,     spinlock_t,      __SEQ_RT, spin)\n");
	auto s = Find(defs, "seqcount_spinlock", SymbolKind::Struct);
	ASSERT_NE(s, nullptr);
	EXPECT_EQ(s->Line, 7u);
	EXPECT_EQ(s->Column, 18u);
	auto t = Find(defs, "seqcount_spinlock_t", SymbolKind::Typedef);
	ASSERT_NE(t, nullptr);
	EXPECT_EQ(t->Line, 7u);
	EXPECT_NE(Find(defs, "seqcount_raw_spinlock_t", SymbolKind::Typedef), nullptr);
}
