#include "pch.h"
#include <FlowGraph.h>

namespace {
	// the block with a line starting with text
	size_t BlockWith(FlowGraph const& g, std::string_view text) {
		for (size_t i = 0; i < g.Blocks.size(); i++)
			for (auto const& line : g.Blocks[i].Lines)
				if (line.starts_with(text))
					return i;
		return SIZE_MAX;
	}

	bool HasEdge(FlowGraph const& g, size_t from, size_t to, FlowEdgeKind kind) {
		return std::ranges::any_of(g.Edges, [&](FlowEdge const& e) { return e.From == from && e.To == to && e.Kind == kind; });
	}

	bool HasEdge(FlowGraph const& g, size_t from, size_t to) {
		return std::ranges::any_of(g.Edges, [&](FlowEdge const& e) { return e.From == from && e.To == to; });
	}

	size_t OutDegree(FlowGraph const& g, size_t from) {
		return std::ranges::count_if(g.Edges, [&](FlowEdge const& e) { return e.From == from; });
	}
}

TEST(Flow, IfElseDiamond) {
	auto g = BuildFlowGraph(
		"static int foo(int x)\n"
		"{\n"
		"\tint y = 0;\n"
		"\tif (x > 1)\n"
		"\t\ty = 1;\n"
		"\telse\n"
		"\t\ty = 2;\n"
		"\treturn y;\n"
		"}\n", 10);
	ASSERT_TRUE(g.Parsed);
	auto test = BlockWith(g, "if (x > 1)");
	auto then = BlockWith(g, "y = 1;");
	auto otherwise = BlockWith(g, "y = 2;");
	auto join = BlockWith(g, "return y;");
	ASSERT_NE(test, SIZE_MAX);
	EXPECT_EQ(test, BlockWith(g, "int y = 0;"));    // the statements before the decision are in its block
	EXPECT_TRUE(HasEdge(g, test, then, FlowEdgeKind::True));
	EXPECT_TRUE(HasEdge(g, test, otherwise, FlowEdgeKind::False));
	EXPECT_TRUE(HasEdge(g, then, join));
	EXPECT_TRUE(HasEdge(g, otherwise, join));
	EXPECT_TRUE(HasEdge(g, join, g.Exit));
	EXPECT_TRUE(HasEdge(g, g.Entry, test));
	EXPECT_EQ(g.Blocks[test].Line, 12u);
	EXPECT_EQ(g.Blocks[test].EndLine, 13u);
	EXPECT_EQ(g.Blocks[join].Ending, FlowEnd::Return);
	EXPECT_EQ(g.Decisions, 1u);
	EXPECT_EQ(g.Blocks[g.Entry].Lines.front(), "static int foo(int x)");
}

TEST(Flow, IfWithoutElse) {
	auto g = BuildFlowGraph("void f(int x)\n{\n\tif (x)\n\t\tx++;\n\tg(x);\n}\n");
	auto test = BlockWith(g, "if (x)");
	auto join = BlockWith(g, "g(x);");
	EXPECT_TRUE(HasEdge(g, test, join, FlowEdgeKind::False));
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "x++;"), join));
	EXPECT_TRUE(HasEdge(g, join, g.Exit));
}

TEST(Flow, WhileLoopGoesBack) {
	auto g = BuildFlowGraph(
		"void f(int n)\n{\n"
		"\twhile (n > 0) {\n"
		"\t\tif (n == 5)\n"
		"\t\t\tbreak;\n"
		"\t\tif (n == 7)\n"
		"\t\t\tcontinue;\n"
		"\t\tn--;\n"
		"\t}\n"
		"\tdone();\n"
		"}\n");
	auto head = BlockWith(g, "while (n > 0)");
	ASSERT_NE(head, SIZE_MAX);
	EXPECT_EQ(g.Blocks[head].Kind, FlowBlockKind::LoopHead);
	auto after = BlockWith(g, "done();");
	EXPECT_TRUE(HasEdge(g, head, after, FlowEdgeKind::False));
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "break;"), after));
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "continue;"), head, FlowEdgeKind::Back));
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "n--;"), head, FlowEdgeKind::Back));
	EXPECT_EQ(g.Decisions, 3u);
}

