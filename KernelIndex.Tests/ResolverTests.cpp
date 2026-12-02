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
