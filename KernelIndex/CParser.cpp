#include "pch.h"
#include "CParser.h"
#include "CTypes.h"
#include "KernelMacros.h"
#include <tree_sitter/api.h>

extern "C" TSLanguage const* tree_sitter_c(void);

namespace {
	bool IsIdentStart(char c) noexcept {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
	}

	bool IsIdentChar(char c) noexcept {
		return IsIdentStart(c) || (c >= '0' && c <= '9');
	}

	bool IsIdentifier(std::string_view s) noexcept {
		return !s.empty() && IsIdentStart(s[0]) && std::ranges::all_of(s, IsIdentChar);
	}

	std::string_view Trim(std::string_view s) noexcept {
		while (!s.empty() && isspace(static_cast<unsigned char>(s.front())))
			s.remove_prefix(1);
		while (!s.empty() && isspace(static_cast<unsigned char>(s.back())))
			s.remove_suffix(1);
		return s;
	}

	//
	// Moves past a string or character literal starting at i (the quote). Stops at an unescaped newline.
	//
	size_t SkipLiteral(std::string_view s, size_t i) noexcept {
		char quote = s[i++];
		while (i < s.size() && s[i] != quote && s[i] != '\n') {
			if (s[i] == '\\' && i + 1 < s.size())
				i++;
			i++;
		}
		return i < s.size() && s[i] == quote ? i + 1 : i;
	}

