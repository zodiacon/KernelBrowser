#include "pch.h"
#include <CTypes.h>
#include <CallHierarchy.h>
#include <CParser.h>
#include <MemberUses.h>
#include <StructLayout.h>

TEST(Types, FromDeclaration) {
	EXPECT_EQ(TypeFromDeclaration("\tstruct task_struct __rcu\t*"), (TypeName{ "task_struct", true }));
	EXPECT_EQ(TypeFromDeclaration("const struct cred *"), (TypeName{ "cred", true }));
	EXPECT_EQ(TypeFromDeclaration("static inline struct rq *"), (TypeName{ "rq", true }));
	EXPECT_EQ(TypeFromDeclaration("\tspinlock_t\t\t"), (TypeName{ "spinlock_t", false }));
	EXPECT_EQ(TypeFromDeclaration("__u32 "), (TypeName{ "__u32", false }));
	EXPECT_FALSE(TypeFromDeclaration("unsigned long ").has_value());
	EXPECT_FALSE(TypeFromDeclaration("static int ").has_value());
}

TEST(Types, Containers) {
	EXPECT_EQ(SplitArguments(" a, f(b, c) ,struct x *"), (std::vector<std::string>{ "a", "f(b, c)", "struct x *" }));
	EXPECT_EQ(ContainerType("container_of", "node, struct sched_entity, run_node"), (TypeName{ "sched_entity", true }));
	EXPECT_EQ(ContainerType("list_first_entry", "&rq->leaf_cfs_rq_list, struct cfs_rq, leaf_cfs_rq_list"), (TypeName{ "cfs_rq", true }));
	EXPECT_FALSE(ContainerType("kmalloc", "size, GFP_KERNEL").has_value());
	EXPECT_TRUE(ReturnsFirstArgumentType("list_next_entry"));
}

TEST(Types, TypedefTarget) {
	EXPECT_EQ(TypedefTarget("typedef struct page *pgtable_t;"), (TypeName{ "page", true }));
	EXPECT_EQ(TypedefTarget("typedef struct spinlock {"), (TypeName{ "spinlock", true }));
	EXPECT_FALSE(TypedefTarget("typedef struct {").has_value());
	EXPECT_EQ(TypedefTarget("typedef u32 phandle;"), (TypeName{ "u32", false }));
}

TEST(Calls, CallersInText) {
	std::string_view text =
		"int target(int x)\n"
		"{\n"
		"\treturn x;\n"
		"}\n"
		"static int a(void)\n"
		"{\n"
		"\treturn target(1) + target(2);\n"
		"}\n"
		"#define B() target(3)\n"
		"int target(int x);\n";
	CParser parser;
	auto callers = FindCallersInText(text, "f.c", "target", parser.Parse(text));
	ASSERT_EQ(callers.size(), 2u);   // not the definition, not the prototype
	EXPECT_EQ(callers[0].Name, "a");
	EXPECT_EQ(callers[0].Calls, 2u);
	EXPECT_EQ(callers[0].SiteLine, 6u);
	EXPECT_EQ(callers[1].Name, "B");
	EXPECT_EQ(callers[1].Kind, SymbolKind::Macro);
}

