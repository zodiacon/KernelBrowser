#include "pch.h"
#include "StructLayout.h"
#include "CodeText.h"

namespace {
	std::string_view Trim(std::string_view s) {
		constexpr std::string_view spaces = " \t\r\n";
		auto start = s.find_first_not_of(spaces);
		if (start == std::string_view::npos)
			return {};
		return s.substr(start, s.find_last_not_of(spaces) + 1 - start);
	}

	uint64_t AlignUp(uint64_t value, uint32_t align) {
		return align <= 1 ? value : (value + align - 1) / align * align;
	}

	// the ')' or '}' or ']' closing the one at open
	size_t Matching(std::string_view text, size_t open) {
		char o = text[open], c = o == '(' ? ')' : o == '{' ? '}' : ']';
		int depth = 0;
		for (size_t i = open; i < text.size(); i++) {
			if (text[i] == o)
				depth++;
			else if (text[i] == c && --depth == 0)
				return i;
		}
		return std::string_view::npos;
	}

	// a constant expression of numbers, macros (object-like through ValueOf, function-like through Expand), sizeof,
	// casts: ?: (and GNU's a ?: b) || && | ^ & == != < <= > >= << >> + - * / % ~ ! unary minus and parentheses
	class Evaluator {
	public:
		Evaluator(std::string_view text, EvalContext const& context, int depth = 0)
			: m_Text(text), m_Context(context), m_Depth(depth) {}
		std::optional<int64_t> Run() {
			if (m_Depth > 12)
				return std::nullopt;
			auto value = Conditional();
			Skip();
			return m_Pos == m_Text.size() ? value : std::nullopt;
		}
	private:
		void Skip() {
			while (m_Pos < m_Text.size() && (m_Text[m_Pos] == ' ' || m_Text[m_Pos] == '\t' || m_Text[m_Pos] == '\n' || m_Text[m_Pos] == '\r'))
				m_Pos++;
		}
		bool Peek(std::string_view op) {
			Skip();
			return m_Text.substr(m_Pos).starts_with(op);
		}
		// c ? a : b (the branch not taken may be one that can't be worked out); c ?: b
		std::optional<int64_t> Conditional() {
			auto condition = LogicalOr();
			if (!condition || !Peek("?"))
				return condition;
			m_Pos++;
			if (Peek(":")) {
				m_Pos++;
				auto other = Conditional();
				return *condition ? condition : other;
			}
			auto yes = Conditional();
			if (!Peek(":"))
				return std::nullopt;
			m_Pos++;
			auto no = Conditional();
			return *condition ? yes : no;
		}
		std::optional<int64_t> LogicalOr() {
			auto value = LogicalAnd();
			while (value && Peek("||")) {
				m_Pos += 2;
				auto right = LogicalAnd();
				if (!right)
					return std::nullopt;
				value = (*value || *right) ? 1 : 0;
			}
			return value;
		}
		std::optional<int64_t> LogicalAnd() {
			auto value = BitOr();
			while (value && Peek("&&")) {
				m_Pos += 2;
				auto right = BitOr();
				if (!right)
					return std::nullopt;
				value = (*value && *right) ? 1 : 0;
			}
			return value;
		}
		std::optional<int64_t> BitOr() {
			auto value = BitXor();
			while (value && Peek("|") && !Peek("||")) {
				m_Pos++;
				auto right = BitXor();
				if (!right)
					return std::nullopt;
				value = *value | *right;
			}
			return value;
		}
		std::optional<int64_t> BitXor() {
			auto value = BitAnd();
			while (value && Peek("^")) {
				m_Pos++;
				auto right = BitAnd();
				if (!right)
					return std::nullopt;
				value = *value ^ *right;
			}
			return value;
		}
		std::optional<int64_t> BitAnd() {
			auto value = Equality();
			while (value && Peek("&") && !Peek("&&")) {
				m_Pos++;
				auto right = Equality();
				if (!right)
					return std::nullopt;
				value = *value & *right;
			}
			return value;
		}
		std::optional<int64_t> Equality() {
			auto value = Relational();
			while (value && (Peek("==") || Peek("!="))) {
				bool equal = m_Text[m_Pos] == '=';
				m_Pos += 2;
				auto right = Relational();
				if (!right)
					return std::nullopt;
				value = ((*value == *right) == equal) ? 1 : 0;
			}
			return value;
		}
		std::optional<int64_t> Relational() {
			auto value = Shift();
			while (value && ((Peek("<") && !Peek("<<")) || (Peek(">") && !Peek(">>")))) {
				bool less = m_Text[m_Pos] == '<';
				bool orEqual = m_Pos + 1 < m_Text.size() && m_Text[m_Pos + 1] == '=';
				m_Pos += orEqual ? 2 : 1;
				auto right = Shift();
				if (!right)
					return std::nullopt;
				value = (less ? (orEqual ? *value <= *right : *value < *right) : (orEqual ? *value >= *right : *value > *right)) ? 1 : 0;
			}
			return value;
		}
		std::optional<int64_t> Shift() {
			auto value = Sum();
			while (value && (Peek("<<") || Peek(">>"))) {
				bool left = m_Text[m_Pos] == '<';
				m_Pos += 2;
				auto right = Sum();
				if (!right || *right < 0 || *right > 63)
					return std::nullopt;
				value = left ? static_cast<int64_t>(static_cast<uint64_t>(*value) << *right) : *value >> *right;
			}
			return value;
		}
		std::optional<int64_t> Sum() {
			auto value = Product();
			while (value) {
				Skip();
				if (m_Pos >= m_Text.size() || (m_Text[m_Pos] != '+' && m_Text[m_Pos] != '-'))
					break;
				char op = m_Text[m_Pos++];
				auto right = Product();
				if (!right)
					return std::nullopt;
				value = op == '+' ? *value + *right : *value - *right;
			}
			return value;
		}
		std::optional<int64_t> Product() {
			auto value = Unary();
			while (value) {
				Skip();
				if (m_Pos >= m_Text.size() || (m_Text[m_Pos] != '*' && m_Text[m_Pos] != '/' && m_Text[m_Pos] != '%'))
					break;
				char op = m_Text[m_Pos++];
				auto right = Unary();
				if (!right || (op != '*' && *right == 0))
					return std::nullopt;
				value = op == '*' ? *value * *right : op == '/' ? *value / *right : *value % *right;
			}
			return value;
		}
		std::optional<int64_t> Unary() {
			Skip();
			if (m_Pos < m_Text.size() && (m_Text[m_Pos] == '-' || m_Text[m_Pos] == '~' || m_Text[m_Pos] == '+' ||
				(m_Text[m_Pos] == '!' && !m_Text.substr(m_Pos).starts_with("!=")))) {
				char op = m_Text[m_Pos++];
				auto value = Unary();
				if (!value)
					return std::nullopt;
				return op == '-' ? -*value : op == '~' ? ~*value : op == '!' ? (*value ? 0 : 1) : *value;
			}
			return Term();
		}
		// the text between the parentheses at m_Pos (which is '('), m_Pos after them
		std::optional<std::string_view> Parenthesized() {
			int depth = 0;
			for (size_t i = m_Pos; i < m_Text.size(); i++) {
				if (m_Text[i] == '(')
					depth++;
				else if (m_Text[i] == ')' && --depth == 0) {
					auto inner = m_Text.substr(m_Pos + 1, i - m_Pos - 1);
					m_Pos = i + 1;
					return inner;
				}
			}
			return std::nullopt;
		}
		static bool IsType(std::string_view text) {
			text = Trim(text);
			if (text.empty())
				return false;
			if (text.back() == '*' || text.starts_with("struct ") || text.starts_with("union ") || text.starts_with("enum "))
				return true;
			return BuiltinSize(text).has_value();
		}
		std::optional<int64_t> Term() {
			Skip();
			if (m_Pos >= m_Text.size())
				return std::nullopt;
			if (m_Text[m_Pos] == '(') {
				auto save = m_Pos;
				auto inner = Parenthesized();
				if (!inner)
					return std::nullopt;
				// a cast: (unsigned long)x
				if (IsType(*inner))
					return Unary();
				m_Pos = save + 1;
				auto value = Conditional();
				Skip();
				if (m_Pos >= m_Text.size() || m_Text[m_Pos] != ')')
					return std::nullopt;
				m_Pos++;
				return value;
			}
			if (m_Text[m_Pos] == '\'') {
				// a character: 'f', '\n', '\x12', '\0'
				auto close = m_Text.find('\'', m_Pos + 1);
				if (close == std::string_view::npos || close == m_Pos + 1)
					return std::nullopt;
				auto inner = m_Text.substr(m_Pos + 1, close - m_Pos - 1);
				m_Pos = close + 1;
				if (inner.size() == 1)
					return static_cast<unsigned char>(inner[0]);
				if (inner[0] != '\\' || inner.size() < 2)
					return std::nullopt;
				switch (inner[1]) {
					case 'n': return '\n';
					case 't': return '\t';
					case 'r': return '\r';
					case '\\': return '\\';
					case '\'': return '\'';
					case 'x': {
						int64_t value = 0;
						auto [end, error] = std::from_chars(inner.data() + 2, inner.data() + inner.size(), value, 16);
						return error == std::errc() ? std::optional<int64_t>(value) : std::nullopt;
					}
					default: {
						int64_t value = 0;
						auto [end, error] = std::from_chars(inner.data() + 1, inner.data() + inner.size(), value, 8);
						return error == std::errc() ? std::optional<int64_t>(value) : std::nullopt;
					}
				}
			}
			auto start = m_Pos;
			while (m_Pos < m_Text.size() && IsIdentChar(m_Text[m_Pos]))
				m_Pos++;
			auto word = m_Text.substr(start, m_Pos - start);
			if (word.empty())
				return std::nullopt;
			if (word[0] >= '0' && word[0] <= '9') {
				// 16, 0x10, 16U, 16UL
				auto digits = word;
				while (!digits.empty() && (digits.back() == 'u' || digits.back() == 'U' || digits.back() == 'l' || digits.back() == 'L'))
					digits.remove_suffix(1);
				int base = digits.starts_with("0x") || digits.starts_with("0X") ? 16 : 10;
				if (base == 16)
					digits.remove_prefix(2);
				int64_t value = 0;
				auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value, base);
				if (error != std::errc() || end != digits.data() + digits.size())
					return std::nullopt;
				return value;
			}
			Skip();
			if (m_Pos < m_Text.size() && m_Text[m_Pos] == '(') {
				auto arguments = Parenthesized();
				if (!arguments)
					return std::nullopt;
				if (word == "sizeof") {
					if (!m_Context.SizeOf)
						return std::nullopt;
					auto size = m_Context.SizeOf(std::string(Trim(*arguments)));
					return size ? std::optional<int64_t>(static_cast<int64_t>(*size)) : std::nullopt;
				}
				// a function-like macro: its expansion's value
				if (!m_Context.Expand)
					return std::nullopt;
				auto expansion = m_Context.Expand(std::string(word), std::string(*arguments));
				if (!expansion)
					return std::nullopt;
				return Evaluator(*expansion, m_Context, m_Depth + 1).Run();
			}
			return m_Context.ValueOf ? m_Context.ValueOf(std::string(word)) : std::nullopt;
		}

