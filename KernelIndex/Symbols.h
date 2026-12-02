#pragma once

#include <cstdint>
#include <string>
#include <string_view>

enum class SymbolKind : uint8_t {
	Function = 1,       // a function with a body (including SYSCALL_DEFINEx and friends)
	Declaration,        // a prototype or an extern variable: no body
	Macro,              // #define
	Struct,
	Union,
	Enum,
	Enumerator,
	Typedef,
	Variable,           // a file-scope variable definition (including DEFINE_MUTEX(x) and friends)
	Member,             // a struct/union field; Scope is the struct's name
	Config,             // a Kconfig symbol (config FOO / menuconfig FOO), named CONFIG_FOO as the C code sees it
	Heading,            // a section of a document (.rst): Column is its level; not indexed
	Label,              // a document's .. _label: target, named ref:label (lower case), as :ref:label finds it
};

std::string_view SymbolKindName(SymbolKind kind) noexcept;

//
// A definition found in one file. Line and Column are 0-based (as Scintilla's), Column in bytes.
//
struct SymbolDef {
	std::string Name;
	SymbolKind Kind{ SymbolKind::Function };
	uint32_t Line{ 0 };
	uint32_t Column{ 0 };
	uint32_t EndLine{ 0 };
	std::string Scope;  // the enclosing struct/union/enum for members and enumerators
};

enum class SourceLanguage : uint8_t {
	Unknown, C, Asm, Kconfig, Makefile, DeviceTree, Rust, Text, Rst,
};

SourceLanguage LanguageFromPath(std::string_view path) noexcept;