	//
	// Given i at '(', the index just past the matching ')' (or the end), skipping literals and comments.
	// Collects where each top-level argument starts and ends.
	//
	size_t MatchParens(std::string_view s, size_t i, std::vector<std::pair<size_t, size_t>>* args = nullptr) noexcept {
		int depth = 0;
		size_t argStart = i + 1;
		while (i < s.size()) {
			char c = s[i];
			if (c == '"' || c == '\'') {
				i = SkipLiteral(s, i);
				continue;
			}
			if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
				auto end = s.find("*/", i + 2);
				i = end == std::string_view::npos ? s.size() : end + 2;
				continue;
			}
			if (c == '(' || c == '[' || c == '{')
				depth++;
			else if (c == ')' || c == ']' || c == '}') {
				if (--depth == 0) {
					if (args)
						args->emplace_back(argStart, i);
					return i + 1;
				}
			}
			else if (c == ',' && depth == 1 && args) {
				args->emplace_back(argStart, i);
				argStart = i + 1;
			}
			i++;
		}
		return i;
	}

	void Blank(std::string& text, size_t from, size_t to) noexcept {
		for (auto i = from; i < to; i++)
			if (text[i] != '\n' && text[i] != '\r')
				text[i] = ' ';
	}

	std::pair<uint32_t, uint32_t> LineColumn(std::string_view s, size_t offset, size_t knownOffset, uint32_t knownLine, size_t knownLineStart) noexcept {
		auto line = knownLine;
		auto lineStart = knownLineStart;
		for (auto i = knownOffset; i < offset; i++)
			if (s[i] == '\n') {
				line++;
				lineStart = i + 1;
			}
		return { line, static_cast<uint32_t>(offset - lineStart) };
	}

	//
	// Walks the syntax tree. Function bodies aren't entered: what's defined in them is local.
	//
	class TreeWalker {
	public:
		TreeWalker(std::string_view source, std::vector<SymbolDef>& out) : m_Source(source), m_Out(out) {}

		void Walk(TSNode root) {
			m_Stack.push_back({ root, {} });
			while (!m_Stack.empty()) {
				auto [node, scope] = std::move(m_Stack.back());
				m_Stack.pop_back();
				Visit(node, scope);
			}
		}

	private:
		struct Item {
			TSNode Node;
			std::string Scope;
		};

		std::string_view Text(TSNode node) const noexcept {
			auto start = ts_node_start_byte(node), end = ts_node_end_byte(node);
			return end <= m_Source.size() ? m_Source.substr(start, end - start) : std::string_view{};
		}

		static std::string_view Type(TSNode node) noexcept {
			return ts_node_type(node);
		}

		static TSNode Field(TSNode node, std::string_view name) noexcept {
			return ts_node_child_by_field_name(node, name.data(), static_cast<uint32_t>(name.size()));
		}

		void PushChildren(TSNode node, std::string const& scope) {
			auto count = ts_node_named_child_count(node);
			for (auto i = count; i > 0; i--)
				m_Stack.push_back({ ts_node_named_child(node, i - 1), scope });
		}

		void Push(TSNode node, std::string const& scope) {
			if (!ts_node_is_null(node))
				m_Stack.push_back({ node, scope });
		}

		// The declarators of a declaration, typedef or field: the children in the "declarator" field
		template<typename F>
		static void ForEachDeclarator(TSNode node, F&& f) {
			auto count = ts_node_child_count(node);
			for (uint32_t i = 0; i < count; i++) {
				auto name = ts_node_field_name_for_child(node, i);
				if (name && strcmp(name, "declarator") == 0)
					f(ts_node_child(node, i));
			}
		}

		// The name a declarator declares, and whether it declares a function (not a pointer to one)
		std::pair<TSNode, bool> DeclaratorName(TSNode node) const noexcept {
			bool function = false;
			for (int depth = 0; depth < 32 && !ts_node_is_null(node); depth++) {
				auto type = Type(node);
				if (type == "identifier" || type == "field_identifier" || type == "type_identifier" || type == "primitive_type")
					return { node, function };
				if (type == "parenthesized_declarator") {
					node = ts_node_named_child(node, 0);
					continue;
				}
				if (type == "function_declarator") {
					auto inner = Field(node, "declarator");
					if (!ts_node_is_null(inner) && Type(inner) == "identifier")
						function = true;
					node = inner;
					continue;
				}
				node = Field(node, "declarator");
			}
			return { TSNode{}, false };
		}

		void Add(TSNode nameNode, SymbolKind kind, TSNode extent, std::string const& scope = {}) {
			if (ts_node_is_null(nameNode))
				return;
			auto name = Text(nameNode);
			if (!IsIdentifier(name) || (kind != SymbolKind::Macro && KernelMacros::FindDefiner(name)))
				return;
			auto start = ts_node_start_point(nameNode);
			auto end = ts_node_end_point(extent);
			m_Out.push_back({ std::string(name), kind, start.row, start.column, end.row, scope });
		}

		bool IsExtern(TSNode declaration) const noexcept {
			auto count = ts_node_named_child_count(declaration);
			for (uint32_t i = 0; i < count; i++) {
				auto child = ts_node_named_child(declaration, i);
				if (Type(child) == "storage_class_specifier" && Text(child) == "extern")
					return true;
			}
			return false;
		}

		void Visit(TSNode node, std::string const& scope) {
			auto type = Type(node);

			if (type == "function_definition") {
				auto [name, function] = DeclaratorName(Field(node, "declarator"));
				Add(name, SymbolKind::Function, node);
				return;
			}

			if (type == "declaration") {
				bool isExtern = IsExtern(node);
				ForEachDeclarator(node, [&](TSNode declarator) {
					auto [name, function] = DeclaratorName(declarator);
					Add(name, function || isExtern ? SymbolKind::Declaration : SymbolKind::Variable, declarator);
					});
				Push(Field(node, "type"), {});
				return;
			}

			if (type == "type_definition") {
				std::string typedefName;
				ForEachDeclarator(node, [&](TSNode declarator) {
					auto [name, function] = DeclaratorName(declarator);
					Add(name, SymbolKind::Typedef, node);
					if (typedefName.empty() && !ts_node_is_null(name))
						typedefName = Text(name);
					});
				Push(Field(node, "type"), typedefName);    // the scope of an anonymous struct's members
				return;
			}

			if (type == "struct_specifier" || type == "union_specifier" || type == "enum_specifier") {
				auto body = Field(node, "body");
				if (ts_node_is_null(body))
					return;
				auto name = Field(node, "name");
				auto kind = type == "struct_specifier" ? SymbolKind::Struct : type == "union_specifier" ? SymbolKind::Union : SymbolKind::Enum;
				std::string ownScope = scope;
				if (!ts_node_is_null(name)) {
					Add(name, kind, node);
					ownScope = Text(name);
				}
				PushChildren(body, ownScope);
				return;
			}

			if (type == "field_declaration") {
				ForEachDeclarator(node, [&](TSNode declarator) {
					auto [name, function] = DeclaratorName(declarator);
					Add(name, SymbolKind::Member, declarator, scope);
					});
				Push(Field(node, "type"), {});
				return;
			}

			if (type == "enumerator") {
				Add(Field(node, "name"), SymbolKind::Enumerator, node, scope);
				return;
			}

			if (type == "preproc_def" || type == "preproc_function_def") {
				Add(Field(node, "name"), SymbolKind::Macro, node);
				return;
			}

			if (type == "preproc_ifdef" && Text(Field(node, "name")) == "__KERNEL__") {
				// user-space shims (raid/pq.h's "#define jiffies raid6_jiffies()") aren't the kernel's definitions
				auto alternative = Field(node, "alternative");
				if (Type(ts_node_child(node, 0)) == "#ifndef") {
					Push(alternative, scope);
					return;
				}
				auto count = ts_node_named_child_count(node);
				for (auto i = count; i > 0; i--) {
					auto child = ts_node_named_child(node, i - 1);
					if (!ts_node_eq(child, alternative) && !ts_node_eq(child, Field(node, "name")))
						m_Stack.push_back({ child, scope });
				}
				return;
			}

			if (type == "translation_unit" || type == "preproc_if" || type == "preproc_ifdef" || type == "preproc_else"
				|| type == "preproc_elif" || type == "preproc_elifdef" || type == "linkage_specification"
				|| type == "declaration_list" || type == "ERROR" || type == "field_declaration_list"
				|| type == "enumerator_list" || type == "attributed_statement") {
				PushChildren(node, scope);
			}
		}

		std::string_view m_Source;
		std::vector<SymbolDef>& m_Out;
		std::vector<Item> m_Stack;
	};
}

