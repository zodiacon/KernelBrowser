#pragma once

#include "Symbols.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//
// reStructuredText, as the kernel's Documentation/ uses it: styles for highlighting, the section headings (for the
// outline) and the references in it that lead into the code (for Ctrl+Click).
//

enum class RstStyle : uint8_t {
	Default, Heading, Adornment, Directive, Comment, Role, RoleTarget, Literal, Emphasis, Strong, Link, Field,
};

// a style for each byte of the text
std::vector<RstStyle> StyleRst(std::string_view text);

// the section titles, as Heading definitions: Column is the level (0 the top), EndLine the line before the next
// heading of the same or a higher level
std::vector<SymbolDef> RstHeadings(std::string_view text);

struct RstReference {
	enum class Kind { Symbol, Tag, Path, Document };
	Kind Type;
	std::string Target;     // a name, a path from the tree's root, or a :doc: target (relative unless it starts with /)
	size_t Start, End;      // in the line: what's underlined
};

// a reference in a line at a column: :c:func:`name`, :c:type:`struct foo`, .. kernel-doc:: path, :doc:`x`, a plain
// foo() or struct foo (which the docs build links), a Documentation/... or include/... path
std::optional<RstReference> RstReferenceAt(std::string_view line, size_t column);
