#include "pch.h"
#include "KernelConfig.h"
#include "CodeText.h"
#include <fstream>
#include <sstream>
#include <unordered_set>

std::optional<KernelConfig> KernelConfig::Load(std::filesystem::path const& path) {
	std::ifstream file(path, std::ios::binary);
	if (!file)
		return std::nullopt;
	std::stringstream text;
	text << file.rdbuf();
	auto config = Parse(text.str());
	if (config.Values.empty())
		return std::nullopt;
	return config;
}

KernelConfig KernelConfig::Parse(std::string_view text) {
	KernelConfig config;
	size_t start = 0;
	while (start < text.size()) {
		auto end = text.find('\n', start);
		auto line = text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
		start = end == std::string_view::npos ? text.size() : end + 1;
		while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
			line.remove_suffix(1);
		if (!line.starts_with("CONFIG_"))
			continue;
		auto eq = line.find('=');
		if (eq == std::string_view::npos || eq + 1 >= line.size())
			continue;
		config.Values.emplace(std::string(line.substr(0, eq)), std::string(line.substr(eq + 1)));
	}
	return config;
}

std::string const* KernelConfig::Find(std::string_view name) const {
	auto it = Values.find(std::string(name));
	return it == Values.end() ? nullptr : &it->second;
}

namespace {
	using Value = std::optional<long long>;

	// what's known of the file's own macros so far
	struct Macros {
		std::unordered_map<std::string, Value> const* Defined;     // defined, with a numeric value if it has one
		std::unordered_set<std::string> const* Undefined;          // #undef'd
		std::unordered_set<std::string> const* Uncertain;          // (un)defined in a branch that may not be taken
	};

	// macros the kernel's build defines (or doesn't) for C: what the preprocessor sees
	std::optional<bool> BuiltinDefined(std::string_view name) {
		if (name == "__KERNEL__" || name == "__GNUC__" || name == "__STDC__" || name == "__linux__")
			return true;
		if (name == "__ASSEMBLY__" || name == "__ASSEMBLER__" || name == "__CHECKER__" || name == "__GENKSYMS__" ||
			name == "__cplusplus" || name == "__clang_analyzer__" || name == "__BPF__")
			return false;
		return std::nullopt;
	}

	class Evaluator {
	public:
		Evaluator(std::string_view text, KernelConfig const& config, Macros macros)
			: m_Text(text), m_Config(config), m_Macros(macros) {}

		Value Run() {
			auto value = Conditional();
			SkipSpace();
			if (m_Pos < m_Text.size())
				return std::nullopt;    // something it didn't understand
			return value;
		}

	private:
		void SkipSpace() {
			while (m_Pos < m_Text.size() && (m_Text[m_Pos] == ' ' || m_Text[m_Pos] == '\t' || m_Text[m_Pos] == '\r' || m_Text[m_Pos] == '\n' || m_Text[m_Pos] == '\\'))
				m_Pos++;
		}

		bool Accept(std::string_view op) {
			SkipSpace();
			if (m_Text.substr(m_Pos).starts_with(op)) {
				// not the start of a longer operator: & vs &&, < vs <<, = vs ==
				auto next = m_Pos + op.size();
				if (op.size() == 1 && next < m_Text.size()) {
					char c = m_Text[next];
					if ((op == "&" && c == '&') || (op == "|" && c == '|') || (op == "<" && (c == '<' || c == '=')) ||
						(op == ">" && (c == '>' || c == '=')) || (op == "!" && c == '='))
						return false;
				}
				m_Pos = next;
				return true;
			}
			return false;
		}

		std::string_view Identifier() {
			SkipSpace();
			auto start = m_Pos;
			if (m_Pos < m_Text.size() && IsIdentStart(m_Text[m_Pos])) {
				while (m_Pos < m_Text.size() && IsIdentChar(m_Text[m_Pos]))
					m_Pos++;
			}
			return m_Text.substr(start, m_Pos - start);
		}

