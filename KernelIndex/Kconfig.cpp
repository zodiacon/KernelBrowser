#include "pch.h"
#include "Kconfig.h"
#include "CodeText.h"

namespace {
	// the first word of a line, and where it starts
	std::pair<std::string_view, size_t> FirstWord(std::string_view line) {
		size_t i = 0;
		while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
			i++;
		auto start = i;
		while (i < line.size() && IsIdentChar(line[i]))
			i++;
		return { line.substr(start, i - start), start };
	}

	bool StartsEntry(std::string_view word) {
		static constexpr std::string_view entries[] = { "config", "menuconfig", "choice", "endchoice", "menu", "endmenu",
			"if", "endif", "source", "rsource", "osource", "orsource", "comment", "mainmenu" };
		return std::ranges::find(entries, word) != std::end(entries);
	}
}

std::vector<SymbolDef> ParseKconfig(std::string_view text) {
	std::vector<std::string_view> lines;
	for (size_t start = 0; start <= text.size();) {
		auto end = text.find('\n', start);
		if (end == std::string_view::npos) {
			if (start < text.size())
				lines.push_back(text.substr(start));
			break;
		}
		lines.push_back(text.substr(start, end - start));
		start = end + 1;
	}

	std::vector<SymbolDef> defs;
	SymbolDef* open = nullptr;   // the entry being read: it ends before the next one
	for (uint32_t n = 0; n < lines.size(); n++) {
		auto [word, column] = FirstWord(lines[n]);
		if (!StartsEntry(word))
			continue;
		if (open) {
			// back over trailing blank lines
			auto end = n - 1;
			while (end > open->Line && FirstWord(lines[end]).first.empty() && lines[end].find_first_not_of(" \t\r") == std::string_view::npos)
				end--;
			open->EndLine = end;
			open = nullptr;
		}
		if (word != "config" && word != "menuconfig")
			continue;
		auto rest = lines[n].substr(column + word.size());
		auto [name, nameColumn] = FirstWord(rest);
		if (name.empty())
			continue;
		defs.push_back({ "CONFIG_" + std::string(name), SymbolKind::Config, n,
			static_cast<uint32_t>(column + word.size() + nameColumn), n, {} });
		open = &defs.back();
	}
	if (open && !lines.empty())
		open->EndLine = static_cast<uint32_t>(lines.size() - 1);
	return defs;
}

std::string BlankMakefileComments(std::string_view text) {
	std::string out(text);
	bool comment = false;
	for (size_t i = 0; i < out.size(); i++) {
		char c = out[i];
		if (c == '\n')
			comment = false;
		else if (c == '#' && (i == 0 || out[i - 1] != '\\'))
			comment = true;
		if (comment && c != '\n')
			out[i] = ' ';
	}
	return out;
}