		std::string_view m_Text;
		EvalContext const& m_Context;
		int m_Depth;
		size_t m_Pos{ 0 };
	};

	// the words dropped from a declaration (qualifiers and annotations); some take arguments
	bool IsQualifier(std::string_view word) {
		static constexpr std::string_view words[] = { "const", "volatile", "static", "register", "__rcu", "__user", "__iomem",
			"__percpu", "__private", "__randomize_layout", "__no_randomize_layout", "__force", "__bitwise", "__data_racy",
			"__must_check", "__maybe_unused", "__used", "__nonstring", "__attribute_const__", "__deprecated", "signed_char",
			"randomized_struct_fields_start", "randomized_struct_fields_end" };     // (randstruct is off: no struct { })
		return std::ranges::find(words, word) != std::end(words);
	}
	bool TakesArguments(std::string_view word) {
		static constexpr std::string_view words[] = { "__attribute__", "__counted_by", "__counted_by_le", "__counted_by_be",
			"__guarded_by", "__pt_guarded_by", "__aligned", "__alloc_size", "__designated_init" };
		return std::ranges::find(words, word) != std::end(words);
	}
	bool IsCachelineAligned(std::string_view word) {
		return word == "____cacheline_aligned" || word == "____cacheline_aligned_in_smp" || word == "__cacheline_aligned" ||
			word == "__cacheline_aligned_in_smp" || word == "____cacheline_internodealigned_in_smp";
	}

	class Layouter {
	public:
		Layouter(bool isUnion, bool packed, LayoutOracle const& oracle, int depth = 0)
			: m_Union(isUnion), m_Packed(packed), m_Oracle(oracle), m_Depth(depth) {
			m_Eval.ValueOf = oracle.ValueOf;
			m_Eval.Expand = oracle.Expand;
			m_Eval.SizeOf = [this](std::string const& type) -> std::optional<uint64_t> {
				auto size = TypeOf(Trim(type));
				return size ? std::optional<uint64_t>(size->Size) : std::nullopt;
			};
		}

		uint32_t Line{ 0 };         // the declaration's line in the body (its members get it)

		void Declaration(std::string_view decl) {
			if (!m_Layout.Complete)
				return;
			decl = Trim(decl);
			if (decl.empty())
				return;
			// a macro declaring members (DECLARE_BITMAP(bits, 64), struct_group(name, ...), DECLARE_FLEX_ARRAY(...)):
			// its expansion's declarations
			if (IsIdentStart(decl[0]) && decl.back() == ')') {
				size_t nameEnd = 0;
				while (nameEnd < decl.size() && IsIdentChar(decl[nameEnd]))
					nameEnd++;
				auto open = decl.find_first_not_of(" \t\r\n", nameEnd);
				auto name = decl.substr(0, nameEnd);
				if (open != std::string_view::npos && decl[open] == '(' && Matching(decl, open) == decl.size() - 1 &&
					!TakesArguments(name) && name != "typeof" && name != "__typeof__" && name != "_Atomic") {
					if (m_Depth > 8 || !m_Oracle.Expand) {
						Unknown(std::string(name));
						return;
					}
					auto expansion = m_Oracle.Expand(std::string(name), std::string(decl.substr(open + 1, decl.size() - open - 2)));
					if (!expansion) {
						Unknown(std::string(name));
						return;
					}
					Statements(*expansion);
					return;
				}
			}
			// an object-like macro declaring members (ACPI_OBJECT_COMMON_HEADER; tc_gen): its body's declarations
			if (IsIdentStart(decl[0]) && std::ranges::all_of(decl, [](char c) { return IsIdentChar(c); }) && m_Oracle.ObjectMacro) {
				auto body = m_Depth > 8 ? std::nullopt : m_Oracle.ObjectMacro(std::string(decl));
				if (!body) {
					Unknown(std::string(decl));
					return;
				}
				Statements(*body);
				return;
			}
			// the annotations out, and what they say (__packed, __aligned(n), ____cacheline_aligned)
			std::string text;
			uint32_t forcedAlign = 0;
			bool packed = false;
			for (size_t i = 0; i < decl.size();) {
				if (IsIdentStart(decl[i]) && (i == 0 || !IsIdentChar(decl[i - 1]))) {
					auto end = i;
					while (end < decl.size() && IsIdentChar(decl[end]))
						end++;
					auto word = decl.substr(i, end - i);
					if (IsQualifier(word)) {
						i = end;
						continue;
					}
					if (word == "__packed") {
						packed = true;
						i = end;
						continue;
					}
					if (IsCachelineAligned(word)) {
						forcedAlign = 64;
						i = end;
						continue;
					}
					if (TakesArguments(word)) {
						auto open = decl.find_first_not_of(" \t\r\n", end);
						if (open != std::string_view::npos && decl[open] == '(') {
							auto close = Matching(decl, open);
							auto arguments = decl.substr(open + 1, close == std::string_view::npos ? std::string_view::npos : close - open - 1);
							if (word == "__aligned")
								forcedAlign = static_cast<uint32_t>(Evaluator(arguments, m_Eval).Run().value_or(0));
							else if (word == "__attribute__") {
								if (arguments.find("packed") != std::string_view::npos)
									packed = true;
								if (auto aligned = arguments.find("aligned("); aligned != std::string_view::npos) {
									auto a = arguments.substr(aligned + 8);
									forcedAlign = static_cast<uint32_t>(Evaluator(a.substr(0, a.find(')')), m_Eval).Run().value_or(0));
								}
							}
							i = close == std::string_view::npos ? decl.size() : close + 1;
							continue;
						}
					}
					text += word;
					i = end;
					continue;
				}
				text += decl[i] == '\t' || decl[i] == '\r' || decl[i] == '\n' ? ' ' : decl[i];
				i++;
			}
			std::string_view d = Trim(text);
			if (d.empty() || d.starts_with("typedef") || d.starts_with("_Static_assert") || d.starts_with("static_assert"))
				return;

			// struct / union { ... } [declarators]: nested
			if ((d.starts_with("struct") || d.starts_with("union")) && d.find('{') != std::string_view::npos) {
				bool innerUnion = d.starts_with("union");
				auto open = d.find('{');
				auto close = Matching(d, open);
				if (close == std::string_view::npos) {
					Unknown("a nested struct");
					return;
				}
				auto inner = LayOutBody(d.substr(open + 1, close - open - 1), innerUnion, packed || m_Packed);
				auto rest = Trim(d.substr(close + 1));
				if (!inner.Complete) {
					Unknown(inner.Unknown);
					return;
				}
				TypeSize size{ inner.Size, forcedAlign ? std::max(forcedAlign, inner.Align) : inner.Align };
				if (rest.empty()) {
					// anonymous: its members are this one's, a level in, and its holes and end padding too (struct_group's
					// members are sk_buff's)
					auto base = Place("", innerUnion ? "union" : "struct", size, 0, false);
					for (auto field : inner.Fields) {
						field.Offset += base;
						field.Depth++;
						m_Layout.Fields.push_back(std::move(field));
					}
					m_Layout.Holes += inner.Holes + (inner.Padding ? 1 : 0);
					m_Layout.HoleBytes += inner.HoleBytes + inner.Padding;
					return;
				}
				Declarators(rest, innerUnion ? "union {...}" : "struct {...}", size, packed, forcedAlign);
				return;
			}
			// a function pointer: ret (*name)(args)
			if (auto star = d.find("(*"); star != std::string_view::npos) {
				auto nameStart = star + 2;
				auto nameEnd = nameStart;
				while (nameEnd < d.size() && IsIdentChar(d[nameEnd]))
					nameEnd++;
				std::string name(d.substr(nameStart, nameEnd - nameStart));
				uint64_t count = 1;
				// (*name[N])(...)
				if (nameEnd < d.size() && d[nameEnd] == '[') {
					auto close = Matching(d, nameEnd);
					count = static_cast<uint64_t>(Evaluator(d.substr(nameEnd + 1, close - nameEnd - 1), m_Eval).Run().value_or(1));
				}
				auto pointer = m_Oracle.Model.Pointer;
				Place(name, std::string(Trim(d.substr(0, star))) + " (*)(...)", { pointer * count, forcedAlign ? forcedAlign : pointer }, 0, packed);
				return;
			}
			// type declarator, declarator...: the type is what comes before the first declarator's name
			auto comma = FindTopLevel(d, ',');
			auto first = Trim(d.substr(0, comma));
			// the first declarator: [*...]name[[n]...][: bits]
			auto end = first.size();
			if (auto colon = FindTopLevel(first, ':'); colon != std::string_view::npos)
				end = colon;
			auto core = Trim(first.substr(0, end));
			// an unnamed bitfield (unsigned :0; int :3;): the type alone before the colon; :0 closes the unit open
			if (end < first.size() && comma == std::string_view::npos) {
				if (auto unnamed = BuiltinSize(core, m_Oracle.Model)) {
					auto bits = static_cast<uint32_t>(Evaluator(Trim(first.substr(end + 1)), m_Eval).Run().value_or(0));
					if (bits == 0)
						m_BitUnitSize = 0;
					else
						Place("", std::string(core), *unnamed, bits, packed);
					return;
				}
			}
			while (!core.empty() && core.back() == ']') {
				auto open = core.rfind('[');
				if (open == std::string_view::npos)
					break;
				core = Trim(core.substr(0, open));
			}
			auto nameEnd = core.size();
			auto nameStart = nameEnd;
			while (nameStart > 0 && IsIdentChar(core[nameStart - 1]))
				nameStart--;
			auto typeEnd = nameStart;
			while (typeEnd > 0 && (core[typeEnd - 1] == '*' || core[typeEnd - 1] == ' '))
				typeEnd--;
			auto type = Trim(core.substr(0, typeEnd));
			// struct foo; in a body (-fms-extensions): foo's members are this one's, as an anonymous struct's
			if ((type == "struct" || type == "union") && nameEnd == core.size() && comma == std::string_view::npos && end == first.size()) {
				auto tag = std::string(core.substr(nameStart));
				auto size = m_Oracle.SizeOf ? m_Oracle.SizeOf(tag, true) : std::nullopt;
				if (!size) {
					Unknown(std::string(d));
					return;
				}
				if (forcedAlign)
					size->Align = std::max(size->Align, forcedAlign);
				Place("", std::string(type) + " " + tag, *size, 0, packed);
				return;
			}
			if (type.empty()) {
				Unknown(std::string(d));
				return;
			}
			auto base = TypeOf(type);
			if (!base && Retry(decl, d, type, core.substr(nameStart, nameEnd - nameStart)))
				return;
			Declarators(Trim(d.substr(typeEnd)), std::string(type), base, packed, forcedAlign);
		}

		// declarations in a macro's text, one by one (split at the ';'s outside braces and parentheses)
		void Statements(std::string const& e) {
			m_Depth++;
			int depth = 0;
			size_t start = 0;
			for (size_t i = 0; i <= e.size() && m_Layout.Complete; i++) {
				char c = i < e.size() ? e[i] : ';';
				if (c == '{' || c == '(')
					depth++;
				else if (c == '}' || c == ')')
					depth--;
				else if (c == ';' && depth == 0) {
					Declaration(std::string_view(e).substr(start, std::min(i, e.size()) - start));
					start = i + 1;
				}
			}
			m_Depth--;
		}

		// a declaration whose type isn't known, read again with a macro expanded: the type a macro's call
		// (STRUCT_KFIFO_PTR(u8) fifo; struct __STRUCT_KFIFO_PTR(u8, 0, u8) fifo), or the name taken an annotation
		// macro after the declarator (char signature[4] ACPI_NONSTRING)
		bool Retry(std::string_view decl, std::string_view d, std::string_view type, std::string_view name) {
			if (m_Depth > 8)
				return false;
			size_t keyword = type.starts_with("struct ") ? 7 : type.starts_with("union ") ? 6 : 0;
			auto callStart = type.find_first_not_of(' ', keyword);
			if (m_Oracle.Expand && callStart != std::string_view::npos && IsIdentStart(type[callStart])) {
				auto callEnd = callStart;
				while (callEnd < type.size() && IsIdentChar(type[callEnd]))
					callEnd++;
				auto open = type.find_first_not_of(' ', callEnd);
				if (open != std::string_view::npos && type[open] == '(') {
					// the call's place in d (type is a part of d, from its start)
					auto offset = static_cast<size_t>(type.data() - d.data());
					auto close = Matching(d, offset + open);
					if (close != std::string_view::npos) {
						auto expansion = m_Oracle.Expand(std::string(type.substr(callStart, callEnd - callStart)),
							std::string(d.substr(offset + open + 1, close - offset - open - 1)));
						if (expansion) {
							auto rewritten = std::string(d.substr(0, offset + keyword)) + *expansion + " " + std::string(d.substr(close + 1));
							m_Depth++;
							Declaration(rewritten);
							m_Depth--;
							return true;
						}
					}
				}
			}
			if (m_Oracle.ObjectMacro && !name.empty() && IsIdentStart(name[0])) {
				auto body = m_Oracle.ObjectMacro(std::string(name));
				if (!body)
					return false;
				auto b = Trim(*body);
				bool annotation = b.empty() || b.starts_with("__attribute__") || IsQualifier(b) || IsCachelineAligned(b) || b == "__packed";
				if (!annotation)
					return false;
				// the last time the word's in the declaration, its body in its place
				for (auto at = decl.rfind(name); at != std::string_view::npos; at = at ? decl.rfind(name, at - 1) : std::string_view::npos) {
					bool whole = (at == 0 || !IsIdentChar(decl[at - 1])) && (at + name.size() >= decl.size() || !IsIdentChar(decl[at + name.size()]));
					if (!whole)
						continue;
					auto rewritten = std::string(decl.substr(0, at)) + " " + std::string(b) + " " + std::string(decl.substr(at + name.size()));
					m_Depth++;
					Declaration(rewritten);
					m_Depth--;
					return true;
				}
			}
			return false;
		}

		StructLayout Finish() {
			auto end = m_Union ? m_UnionSize : m_Offset;
			m_Layout.Align = m_Packed ? 1 : m_MaxAlign;
			m_Layout.Size = AlignUp(end, m_Layout.Align);
			m_Layout.Padding = m_Layout.Size - end;
			return std::move(m_Layout);
		}

	private:
		static size_t FindTopLevel(std::string_view text, char c) {
			int depth = 0;
			for (size_t i = 0; i < text.size(); i++) {
				if (text[i] == '(' || text[i] == '[' || text[i] == '{')
					depth++;
				else if (text[i] == ')' || text[i] == ']' || text[i] == '}')
					depth--;
				else if (text[i] == c && depth == 0)
					return i;
			}
			return std::string_view::npos;
		}

		StructLayout LayOutBody(std::string_view body, bool isUnion, bool packed) {
			auto inner = LayOutText(body, isUnion, packed, m_Oracle, m_Depth);
			for (auto& field : inner.Fields)
				field.Line += Line;     // the nested body's lines from this declaration's
			return inner;
		}

		void Unknown(std::string const& what) {
			m_Layout.Complete = false;
			if (m_Layout.Unknown.empty())
				m_Layout.Unknown = what;
		}

		// a type by its text: a pointer is 8; built in; a struct, union or enum's tag; a typedef
		std::optional<TypeSize> TypeOf(std::string_view type) {
			if (type.find('*') != std::string_view::npos)
				return TypeSize{ m_Oracle.Model.Pointer, m_Oracle.Model.Pointer };
			if (auto size = BuiltinSize(type, m_Oracle.Model))
				return size;
			for (auto keyword : { std::string_view("struct "), std::string_view("union "), std::string_view("enum ") }) {
				if (type.starts_with(keyword)) {
					auto name = Trim(type.substr(keyword.size()));
					if (keyword == "enum ")
						return TypeSize{ 4, 4 };
					return m_Oracle.SizeOf ? m_Oracle.SizeOf(std::string(name), true) : std::nullopt;
				}
			}
			// a typedef: its last word (what qualifiers are left aside)
			auto last = type.substr(type.find_last_of(' ') == std::string_view::npos ? 0 : type.find_last_of(' ') + 1);
			return m_Oracle.SizeOf ? m_Oracle.SizeOf(std::string(last), false) : std::nullopt;
		}

		// each declarator of a declaration: name, its pointers, arrays and bitfield
		void Declarators(std::string_view list, std::string const& type, std::optional<TypeSize> base, bool packed, uint32_t forcedAlign) {
			for (size_t start = 0; start <= list.size() && m_Layout.Complete;) {
				auto rest = list.substr(start);
				auto comma = FindTopLevel(rest, ',');
				auto one = Trim(rest.substr(0, comma));
				start = comma == std::string_view::npos ? list.size() + 1 : start + comma + 1;
				if (one.empty())
					continue;
				uint32_t bits = 0;
				if (auto colon = FindTopLevel(one, ':'); colon != std::string_view::npos) {
					bits = static_cast<uint32_t>(Evaluator(Trim(one.substr(colon + 1)), m_Eval).Run().value_or(0));
					one = Trim(one.substr(0, colon));
				}
				bool pointer = false;
				while (!one.empty() && (one.front() == '*' || one.front() == ' ')) {
					pointer = pointer || one.front() == '*';
					one.remove_prefix(1);
				}
				uint64_t count = 1;
				bool flexible = false;
				auto nameEnd = 0u;
				while (nameEnd < one.size() && IsIdentChar(one[nameEnd]))
					nameEnd++;
				std::string name(one.substr(0, nameEnd));
				for (auto at = one.find('[', nameEnd); at != std::string_view::npos; at = one.find('[', at + 1)) {
					auto close = Matching(one, at);
					if (close == std::string_view::npos)
						break;
					auto dim = Trim(one.substr(at + 1, close - at - 1));
					if (dim.empty()) {
						flexible = true;
						continue;
					}
					auto n = Evaluator(dim, m_Eval).Run();
					if (!n) {
						Unknown(std::string(dim));
						return;
					}
					count *= static_cast<uint64_t>(*n);
				}
				auto element = pointer ? std::optional<TypeSize>(TypeSize{ m_Oracle.Model.Pointer, m_Oracle.Model.Pointer }) : base;
				if (!element) {
					Unknown(type);
					return;
				}
				TypeSize size{ flexible ? 0 : element->Size * count, forcedAlign ? std::max(forcedAlign, element->Align) : element->Align };
				Place(name, type + (pointer ? " *" : ""), size, bits, packed);
			}
		}

		// the member's offset (and a hole before it, if any)
		uint64_t Place(std::string const& name, std::string const& type, TypeSize size, uint32_t bits, bool packed) {
			auto align = (m_Packed || packed) ? 1u : std::max(size.Align, 1u);
			m_MaxAlign = std::max(m_MaxAlign, align);
			if (m_Union) {
				m_UnionSize = std::max(m_UnionSize, size.Size);
				if (!name.empty() || (type != "struct" && type != "union"))   // an anonymous one's members are listed instead
					Add({ name, type, 0, size.Size, bits });
				return 0;
			}
			if (bits > 0 && size.Size > 0) {
				// within the storage unit open, if it has room; else a new one
				if (m_BitUnitSize == size.Size && m_BitsUsed + bits <= size.Size * 8) {
					m_BitsUsed += bits;
					Add({ name, type, m_BitUnitOffset, size.Size, bits });
					return m_BitUnitOffset;
				}
				auto offset = Aligned(align);
				m_BitUnitOffset = offset;
				m_BitUnitSize = size.Size;
				m_BitsUsed = bits;
				m_Offset = offset + size.Size;
				Add({ name, type, offset, size.Size, bits });
				return offset;
			}
			m_BitUnitSize = 0;
			auto offset = Aligned(align);
			m_Offset = offset + size.Size;
			if (!name.empty() || type != "struct" && type != "union")
				Add({ name, type, offset, size.Size });
			return offset;
		}

		// a member (or a hole), at the declaration's line
		void Add(LayoutField field) {
			field.Line = Line;
			m_Layout.Fields.push_back(std::move(field));
		}

		uint64_t Aligned(uint32_t align) {
			auto offset = AlignUp(m_Offset, align);
			if (offset > m_Offset) {
				Add({ "", "", m_Offset, offset - m_Offset, 0, 0, true });
				m_Layout.Holes++;
				m_Layout.HoleBytes += offset - m_Offset;
			}
			return offset;
		}

		bool m_Union, m_Packed;
		LayoutOracle const& m_Oracle;
		int m_Depth;
		EvalContext m_Eval;
		StructLayout m_Layout;
		uint64_t m_Offset{ 0 }, m_UnionSize{ 0 };
		uint32_t m_MaxAlign{ 1 };
		uint64_t m_BitUnitOffset{ 0 }, m_BitUnitSize{ 0 };
		uint32_t m_BitsUsed{ 0 };

	public:
		static StructLayout LayOutText(std::string_view body, bool isUnion, bool packed, LayoutOracle const& oracle, int depth = 0) {
			Layouter layouter(isUnion, packed, oracle, depth);
			// declarations end at a ';' outside braces and parentheses; each one's line is where its text starts
			int nesting = 0;
			size_t start = 0;
			for (size_t i = 0; i < body.size(); i++) {
				char c = body[i];
				if (c == '{' || c == '(')
					nesting++;
				else if (c == '}' || c == ')')
					nesting--;
				else if (c == ';' && nesting == 0) {
					auto piece = body.substr(start, i - start);
					auto first = piece.find_first_not_of(" \t\r\n");
					auto at = start + (first == std::string_view::npos ? 0 : first);
					layouter.Line = static_cast<uint32_t>(std::count(body.begin(), body.begin() + at, '\n'));
					layouter.Declaration(piece);
					start = i + 1;
				}
			}
			return layouter.Finish();
		}
	};
}

