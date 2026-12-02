#pragma once

#include <string>
#include <string_view>
#include <vector>

//
// Lexical helpers over C (and preprocessed assembly) text, without parsing.
//

constexpr bool IsIdentStart(char c) noexcept {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

constexpr bool IsIdentChar(char c) noexcept {
	return IsIdentStart(c) || (c >= '0' && c <= '9');
}

// The text with comments, string and character literals and #include paths replaced by spaces; newlines and every
// byte offset stay where they were.
std::string BlankCommentsAndStrings(std::string_view text);

// The distinct identifiers in (blanked) text, keywords and numbers left out, in no particular order. The views
// point into the text.
std::vector<std::string_view> CollectIdentifiers(std::string_view blanked);

bool IsCKeyword(std::string_view word) noexcept;

// A line's text without the spaces around it
std::string_view TrimLine(std::string_view line) noexcept;

// Where a line with the given (trimmed) text is now: the line itself if it still has it, else the nearest line that
// does, else the line (within the file). For a bookmark set on another version's text.
uint32_t FollowLine(std::vector<std::string_view> const& lines, uint32_t line, std::string_view text);

// The symbols a file exports to modules: EXPORT_SYMBOL(name), EXPORT_SYMBOL_GPL, the _NS forms (with their namespace),
// EXPORT_SYMBOL_FOR_MODULES and the per-CPU ones; in comments and strings they don't count
struct ExportInfo {
	std::string Name;
	bool Gpl{ false };
	std::string Namespace;      // _NS: the namespace a module has to import (MODULE_IMPORT_NS)
	std::string Modules;        // _FOR_MODULES: the only modules it's for
	uint32_t Line{ 0 };
};
std::vector<ExportInfo> FindExports(std::string_view text);