CParser::CParser() : m_Parser(ts_parser_new()) {
	ts_parser_set_language(m_Parser, tree_sitter_c());
}

CParser::~CParser() {
	ts_parser_delete(m_Parser);
}

namespace {
	// a #define whose body pastes a struct's or typedef's name (typedef struct seqcount_##lockname { ... }
	// seqcount_##lockname##_t;): its text, by its name
	void CollectGenerator(std::string_view directive, CParser::Generators& generators, bool all = false) {
		auto rest = directive.substr(1);
		auto skip = [&] {
			while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t'))
				rest.remove_prefix(1);
		};
		skip();
		if (!rest.starts_with("define"))
			return;
		rest.remove_prefix(6);
		skip();
		size_t end = 0;
		while (end < rest.size() && IsIdentChar(rest[end]))
			end++;
		if (end == 0 || end >= rest.size() || rest[end] != '(')
			return;
		auto body = rest.substr(end);
		if (!all && (body.find("##") == std::string_view::npos || (body.find("struct") == std::string_view::npos &&
			body.find("union") == std::string_view::npos && body.find("typedef") == std::string_view::npos)))
			return;
		auto& list = generators[std::string(rest.substr(0, end))];
		if (std::ranges::find(list, directive) == list.end())
			list.emplace_back(directive);
	}

	// whether a #define makes a type by itself (pastes a struct's, union's or typedef's name)
	bool IsGenerator(std::string const& directive) {
		CParser::Generators one;
		CollectGenerator(directive, one);
		return !one.empty();
	}

	// the names a macro's body calls (identifiers followed by '(')
	std::vector<std::string> CalledNames(std::string_view directive) {
		std::vector<std::string> names;
		auto body = directive.find(')');
		for (size_t i = body == std::string_view::npos ? directive.size() : body; i < directive.size();) {
			if (!IsIdentStart(directive[i]) || IsIdentChar(directive[i - 1])) {
				i++;
				continue;
			}
			auto start = i;
			while (i < directive.size() && IsIdentChar(directive[i]))
				i++;
			auto open = i;
			while (open < directive.size() && (directive[open] == ' ' || directive[open] == '\t'))
				open++;
			if (open < directive.size() && directive[open] == '(')
				names.emplace_back(directive.substr(start, i - start));
		}
		return names;
	}