std::optional<TypeSize> BuiltinSize(std::string_view type, DataModel const& model) {
	// the words, one space apart
	std::string words;
	for (size_t i = 0; i < type.size();) {
		while (i < type.size() && (type[i] == ' ' || type[i] == '\t'))
			i++;
		auto start = i;
		while (i < type.size() && type[i] != ' ' && type[i] != '\t')
			i++;
		if (i > start)
			words += (words.empty() ? "" : " ") + std::string(type.substr(start, i - start));
	}
	// the table's sizes: Long and Pointer stand for the model's
	constexpr int64_t Long = -1, Pointer = -2;
	auto sized = [&](int64_t size) {
		if (size == Long)
			return TypeSize{ model.Long, model.Long };
		if (size == Pointer)
			return TypeSize{ model.Pointer, model.Pointer };
		return TypeSize{ static_cast<uint64_t>(size), size == 8 ? model.Align64 : static_cast<uint32_t>(std::min<int64_t>(size, 8)) };
	};
	// signed and unsigned don't change the size
	for (auto sign : { std::string_view("unsigned "), std::string_view("signed ") })
		if (words.starts_with(sign))
			words.erase(0, sign.size());
	if (words == "unsigned" || words == "signed")
		return sized(4);
	// (the lock types aren't here: the index has them, and a .config's debugging options make them bigger)
	static const std::unordered_map<std::string_view, int64_t> sizes{
		{ "char", 1 }, { "short", 2 }, { "short int", 2 }, { "int", 4 }, { "long", Long }, { "long int", Long }, { "long long", 8 },
		{ "long long int", 8 }, { "float", 4 }, { "double", 8 }, { "_Bool", 1 }, { "bool", 1 },
		{ "u8", 1 }, { "s8", 1 }, { "__u8", 1 }, { "__s8", 1 }, { "uint8_t", 1 }, { "int8_t", 1 }, { "u_int8_t", 1 },
		{ "u16", 2 }, { "s16", 2 }, { "__u16", 2 }, { "__s16", 2 }, { "uint16_t", 2 }, { "int16_t", 2 }, { "__le16", 2 }, { "__be16", 2 },
		{ "u32", 4 }, { "s32", 4 }, { "__u32", 4 }, { "__s32", 4 }, { "uint32_t", 4 }, { "int32_t", 4 }, { "__le32", 4 }, { "__be32", 4 },
		{ "u64", 8 }, { "s64", 8 }, { "__u64", 8 }, { "__s64", 8 }, { "uint64_t", 8 }, { "int64_t", 8 }, { "__le64", 8 }, { "__be64", 8 },
		{ "size_t", Long }, { "ssize_t", Long }, { "ptrdiff_t", Long }, { "uintptr_t", Pointer }, { "intptr_t", Pointer },
		{ "loff_t", 8 }, { "off_t", Long }, { "pgoff_t", Long }, { "sector_t", 8 }, { "blkcnt_t", 8 }, { "phys_addr_t", Long },
		{ "dma_addr_t", Long }, { "resource_size_t", Long }, { "ktime_t", 8 }, { "time64_t", 8 }, { "ulong", Long },
		{ "vm_flags_t", Long }, { "atomic64_t", 8 }, { "atomic_long_t", Long },
		{ "pid_t", 4 }, { "uid_t", 4 }, { "gid_t", 4 }, { "dev_t", 4 }, { "gfp_t", 4 }, { "fmode_t", 4 }, { "mode_t", 4 },
		{ "umode_t", 2 }, { "slab_flags_t", 4 }, { "atomic_t", 4 }, { "refcount_t", 4 }, { "kuid_t", 4 }, { "kgid_t", 4 },
		{ "blk_opf_t", 4 }, { "__poll_t", 4 }, { "uint", 4 }, { "u_int", 4 }, { "ushort", 2 }, { "unchar", 1 }, { "__wsum", 4 },
		{ "__sum16", 2 }, { "irqreturn_t", 4 }, { "fl_owner_t", Pointer },
	};
	if (auto it = sizes.find(words); it != sizes.end())
		return sized(it->second);
	if (words == "long double")
		return TypeSize{ 16, 16 };
	return std::nullopt;
}

