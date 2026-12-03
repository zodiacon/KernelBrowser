#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//
// A struct's (or union's) layout on x86-64 (LP64), as pahole would show it, worked out from its source: each member's
// offset and size, the holes alignment leaves, the size. Nested and anonymous structs and unions, arrays (sized by
// numbers or macros), bitfields, function pointers, __packed and __aligned(n) are followed; other types' sizes come
// from the caller. It's an approximation: no compiler, and the #if's that are counted are those the caller says are.
//
struct TypeSize {
	uint64_t Size{ 0 };
	uint32_t Align{ 1 };
};

// The target's sizes: x86-64 and the other 64-bit architectures (LP64) by default; 32-bit ones are ILP32, i386
// aligning 64-bit integers to 4 bytes (m68k to 2)
struct DataModel {
	uint32_t Pointer{ 8 }, Long{ 8 }, Align64{ 8 };
	std::string Name{ "x86-64" };
};

struct LayoutField {
	std::string Name;           // "" for a hole
	std::string Type;           // the declaration's type as written (a hole's: "")
	uint64_t Offset{ 0 }, Size{ 0 };
	uint32_t Bits{ 0 };         // a bitfield's width (Offset is its storage unit's)
	int Depth{ 0 };             // within a nested anonymous struct or union
	bool Hole{ false };
	uint32_t Line{ 0 };         // where it's declared: 0-based, from the body's first line (the resolver's: the file's)
};

struct StructLayout {
	std::vector<LayoutField> Fields;
	std::string Path;           // where it's defined (the resolver's; the fields' lines are in it)
	uint64_t Size{ 0 };
	uint32_t Align{ 1 };
	bool Complete{ true };      // false: a member's size wasn't known (Unknown); the fields stop before it
	std::string Unknown;
	uint64_t Holes{ 0 }, HoleBytes{ 0 }, Padding{ 0 };
};

// what an expression's names are: macros' values, function-like macros' expansions (name, the arguments' text),
// types' sizes (sizeof)
struct EvalContext {
	std::function<std::optional<int64_t>(std::string const& name)> ValueOf;
	std::function<std::optional<std::string>(std::string const& name, std::string const& arguments)> Expand;
	std::function<std::optional<uint64_t>(std::string const& type)> SizeOf;
};

struct LayoutOracle {
	DataModel Model;
	// a function-like macro's call expanded (a member-declaring one like DECLARE_BITMAP, or one in a constant)
	std::function<std::optional<std::string>(std::string const& name, std::string const& arguments)> Expand;
	// an object-like macro's body ("" for one defined empty), nullopt if it isn't one: a member-declaring one
	// (ACPI_OBJECT_COMMON_HEADER), or an annotation after a declarator (char sig[4] ACPI_NONSTRING)
	std::function<std::optional<std::string>(std::string const& name)> ObjectMacro;
	// a type's size: a struct, union or enum (tag) or a typedef by name; nullopt if not known
	std::function<std::optional<TypeSize>(std::string const& name, bool tag)> SizeOf;
	// a macro's value (an array's size); nullopt if not a number
	std::function<std::optional<int64_t>(std::string const& name)> ValueOf;
	// whether a line of the body (0-based, from the body's first line) is compiled (#if's); when not set, each #if's
	// first branch is, or its second when it's on debugging options only (DebugOnlyCondition)
	std::function<bool(uint32_t line)> Active;
};

// body: the text between the struct's braces; packed: } __packed; after them
StructLayout LayOut(std::string_view body, bool isUnion, LayoutOracle const& oracle, bool packed = false);

// a constant expression's value: numbers (16, 0x10, 16UL), names (macros, through valueOf), + - * / and parentheses
std::optional<int64_t> EvaluateConstant(std::string_view expression, std::function<std::optional<int64_t>(std::string const&)> const& valueOf);
// with function-like macros (Expand), sizeof (SizeOf), casts, shifts and bit operations
std::optional<int64_t> EvaluateConstant(std::string_view expression, EvalContext const& context);

// a debugging or sanitizer option (CONFIG_DEBUG_*, LOCKDEP, KASAN, PREEMPT_RT...), off in a usual build
bool IsDebugOption(std::string_view name);
// an #if's text from "if" on: whether its condition is on such options only, and if so, true when its first branch
// isn't compiled with them off; nullopt for other conditions
std::optional<bool> DebugOnlyCondition(std::string_view directive);

// a C type's size by itself (int, unsigned long, a pointer, u32, spinlock_t...); nullopt for one it doesn't know
std::optional<TypeSize> BuiltinSize(std::string_view type, DataModel const& model = {});

// Two layouts of a struct side by side (another version, architecture or .config): the members matched by name (the
// longest common sequence, so the order of each is kept), each row with what changed; a hole, and a member only one
// side has, is a row of its own, where it falls in that side's order
struct LayoutDiffRow {
	std::optional<size_t> Before, After;    // indices into each side's Fields
	bool Moved{ false }, Resized{ false }, Retyped{ false };
	bool Changed() const noexcept { return !Before || !After || Moved || Resized || Retyped; }
};
struct LayoutDiff {
	std::vector<LayoutDiffRow> Rows;
	size_t Added{ 0 }, Removed{ 0 }, Moved{ 0 }, Resized{ 0 }, Retyped{ 0 };
};
LayoutDiff CompareLayouts(StructLayout const& before, StructLayout const& after);