	// the struct, union and typedef names an expansion defines: struct NAME {, } NAME; after a typedef
	std::vector<std::pair<std::string, SymbolKind>> GeneratedNames(std::string_view expansion) {
		std::vector<std::pair<std::string, SymbolKind>> names;
		auto word = [&](size_t at) {
			size_t end = at;
			while (end < expansion.size() && IsIdentChar(expansion[end]))
				end++;
			return expansion.substr(at, end - at);
		};
		auto skipSpaces = [&](size_t at) {
			while (at < expansion.size() && (expansion[at] == ' ' || expansion[at] == '\t'))
				at++;
			return at;
		};
		for (auto keyword : { std::string_view("struct"), std::string_view("union") }) {
			for (size_t at = expansion.find(keyword); at != std::string_view::npos; at = expansion.find(keyword, at + 1)) {
				if ((at > 0 && IsIdentChar(expansion[at - 1])) || at + keyword.size() >= expansion.size() || IsIdentChar(expansion[at + keyword.size()]))
					continue;
				auto nameAt = skipSpaces(at + keyword.size());
				auto name = word(nameAt);
				if (name.empty())
					continue;
				if (auto brace = skipSpaces(nameAt + name.size()); brace < expansion.size() && expansion[brace] == '{')
					names.emplace_back(std::string(name), keyword == "struct" ? SymbolKind::Struct : SymbolKind::Union);
			}
		}
		// each typedef statement's name: the last word before its ';' (typedef T name; typedef struct {...} name;),
		// or a function pointer's (typedef int (*name)(...);)
		for (size_t at = expansion.find("typedef"); at != std::string_view::npos; at = expansion.find("typedef", at + 1)) {
			if ((at > 0 && IsIdentChar(expansion[at - 1])) || (at + 7 < expansion.size() && IsIdentChar(expansion[at + 7])))
				continue;
			int nesting = 0;
			size_t end = at;
			for (; end < expansion.size(); end++) {
				if (expansion[end] == '{' || expansion[end] == '(')
					nesting++;
				else if (expansion[end] == '}' || expansion[end] == ')')
					nesting--;
				else if (expansion[end] == ';' && nesting == 0)
					break;
			}
			auto statement = expansion.substr(at, end - at);
			std::string_view name;
			if (auto pointer = statement.find("(*"); pointer != std::string_view::npos) {
				auto from = pointer + 2;
				while (from < statement.size() && statement[from] == ' ')
					from++;
				auto to = from;
				while (to < statement.size() && IsIdentChar(statement[to]))
					to++;
				name = statement.substr(from, to - from);
			}
			else {
				auto to = statement.size();
				while (to > 0 && !IsIdentChar(statement[to - 1]))
					to--;
				auto from = to;
				while (from > 0 && IsIdentChar(statement[from - 1]))
					from--;
				name = statement.substr(from, to - from);
			}
			if (!name.empty() && name != "typedef")
				names.emplace_back(std::string(name), SymbolKind::Typedef);
			at = end;
		}
		return names;
	}
}