std::optional<int64_t> EvaluateConstant(std::string_view expression, std::function<std::optional<int64_t>(std::string const&)> const& valueOf) {
	EvalContext context{ valueOf };
	return Evaluator(Trim(expression), context).Run();
}

std::optional<int64_t> EvaluateConstant(std::string_view expression, EvalContext const& context) {
	return Evaluator(Trim(expression), context).Run();
}

bool IsDebugOption(std::string_view name) {
	if (name.starts_with("CONFIG_"))
		name.remove_prefix(7);
	if (name == "SLUB_DEBUG")
		return false;    // on by default
	if (name.find("DEBUG") != std::string_view::npos)
		return true;
	static constexpr std::string_view prefixes[] = { "LOCKDEP", "LOCK_STAT", "PROVE_", "KASAN", "KCSAN", "KMSAN", "KFENCE",
		"KCOV", "GCOV", "UBSAN", "KMEMLEAK", "PAGE_OWNER", "PAGE_POISONING", "PREEMPT_RT", "TRACE_IRQFLAGS", "DEBUG_",
		"FAULT_INJECTION", "FAIL_", "KUNIT", "RANDSTRUCT", "LATENCYTOP", "LOCK_TORTURE", "RCU_TORTURE", "TORTURE",
		"TRACE_BRANCH_PROFILING", "PROFILE_ALL_BRANCHES", "PROFILE_ANNOTATED_BRANCHES" };
	return std::ranges::any_of(prefixes, [&](std::string_view p) { return name.starts_with(p); });
}

