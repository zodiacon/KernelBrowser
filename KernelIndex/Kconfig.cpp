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

namespace {
	std::string_view TrimKconfig(std::string_view s) {
		while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
			s.remove_prefix(1);
		while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
			s.remove_suffix(1);
		return s;
	}

	// "select FOO if BAR" -> FOO
	std::string_view Target(std::string_view rest) {
		rest = TrimKconfig(rest);
		size_t end = 0;
		while (end < rest.size() && IsIdentChar(rest[end]))
			end++;
		return rest.substr(0, end);
	}

	// each line, trimmed, outside help texts: a help text goes on while its lines are indented at least as its first
	// (or are empty)
	template<typename F>
	void ForEachLine(std::string_view text, F&& f) {
		bool help = false;
		int helpIndent = -1;
		for (size_t start = 0; start < text.size();) {
			auto end = text.find('\n', start);
			if (end == std::string_view::npos)
				end = text.size();
			auto raw = text.substr(start, end - start);
			start = end + 1;
			auto line = TrimKconfig(raw);
			if (line.empty())
				continue;
			int indent = 0;
			for (char c : raw) {
				if (c == ' ')
					indent++;
				else if (c == '\t')
					indent = (indent / 8 + 1) * 8;
				else
					break;
			}
			if (help) {
				if (helpIndent < 0)
					helpIndent = indent;
				if (indent >= helpIndent)
					continue;
				help = false;
			}
			if (line == "help" || line == "---help---") {
				help = true;
				helpIndent = -1;
				continue;
			}
			f(line);
		}
	}
}

KconfigEntry ParseKconfigEntry(std::string_view lines) {
	KconfigEntry entry;
	ForEachLine(lines, [&](std::string_view line) {
		if (line.starts_with('#'))
			return;
		if (line.starts_with("depends on"))
			entry.DependsOn.emplace_back(TrimKconfig(line.substr(10)));
		else if (line.starts_with("select ") || line.starts_with("select\t"))
			entry.Selects.emplace_back(Target(line.substr(6)));
		else if (line.starts_with("imply ") || line.starts_with("imply\t"))
			entry.Implies.emplace_back(Target(line.substr(5)));
		});
	return entry;
}

std::vector<std::string> KconfigSymbols(std::string_view expression) {
	std::vector<std::string> symbols;
	for (size_t i = 0; i < expression.size();) {
		if (expression[i] == '"') {
			auto close = expression.find('"', i + 1);
			i = close == std::string_view::npos ? expression.size() : close + 1;
			continue;
		}
		if (!IsIdentChar(expression[i])) {
			i++;
			continue;
		}
		auto start = i;
		while (i < expression.size() && IsIdentChar(expression[i]))
			i++;
		auto word = expression.substr(start, i - start);
		if (word == "y" || word == "m" || word == "n" || word == "if" || (word[0] >= '0' && word[0] <= '9'))
			continue;
		if (std::ranges::find(symbols, word) == symbols.end())
			symbols.emplace_back(word);
	}
	return symbols;
}

std::vector<std::pair<std::string, bool>> KconfigSelectors(std::string_view text, std::string_view name) {
	std::vector<std::pair<std::string, bool>> selectors;
	for (auto& s : KconfigSelects(text))
		if (s.Target == name)
			selectors.emplace_back(std::move(s.Selector), s.Imply);
	return selectors;
}

std::vector<KconfigSelect> KconfigSelects(std::string_view text) {
	std::vector<KconfigSelect> selects;
	std::string_view current;
	ForEachLine(text, [&](std::string_view line) {
		for (auto keyword : { std::string_view("config"), std::string_view("menuconfig") }) {
			if (line.starts_with(keyword) && line.size() > keyword.size() && (line[keyword.size()] == ' ' || line[keyword.size()] == '\t')) {
				current = Target(line.substr(keyword.size()));
				return;
			}
		}
		bool imply = line.starts_with("imply");
		if (current.empty() || !(line.starts_with("select") || imply))
			return;
		auto rest = line.substr(imply ? 5 : 6);
		if (rest.empty() || (rest[0] != ' ' && rest[0] != '\t'))
			return;
		if (auto target = Target(rest); !target.empty())
			selects.push_back({ std::string(current), std::string(target), imply });
		});
	return selects;
}