CParser::Generators CParser::SelectGenerators(Generators macros) {
	// pasting a struct's or typedef's name; then, until no more are added, calling one of those
	// (of a name's definitions, those that do: another DECLARE_EVENT_CLASS of the tracing headers' stages makes none)
	Generators generators;
	std::unordered_map<std::string, std::vector<std::string>> calls;
	for (auto& [name, definitions] : macros) {
		std::vector<std::string> making;
		std::vector<std::string> called;
		for (auto const& definition : definitions) {
			if (IsGenerator(definition))
				making.push_back(definition);
			else
				std::ranges::move(CalledNames(definition), std::back_inserter(called));
		}
		if (!making.empty())
			generators.emplace(name, std::move(making));
		else
			calls.emplace(name, std::move(called));
	}
	std::vector<std::string> callers;
	for (bool added = true; added;) {
		added = false;
		for (auto it = calls.begin(); it != calls.end();) {
			if (std::ranges::any_of(it->second, [&](std::string const& n) { return generators.contains(n); })) {
				generators.emplace(it->first, std::vector<std::string>());
				callers.push_back(it->first);
				it = calls.erase(it);
				added = true;
			}
			else
				++it;
		}
	}
	// a caller's definitions that call one, once they're all known (in whatever order they were found)
	for (auto const& name : callers)
		for (auto& definition : macros[name])
			if (std::ranges::any_of(CalledNames(definition), [&](std::string const& n) { return generators.contains(n); }))
				generators[name].push_back(std::move(definition));
	SortGenerators(generators);
	return generators;
}

void CParser::SortGenerators(Generators& generators) {
	for (auto& [name, definitions] : generators) {
		std::ranges::sort(definitions);
		definitions.erase(std::unique(definitions.begin(), definitions.end()), definitions.end());
	}
}

void CParser::FindGenerators(std::string_view source, Generators& generators) {
	Generators macros;
	FindMacros(source, macros);
	for (auto& [name, definitions] : SelectGenerators(std::move(macros))) {
		auto& list = generators[name];
		for (auto& definition : definitions)
			if (std::ranges::find(list, definition) == list.end())
				list.push_back(std::move(definition));
		std::ranges::sort(list);
	}
}

void CParser::FindMacros(std::string_view source, Generators& macros) {
	// the #define lines only (with their continuations): quick
	for (size_t at = source.find("define"); at != std::string_view::npos; at = source.find("define", at + 1)) {
		// "#  define" at a line's start
		auto hash = at;
		while (hash > 0 && (source[hash - 1] == ' ' || source[hash - 1] == '\t'))
			hash--;
		if (hash == 0 || source[hash - 1] != '#')
			continue;
		auto lineStart = hash - 1;
		while (lineStart > 0 && (source[lineStart - 1] == ' ' || source[lineStart - 1] == '\t'))
			lineStart--;
		if (lineStart > 0 && source[lineStart - 1] != '\n')
			continue;
		auto end = at;
		while (end < source.size() && source[end] != '\n')
			end++;
		while (end < source.size() && end > 0 && (source[end - 1] == '\\' || (source[end - 1] == '\r' && end > 1 && source[end - 2] == '\\'))) {
			end++;
			while (end < source.size() && source[end] != '\n')
				end++;
		}
		CollectGenerator(source.substr(hash - 1, end - (hash - 1)), macros, true);
		at = end;
	}
}