// "if..." (the directive's word on): whether it's on debugging options only, and then whether it's taken with them off
std::optional<bool> DebugOnlyCondition(std::string_view directive) {
	bool negative = directive.starts_with("ifndef");
	auto condition = directive.substr(directive.starts_with("ifdef") || directive.starts_with("ifndef") ? 6 : 2);
	// a conjunction one of whose terms needs a debugging option on (#if defined(CONFIG_TRACE_BRANCH_PROFILING) &&
	// !defined(DISABLE_BRANCH_PROFILING)): false with them off, whatever the others are
	if (!directive.starts_with("ifdef") && !negative && condition.find("||") == std::string_view::npos &&
		condition.find("&&") != std::string_view::npos) {
		for (size_t from = 0; from <= condition.size();) {
			auto end = condition.find("&&", from);
			auto term = condition.substr(from, end == std::string_view::npos ? std::string_view::npos : end - from);
			from = end == std::string_view::npos ? condition.size() + 1 : end + 2;
			if (term.find('!') != std::string_view::npos)
				continue;
			for (size_t i = 0; i < term.size();) {
				if (!IsIdentStart(term[i]) || (i > 0 && IsIdentChar(term[i - 1]))) {
					i++;
					continue;
				}
				auto start = i;
				while (i < term.size() && IsIdentChar(term[i]))
					i++;
				auto word = term.substr(start, i - start);
				if (word.starts_with("CONFIG_") && IsDebugOption(word))
					return true;
			}
		}
	}
	int names = 0, debug = 0;
	for (size_t i = 0; i < condition.size();) {
		if (!IsIdentStart(condition[i]) || (i > 0 && IsIdentChar(condition[i - 1]))) {
			i++;
			continue;
		}
		auto start = i;
		while (i < condition.size() && IsIdentChar(condition[i]))
			i++;
		auto word = condition.substr(start, i - start);
		if (word == "defined" || word == "IS_ENABLED" || word == "IS_BUILTIN" || word == "IS_MODULE" || word == "IS_REACHABLE")
			continue;
		names++;
		debug += word.starts_with("CONFIG_") && IsDebugOption(word) ? 1 : 0;
	}
	if (names == 0 || debug != names || condition.find("!=") != std::string_view::npos)
		return std::nullopt;
	// with every option off: #ifdef X, #if defined(X) (&& or || more of them) are false; #ifndef X, #if !defined(X)
	// true; a mix of ! and && or || isn't worked out
	auto bangs = std::ranges::count(condition, '!');
	bool combined = condition.find("&&") != std::string_view::npos || condition.find("||") != std::string_view::npos;
	if (bangs > 1 || (bangs == 1 && (combined || negative)))
		return std::nullopt;
	if (bangs == 1)
		negative = true;
	return !negative;      // true: the first branch isn't taken
}