		// a ( ... ) argument list skipped
		bool SkipArguments() {
			SkipSpace();
			if (m_Pos >= m_Text.size() || m_Text[m_Pos] != '(')
				return false;
			int depth = 0;
			for (; m_Pos < m_Text.size(); m_Pos++) {
				if (m_Text[m_Pos] == '(')
					depth++;
				else if (m_Text[m_Pos] == ')' && --depth == 0) {
					m_Pos++;
					return true;
				}
			}
			return false;
		}

		Value Defined(std::string_view name) {
			if (name.starts_with("CONFIG_")) {
				if (auto value = m_Config.Find(name))
					return *value != "m" ? 1 : 0;
				// CONFIG_FOO_MODULE: FOO is =m
				if (name.ends_with("_MODULE")) {
					auto base = m_Config.Find(name.substr(0, name.size() - 7));
					return base && *base == "m" ? 1 : 0;
				}
				return 0;
			}
			std::string key(name);
			if (m_Macros.Uncertain && m_Macros.Uncertain->contains(key))
				return std::nullopt;
			if (m_Macros.Defined && m_Macros.Defined->contains(key))
				return 1;
			if (m_Macros.Undefined && m_Macros.Undefined->contains(key))
				return 0;
			if (auto builtin = BuiltinDefined(name))
				return *builtin ? 1 : 0;
			return std::nullopt;
		}

		Value Config(std::string_view name, char which) {
			// IS_ENABLED: y or m; IS_BUILTIN: y; IS_MODULE: m; IS_REACHABLE: y, or m from a module (unknown)
			auto value = m_Config.Find(name);
			bool y = value && *value == "y", m = value && *value == "m";
			switch (which) {
				case 'E': return y || m ? 1 : 0;
				case 'B': return y ? 1 : 0;
				case 'M': return m ? 1 : 0;
				default: return y ? Value(1) : m ? Value() : Value(0);
			}
		}

		Value Number() {
			SkipSpace();
			auto start = m_Pos;
			if (m_Pos < m_Text.size() && m_Text[m_Pos] == '\'') {
				// 'a', '\n'
				auto end = m_Text.find('\'', m_Pos + 1);
				if (end == std::string_view::npos)
					return std::nullopt;
				auto c = m_Text.substr(m_Pos + 1, end - m_Pos - 1);
				m_Pos = end + 1;
				return c.size() == 1 ? Value(static_cast<unsigned char>(c[0])) : Value();
			}
			while (m_Pos < m_Text.size() && IsIdentChar(m_Text[m_Pos]))
				m_Pos++;
			auto token = std::string(m_Text.substr(start, m_Pos - start));
			while (!token.empty() && (token.back() == 'u' || token.back() == 'U' || token.back() == 'l' || token.back() == 'L'))
				token.pop_back();
			int base = 10;
			size_t skip = 0;
			if (token.size() > 2 && token[0] == '0' && (token[1] == 'x' || token[1] == 'X')) {
				base = 16;
				skip = 2;
			}
			else if (token.size() > 2 && token[0] == '0' && (token[1] == 'b' || token[1] == 'B')) {
				base = 2;
				skip = 2;
			}
			else if (token.size() > 1 && token[0] == '0') {
				base = 8;
			}
			long long value = 0;
			auto [ptr, ec] = std::from_chars(token.data() + skip, token.data() + token.size(), value, base);
			if (ec != std::errc() || ptr != token.data() + token.size())
				return std::nullopt;
			return value;
		}