CParser::PrescanResult CParser::Prescan(std::string_view src, Generators const* external) {
	PrescanResult result;
	Generators generators;
	if (external)
		generators = *external;
	result.Text.assign(src);
	auto& text = result.Text;

	size_t i = 0, n = src.size(), lineStart = 0;
	uint32_t line = 0;
	int depth = 0;
	bool atLineStart = true;

	auto advanceTo = [&](size_t to) {
		for (; i < to && i < n; i++)
			if (src[i] == '\n') {
				line++;
				lineStart = i + 1;
			}
	};

	while (i < n) {
		char c = src[i];
		if (c == '\n') {
			line++;
			lineStart = ++i;
			atLineStart = true;
			continue;
		}
		if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
			i++;
			continue;
		}
		if (c == '/' && i + 1 < n && src[i + 1] == '/') {
			auto end = src.find('\n', i);
			i = end == std::string_view::npos ? n : end;
			continue;
		}
		if (c == '/' && i + 1 < n && src[i + 1] == '*') {
			auto end = src.find("*/", i + 2);
			advanceTo(end == std::string_view::npos ? n : end + 2);
			continue;
		}
		if (c == '#' && atLineStart) {
			// a directive: to the end of the line, with its continuations
			auto directiveStart = i;
			while (i < n && src[i] != '\n') {
				if (src[i] == '\\' && i + 1 < n && (src[i + 1] == '\n' || (src[i + 1] == '\r' && i + 2 < n && src[i + 2] == '\n'))) {
					advanceTo(src[i + 1] == '\r' ? i + 3 : i + 2);
					continue;
				}
				if (src[i] == '/' && i + 1 < n && src[i + 1] == '*') {
					// blanked: tree-sitter takes a macro whose body has one in a call's arguments
					// (__struct_group(/* no tag */, NAME, ...)) for one named after a later word
					auto end = src.find("*/", i + 2);
					end = end == std::string_view::npos ? n : end + 2;
					Blank(text, i, end);
					advanceTo(end);
					continue;
				}
				i++;
			}
			CollectGenerator(src.substr(directiveStart, i - directiveStart), generators);
			continue;
		}
		atLineStart = false;
		if (c == '"' || c == '\'') {
			i = SkipLiteral(src, i);
			continue;
		}
		if (c == '{') {
			depth++;
			i++;
			continue;
		}
		if (c == '}') {
			depth = std::max(0, depth - 1);
			i++;
			continue;
		}
		if (!IsIdentStart(c)) {
			i++;
			continue;
		}

		auto start = i;
		while (i < n && IsIdentChar(src[i]))
			i++;
		auto ident = src.substr(start, i - start);

		auto paren = i;
		while (paren < n && (src[paren] == ' ' || src[paren] == '\t' || src[paren] == '\n' || src[paren] == '\r'))
			paren++;
		bool call = paren < n && src[paren] == '(';

		if (call && depth == 0 && generators.contains(std::string(ident))) {
			// a type generator's call (SEQCOUNT_LOCKNAME(spinlock, ...)): the names it defines, at its first argument
			std::vector<std::pair<size_t, size_t>> args;
			auto end = MatchParens(src, paren, &args);
			if (!args.empty() && end > paren + 1) {
				auto arguments = src.substr(paren + 1, end - paren - 2);
				auto offset = args[0].first;
				while (offset < args[0].second && (src[offset] == ' ' || src[offset] == '\t'))
					offset++;
				auto [argLine, argColumn] = LineColumn(src, offset, start, line, lineStart);
				// each definition's names (DECLARE_EVENT_CLASS: trace_event_raw_NAME, trace_event_data_offsets_NAME), once
				std::vector<std::pair<std::string, SymbolKind>> made;
				for (auto const& definition : generators[std::string(ident)]) {
					auto expansion = ExpandMacro(definition, arguments);
					if (!expansion)
						continue;
					// the generators it calls expanded too (the first of a name's definitions that fits)
					auto all = ExpandNested(std::move(*expansion), [&](std::string const& name, std::string const& a) -> std::optional<std::string> {
						auto it = generators.find(name);
						if (it == generators.end())
							return std::nullopt;
						for (auto const& d : it->second)
							if (auto e = ExpandMacro(d, a))
								return e;
						return std::nullopt;
						});
					for (auto& found : GeneratedNames(all))
						if (std::ranges::find(made, found) == made.end())
							made.push_back(std::move(found));
				}
				for (auto& [name, kind] : made)
					result.Definitions.push_back({ std::move(name), kind, argLine, argColumn, argLine, {} });
			}
			// on to the rules below: a generator can be a definer too (SYSCALL_DEFINE3, whose expansion has structs)
		}
		if (!call && depth == 0 && ident == "struct") {
			// struct kfifo __STRUCT_KFIFO_PTR(unsigned char, 0, void);: a struct whose body is a macro's (the kernel's
			// __STRUCT_ ones; tree-sitter takes it for a declaration of the macro)
			auto nameStart = src.find_first_not_of(" \t", i);
			auto nameEnd = nameStart;
			while (nameEnd < n && IsIdentChar(src[nameEnd]))
				nameEnd++;
			auto macroStart = nameEnd < n ? src.find_first_not_of(" \t", nameEnd) : std::string_view::npos;
			if (nameEnd > nameStart && macroStart != std::string_view::npos && src.substr(macroStart).starts_with("__STRUCT_")) {
				auto macroEnd = macroStart;
				while (macroEnd < n && IsIdentChar(src[macroEnd]))
					macroEnd++;
				auto open = src.find_first_not_of(" \t", macroEnd);
				if (open != std::string_view::npos && src[open] == '(') {
					auto end = MatchParens(src, open);
					auto [nameLine, nameColumn] = LineColumn(src, nameStart, start, line, lineStart);
					auto [endLine, endColumn] = LineColumn(src, end > 0 ? end - 1 : end, start, line, lineStart);
					result.Definitions.push_back({ std::string(src.substr(nameStart, nameEnd - nameStart)), SymbolKind::Struct,
						nameLine, nameColumn, endLine, {} });
					continue;
				}
			}
		}
		if (call && (ident == "struct_group_tagged" || ident == "__struct_group")) {
			// a struct group with a tag (in a struct's body): struct TAG is its members, defined at TAG; the call's
			// lines are its own (the members in them are the outer struct's too)
			std::vector<std::pair<size_t, size_t>> args;
			auto end = MatchParens(src, paren, &args);
			if (!args.empty()) {
				auto tag = Trim(src.substr(args[0].first, args[0].second - args[0].first));
				if (IsIdentifier(tag)) {
					auto offset = static_cast<size_t>(tag.data() - src.data());
					auto [tagLine, tagColumn] = LineColumn(src, offset, start, line, lineStart);
					auto [endLine, endColumn] = LineColumn(src, end > 0 ? end - 1 : end, start, line, lineStart);
					result.Definitions.push_back({ std::string(tag), SymbolKind::Struct, tagLine, tagColumn, endLine, {} });
				}
			}
			continue;   // the members are scanned as usual
		}
		if (call && ident == "context_lock_struct") {
			// 7.x's locks: context_lock_struct(mutex) { ... } is struct mutex { ... } (with the context analysis's
			// attributes): "struct", the name where it is, the rest blanked
			std::vector<std::pair<size_t, size_t>> args;
			auto end = MatchParens(src, paren, &args);
			if (!args.empty()) {
				auto [from, to] = args[0];
				auto name = Trim(src.substr(from, to - from));
				auto nameStart = static_cast<size_t>(name.data() - src.data());
				Blank(text, start, nameStart);
				text.replace(start, 6, "struct");
				Blank(text, nameStart + name.size(), end);
			}
			continue;
		}
		if (call) {
			if (auto rule = KernelMacros::FindDefiner(ident); rule && (!rule->FileScopeOnly || depth == 0)) {
				std::vector<std::pair<size_t, size_t>> args;
				MatchParens(src, paren, &args);
				if (rule->Argument < static_cast<int>(args.size())) {
					auto [from, to] = args[rule->Argument];
					auto raw = src.substr(from, to - from);
					auto arg = Trim(raw);
					if (IsIdentifier(arg)) {
						auto offset = static_cast<size_t>(arg.data() - src.data());
						auto [argLine, argColumn] = LineColumn(src, offset, start, line, lineStart);
						result.Definitions.push_back({ std::string(rule->Prefix) + std::string(arg), rule->Kind, argLine, argColumn, argLine, {} });
					}
				}
				continue;   // the arguments are scanned as usual
			}
			if (KernelMacros::IsFunctionLikeAnnotation(ident)) {
				auto end = MatchParens(src, paren);
				Blank(text, start, end);
				advanceTo(end);
				continue;
			}
		}
		if (KernelMacros::IsAnnotation(ident))
			Blank(text, start, i);
	}
	return result;
}

std::vector<SymbolDef> CParser::Parse(std::string_view source, Generators const* generators) {
	auto [text, definitions] = Prescan(source, generators);
	auto tree = ts_parser_parse_string(m_Parser, nullptr, text.data(), static_cast<uint32_t>(text.size()));
	if (tree) {
		TreeWalker walker(text, definitions);
		walker.Walk(ts_tree_root_node(tree));
		ts_tree_delete(tree);
	}
	return definitions;
}
