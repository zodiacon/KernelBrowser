#include "pch.h"
#include <Rst.h>

namespace {
	constexpr std::string_view Doc =
		"=========\n"           // 0
		"Scheduler\n"           // 1
		"=========\n"           // 2
		"\n"                    // 3
		"Overview\n"            // 4
		"--------\n"            // 5
		"\n"                    // 6
		"Call :c:func:`schedule` or ``x``. **Bold** and *it*. See schedule() and struct task_struct.\n"   // 7
		"\n"                    // 8
		"Details\n"             // 9
		"~~~~~~~\n"             // 10
		"\n"                    // 11
		"Example::\n"           // 12
		"\n"                    // 13
		"    int x = 1;\n"      // 14
		"\n"                    // 15
		".. kernel-doc:: include/linux/sched.h\n"   // 16
		"   :functions: schedule\n"                 // 17
		"\n"                    // 18
		".. a comment\n"        // 19
		"   still the comment\n"// 20
		"\n"                    // 21
		"Other\n"               // 22
		"-----\n";              // 23

	RstStyle StyleAt(std::vector<RstStyle> const& styles, std::string_view text, std::string_view what, size_t skip = 0) {
		auto at = text.find(what);
		while (skip-- > 0)
			at = text.find(what, at + 1);
		return styles[at];
	}
}

TEST(Rst, Styles) {
	auto styles = StyleRst(Doc);
	ASSERT_EQ(styles.size(), Doc.size());
	EXPECT_EQ(StyleAt(styles, Doc, "Scheduler"), RstStyle::Heading);
	EXPECT_EQ(styles[0], RstStyle::Adornment);
	EXPECT_EQ(StyleAt(styles, Doc, ":c:func:"), RstStyle::Role);
	EXPECT_EQ(StyleAt(styles, Doc, "`schedule`"), RstStyle::RoleTarget);
	EXPECT_EQ(StyleAt(styles, Doc, "``x``"), RstStyle::Literal);
	EXPECT_EQ(StyleAt(styles, Doc, "**Bold**"), RstStyle::Strong);
	EXPECT_EQ(StyleAt(styles, Doc, "*it*"), RstStyle::Emphasis);
	EXPECT_EQ(StyleAt(styles, Doc, "int x = 1"), RstStyle::Literal);
	EXPECT_EQ(StyleAt(styles, Doc, ".. kernel-doc::"), RstStyle::Directive);
	EXPECT_EQ(StyleAt(styles, Doc, ":functions:"), RstStyle::Field);
	EXPECT_EQ(StyleAt(styles, Doc, "still the comment"), RstStyle::Comment);
	EXPECT_EQ(StyleAt(styles, Doc, "Other"), RstStyle::Heading);
}

TEST(Rst, Headings) {
	auto headings = RstHeadings(Doc);
	ASSERT_EQ(headings.size(), 4u);
	EXPECT_EQ(headings[0].Name, "Scheduler");
	EXPECT_EQ(headings[0].Line, 1u);
	EXPECT_EQ(headings[0].Column, 0u);          // overlined =: the top level
	EXPECT_EQ(headings[0].EndLine, 24u);          // the empty line after the last newline
	EXPECT_EQ(headings[1].Name, "Overview");
	EXPECT_EQ(headings[1].Column, 1u);
	EXPECT_EQ(headings[1].EndLine, 21u);        // until Other, the same level
	EXPECT_EQ(headings[2].Name, "Details");
	EXPECT_EQ(headings[2].Column, 2u);
	EXPECT_EQ(headings[3].Name, "Other");
	EXPECT_EQ(headings[3].Column, 1u);
}

TEST(Rst, Labels) {
	auto labels = RstLabels(".. _sched-design:\n\nTitle\n=====\n\n.. __: anonymous\n   .. _`Odd  Label`:\n");
	ASSERT_EQ(labels.size(), 2u);
	EXPECT_EQ(labels[0].Name, "ref:sched-design");
	EXPECT_EQ(labels[0].Kind, SymbolKind::Label);
	EXPECT_EQ(labels[0].Line, 0u);
	EXPECT_EQ(labels[0].Column, 4u);
	EXPECT_EQ(labels[1].Name, "ref:odd label");
	EXPECT_EQ(labels[1].Line, 6u);

	auto r = RstReferenceAt("see :ref:`the design <Sched-Design>` for more", 20);
	ASSERT_TRUE(r);
	EXPECT_EQ(r->Type, RstReference::Kind::Label);
	EXPECT_EQ(r->Target, "sched-design");
	r = RstReferenceAt(":ref:`sched-design`", 8);
	ASSERT_TRUE(r);
	EXPECT_EQ(r->Target, "sched-design");
}

TEST(Rst, References) {
	std::string_view line = "Call :c:func:`schedule` or :c:type:`struct rq <rq>`. See schedule() and struct task_struct, :doc:`../core`.";
	auto at = [&](std::string_view what, size_t delta = 0) { return RstReferenceAt(line, line.find(what) + delta); };

	auto r = at("schedule`");
	ASSERT_TRUE(r);
	EXPECT_EQ(r->Type, RstReference::Kind::Symbol);
	EXPECT_EQ(r->Target, "schedule");
	r = at("struct rq");
	ASSERT_TRUE(r);
	EXPECT_EQ(r->Target, "rq");          // the target in <...>
	EXPECT_EQ(r->Type, RstReference::Kind::Tag);
	r = at("schedule()", 2);
	ASSERT_TRUE(r);
	EXPECT_EQ(r->Type, RstReference::Kind::Symbol);
	r = at("task_struct");
	ASSERT_TRUE(r);
	EXPECT_EQ(r->Type, RstReference::Kind::Tag);
	EXPECT_EQ(r->Target, "task_struct");
	r = at("../core");
	ASSERT_TRUE(r);
	EXPECT_EQ(r->Type, RstReference::Kind::Document);
	EXPECT_EQ(r->Target, "../core");
	EXPECT_FALSE(at("Call"));

	r = RstReferenceAt(".. kernel-doc:: include/linux/sched.h", 20);
	ASSERT_TRUE(r);
	EXPECT_EQ(r->Type, RstReference::Kind::Path);
	EXPECT_EQ(r->Target, "include/linux/sched.h");
	r = RstReferenceAt("see Documentation/scheduler/sched-design-CFS.rst.", 10);
	ASSERT_TRUE(r);
	EXPECT_EQ(r->Target, "Documentation/scheduler/sched-design-CFS.rst");
}
