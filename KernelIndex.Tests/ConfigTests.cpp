#include "pch.h"
#include <KernelConfig.h>

namespace {
	KernelConfig Sample() {
		return KernelConfig::Parse(
			"# comment\n"
			"CONFIG_SMP=y\n"
			"CONFIG_E1000=m\n"
			"CONFIG_NR_CPUS=64\n"
			"CONFIG_LOCALVERSION=\"\"\n"
			"# CONFIG_PREEMPT_RT is not set\n");
	}
}

TEST(Config, Parse) {
	auto config = Sample();
	EXPECT_EQ(config.Values.size(), 4u);
	ASSERT_TRUE(config.Find("CONFIG_E1000"));
	EXPECT_EQ(*config.Find("CONFIG_E1000"), "m");
	EXPECT_FALSE(config.Find("CONFIG_PREEMPT_RT"));
}

TEST(Config, Conditions) {
	auto c = Sample();
	EXPECT_EQ(EvaluateCondition("defined(CONFIG_SMP)", c), 1);
	EXPECT_EQ(EvaluateCondition("defined CONFIG_E1000", c), 0);          // =m: #ifdef is false
	EXPECT_EQ(EvaluateCondition("defined(CONFIG_E1000_MODULE)", c), 1);
	EXPECT_EQ(EvaluateCondition("IS_ENABLED(CONFIG_E1000)", c), 1);      // but IS_ENABLED is true
	EXPECT_EQ(EvaluateCondition("IS_BUILTIN(CONFIG_E1000)", c), 0);
	EXPECT_EQ(EvaluateCondition("IS_MODULE(CONFIG_E1000)", c), 1);
	EXPECT_EQ(EvaluateCondition("IS_ENABLED(CONFIG_PREEMPT_RT)", c), 0);
	EXPECT_EQ(EvaluateCondition("CONFIG_NR_CPUS > 32 && !defined(CONFIG_PREEMPT_RT)", c), 1);
	EXPECT_EQ(EvaluateCondition("CONFIG_NR_CPUS == 0x40", c), 1);
	EXPECT_FALSE(EvaluateCondition("BITS_PER_LONG == 64", c).has_value());   // from a header: unknown
	EXPECT_EQ(EvaluateCondition("BITS_PER_LONG == 64 && defined(CONFIG_PREEMPT_RT)", c), 0);   // but 0 && x is 0
	EXPECT_EQ(EvaluateCondition("BITS_PER_LONG == 64 || CONFIG_SMP", c), 1);
	EXPECT_FALSE(EvaluateCondition("__has_attribute(__fallthrough__)", c).has_value());
	EXPECT_EQ(EvaluateCondition("defined(__KERNEL__) && !defined(__ASSEMBLY__)", c), 1);
	EXPECT_EQ(EvaluateCondition("FOO >= 2", c, { { "FOO", 3 } }), 1);
	EXPECT_EQ(EvaluateCondition("(1 << 4) - 1 == 15 ? 7 : 8", c), 7);
}

TEST(Config, InactiveLines) {
	auto c = Sample();
	std::string_view text =
		"#ifndef _X_H\n"                    // 0: an include guard: taken
		"#define _X_H\n"                    // 1
		"#ifdef CONFIG_PREEMPT_RT\n"        // 2
		"int rt;\n"                         // 3: off
		"#else\n"                           // 4
		"int not_rt;\n"                     // 5
		"#endif\n"                          // 6
		"#if BITS_PER_LONG == 64\n"         // 7: unknown
		"int wide;\n"                       // 8
		"#else\n"                           // 9: may be taken
		"int narrow;\n"                     // 10
		"#endif\n"                          // 11
		"#if IS_ENABLED(CONFIG_E1000)\n"    // 12
		"int e1000;\n"                      // 13
		"#elif defined(CONFIG_SMP)\n"       // 14: after a taken branch: off
		"int smp;\n"                        // 15
		"#endif\n"                          // 16
		"#define LOCAL 1\n"                 // 17
		"#if !LOCAL /* comment */\n"        // 18
		"int local_off;\n"                  // 19
		"#ifdef CONFIG_SMP\n"               // 20: inside an off branch
		"int nested;\n"                     // 21
		"#endif\n"                          // 22
		"#endif\n"                          // 23
		"#endif\n";                         // 24
	auto ranges = FindInactiveLines(text, c);
	ASSERT_EQ(ranges.size(), 3u);
	EXPECT_EQ(ranges[0].First, 3u);
	EXPECT_EQ(ranges[0].Last, 3u);
	EXPECT_EQ(ranges[1].First, 15u);
	EXPECT_EQ(ranges[1].Last, 15u);
	EXPECT_EQ(ranges[2].First, 19u);
	EXPECT_EQ(ranges[2].Last, 22u);
}
