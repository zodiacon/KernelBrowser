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

std::string_view TrimLine(std::string_view line) noexcept {
	constexpr std::string_view spaces = " \t\r\n";
	auto start = line.find_first_not_of(spaces);
	if (start == std::string_view::npos)
		return {};
	return line.substr(start, line.find_last_not_of(spaces) + 1 - start);
}

uint32_t FollowLine(std::vector<std::string_view> const& lines, uint32_t line, std::string_view text) {
	if (lines.empty())
		return 0;
	auto last = static_cast<uint32_t>(lines.size() - 1);
	if (text.empty())
		return std::min(line, last);
	auto matches = [&](int64_t i) { return i >= 0 && i <= last && TrimLine(lines[static_cast<size_t>(i)]) == text; };
	for (int64_t distance = 0; distance <= last; distance++) {
		if (matches(int64_t(line) + distance))
			return static_cast<uint32_t>(int64_t(line) + distance);
		if (distance > 0 && matches(int64_t(line) - distance))
			return static_cast<uint32_t>(int64_t(line) - distance);
		if (int64_t(line) - distance < 0 && int64_t(line) + distance > last)
			break;
	}
	return std::min(line, last);
}

std::vector<ExportInfo> FindExports(std::string_view source) {
	std::vector<ExportInfo> exports;
	auto blanked = BlankCommentsAndStrings(source);
	std::string_view text = blanked;
	constexpr std::string_view macro = "EXPORT_";
	for (auto at = text.find(macro); at != std::string_view::npos; at = text.find(macro, at + macro.size())) {
		if (at > 0 && IsIdentChar(text[at - 1]))
			continue;
		auto end = at;
		while (end < text.size() && IsIdentChar(text[end]))
			end++;
		auto name = text.substr(at, end - at);
		bool symbol = name.starts_with("EXPORT_SYMBOL") || name.starts_with("EXPORT_PER_CPU_SYMBOL");
		if (!symbol)
			continue;
		auto open = text.find_first_not_of(" \t", end);
		if (open == std::string_view::npos || text[open] != '(')
			continue;
		auto close = text.find(')', open);
		if (close == std::string_view::npos)
			continue;
		// the arguments from the source (a namespace or the modules are strings, blanked in the other)
		std::vector<std::string> arguments;
		auto add = [&](size_t from, size_t to) {
			auto argument = TrimLine(source.substr(from, to - from));
			if (argument.size() >= 2 && argument.front() == '"' && argument.back() == '"')
				argument = argument.substr(1, argument.size() - 2);
			arguments.emplace_back(argument);
		};
		// split at the commas outside strings (the blanked text has none in them)
		auto part = open + 1;
		for (auto i = open + 1; i < close; i++) {
			if (text[i] == ',') {
				add(part, i);
				part = i + 1;
			}
		}
		add(part, close);
		if (arguments.empty() || arguments[0].empty() || !IsIdentStart(arguments[0][0]))
			continue;
		ExportInfo info{ arguments[0], name.find("_GPL") != std::string_view::npos };
		if (name.find("_NS") != std::string_view::npos && arguments.size() > 1)
			info.Namespace = arguments[1];
		if (name.find("_FOR_MODULES") != std::string_view::npos && arguments.size() > 1)
			info.Modules = arguments[1];
		info.Line = static_cast<uint32_t>(std::count(text.begin(), text.begin() + at, '\n'));
		exports.push_back(std::move(info));
	}
	return exports;
}