TEST(Flow, ForAndInfiniteLoops) {
	auto g = BuildFlowGraph(
		"void f(void)\n{\n"
		"\tfor (i = 0; i < n; i++)\n"
		"\t\ta(i);\n"
		"\tfor (;;) {\n"
		"\t\tif (b())\n"
		"\t\t\treturn;\n"
		"\t}\n"
		"}\n");
	auto first = BlockWith(g, "for (i = 0; i < n; i++)");
	auto second = BlockWith(g, "for (;;)");
	EXPECT_TRUE(HasEdge(g, first, second, FlowEdgeKind::False));
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "a(i);"), first, FlowEdgeKind::Back));
	// nothing leaves for (;;) but the return
	EXPECT_EQ(OutDegree(g, second), 1u);
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "return;"), g.Exit));
}

TEST(Flow, DoWhile) {
	auto g = BuildFlowGraph(
		"void f(void)\n{\n"
		"\tdo {\n"
		"\t\tx = next();\n"
		"\t} while (x);\n"
		"\tdo { y(); } while (0);\n"
		"}\n");
	auto body = BlockWith(g, "x = next();");
	auto test = BlockWith(g, "while (x)");
	ASSERT_NE(test, SIZE_MAX);
	EXPECT_TRUE(HasEdge(g, test, body, FlowEdgeKind::True));
	// while (0) is no loop
	auto y = BlockWith(g, "do { y(); } while (0);");
	EXPECT_EQ(y, SIZE_MAX);
	auto once = BlockWith(g, "y();");
	ASSERT_NE(once, SIZE_MAX);
	EXPECT_TRUE(HasEdge(g, test, once, FlowEdgeKind::False));
	EXPECT_FALSE(HasEdge(g, once, once));
}

TEST(Flow, SwitchCasesShareAndFallThrough) {
	auto g = BuildFlowGraph(
		"int f(int cmd)\n{\n"
		"\tswitch (cmd) {\n"
		"\tcase A:\n"
		"\tcase B:\n"
		"\t\ta();\n"
		"\t\tbreak;\n"
		"\tcase C:\n"
		"\t\tc();\n"
		"\t\tfallthrough;\n"
		"\tcase D:\n"
		"\t\td();\n"
		"\t\treturn 1;\n"
		"\t}\n"
		"\treturn 0;\n"
		"}\n");
	auto head = BlockWith(g, "switch (cmd)");
	auto ab = BlockWith(g, "case A:");
	EXPECT_EQ(ab, BlockWith(g, "case B:"));
	EXPECT_EQ(ab, BlockWith(g, "a();"));
	auto c = BlockWith(g, "case C:");
	auto d = BlockWith(g, "case D:");
	auto after = BlockWith(g, "return 0;");
	EXPECT_TRUE(HasEdge(g, head, ab, FlowEdgeKind::Case));
	EXPECT_TRUE(HasEdge(g, head, c, FlowEdgeKind::Case));
	EXPECT_TRUE(HasEdge(g, head, d, FlowEdgeKind::Case));
	EXPECT_TRUE(HasEdge(g, c, d, FlowEdgeKind::Plain));      // falls through
	EXPECT_TRUE(HasEdge(g, ab, after));
	EXPECT_TRUE(HasEdge(g, head, after, FlowEdgeKind::Case)); // no default
	EXPECT_TRUE(HasEdge(g, d, g.Exit));
	EXPECT_EQ(g.Decisions, 4u);
}