TEST(Calls, ThroughPointers) {
	std::string_view text =
		"static const struct file_operations demo_fops = {\n"   // 0
		"\t.owner\t\t= THIS_MODULE,\n"                         // 1
		"\t.open\t\t= demo_open,\n"                            // 2
		"\t.read\t\t= &demo_read,\n"                           // 3
		"\t.llseek\t\t= no_llseek + 0,\n"                      // 4: an expression
		"};\n"                                                  // 5
		"static int user(struct file *f)\n"                     // 6
		"{\n"                                                   // 7
		"\treturn f->f_op->open(f) + f->f_op.read (f);\n"      // 8
		"}\n";
	CParser parser;
	auto definitions = parser.Parse(text);
	auto open = FindFunctionStoresInText(text, "d.c", "demo_open", definitions);
	ASSERT_EQ(open.size(), 1u);
	EXPECT_EQ(open[0].Kind, MemberUseKind::Initializer);
	EXPECT_EQ(open[0].Struct, "file_operations");
	EXPECT_EQ(open[0].Member, "open");
	EXPECT_EQ(open[0].Object, "demo_fops");
	EXPECT_EQ(open[0].Line, 2u);
	EXPECT_EQ(FindFunctionStoresInText(text, "d.c", "demo_read", definitions).size(), 1u);   // &demo_read
	EXPECT_TRUE(FindFunctionStoresInText(text, "d.c", "no_llseek", definitions).empty());   // an expression

	auto uses = FindMemberUsesInText(text, "d.c", "open", definitions);
	ASSERT_EQ(uses.size(), 2u);
	EXPECT_EQ(uses[0].Kind, MemberUseKind::Initializer);
	EXPECT_EQ(uses[1].Kind, MemberUseKind::Call);
	EXPECT_EQ(uses[1].Function, "user");
	EXPECT_EQ(uses[1].Line, 8u);
	EXPECT_EQ(uses[1].Chain, (std::vector<std::string>{ "f", "f_op", "open" }));
	EXPECT_EQ(uses[1].Object, "f->f_op->open");
	EXPECT_EQ(uses[1].RootType, (TypeName{ "file", true }));

	std::string_view stores =
		"static void setup(struct inode_operations *iop, struct foo *f)\n"
		"{\n"
		"\tiop->lookup = my_lookup;\n"
		"\tf->ops.lookup = &my_lookup;\n"
		"\tif (iop->lookup == my_lookup)\n"
		"\t\treturn;\n"
		"}\n";
	auto storeDefinitions = parser.Parse(stores);
	auto stored = FindFunctionStoresInText(stores, "s.c", "my_lookup", storeDefinitions);
	ASSERT_EQ(stored.size(), 2u);   // not the comparison
	EXPECT_EQ(stored[0].Kind, MemberUseKind::Store);
	EXPECT_EQ(stored[0].Chain, (std::vector<std::string>{ "iop", "lookup" }));
	EXPECT_EQ(stored[0].RootType, (TypeName{ "inode_operations", true }));
	EXPECT_EQ(stored[0].Function, "setup");
	EXPECT_EQ(stored[1].Chain, (std::vector<std::string>{ "f", "ops", "lookup" }));
	auto lookups = FindMemberUsesInText(stores, "s.c", "lookup", storeDefinitions);
	ASSERT_EQ(lookups.size(), 3u);
	EXPECT_EQ(lookups[0].Kind, MemberUseKind::Store);
	EXPECT_EQ(lookups[0].Value, "my_lookup");
	EXPECT_EQ(lookups[2].Kind, MemberUseKind::Access);

	auto memberCalls = FindMemberCalls("{ f->f_op->open(f); ops[i].release (x); get()->run(); }");
	ASSERT_EQ(memberCalls.size(), 3u);
	EXPECT_EQ(memberCalls[0].Chain, (std::vector<std::string>{ "f", "f_op", "open" }));
	EXPECT_EQ(memberCalls[1].Chain, (std::vector<std::string>{ "ops", "release" }));
	EXPECT_EQ(memberCalls[2].Chain, (std::vector<std::string>{ "get", "run" }));   // get()'s result
	EXPECT_TRUE(memberCalls[2].RootIsCall);

	// roots that are calls and casts
	auto cast = AccessChainAt("((struct foo *)p)->ops->run", 24, 3);
	ASSERT_TRUE(cast);
	EXPECT_EQ(cast->CastType, (TypeName{ "foo", true }));
	EXPECT_EQ(cast->Names, (std::vector<std::string>{ "", "ops", "run" }));
	auto call = AccessChainAt("x = file_inode(f)->i_op->lookup", 25, 6);
	ASSERT_TRUE(call);
	EXPECT_TRUE(call->RootIsCall);
	EXPECT_EQ(call->RootArguments, "f");
	EXPECT_EQ(call->Names, (std::vector<std::string>{ "file_inode", "i_op", "lookup" }));
	EXPECT_FALSE(AccessChainAt("if (a)->b", 8, 1));
	EXPECT_FALSE(AccessChainAt("x->get()->b", 10, 1));   // a member's call

	// a member copied to a local, then called
	std::string_view copied =
		"static int do_open(struct file *f)\n"
		"{\n"
		"\tint (*open)(struct inode *, struct file *);\n"
		"\topen = f->f_op->open;\n"
		"\tif (!open)\n"
		"\t\topen = generic_open;\n"
		"\treturn open(NULL, f);\n"
		"}\n"
		"static void *of(struct list_head *n)\n"
		"{\n"
		"\treturn container_of(n, struct bar, node)->ops->open;\n"
		"}\n";
	auto copies = FindMemberUsesInText(copied, "o.c", "open", parser.Parse(copied));
	ASSERT_EQ(copies.size(), 2u);
	EXPECT_EQ(copies[0].Kind, MemberUseKind::Call);
	EXPECT_EQ(copies[0].Line, 3u);
	EXPECT_EQ(copies[0].CallLine, 6u);
	EXPECT_EQ(copies[0].RootType, (TypeName{ "file", true }));
	EXPECT_EQ(copies[1].Kind, MemberUseKind::Access);
	EXPECT_EQ(copies[1].RootType, (TypeName{ "bar", true }));   // container_of() names it

	auto declaration = FindDeclaration(text.substr(text.find("static int user")), "f", 60);
	ASSERT_TRUE(declaration);
	EXPECT_EQ(TypeFromDeclaration(DeclarationPrefix(text.substr(text.find("static int user")), *declaration)), (TypeName{ "file", true }));

	// a later declarator in a list: the statement's type
	std::string_view list = "{\n\tstruct vm_area_struct *mpnt = NULL, *tmp;\n\tint a, b;\n";
	EXPECT_EQ(TypeFromDeclaration(DeclarationPrefix(list, list.find("tmp"))), (TypeName{ "vm_area_struct", true }));
	EXPECT_EQ(DeclarationPrefix(list, list.find("b;")), "\n\tint ");

	// found as declarations: a later name in a list, a name with an attribute; not a call's arguments
	std::string_view body = "{\n\tstruct vm_area_struct *mpnt, *tmp;\n\tstruct rec *rec __free(put) = get(i);\n\tf(a, b);\n\ttmp = rec;\n";
	EXPECT_TRUE(FindDeclaration(body, "tmp", body.find("tmp =")));
	EXPECT_TRUE(FindDeclaration(body, "rec", body.find("tmp =")));
	EXPECT_FALSE(FindDeclaration(body, "b", body.size()));
}

