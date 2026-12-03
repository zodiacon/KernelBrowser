#pragma once

#include "CTypes.h"
#include "SourceProvider.h"
#include "SymbolDb.h"
#include "Symbols.h"
#include "StructLayout.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

//
// Uses of a struct's member in code, and which struct's member each one is: x->member, x.member(...),
// x->member = function; and designated initializers, struct foo obj = { .member = function }.
//
enum class MemberUseKind {
	Access,         // read, or anything else
	Call,           // x->member(...), or a local it's copied to called: fn = x->member; ... fn(...)
	Store,          // x->member = value;
	Initializer,    // .member = value in a struct's initializer
};

struct MemberUse {
	MemberUseKind Kind{ MemberUseKind::Access };
	std::string Member;
	std::string Path;
	uint32_t Line{ 0 }, Column{ 0 };        // the member's name, 0-based
	uint32_t CallLine{ 0 }, CallColumn{ 0 }; // a Call's call: the member's name, or the call of the local it was copied to
	std::vector<std::string> Chain;         // the root, the members, this one last (x->a->member); empty for an initializer
	std::optional<TypeName> RootType;       // the root's type, when the function it's in declares it (a parameter or local),
	                                        // or a cast or container_of() names it
	bool RootIsCall{ false };               // the root is a call's result: Chain[0] is the function, these its arguments
	std::string RootArguments;
	// the call's arguments that are names, and their types where the function declares them: a macro's expansion
	// (GET_OPS(dev)->open is ((dev)->hw->ops)->open) is typed with them
	std::vector<std::pair<std::string, TypeName>> ArgumentTypes;
	std::string Struct;                     // an initializer's struct (its tag)
	std::string Object;                     // an initializer's object, or the access as written ("x->a->member")
	std::string Value;                      // what's stored (Store, Initializer) when it's a name: a function, usually
	std::string Function;                   // the function or macro the use is in ("" at file scope)
	SymbolKind FunctionKind{ SymbolKind::Function };
	uint32_t FunctionLine{ 0 }, FunctionColumn{ 0 };
	std::string Text;                       // the line
	std::optional<DefinitionLocation> Target;   // the member's definition, once resolved (MemberResolver)
};

// The member's uses in a file; definitions are the file's (for the functions they're in)
std::vector<MemberUse> FindMemberUsesInText(std::string_view text, std::string const& path, std::string_view member,
	std::vector<SymbolDef> const& definitions);

// Where a function is stored in a member: x->member = function; or .member = function in an initializer
std::vector<MemberUse> FindFunctionStoresInText(std::string_view text, std::string const& path, std::string_view function,
	std::vector<SymbolDef> const& definitions);

//
// Which struct's member a use is: the root's type (declared in the function, else a global's), then each member's type
// along the chain, through the index. One thread; it reads the files it needs through its own reader.
//
class MemberResolver {
public:
	MemberResolver(SymbolDb& db, std::string version, std::vector<SourceFile> const& files,
		std::unique_ptr<IContentReader> reader, std::string arch);
	// reading files by path (the UI's: the provider's current version, no file list needed)
	using ReadFile = std::function<std::optional<std::string>(std::string const& path)>;
	MemberResolver(SymbolDb& db, std::string version, ReadFile readFile, std::string arch);
	// a long-lived one's caches kept to a size (between lookups only: the files' texts go)
	void TrimCaches();