TEST(Flow, GotoUnwindLadder) {
	auto g = BuildFlowGraph(
		"int f(void)\n{\n"
		"\tint err;\n"
		"\tif (!a())\n"
		"\t\tgoto out;\n"
		"\tif (!b())\n"
		"\t\tgoto free_a;\n"
		"\treturn 0;\n"
		"free_a:\n"
		"\tfree(a);\n"
		"out:\n"
		"\treturn err;\n"
		"}\n");
	auto freeA = BlockWith(g, "free_a:");
	auto out = BlockWith(g, "out:");
	ASSERT_NE(freeA, SIZE_MAX);
	ASSERT_NE(out, SIZE_MAX);
	EXPECT_EQ(g.Blocks[out].Label, "out");
	EXPECT_EQ(freeA, BlockWith(g, "free(a);"));
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "goto out;"), out, FlowEdgeKind::Goto));
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "goto free_a;"), freeA, FlowEdgeKind::Goto));
	EXPECT_TRUE(HasEdge(g, freeA, out));
	EXPECT_TRUE(HasEdge(g, out, g.Exit));
}

TEST(Flow, IteratorMacroIsALoop) {
	auto g = BuildFlowGraph(
		"static void f(struct list_head *head)\n{\n"
		"\tstruct foo *pos;\n"
		"\tlist_for_each_entry(pos, head, list) {\n"
		"\t\tif (pos->x)\n"
		"\t\t\tbreak;\n"
		"\t}\n"
		"\tfor_each_possible_cpu(cpu)\n"
		"\t\tcount(cpu);\n"
		"\tscoped_guard(mutex, &lock) {\n"
		"\t\tlocked();\n"
		"\t}\n"
		"}\n");
	auto loop = BlockWith(g, "list_for_each_entry(pos, head, list)");
	ASSERT_NE(loop, SIZE_MAX);
	EXPECT_EQ(g.Blocks[loop].Kind, FlowBlockKind::LoopHead);
	auto cpus = BlockWith(g, "for_each_possible_cpu(cpu)");
	ASSERT_NE(cpus, SIZE_MAX);
	EXPECT_EQ(g.Blocks[cpus].Kind, FlowBlockKind::LoopHead);
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "break;"), cpus));
	EXPECT_TRUE(HasEdge(g, BlockWith(g, "count(cpu);"), cpus, FlowEdgeKind::Back));
	// a scoped block runs once, no decision
	auto guard = BlockWith(g, "scoped_guard(mutex, &lock)");
	ASSERT_NE(guard, SIZE_MAX);
	EXPECT_EQ(guard, BlockWith(g, "locked();"));
	EXPECT_EQ(g.Decisions, 3u);
}

TEST(Flow, NoReturnAndDeadCode) {
	auto g = BuildFlowGraph("void f(int x)\n{\n\tif (x)\n\t\tBUG();\n\tok();\n}\n");
	auto bug = BlockWith(g, "BUG();");
	ASSERT_NE(bug, SIZE_MAX);
	EXPECT_EQ(g.Blocks[bug].Ending, FlowEnd::NoReturn);
	EXPECT_EQ(OutDegree(g, bug), 0u);
}

TEST(Flow, AnnotatedHeaderAndSyscall) {
	auto g = BuildFlowGraph(
		"SYSCALL_DEFINE3(openat, int, dfd, const char __user *, filename, int, flags)\n"
		"{\n"
		"\tif (force_o_largefile())\n"
		"\t\tflags |= O_LARGEFILE;\n"
		"\treturn do_sys_open(dfd, filename, flags, 0);\n"
		"}\n");
	ASSERT_TRUE(g.Parsed);
	EXPECT_NE(BlockWith(g, "if (force_o_largefile())"), SIZE_MAX);
	EXPECT_TRUE(g.Blocks[g.Entry].Lines.front().starts_with("SYSCALL_DEFINE3(openat"));
}