TEST(Types, Calls) {
	std::string_view text =
		"static void f(void)\n"
		"{\n"
		"\tg(1); /* g(2) in a comment */\n"
		"\tops->g(3);\n"
		"\tif (h (x) && g(y))\n"
		"\t\treturn;\n"
		"}\n"
		"#define g(x) (x)\n";
	auto sites = FindCallSites(text, "g");
	ASSERT_EQ(sites.size(), 2u);
	EXPECT_EQ(sites[0].Line, 2u);
	EXPECT_EQ(sites[0].Column, 1u);
	EXPECT_EQ(sites[1].Line, 4u);

	auto callees = FindCallees(text.substr(text.find('{')));
	EXPECT_EQ(callees, (std::vector<std::string>{ "g", "h" }));   // not if/return, not ops->g, not the #define
}

TEST(Types, ExpandMacro) {
	EXPECT_EQ(ExpandMacro("#define max(a, b) ((a) > (b) ? (a) : (b))", "x, y + 1"), "((x) > (y + 1) ? (x) : (y + 1))");
	EXPECT_EQ(ExpandMacro("#define list_entry(ptr, type, member) \\\n\tcontainer_of(ptr, type, member)", "p, struct foo, node"),
		"container_of(p, struct foo, node)");
	EXPECT_EQ(ExpandMacro("#define STR(x) #x", "a \"b\""), "\"a \\\"b\\\"\"");
	EXPECT_EQ(ExpandMacro("#define CAT(a, b) a ## b", "foo, _bar"), "foo_bar");
	EXPECT_EQ(ExpandMacro("#define pr_err(fmt, ...) printk(KERN_ERR pr_fmt(fmt), ##__VA_ARGS__)", "\"x %d\", n, m"),
		"printk(KERN_ERR pr_fmt(\"x %d\"), n, m)");
	EXPECT_EQ(ExpandMacro("#define dbg(fmt, args...) printk(fmt, ## args)", "\"y\""), "printk(\"y\")");   // no more arguments: the comma goes
	EXPECT_EQ(ExpandMacro("#define ONE() 1", ""), "1");
	// __VA_OPT__: its content only when there are more arguments, filled in like the rest of the body
	EXPECT_EQ(ExpandMacro("#define LOG(fmt, ...) printf(fmt __VA_OPT__(,) __VA_ARGS__)", "\"a %d\", n"), "printf(\"a %d\" , n)");
	EXPECT_EQ(ExpandMacro("#define LOG(fmt, ...) printf(fmt __VA_OPT__(,) __VA_ARGS__)", "\"a\""), "printf(\"a\" )");
	EXPECT_EQ(ExpandMacro("#define F(a, ...) f(a __VA_OPT__(, #a, __VA_ARGS__))", "x, 1, 2"), "f(x , \"x\", 1, 2)");
	EXPECT_EQ(ExpandMacro("#define G(...) g(0 __VA_OPT__(, (__VA_ARGS__)))", ""), "g(0 )");
	EXPECT_EQ(ExpandMacro("#define IF(t, e, ...) FIRST(__VA_OPT__(t,) e)", "y, n"), "FIRST(n)");
	EXPECT_EQ(ExpandMacro("#define IF(t, e, ...) FIRST(__VA_OPT__(t,) e)", "y, n, x"), "FIRST(y, n)");
	// the arguments as they expand: a macro that's nothing is no argument
	EXPECT_EQ(ExpandMacro("#define IF(t, e, ...) FIRST(__VA_OPT__(t,) e)", "y, n, NONE",
		[](std::string const& a) { return a == "NONE" ? std::string() : a; }), "FIRST(n)");
	EXPECT_FALSE(ExpandMacro("#define VALUE 42", "x").has_value());       // object-like
	EXPECT_FALSE(ExpandMacro("#define two(a, b) a + b", "x").has_value());  // too few
}

