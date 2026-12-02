#include "pch.h"
#include <CTypes.h>
#include <CallHierarchy.h>
#include <CParser.h>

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
	auto all = FindAssignmentsInText(text, "d.c", {}, {}, {});
	ASSERT_EQ(all.size(), 3u);   // owner (THIS_MODULE reads like a name too), open, read
	auto open = FindAssignmentsInText(text, "d.c", "demo_open", {}, {});
	ASSERT_EQ(open.size(), 1u);
	EXPECT_EQ(open[0].Struct, "file_operations");
	EXPECT_EQ(open[0].Member, "open");
	EXPECT_EQ(open[0].Object, "demo_fops");
	EXPECT_EQ(open[0].Line, 2u);
	EXPECT_EQ(FindAssignmentsInText(text, "d.c", {}, "file_operations", "read").size(), 1u);
	EXPECT_TRUE(FindAssignmentsInText(text, "d.c", {}, "inode_operations", "open").empty());

	CParser parser;
	auto callers = FindMemberCallersInText(text, "d.c", "open", parser.Parse(text));
	ASSERT_EQ(callers.size(), 1u);
	EXPECT_EQ(callers[0].Name, "user");
	EXPECT_EQ(callers[0].SiteLine, 8u);

	auto memberCalls = FindMemberCalls("{ f->f_op->open(f); ops[i].release (x); get()->run(); }");
	ASSERT_EQ(memberCalls.size(), 2u);   // not get()->run(): a call's result
	EXPECT_EQ(memberCalls[0].Chain, (std::vector<std::string>{ "f", "f_op", "open" }));
	EXPECT_EQ(memberCalls[1].Chain, (std::vector<std::string>{ "ops", "release" }));

	auto declaration = FindDeclaration(text.substr(text.find("static int user")), "f", 60);
	ASSERT_TRUE(declaration);
	EXPECT_EQ(TypeFromDeclaration(DeclarationPrefix(text.substr(text.find("static int user")), *declaration)), (TypeName{ "file", true }));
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
