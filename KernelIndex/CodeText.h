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