TEST(Types, TypeUses) {
	std::string_view text =
		"struct foo {\n"                        // 0
		"\tint a;\n"                            // 1
		"\tstruct bar b;\n"                     // 2: foo contains a bar
		"\tspinlock_t lock;\n"                  // 3: and a typedef'd type
		"};\n"
		"struct baz {\n"                        // 5
		"\tstruct foo embedded;\n"              // 6
		"\tstruct foo *pointer, *other;\n"      // 7
		"\tstruct foo *(*make)(void);\n"        // 8: a function pointer's result isn't a member's type
		"};\n";
	CParser parser;
	auto uses = FindTypeUsesInText(text, "t.h", "foo", parser.Parse(text));
	ASSERT_EQ(uses.size(), 5u);
	EXPECT_EQ(uses[0].Container, "foo");
	EXPECT_EQ(uses[0].Member, "b");
	EXPECT_EQ(uses[0].Type, (TypeName{ "bar", true }));
	EXPECT_EQ(uses[1].Member, "lock");
	EXPECT_EQ(uses[2].Container, "baz");
	EXPECT_EQ(uses[2].Member, "embedded");
	EXPECT_FALSE(uses[2].Pointer);
	EXPECT_TRUE(uses[3].Pointer);
	EXPECT_EQ(uses[4].Member, "other");
	EXPECT_TRUE(uses[4].Pointer);
}

TEST(Types, TypeUsesNested) {
	// mm_struct's members are in an anonymous struct within it: still its
	std::string_view text =
		"struct mm {\n"
		"\tstruct {\n"
		"\t\tstruct maple_tree mm_mt;\n"
		"\t\tint count;\n"
		"\t} __randomize_layout;\n"
		"};\n";
	CParser parser;
	auto uses = FindTypeUsesInText(text, "t.h", "mm", parser.Parse(text));
	ASSERT_EQ(uses.size(), 1u);
	EXPECT_EQ(uses[0].Container, "mm");
	EXPECT_EQ(uses[0].Member, "mm_mt");
	EXPECT_EQ(uses[0].Type, (TypeName{ "maple_tree", true }));
}