	// a struct's or union's layout from its definition (x86-64; see StructLayout.h); the lines a .config leaves out
	// of a file, when one's loaded (each #if's counted otherwise)
	std::optional<StructLayout> Layout(DefinitionLocation const& definition);
	// text with its macros expanded through the index (each one's best-ranked definition that fits): the macros in the
	// text once (OneLevel), and again in what they expand to until none is left (Full; a macro isn't expanded in its
	// own expansion, as the preprocessor does), with the definitions used, in the order met
	struct MacroExpansion {
		std::string OneLevel, Full;
		std::vector<DefinitionLocation> Macros;
		bool Truncated{ false };    // too deep or too long: what's left of the text as it was
	};
	// (from: the file the text is in: its own macros first, then include/'s and the architecture's headers; tools/,
	// scripts/, samples/ and other architectures' copies aren't used, nor are C's keywords expanded)
	MacroExpansion ExpandMacros(std::string_view text, std::string const& from = {});
	// a definition given as text (another release's, from git): laid out with this resolver's types and macros (each
	// #if's first branch, or its second on debugging options only); the fields' lines are the body's
	std::optional<StructLayout> LayoutText(std::string_view text, bool isUnion);
	// a type's layout by name (a struct or union tag, or a typedef of one, spelled out or not); the first complete one
	std::optional<StructLayout> TypeLayout(TypeName const& type);
	// a member's place in its struct (the one named by its Scope whose lines hold it)
	struct MemberPlacement {
		LayoutField Field;
		DefinitionLocation Container;
		uint64_t ContainerSize{ 0 };
	};
	std::optional<MemberPlacement> PlaceMember(DefinitionLocation const& member);
	// a type's size (a tag, a typedef, built in), nullopt if not known
	std::optional<TypeSize> TypeSizeOf(TypeName const& type);
	DataModel Model;            // the target's sizes, for layouts (set before the first)
	// for constant expressions: macros, enumerators, sizeof through the index
	EvalContext Constants() { return Evaluation(0); }
	// a loaded .config's value of a CONFIG_ option ("" when it isn't set there); not set: the options' Kconfig
	// defaults are used (an int option as an array's size)
	std::function<std::optional<std::string>(std::string const& name)> ConfigValue;
	std::function<std::vector<std::pair<uint32_t, uint32_t>>(std::string const& path, std::string_view text)> InactiveLines;

	// the member's definition, nullopt when a type along the way isn't known
	std::optional<DefinitionLocation> Resolve(MemberUse const& use);
	using Locals = std::vector<std::pair<std::string, TypeName>>;
	std::optional<DefinitionLocation> ResolveChain(std::vector<std::string> const& chain, std::optional<TypeName> rootType,
		bool rootIsCall = false, std::string const& rootArguments = {}, Locals const& locals = {});
	// an expression's type (what a macro expands to): parentheses, & and * aside, a cast, a call, or a name and its members
	std::optional<TypeName> ExpressionType(std::string_view expression, Locals const& locals, int depth = 0);
	std::optional<DefinitionLocation> MemberOf(TypeName const& type, std::string const& member);

private:
	struct FileText {
		std::string Text;
		std::vector<std::string_view> Lines;
	};
	std::vector<DefinitionLocation> const& Definitions(std::string const& name);
	FileText const* File(std::string const& path);
	std::vector<DefinitionLocation> const& Containers(TypeName const& type, int depth = 0);
	std::optional<TypeName> GlobalType(std::string const& name, int depth = 0);
	std::optional<TypeName> CallType(std::string const& name, std::string const& arguments, int depth = 0, Locals const& locals = {});
	// the members' containers along a chain: a member's struct's, or the anonymous struct or union it's declared with
	std::optional<DefinitionLocation> FindMember(std::vector<DefinitionLocation> const& containers, std::string const& member);
	std::vector<DefinitionLocation> MemberContainers(DefinitionLocation const& member);
	std::string MacroText(DefinitionLocation const& macro);
	std::optional<TypeSize> SizeOf(std::string const& name, bool tag, int depth);
	std::optional<int64_t> MacroValue(std::string const& name, int depth);
	std::optional<StructLayout> Layout(DefinitionLocation const& definition, int depth);
	std::unordered_map<std::string, std::optional<TypeSize>> m_Sizes;
	std::unordered_set<std::string> m_SizesInProgress;
	std::unordered_map<std::string, std::optional<int64_t>> m_Values;
	std::optional<int64_t> EnumeratorValue(DefinitionLocation const& enumerator, int depth);
	// a function-like macro's call expanded one level (the index's definition of it)
	std::optional<std::string> ExpandCall(std::string const& name, std::string const& arguments);
	// an object-like macro's body (comments out, one line), nullopt when the index has none of the name
	std::optional<std::string> ObjectMacro(std::string const& name);
	// the same, and a function-like one's call expanded, with the definition used
	std::optional<std::pair<std::string, DefinitionLocation>> ObjectMacroDefinition(std::string const& name,
		std::vector<DefinitionLocation> const& definitions);
	// expandArguments: what the variable arguments become, for __VA_OPT__ (ExpandMacro's)
	std::optional<std::pair<std::string, DefinitionLocation>> ExpandCallDefinition(std::string const& name, std::string const& arguments,
		std::vector<DefinitionLocation> const& definitions, std::function<std::string(std::string const&)> const& expandArguments = {});
	// a name's macros for ExpandMacros, the best first (cached for one expansion)
	std::vector<DefinitionLocation> const& ExpansionMacros(std::string const& name);
	std::string m_ExpandFrom;
	std::unordered_map<std::string, std::vector<DefinitionLocation>> m_ExpansionMacros;
	// whether a line of a file is compiled: the .config's #ifs when one's loaded (InactiveLines), else each #if's
	// first branch, or the next when it's on debugging options only (as layouts take them); cached for one expansion
	bool LineActive(std::string const& path, uint32_t line);
	std::unordered_map<std::string, std::vector<bool>> m_ActiveLines;
	std::string ExpandText(std::string_view text, std::vector<std::string>& hidden, int depth, size_t& budget, bool once,
		MacroExpansion& result);
	// a definition made by a macro's call (its name isn't in its line's text): the call expanded
	std::optional<std::string> GeneratedText(DefinitionLocation const& definition);
	EvalContext Evaluation(int depth);
	std::optional<int64_t> ConfigNumber(std::string const& name, int depth);
	bool IsPointerTypedef(std::string const& name);
	bool IsEnumTypedef(std::string const& name);
	// what a typedef names: the text between "typedef" and the name (on its line, or in its macro's expansion)
	std::optional<std::string> TypedefType(DefinitionLocation const& d);
	static constexpr int MaxTypeDepth = 24;     // structs within structs, followed for sizes
	bool m_DepthLimited{ false };
	std::optional<TypeName> MacroType(DefinitionLocation const& macro, int depth);
	std::string TextBeforeName(DefinitionLocation const& d);

