#include "pch.h"
#include "CodeText.h"

std::string BlankCommentsAndStrings(std::string_view text) {
	std::string out(text);
	auto const n = out.size();
	auto blank = [&](size_t from, size_t to) {
		for (auto i = from; i < to && i < n; i++)
			if (out[i] != '\n')
				out[i] = ' ';
	};

	bool lineStart = true;     // only whitespace so far on this line
	size_t i = 0;
	while (i < n) {
		char c = out[i];
		if (c == '\n') {
			lineStart = true;
			i++;
			continue;
		}
		if (c == '/' && i + 1 < n && out[i + 1] == '*') {
			auto end = out.find("*/", i + 2);
			end = end == std::string::npos ? n : end + 2;
			blank(i, end);
			i = end;
			continue;
		}
		if (c == '/' && i + 1 < n && out[i + 1] == '/') {
			// to the end of the line, continued by a backslash
			auto j = i;
			while (j < n && out[j] != '\n') {
				if (out[j] == '\\' && j + 1 < n && out[j + 1] == '\n')
					j++;
				j++;
			}
			blank(i, j);
			i = j;
			continue;
		}
		if (c == '"' || c == '\'') {
			// to the closing quote; escapes skipped; an unterminated one ends at the line
			auto j = i + 1;
			while (j < n && out[j] != c && out[j] != '\n') {
				if (out[j] == '\\' && j + 1 < n)
					j++;
				j++;
			}
			if (j < n && out[j] == c)
				j++;
			blank(i, j);
			i = j;
			lineStart = false;
			continue;
		}
		if (c == '#' && lineStart) {
			// #include <path>: the path isn't code
			auto j = i + 1;
			while (j < n && (out[j] == ' ' || out[j] == '\t'))
				j++;
			if (std::string_view(out).substr(j, 7) == "include") {
				j += 7;
				while (j < n && (out[j] == ' ' || out[j] == '\t'))
					j++;
				if (j < n && out[j] == '<') {
					auto end = out.find_first_of(">\n", j);
					end = end == std::string::npos ? n : (out[end] == '>' ? end + 1 : end);
					blank(j, end);
					i = end;
					lineStart = false;
					continue;
				}
			}
		}
		if (c != ' ' && c != '\t' && c != '\r')
			lineStart = false;
		i++;
	}
	return out;
}

bool IsCKeyword(std::string_view word) noexcept {
	static const std::unordered_set<std::string_view> keywords = {
		"auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum", "extern",
		"float", "for", "goto", "if", "inline", "int", "long", "register", "restrict", "return", "short", "signed",
		"sizeof", "static", "struct", "switch", "typedef", "union", "unsigned", "void", "volatile", "while",
		"bool", "true", "false", "define", "include", "ifdef", "ifndef", "endif", "elif", "undef", "defined",
		"pragma", "asm", "typeof", "__asm__", "__volatile__", "__typeof__", "_Bool",
	};
	return keywords.contains(word);
}

std::vector<std::string_view> CollectIdentifiers(std::string_view blanked) {
	std::unordered_set<std::string_view> seen;
	auto const n = blanked.size();
	size_t i = 0;
	while (i < n) {
		char c = blanked[i];
		if (IsIdentStart(c)) {
			auto j = i + 1;
			while (j < n && IsIdentChar(blanked[j]))
				j++;
			auto word = blanked.substr(i, j - i);
			if (word.size() > 1 && !IsCKeyword(word))
				seen.insert(word);
			i = j;
		}
		else if (c >= '0' && c <= '9') {
			// a number with its suffix (0x1fULL)
			while (i < n && IsIdentChar(blanked[i]))
				i++;
		}
		else {
			i++;
		}
	}
	return { seen.begin(), seen.end() };
}