TEST(Types, DeclarationAtItsName) {
	// the caret on a parameter's own name: declared there (the ')' after it tells)
	std::string_view text = "void walk(struct task_struct *top, void *data)\n{\n\tuse(data);\n}\n";
	EXPECT_EQ(FindDeclaration(text, "data", text.find("data") + 1), text.find("data"));
	// an #ifdef above a member isn't its type
	std::string_view header = "struct s {\n#ifdef CONFIG_X\n\tunsigned long base;\n#endif\n\tstruct t member;\n};\n";
	CParser parser;
	auto uses = FindTypeUsesInText(header, "h.h", "s", parser.Parse(header));
	ASSERT_EQ(uses.size(), 1u);
	EXPECT_EQ(uses[0].Member, "member");
}

TEST(Layout, Struct) {
	LayoutOracle oracle;
	oracle.SizeOf = [](std::string const& name, bool tag) -> std::optional<TypeSize> {
		if (tag && name == "list_head")
			return TypeSize{ 16, 8 };
		return std::nullopt;
	};
	oracle.ValueOf = [](std::string const& name) -> std::optional<int64_t> {
		return name == "TASK_COMM_LEN" ? std::optional<int64_t>(16) : std::nullopt;
	};
	std::string_view body =
		"\n"                                    // 0
		"\tint a;\n"                            // 1
		"\tvoid *p;\n"                          // 2: after a 4-byte hole
		"\tchar comm[TASK_COMM_LEN];\n"         // 3
		"#ifdef CONFIG_X\n"                     // 4
		"\tlong x;\n"                           // 5
		"#endif\n"                              // 6
		"\tstruct list_head list; /* a list */\n" // 7
		"\tunsigned int f1:3, f2:5;\n"          // 8: one unit
		"\tu8 tail;\n";                         // 9
	auto layout = LayOut(body, false, oracle);
	ASSERT_TRUE(layout.Complete);
	ASSERT_EQ(layout.Fields.size(), 9u);
	EXPECT_TRUE(layout.Fields[1].Hole);
	EXPECT_EQ(layout.Fields[1].Size, 4u);
	EXPECT_EQ(layout.Fields[2].Offset, 8u);
	EXPECT_EQ(layout.Fields[3].Size, 16u);
	EXPECT_EQ(layout.Fields[4].Name, "x");
	EXPECT_EQ(layout.Fields[4].Offset, 32u);
	EXPECT_EQ(layout.Fields[5].Offset, 40u);
	EXPECT_EQ(layout.Fields[6].Offset, 56u);
	EXPECT_EQ(layout.Fields[7].Offset, 56u);   // the same unit as f1
	EXPECT_EQ(layout.Fields[8].Offset, 60u);
	EXPECT_EQ(layout.Size, 64u);
	EXPECT_EQ(layout.Padding, 3u);
	EXPECT_EQ(layout.Holes, 1u);

	// the #ifdef left out (its line inactive)
	oracle.Active = [](uint32_t line) { return line != 5; };
	auto without = LayOut(body, false, oracle);
	EXPECT_EQ(without.Size, 56u);

	// an anonymous union's members a level in, a named struct as one member, a function pointer
	LayoutOracle none;
	auto nested = LayOut("\tunion {\n\t\tint i;\n\t\tlong l;\n\t};\n\tchar c;\n\tstruct {\n\t\tshort s;\n\t} named;\n"
		"\tint (*open)(struct inode *, struct file *);\n", false, none);
	ASSERT_TRUE(nested.Complete);
	ASSERT_GE(nested.Fields.size(), 5u);
	EXPECT_EQ(nested.Fields[0].Name, "i");
	EXPECT_EQ(nested.Fields[0].Depth, 1);
	EXPECT_EQ(nested.Fields[1].Name, "l");
	EXPECT_EQ(nested.Fields[2].Name, "c");
	EXPECT_EQ(nested.Fields[2].Offset, 8u);
	EXPECT_TRUE(nested.Fields[3].Hole);
	EXPECT_EQ(nested.Fields[4].Name, "named");
	EXPECT_EQ(nested.Fields[4].Offset, 10u);
	EXPECT_EQ(nested.Fields.back().Name, "open");
	EXPECT_EQ(nested.Fields.back().Offset, 16u);
	EXPECT_EQ(nested.Size, 24u);

	// no .config: an #if's first branch, not its #else
	auto branches = LayOut("#ifdef CONFIG_64BIT\n\tlong a;\n#else\n\tint a;\n\tint b;\n#endif\n\tchar c;\n", false, none);
	ASSERT_EQ(branches.Fields.size(), 2u);
	EXPECT_EQ(branches.Fields[1].Offset, 8u);
	EXPECT_EQ(branches.Size, 16u);

	// a type it can't size: what's known, and what stopped it
	auto unknown = LayOut("\tint a;\n\tstruct mystery m;\n\tint after;\n", false, none);
	EXPECT_FALSE(unknown.Complete);
	EXPECT_EQ(unknown.Unknown, "struct mystery");
	EXPECT_EQ(unknown.Fields.size(), 1u);
}