	SymbolDb& m_Db;
	std::string m_Version, m_Arch;
	std::unordered_map<std::string, SourceFile> m_Files;
	std::unique_ptr<IContentReader> m_Reader;
	ReadFile m_ReadFile;
	std::unordered_map<std::string, std::vector<DefinitionLocation>> m_Definitions;
	std::unordered_map<std::string, std::unique_ptr<FileText>> m_Texts;
	std::unordered_map<std::string, std::vector<DefinitionLocation>> m_Containers;
	std::unordered_map<std::string, std::optional<DefinitionLocation>> m_Members;
	std::unordered_map<std::string, std::optional<TypeName>> m_Globals;
};

// Whether a struct defined there belongs in a padding report for the architecture: the kernel's own (not tools/,
// samples/, scripts/, Documentation/), and of arch/ only the architecture's; not the tracing headers' (TRACE_EVENT's
// trace_event_raw_ and trace_event_data_offsets_ structs, which can't be laid out from their macros)
bool IsPaddingCandidate(std::string_view path, std::string_view arch, std::string_view name = {});

// C on one line (a macro's expansion) in lines: a statement's ';', a block's braces (indented by tabs); spaces collapsed
std::string FormatExpandedCode(std::string_view code);

// Where a struct (or union) is a member's type: embedded (struct foo x;) or pointed to (struct foo *p;); and its own
// members whose type is a struct, union or typedef (what it contains)
struct TypeUse {
	std::string Path;
	uint32_t Line{ 0 }, Column{ 0 };    // the member's name
	std::string Container, Member;      // the struct the member is in ("" for an anonymous one), and the member
	TypeName Type;                      // the member's type
	bool Pointer{ false };
	std::string Text;                   // the line
};
std::vector<TypeUse> FindTypeUsesInText(std::string_view text, std::string const& path, std::string_view type,
	std::vector<SymbolDef> const& definitions);