StructLayout LayOut(std::string_view body, bool isUnion, LayoutOracle const& oracle, bool packed) {
	// comments, strings and the preprocessor's lines out; the lines the #if's leave out too
	auto blanked = BlankCommentsAndStrings(body);
	uint32_t line = 0;
	bool directive = false;
	// with no word on the #if's (no .config), one branch of each counts (both of an #ifdef / #else would be too many):
	// the #else of a condition on debugging options only (off in a usual build), else the first
	struct Branch {
		int Taken, Current;
	};
	std::vector<Branch> branches;
	for (size_t i = 0, lineStart = 0; i <= blanked.size(); i++) {
		if (i == blanked.size() || blanked[i] == '\n') {
			auto text = std::string_view(blanked).substr(lineStart, i - lineStart);
			auto first = text.find_first_not_of(" \t");
			bool startsDirective = first != std::string_view::npos && text[first] == '#';
			if (startsDirective && !directive && !oracle.Active) {
				auto word = text.substr(first + 1);
				word = word.substr(word.find_first_not_of(" \t") == std::string_view::npos ? word.size() : word.find_first_not_of(" \t"));
				if (word.starts_with("if")) {
					auto debugOnly = DebugOnlyCondition(word);
					branches.push_back({ debugOnly && *debugOnly ? 1 : 0, 0 });
				}
				else if (word.starts_with("el") && !branches.empty())
					branches.back().Current++;
				else if (word.starts_with("endif") && !branches.empty())
					branches.pop_back();
			}
			bool inactive = oracle.Active ? !oracle.Active(line)
				: std::ranges::any_of(branches, [](Branch const& b) { return b.Current != b.Taken; });
			if (directive || startsDirective || inactive)
				std::fill(blanked.begin() + lineStart, blanked.begin() + i, ' ');
			// a directive goes on while its lines end with '\'
			auto last = text.find_last_not_of(" \t\r");
			directive = (directive || startsDirective) && last != std::string_view::npos && text[last] == '\\';
			line++;
			lineStart = i + 1;
		}
	}
	return Layouter::LayOutText(blanked, isUnion, packed, oracle);
}