TEST(Layout, DataModels) {
	std::string_view body = "\tchar c;\n\tlong l;\n\tvoid *p;\n\tu64 x;\n\tsize_t n;\n";
	LayoutOracle lp64;
	auto big = LayOut(body, false, lp64);
	EXPECT_EQ(big.Size, 40u);
	LayoutOracle arm;
	arm.Model = { 4, 4, 8, "arm" };
	auto small = LayOut(body, false, arm);
	// c 0, l 4, p 8, x 16 (8-aligned), n 24; 28 rounded to 8
	EXPECT_EQ(small.Fields[3].Offset, 8u);
	EXPECT_EQ(small.Size, 32u);
	LayoutOracle i386;
	i386.Model = { 4, 4, 4, "i386" };
	auto x86 = LayOut(body, false, i386);
	EXPECT_EQ(x86.Size, 24u);        // u64 4-aligned: x at 12
	EXPECT_EQ(BuiltinSize("unsigned long", i386.Model)->Size, 4u);
}

TEST(Layout, UnnamedBitfields) {
	LayoutOracle none;
	// a:1 in the first unit; :0 closes it, so b starts a new one; :3 takes bits of b's unit
	auto layout = LayOut("\tunsigned a:1;\n\tunsigned :0;\n\tunsigned b:1;\n\tunsigned :3;\n\tunsigned c:2;\n", false, none);
	ASSERT_TRUE(layout.Complete);
	EXPECT_EQ(layout.Fields[1].Name, "b");
	EXPECT_EQ(layout.Fields[1].Offset, 4u);
	EXPECT_EQ(layout.Fields.back().Name, "c");
	EXPECT_EQ(layout.Fields.back().Offset, 4u);
	EXPECT_EQ(layout.Size, 8u);
}

