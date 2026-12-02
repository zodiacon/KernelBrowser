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

	// each line, trimmed, outside help texts (with its number, 0-based): a help text goes on while its lines are
	// indented at least as its first (or are empty)
	template<typename F>
	void ForEachNumberedLine(std::string_view text, F&& f) {
		bool help = false;
		int helpIndent = -1;
		uint32_t number = 0;
		for (size_t start = 0; start < text.size(); number++) {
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
			if (!f(line, number))
				return;
		}
	}

	template<typename F>
	void ForEachLine(std::string_view text, F&& f) {
		ForEachNumberedLine(text, [&](std::string_view line, uint32_t) { f(line); return true; });
	}

	bool StartsWithWord(std::string_view line, std::string_view word) {
		return line.starts_with(word) && (line.size() == word.size() || line[word.size()] == ' ' || line[word.size()] == '\t');
	}

	// a quoted prompt: "Foo bar" -> Foo bar
	std::string Quoted(std::string_view rest) {
		auto open = rest.find('"');
		auto close = open == std::string_view::npos ? open : rest.find('"', open + 1);
		return close == std::string_view::npos ? std::string(TrimKconfig(rest)) : std::string(rest.substr(open + 1, close - open - 1));
	}

	class KconfigEvaluator {
	public:
		KconfigEvaluator(std::string_view text, std::function<std::string(std::string const&)> const& value) : m_Text(text), m_Value(value) {}
		std::optional<int> Run() {
			auto v = Or();
			Skip();
			if (!v || m_Pos != m_Text.size())
				return std::nullopt;
			return v->Tristate;
		}
	private:
		struct Value {
			std::string Text;
			int Tristate;
		};
		static int Tristate(std::string const& text) {
			return text == "y" ? 2 : text == "m" ? 1 : 0;
		}
		void Skip() {
			while (m_Pos < m_Text.size() && (m_Text[m_Pos] == ' ' || m_Text[m_Pos] == '\t'))
				m_Pos++;
		}
		bool Eat(std::string_view token) {
			Skip();
			if (m_Text.substr(m_Pos).starts_with(token)) {
				m_Pos += token.size();
				return true;
			}
			return false;
		}
		std::optional<Value> Or() {
			auto left = And();
			while (left && Eat("||")) {
				auto right = And();
				if (!right)
					return std::nullopt;
				left = Value{ "", std::max(left->Tristate, right->Tristate) };
			}
			return left;
		}
		std::optional<Value> And() {
			auto left = Not();
			while (left && Eat("&&")) {
				auto right = Not();
				if (!right)
					return std::nullopt;
				left = Value{ "", std::min(left->Tristate, right->Tristate) };
			}
			return left;
		}
		std::optional<Value> Not() {
			Skip();
			if (m_Pos < m_Text.size() && m_Text[m_Pos] == '!' && (m_Pos + 1 >= m_Text.size() || m_Text[m_Pos + 1] != '=')) {
				m_Pos++;
				auto v = Not();
				if (!v)
					return std::nullopt;
				return Value{ "", 2 - v->Tristate };
			}
			return Compare();
		}
		std::optional<Value> Compare() {
			auto left = Primary();
			if (!left)
				return std::nullopt;
			for (auto op : { std::string_view("!="), std::string_view("<="), std::string_view(">="), std::string_view("="),
				std::string_view("<"), std::string_view(">") }) {
				if (!Eat(op))
					continue;
				auto right = Primary();
				if (!right)
					return std::nullopt;
				// numbers compare as numbers (decimal or hex), anything else as text
				auto number = [](std::string const& s) -> std::optional<long long> {
					if (s.empty())
						return std::nullopt;
					char* end = nullptr;
					auto v = std::strtoll(s.c_str(), &end, 0);
					return *end == 0 ? std::optional<long long>(v) : std::nullopt;
				};
				int order;
				auto a = number(left->Text), b = number(right->Text);
				if (a && b)
					order = *a < *b ? -1 : *a > *b ? 1 : 0;
				else
					order = left->Text < right->Text ? -1 : left->Text > right->Text ? 1 : 0;
				bool result = op == "=" ? order == 0 : op == "!=" ? order != 0 : op == "<" ? order < 0 : op == ">" ? order > 0
					: op == "<=" ? order <= 0 : order >= 0;
				return Value{ "", result ? 2 : 0 };
			}
			return left;
		}
		std::optional<Value> Primary() {
			Skip();
			if (m_Pos >= m_Text.size())
				return std::nullopt;
			if (m_Text[m_Pos] == '(') {
				m_Pos++;
				auto v = Or();
				if (!v || !Eat(")"))
					return std::nullopt;
				return v;
			}
			if (m_Text[m_Pos] == '"') {
				auto close = m_Text.find('"', m_Pos + 1);
				if (close == std::string_view::npos)
					return std::nullopt;
				std::string text(m_Text.substr(m_Pos + 1, close - m_Pos - 1));
				m_Pos = close + 1;
				return Value{ text, Tristate(text) };
			}
			auto start = m_Pos;
			while (m_Pos < m_Text.size() && (IsIdentChar(m_Text[m_Pos]) || m_Text[m_Pos] == '-'))
				m_Pos++;
			if (start == m_Pos)
				return std::nullopt;
			std::string word(m_Text.substr(start, m_Pos - start));
			if (word == "y" || word == "m" || word == "n")
				return Value{ word, Tristate(word) };
			if (word[0] >= '0' && word[0] <= '9' || word[0] == '-')
				return Value{ word, 0 };
			auto value = m_Value ? m_Value(word) : std::string();
			return Value{ value.empty() ? std::string("n") : value, Tristate(value) };
		}

		std::string_view m_Text;
		std::function<std::string(std::string const&)> const& m_Value;
		size_t m_Pos{ 0 };
	};
}