TEST(Flow, PreprocessorBranches) {
	std::string_view text =
		"void f(void)\n{\n"
		"#ifdef CONFIG_A\n"
		"\ta();\n"
		"#else\n"
		"\tb();\n"
		"#endif\n"
		"\tc();\n"
		"}\n";
	auto g = BuildFlowGraph(text);
	auto test = BlockWith(g, "#ifdef CONFIG_A");
	ASSERT_NE(test, SIZE_MAX);
	EXPECT_EQ(g.Blocks[test].Ending, FlowEnd::Preprocessor);
	EXPECT_TRUE(HasEdge(g, test, BlockWith(g, "a();"), FlowEdgeKind::True));
	EXPECT_TRUE(HasEdge(g, test, BlockWith(g, "b();"), FlowEdgeKind::False));
	// with a .config that leaves out the first branch (line 3): only b
	FlowOptions options;
	options.Inactive = [](uint32_t line) { return line == 3; };
	auto config = BuildFlowGraph(text, 0, options);
	EXPECT_EQ(BlockWith(config, "#ifdef CONFIG_A"), SIZE_MAX);
	EXPECT_EQ(BlockWith(config, "a();"), SIZE_MAX);
	EXPECT_EQ(BlockWith(config, "b();"), BlockWith(config, "c();"));
}

TEST(Flow, PrototypeHasNoGraph) {
	EXPECT_FALSE(BuildFlowGraph("int f(int x);\n").Parsed);
}

TEST(Flow, LayoutLoopsGoUp) {
	// 0 -> 1 -> 2 -> 1 (a loop), 1 -> 3
	std::vector<FlowSize> sizes(4, FlowSize{ 100, 40 });
	std::vector<LayoutEdge> edges{ { 0, 1 }, { 1, 2 }, { 2, 1 }, { 1, 3 } };
	auto layout = LayoutLayered(sizes, edges, 0);
	EXPECT_LT(layout.Nodes[0].Y, layout.Nodes[1].Y);
	EXPECT_LT(layout.Nodes[1].Y, layout.Nodes[2].Y);
	EXPECT_TRUE(layout.Back[2]);
	EXPECT_FALSE(layout.Back[1]);
	// the way back goes around the side
	ASSERT_EQ(layout.Edges[2].size(), 2u);
	EXPECT_GT(layout.Edges[2][0].X, layout.Nodes[2].X + 50);
}

TEST(Flow, LayoutLeftToRight) {
	// a caller, the function, two callees: in columns from the left, the callees one above the other
	std::vector<FlowSize> sizes{ { 100, 30 }, { 100, 30 }, { 100, 30 }, { 100, 30 } };
	std::vector<LayoutEdge> edges{ { 0, 1 }, { 1, 2 }, { 1, 3 } };
	FlowLayoutOptions options;
	options.LeftToRight = true;
	auto layout = LayoutLayered(sizes, edges, 1, options);
	EXPECT_LT(layout.Nodes[0].X, layout.Nodes[1].X);
	EXPECT_LT(layout.Nodes[1].X, layout.Nodes[2].X);
	EXPECT_EQ(layout.Nodes[2].X, layout.Nodes[3].X);
	EXPECT_GE(std::abs(layout.Nodes[2].Y - layout.Nodes[3].Y), 30.0f);
}

TEST(Flow, LayoutLeftToRightAlignsColumns) {
	// callees of different widths: their left edges in line
	std::vector<FlowSize> sizes{ { 100, 30 }, { 60, 30 }, { 200, 30 } };
	std::vector<LayoutEdge> edges{ { 0, 1 }, { 0, 2 } };
	FlowLayoutOptions options;
	options.LeftToRight = true;
	auto layout = LayoutLayered(sizes, edges, 0, options);
	EXPECT_FLOAT_EQ(layout.Nodes[1].X - 30, layout.Nodes[2].X - 100);
}

TEST(Flow, LayoutExitAtTheBottom) {
	// 0 -> 1 -> 2 (exit), 0 -> 3 -> 4 -> 5: the exit below 5
	std::vector<FlowSize> sizes(6, FlowSize{ 50, 20 });
	std::vector<LayoutEdge> edges{ { 0, 1 }, { 1, 2 }, { 0, 3 }, { 3, 4 }, { 4, 5 } };
	FlowLayoutOptions options;
	options.Sink = 2;
	auto layout = LayoutLayered(sizes, edges, 0, options);
	EXPECT_GT(layout.Nodes[2].Y, layout.Nodes[5].Y);
}