		Value Primary() {
			SkipSpace();
			if (m_Pos >= m_Text.size())
				return std::nullopt;
			char c = m_Text[m_Pos];
			if (c == '(') {
				m_Pos++;
				auto value = Conditional();
				if (!Accept(")"))
					m_Failed = true;
				return value;
			}
			if ((c >= '0' && c <= '9') || c == '\'')
				return Number();
			auto name = Identifier();
			if (name.empty()) {
				m_Failed = true;
				return std::nullopt;
			}
			if (name == "defined") {
				bool paren = Accept("(");
				auto macro = Identifier();
				if (paren && !Accept(")"))
					m_Failed = true;
				return Defined(macro);
			}
			if (name == "IS_ENABLED" || name == "IS_BUILTIN" || name == "IS_MODULE" || name == "IS_REACHABLE") {
				if (!Accept("("))
					return std::nullopt;
				auto option = Identifier();
				if (!Accept(")"))
					m_Failed = true;
				return Config(option, name == "IS_ENABLED" ? 'E' : name == "IS_BUILTIN" ? 'B' : name == "IS_MODULE" ? 'M' : 'R');
			}
			SkipSpace();
			if (m_Pos < m_Text.size() && m_Text[m_Pos] == '(') {
				// some other function-like macro (__has_attribute, a header's): can't know
				SkipArguments();
				return std::nullopt;
			}
			if (name == "true")
				return 1;
			if (name == "false")
				return 0;
			if (name.starts_with("CONFIG_")) {
				// =y is 1, =m and unset aren't defined (0), a number its value
				if (auto value = m_Config.Find(name)) {
					if (*value == "y")
						return 1;
					if (*value == "m")
						return 0;
					long long n = 0;
					auto text = std::string_view(*value);
					int base = text.starts_with("0x") ? 16 : 10;
					if (base == 16)
						text.remove_prefix(2);
					auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), n, base);
					return ec == std::errc() && ptr == text.data() + text.size() ? Value(n) : Value();
				}
				return Defined(name).value_or(0) ? Value(1) : Value(0);
			}
			std::string key(name);
			if (m_Macros.Uncertain && m_Macros.Uncertain->contains(key))
				return std::nullopt;
			if (m_Macros.Defined) {
				if (auto it = m_Macros.Defined->find(key); it != m_Macros.Defined->end())
					return it->second;
			}
			if (m_Macros.Undefined && m_Macros.Undefined->contains(key))
				return 0;
			if (auto builtin = BuiltinDefined(name); builtin && !*builtin)
				return 0;
			return std::nullopt;    // from some header: can't know
		}

		Value Unary() {
			if (Accept("!")) {
				auto v = Unary();
				return v ? Value(!*v) : Value();
			}
			if (Accept("~")) {
				auto v = Unary();
				return v ? Value(~*v) : Value();
			}
			if (Accept("-")) {
				auto v = Unary();
				return v ? Value(-*v) : Value();
			}
			if (Accept("+"))
				return Unary();
			return Primary();
		}

		static Value Apply(std::string_view op, Value a, Value b) {
			if (!a || !b)
				return std::nullopt;
			auto x = *a, y = *b;
			if (op == "*") return x * y;
			if (op == "/") return y ? Value(x / y) : Value();
			if (op == "%") return y ? Value(x % y) : Value();
			if (op == "+") return x + y;
			if (op == "-") return x - y;
			if (op == "<<") return y >= 0 && y < 63 ? Value(x << y) : Value();
			if (op == ">>") return y >= 0 && y < 63 ? Value(x >> y) : Value();
			if (op == "<") return x < y;
			if (op == ">") return x > y;
			if (op == "<=") return x <= y;
			if (op == ">=") return x >= y;
			if (op == "==") return x == y;
			if (op == "!=") return x != y;
			if (op == "&") return x & y;
			if (op == "^") return x ^ y;
			if (op == "|") return x | y;
			return std::nullopt;
		}

		// binary operators by precedence, loosest last
		Value Binary(int level) {
			static const std::vector<std::vector<std::string_view>> levels = {
				{ "*", "/", "%" }, { "+", "-" }, { "<<", ">>" }, { "<=", ">=", "<", ">" }, { "==", "!=" }, { "&" }, { "^" }, { "|" },
			};
			if (level < 0)
				return Unary();
			auto left = Binary(level - 1);
			for (;;) {
				std::string_view op;
				for (auto candidate : levels[level]) {
					if (Accept(candidate)) {
						op = candidate;
						break;
					}
				}
				if (op.empty())
					return left;
				left = Apply(op, left, Binary(level - 1));
			}
		}

		Value LogicalAnd() {
			auto left = Binary(7);
			while (Accept("&&")) {
				auto right = Binary(7);
				// 0 && anything is 0, even if the other side can't be known
				if ((left && !*left) || (right && !*right))
					left = 0;
				else if (left && right)
					left = 1;
				else
					left = std::nullopt;
			}
			return left;
		}

		Value LogicalOr() {
			auto left = LogicalAnd();
			while (Accept("||")) {
				auto right = LogicalAnd();
				if ((left && *left) || (right && *right))
					left = 1;
				else if (left && right)
					left = 0;
				else
					left = std::nullopt;
			}
			return left;
		}

		Value Conditional() {
			auto cond = LogicalOr();
			if (!Accept("?"))
				return cond;
			auto a = Conditional();
			if (!Accept(":"))
				m_Failed = true;
			auto b = Conditional();
			if (!cond)
				return a && b && *a == *b ? a : Value();
			return *cond ? a : b;
		}

	public:
		bool Failed() const noexcept { return m_Failed; }

	private:
		std::string_view m_Text;
		KernelConfig const& m_Config;
		Macros m_Macros;
		size_t m_Pos{ 0 };
		bool m_Failed{ false };
	};

	Value Evaluate(std::string_view expression, KernelConfig const& config, Macros macros) {
		Evaluator e(expression, config, macros);
		auto value = e.Run();
		return e.Failed() ? Value() : value;
	}
}