TEST(Layout, MacrosInBodiesAndConstants) {
	// function-like macros, sizeof, casts, shifts and bit operations in constants
	EvalContext context;
	context.ValueOf = [](std::string const& name) -> std::optional<int64_t> {
		return name == "BITS_PER_BYTE" ? std::optional<int64_t>(8) : std::nullopt;
	};
	context.Expand = [](std::string const& name, std::string const& arguments) -> std::optional<std::string> {
		if (name == "BITS_TO_LONGS")
			return "DIV_ROUND_UP(" + arguments + ", BITS_PER_TYPE(long))";
		if (name == "DIV_ROUND_UP") {
			auto comma = arguments.find(',');
			return "(((" + arguments.substr(0, comma) + ") + (" + arguments.substr(comma + 1) + ") - 1) / (" + arguments.substr(comma + 1) + "))";
		}
		if (name == "BITS_PER_TYPE")
			return "(sizeof(" + arguments + ") * BITS_PER_BYTE)";
		if (name == "BIT")
			return "(1UL << (" + arguments + "))";
		return std::nullopt;
	};
	context.SizeOf = [](std::string const& type) -> std::optional<uint64_t> {
		auto size = BuiltinSize(type);
		return size ? std::optional<uint64_t>(size->Size) : std::nullopt;
	};
	EXPECT_EQ(EvaluateConstant("BITS_TO_LONGS(70)", context), std::optional<int64_t>(2));
	EXPECT_EQ(EvaluateConstant("BIT(4) | 2", context), std::optional<int64_t>(18));
	EXPECT_EQ(EvaluateConstant("(unsigned long)5 + 1", context), std::optional<int64_t>(6));
	EXPECT_EQ(EvaluateConstant("~0 & 0xff", context), std::optional<int64_t>(255));
	EXPECT_EQ(EvaluateConstant("17 % 5 << 1", context), std::optional<int64_t>(4));
	// DECLARE_KFIFO's size check, comparisons, logic, GNU's ?:
	EXPECT_EQ(EvaluateConstant("((16 < 2) || (16 & (16 - 1))) ? -1 : 16", context), std::optional<int64_t>(16));
	EXPECT_EQ(EvaluateConstant("((12 < 2) || (12 & (12 - 1))) ? -1 : 12", context), std::optional<int64_t>(-1));
	EXPECT_EQ(EvaluateConstant("4 >> 3 ?: 1", context), std::optional<int64_t>(1));
	EXPECT_EQ(EvaluateConstant("1 + 3 > 3 + 16 ? 1 + 3 : 3 + 16", context), std::optional<int64_t>(19));
	EXPECT_EQ(EvaluateConstant("(10 / 4) + ((10 % 4) != 0)", context), std::optional<int64_t>(3));
	EXPECT_EQ(EvaluateConstant("!0 + (2 <= 2) + (3 >= 4) + (5 ^ 1) + (1 && 0)", context), std::optional<int64_t>(6));

	// member-declaring macros expanded: DECLARE_BITMAP, struct_group
	LayoutOracle oracle;
	oracle.ValueOf = context.ValueOf;
	oracle.Expand = [&](std::string const& name, std::string const& arguments) -> std::optional<std::string> {
		if (name == "DECLARE_BITMAP") {
			auto comma = arguments.find(',');
			return "unsigned long " + arguments.substr(0, comma) + "[BITS_TO_LONGS(" + arguments.substr(comma + 1) + ")]";
		}
		if (name == "struct_group") {
			auto comma = arguments.find(',');
			auto members = arguments.substr(comma + 1);
			return "union { struct { " + members + " }; struct { " + members + " } " + arguments.substr(0, comma) + "; }";
		}
		return context.Expand(name, arguments);
	};
	auto layout = LayOut("\tint first;\n\tDECLARE_BITMAP(bits, 70);\n\tstruct_group(pair,\n\t\tint a;\n\t\tint b;\n\t);\n", false, oracle);
	ASSERT_TRUE(layout.Complete) << layout.Unknown;
	ASSERT_GE(layout.Fields.size(), 5u);
	EXPECT_EQ(layout.Fields[0].Line, 0u);
	EXPECT_EQ(layout.Fields[2].Name, "bits");
	EXPECT_EQ(layout.Fields[2].Offset, 8u);
	EXPECT_EQ(layout.Fields[2].Size, 16u);
	EXPECT_EQ(layout.Fields[2].Line, 1u);
	EXPECT_EQ(layout.Fields[3].Name, "a");
	EXPECT_EQ(layout.Fields[3].Offset, 24u);
	EXPECT_EQ(layout.Fields.back().Name, "pair");
	EXPECT_EQ(layout.Fields.back().Offset, 24u);
	EXPECT_EQ(layout.Size, 32u);

	// a macro it can't expand: the layout stops there, naming it
	LayoutOracle none;
	auto unknown = LayOut("\tint a;\n\tMYSTERY(x);\n", false, none);
	EXPECT_FALSE(unknown.Complete);
	EXPECT_EQ(unknown.Unknown, "MYSTERY");
}
