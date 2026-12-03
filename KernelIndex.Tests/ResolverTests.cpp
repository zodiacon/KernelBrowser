#include "pch.h"
#include <CParser.h>
#include <MemberUses.h>
#include <SymbolDb.h>
#include <map>

namespace {
	// files by key
	class MapReader : public IContentReader {
	public:
		explicit MapReader(std::map<std::string, std::string> const& files) : m_Files(files) {}
		std::optional<std::string> Read(SourceFile const& file) override {
			auto it = m_Files.find(file.Key);
			return it == m_Files.end() ? std::nullopt : std::optional<std::string>(it->second);
		}
	private:
		std::map<std::string, std::string> const& m_Files;
	};
}

// which struct's member a use is, through an anonymous union's member, a macro wrapping a member chain on its argument,
// and a function's result
TEST(Resolver, MemberChains) {
	std::map<std::string, std::string> texts{
		{ "k-info", "struct entry_ops {\n"                          // 0
					"\tint (*open)(void);\n"                         // 1
					"};\n"                                           // 2
					"struct entry {\n"                               // 3
					"\tunion {\n"                                    // 4
					"\t\tint text;\n"                                // 5
					"\t\tconst struct entry_ops *ops;\n"             // 6
					"\t} c;\n"                                       // 7
					"};\n" },                                        // 8
		{ "k-dev", "struct mig_ops {\n"                             // 0
				   "\tint (*open)(void);\n"                          // 1
				   "};\n"                                            // 2
				   "struct hw {\n"                                   // 3
				   "\tstruct mig_ops vfmig_ops;\n"                   // 4
				   "};\n"                                            // 5
				   "struct dev {\n"                                  // 6
				   "\tstruct hw *hw_device;\n"                       // 7
				   "};\n"                                            // 8
				   "#define GET_OPS(d) (&(d)->hw_device->vfmig_ops)\n"   // 9
				   "struct dev *to_dev(int n);\n" },                 // 10
		{ "k-drv", "static int a(struct entry *entry)\n"
				   "{\n"
				   "\treturn entry->c.ops->open();\n"
				   "}\n"
				   "static int b(struct dev *accel)\n"
				   "{\n"
				   "\treturn GET_OPS(accel)->open();\n"
				   "}\n"
				   "static int c(int n)\n"
				   "{\n"
				   "\treturn to_dev(n)->hw_device->vfmig_ops.open();\n"
				   "}\n" },
	};
	std::vector<SourceFile> files{ { "include/info.h", "k-info" }, { "include/dev.h", "k-dev" }, { "drv.c", "k-drv" } };
	SymbolDb db;
	ASSERT_TRUE(db.OpenInMemory());
	auto version = db.GetOrCreateVersion("v1");
	CParser parser;
	for (auto const& blob : db.RegisterFiles(version, files))
		db.StoreDefinitions(blob.BlobId, parser.Parse(texts[blob.File.Key]));
	db.SetVersionIndexed(version, true);

	auto drv = texts["k-drv"];
	auto uses = FindMemberUsesInText(drv, "drv.c", "open", parser.Parse(drv));
	ASSERT_EQ(uses.size(), 3u);
	MemberResolver resolver(db, "v1", files, std::make_unique<MapReader>(texts), "x86");
	auto entry = resolver.Resolve(uses[0]);   // entry->c.ops->open: c is an anonymous union's
	ASSERT_TRUE(entry);
	EXPECT_EQ(entry->Path, "include/info.h");
	EXPECT_EQ(entry->Line, 1u);
	auto macro = resolver.Resolve(uses[1]);   // GET_OPS(accel)->open: (&(accel)->hw_device->vfmig_ops)
	ASSERT_TRUE(macro);
	EXPECT_EQ(macro->Path, "include/dev.h");
	EXPECT_EQ(macro->Line, 1u);
	auto call = resolver.Resolve(uses[2]);    // to_dev(n)->...: the function's return type
	ASSERT_TRUE(call);
	EXPECT_EQ(call->Line, 1u);
}

// a macro expanded through the index, one level and all the way: arguments, object-like ones, # and ##, a macro not
// expanded in its own expansion, literals left alone
TEST(Resolver, ExpandMacros) {
	std::map<std::string, std::string> texts{
		{ "k-m", "#define WRAP(x) do { INNER(x); } while (0)\n"       // 0
				 "#define INNER(y) pr_info(NAME(y), LIMIT)\n"        // 1
				 "#define NAME(z) \"name: \" #z\n"                  // 2
				 "#define LIMIT (MAX_COUNT * 2)\n"                  // 3
				 "#define MAX_COUNT 16\n"                           // 4
				 "#define pr_info(...) printk(__VA_ARGS__)\n"       // 5
				 "#define printk(fmt, ...) printk(fmt, ##__VA_ARGS__)\n"   // 6: itself, not again
				 "#define PASTE(a, b) a##b\n"                       // 7
				 "#define IF_ARGS(then, else, ...) FIRST(__VA_OPT__(then,) else)\n"
				 "#define FIRST(x, ...) x\n"
				 "#define NO_ARGS\n"
				 "#define FOO_ARGS a, b\n" },
	};
	std::vector<SourceFile> files{ { "include/m.h", "k-m" } };
	SymbolDb db;
	ASSERT_TRUE(db.OpenInMemory());
	auto version = db.GetOrCreateVersion("v1");
	CParser parser;
	for (auto const& blob : db.RegisterFiles(version, files))
		db.StoreDefinitions(blob.BlobId, parser.Parse(texts[blob.File.Key]));
	db.SetVersionIndexed(version, true);
	MemberResolver resolver(db, "v1", files, std::make_unique<MapReader>(texts), "x86");

	auto e = resolver.ExpandMacros("WRAP(count) /* a comment */");
	EXPECT_EQ(e.OneLevel.find("WRAP"), std::string::npos);
	EXPECT_NE(e.OneLevel.find("INNER(count)"), std::string::npos);
	EXPECT_NE(FormatExpandedCode(e.Full).find("printk(\"name: \" \"count\", (16 * 2))"), std::string::npos) << e.Full;
	EXPECT_EQ(e.Full.find("comment"), std::string::npos);
	EXPECT_FALSE(e.Truncated);
	ASSERT_EQ(e.Macros.size(), 7u);
	EXPECT_EQ(e.Macros[0].Name, "WRAP");
	EXPECT_EQ(e.Macros[0].Line, 0u);
	// in a literal: not expanded; pasted: the name made
	auto literal = resolver.ExpandMacros("x = \"LIMIT\" + PASTE(MAX_, COUNT)");
	EXPECT_EQ(FormatExpandedCode(literal.Full), "x = \"LIMIT\" + 16") << literal.Full;
	// laid out in lines
	EXPECT_EQ(FormatExpandedCode(e.Full),
		"do {\n\tprintk(\"name: \" \"count\", (16 * 2));\n} while (0)");
	// __VA_OPT__: the variable arguments as they expand (xe's IF_ARGS: NO_ARGS is none)
	EXPECT_EQ(resolver.ExpandMacros("IF_ARGS(yes, no, FOO_ARGS)").Full, "yes");
	EXPECT_EQ(resolver.ExpandMacros("IF_ARGS(yes, no, NO_ARGS)").Full, "no");
	EXPECT_EQ(resolver.ExpandMacros("IF_ARGS(yes, no)").Full, "no");
}