std::optional<long long> EvaluateCondition(std::string_view expression, KernelConfig const& config,
	std::unordered_map<std::string, std::optional<long long>> const& defines) {
	return Evaluate(expression, config, { &defines, nullptr, nullptr });
}

std::vector<InactiveRange> FindInactiveLines(std::string_view source, KernelConfig const& config) {
	// comments and strings out of the way, lines kept
	auto blanked = BlankCommentsAndStrings(source);
	std::string_view text = blanked;
	std::vector<std::string_view> lines;
	for (size_t start = 0; start <= text.size();) {
		auto end = text.find('\n', start);
		lines.push_back(text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
		if (end == std::string_view::npos)
			break;
		start = end + 1;
	}

	enum class State { Active, Inactive, Unknown };
	struct Group {
		State Parent;
		State Current{ State::Active };
		bool Taken{ false };        // a branch was certainly taken: the rest aren't
		bool MaybeTaken{ false };   // an unknown branch may have been
		uint32_t Start{ 0 };        // the current branch's first line
	};
	std::vector<Group> groups;
	std::vector<InactiveRange> ranges;
	std::unordered_map<std::string, Value> defined;
	std::unordered_set<std::string> undefined, uncertain;
	Macros macros{ &defined, &undefined, &uncertain };

	auto state = [&] { return groups.empty() ? State::Active : groups.back().Current; };
	auto closeBranch = [&](uint32_t directiveLine) {
		auto& g = groups.back();
		if (g.Current == State::Inactive && g.Parent != State::Inactive && directiveLine > g.Start)
			ranges.push_back({ g.Start, directiveLine - 1 });
	};
	auto openBranch = [&](Group& g, std::function<Value()> const& condition, uint32_t nextLine) {
		g.Start = nextLine;
		if (g.Parent == State::Inactive || g.Taken) {
			g.Current = State::Inactive;
			return;
		}
		auto value = condition();
		if (!value) {
			g.Current = State::Unknown;
			g.MaybeTaken = true;
		}
		else if (*value) {
			g.Current = g.MaybeTaken ? State::Unknown : State::Active;
			g.Taken = true;
		}
		else {
			g.Current = State::Inactive;
		}
	};

	for (uint32_t n = 0; n < lines.size(); n++) {
		auto line = lines[n];
		auto hash = line.find_first_not_of(" \t");
		if (hash == std::string_view::npos || line[hash] != '#')
			continue;
		// the directive with its continuation lines
		auto first = n;
		std::string directive(line.substr(hash + 1));
		while (!directive.empty() && (directive.back() == '\r' || directive.back() == ' ' || directive.back() == '\t'))
			directive.pop_back();
		while (directive.ends_with('\\') && n + 1 < lines.size()) {
			directive.pop_back();
			directive += ' ';
			directive += lines[++n];
			while (!directive.empty() && directive.back() == '\r')
				directive.pop_back();
		}
		std::string_view d = directive;
		while (!d.empty() && (d.front() == ' ' || d.front() == '\t'))
			d.remove_prefix(1);
		size_t wordEnd = 0;
		while (wordEnd < d.size() && IsIdentChar(d[wordEnd]))
			wordEnd++;
		auto word = d.substr(0, wordEnd);
		auto rest = d.substr(wordEnd);
		auto macroName = [&] {
			size_t i = 0;
			while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t'))
				i++;
			auto start = i;
			while (i < rest.size() && IsIdentChar(rest[i]))
				i++;
			return std::string(rest.substr(start, i - start));
		};
		auto next = n + 1;

		if (word == "if" || word == "ifdef" || word == "ifndef") {
			groups.push_back({ state() });
			auto name = macroName();
			openBranch(groups.back(), [&]() -> Value {
				if (word == "if")
					return Evaluate(rest, config, macros);
				auto v = Evaluate("defined " + name, config, macros);
				if (word == "ifndef" && !v && next < lines.size()) {
					// an include guard (#ifndef X / #define X): the first time through, it's taken
					auto following = lines[next];
					auto at = following.find_first_not_of(" \t");
					if (at != std::string_view::npos && following[at] == '#') {
						auto directive = following.substr(at + 1);
						directive.remove_prefix(std::min(directive.find_first_not_of(" \t"), directive.size()));
						if (directive.starts_with("define")) {
							directive.remove_prefix(6);
							directive.remove_prefix(std::min(directive.find_first_not_of(" \t"), directive.size()));
							if (directive.starts_with(name) && (directive.size() == name.size() || !IsIdentChar(directive[name.size()])))
								return 1;
						}
					}
				}
				return word == "ifndef" && v ? Value(!*v) : v;
				}, next);
		}
		else if ((word == "elif" || word == "elifdef" || word == "elifndef") && !groups.empty()) {
			closeBranch(first);
			auto name = macroName();
			openBranch(groups.back(), [&]() -> Value {
				if (word == "elif")
					return Evaluate(rest, config, macros);
				auto v = Evaluate("defined " + name, config, macros);
				return word == "elifndef" && v ? Value(!*v) : v;
				}, next);
		}
		else if (word == "else" && !groups.empty()) {
			closeBranch(first);
			openBranch(groups.back(), [] { return Value(1); }, next);
		}
		else if (word == "endif" && !groups.empty()) {
			closeBranch(first);
			groups.pop_back();
		}
		else if (word == "define" || word == "undef") {
			auto s = state();
			if (s == State::Inactive)
				continue;
			auto name = macroName();
			if (name.empty())
				continue;
			if (s == State::Unknown) {
				uncertain.insert(name);
				continue;
			}
			uncertain.erase(name);
			if (word == "undef") {
				defined.erase(name);
				undefined.insert(name);
				continue;
			}
			undefined.erase(name);
			// its value if it's a plain number; defined either way
			auto afterName = rest.substr(rest.find(name) + name.size());
			Value value;
			if (!afterName.starts_with('(')) {
				auto body = afterName;
				while (!body.empty() && (body.front() == ' ' || body.front() == '\t'))
					body.remove_prefix(1);
				while (!body.empty() && (body.back() == ' ' || body.back() == '\t'))
					body.remove_suffix(1);
				value = body.empty() ? Value(1) : Evaluate(body, config, macros);
			}
			defined[name] = value;
		}
	}
	// unterminated groups end with the file
	auto last = static_cast<uint32_t>(lines.size());
	while (!groups.empty()) {
		closeBranch(last);
		groups.pop_back();
	}
	std::ranges::sort(ranges, {}, &InactiveRange::First);
	return ranges;
}