namespace {
	// what matches a member on the other side: its name, an unnamed one's kind (struct, union, a bitfield's type)
	// with which of them it is; "" for a hole
	std::vector<std::string> LayoutKeys(StructLayout const& layout) {
		std::vector<std::string> keys;
		std::unordered_map<std::string, int> seen;
		for (auto const& field : layout.Fields) {
			if (field.Hole) {
				keys.emplace_back();
				continue;
			}
			auto key = field.Name.empty() ? "(" + field.Type + ")" : field.Name;
			key += "#" + std::to_string(field.Depth) + "#" + std::to_string(seen[key]++);
			keys.push_back(std::move(key));
		}
		return keys;
	}

	std::string SquashSpaces(std::string_view text) {
		std::string out;
		for (auto c : text) {
			bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r';
			if (space) {
				if (!out.empty() && out.back() != ' ')
					out += ' ';
			}
			else
				out += c;
		}
		while (!out.empty() && out.back() == ' ')
			out.pop_back();
		return out;
	}
}

LayoutDiff CompareLayouts(StructLayout const& before, StructLayout const& after) {
	auto a = LayoutKeys(before);
	auto b = LayoutKeys(after);
	auto n = a.size(), m = b.size();
	// the longest common sequence of keys (holes never match)
	std::vector<uint32_t> table((n + 1) * (m + 1), 0);
	auto at = [&](size_t i, size_t j) -> uint32_t& { return table[i * (m + 1) + j]; };
	for (size_t i = n; i-- > 0;)
		for (size_t j = m; j-- > 0;)
			at(i, j) = !a[i].empty() && a[i] == b[j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
	LayoutDiff diff;
	auto unmatched = [&](std::optional<size_t> i, std::optional<size_t> j) {
		LayoutDiffRow row{ i, j };
		auto const& field = i ? before.Fields[*i] : after.Fields[*j];
		if (!field.Hole)
			(i ? diff.Removed : diff.Added)++;
		diff.Rows.push_back(row);
	};
	size_t i = 0, j = 0;
	while (i < n && j < m) {
		if (!a[i].empty() && a[i] == b[j]) {
			auto const& x = before.Fields[i];
			auto const& y = after.Fields[j];
			LayoutDiffRow row{ i, j };
			row.Moved = x.Offset != y.Offset;
			row.Resized = x.Size != y.Size || x.Bits != y.Bits;
			row.Retyped = SquashSpaces(x.Type) != SquashSpaces(y.Type);
			diff.Moved += row.Moved;
			diff.Resized += row.Resized;
			diff.Retyped += row.Retyped;
			diff.Rows.push_back(row);
			i++, j++;
		}
		else if (at(i + 1, j) >= at(i, j + 1))
			unmatched(i++, std::nullopt);
		else
			unmatched(std::nullopt, j++);
	}
	for (; i < n; i++)
		unmatched(i, std::nullopt);
	for (; j < m; j++)
		unmatched(std::nullopt, j);
	return diff;
}