KconfigScope KconfigEnclosing(std::string_view text, uint32_t line) {
	struct Block {
		std::string Kind, Description;
		std::vector<std::string> Conditions;
		bool Header;            // a menu's or choice's attributes are still coming
	};
	std::vector<Block> stack;
	ForEachNumberedLine(text, [&](std::string_view l, uint32_t number) {
		if (number >= line)
			return false;
		if (l.starts_with('#'))
			return true;
		auto header = !stack.empty() && stack.back().Header ? &stack.back() : nullptr;
		if (StartsWithWord(l, "if")) {
			auto condition = std::string(TrimKconfig(l.substr(2)));
			stack.push_back({ "if", "if " + condition, { condition }, false });
		}
		else if (StartsWithWord(l, "endif")) {
			if (!stack.empty() && stack.back().Kind == "if")
				stack.pop_back();
		}
		else if (StartsWithWord(l, "menu"))
			stack.push_back({ "menu", "menu \"" + Quoted(l.substr(4)) + "\"", {}, true });
		else if (StartsWithWord(l, "endmenu")) {
			if (!stack.empty() && stack.back().Kind == "menu")
				stack.pop_back();
		}
		else if (StartsWithWord(l, "choice"))
			stack.push_back({ "choice", "choice", {}, true });
		else if (StartsWithWord(l, "endchoice")) {
			if (!stack.empty() && stack.back().Kind == "choice")
				stack.pop_back();
		}
		else if (header && l.starts_with("depends on"))
			header->Conditions.emplace_back(TrimKconfig(l.substr(10)));
		else if (header && header->Kind == "choice" && (StartsWithWord(l, "prompt") || StartsWithWord(l, "bool") || StartsWithWord(l, "tristate")) &&
			l.find('"') != std::string_view::npos)
			header->Description = "choice \"" + Quoted(l.substr(l.find('"'))) + "\"";
		else if (header && (StartsWithWord(l, "config") || StartsWithWord(l, "menuconfig") || StartsWithWord(l, "source") ||
			StartsWithWord(l, "comment")))
			header->Header = false;
		return true;
		});
	KconfigScope scope;
	for (auto const& block : stack) {
		for (auto const& condition : block.Conditions)
			scope.Conditions.push_back(condition);
		auto description = block.Description;
		if (block.Kind != "if" && !block.Conditions.empty()) {
			std::string all;
			for (auto const& c : block.Conditions)
				all += (all.empty() ? "" : " && ") + c;
			description += " (depends on " + all + ")";
		}
		scope.Blocks.push_back(std::move(description));
		if (block.Kind == "choice")
			scope.Choice = block.Description;
	}
	return scope;
}

std::optional<int> EvaluateKconfig(std::string_view expression, std::function<std::string(std::string const&)> const& value) {
	return KconfigEvaluator(TrimKconfig(expression), value).Run();
}

KconfigEntry ParseKconfigEntry(std::string_view lines) {
	KconfigEntry entry;
	ForEachLine(lines, [&](std::string_view line) {
		if (line.starts_with('#'))
			return;
		if (line.starts_with("depends on"))
			entry.DependsOn.emplace_back(TrimKconfig(line.substr(10)));
		else if (StartsWithWord(line, "bool") || StartsWithWord(line, "tristate") || StartsWithWord(line, "int") ||
			StartsWithWord(line, "hex") || StartsWithWord(line, "string"))
			entry.Type = std::string(line.substr(0, line.find_first_of(" \t")));
		else if (StartsWithWord(line, "def_bool") || StartsWithWord(line, "def_tristate")) {
			auto space = line.find_first_of(" \t");
			entry.Type = line.starts_with("def_bool") ? "bool" : "tristate";
			entry.Defaults.emplace_back(TrimKconfig(line.substr(space)));
		}
		else if (StartsWithWord(line, "default"))
			entry.Defaults.emplace_back(TrimKconfig(line.substr(7)));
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
		if (auto target = Target(rest); !target.empty()) {
			std::string condition;
			auto after = TrimKconfig(rest);
			after = TrimKconfig(after.substr(target.size()));
			if (after.starts_with("if") && (after.size() == 2 || after[2] == ' ' || after[2] == '\t'))
				condition = std::string(TrimKconfig(after.substr(2)));
			selects.push_back({ std::string(current), std::string(target), imply, std::move(condition) });
		}
		});
	return selects;
}
