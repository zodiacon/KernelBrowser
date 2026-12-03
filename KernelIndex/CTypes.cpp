#include "pch.h"
#include "CTypes.h"
#include "CodeText.h"

namespace {
	std::vector<std::string_view> Identifiers(std::string_view text) {
		std::vector<std::string_view> words;
		for (size_t i = 0; i < text.size();) {
			if (IsIdentStart(text[i])) {
				auto start = i;
				while (i < text.size() && IsIdentChar(text[i]))
					i++;
				words.push_back(text.substr(start, i - start));
			}
			else if (text[i] >= '0' && text[i] <= '9') {
				while (i < text.size() && IsIdentChar(text[i]))
					i++;
			}
			else {
				i++;
			}
		}
		return words;
	}

	// words in a type that aren't its name: qualifiers, storage, the basic types, kernel annotations
	bool IsTypeNoise(std::string_view word) {
		static const std::unordered_set<std::string_view> noise = {
			"const", "volatile", "static", "extern", "inline", "register", "restrict", "unsigned", "signed", "long",
			"short", "int", "char", "void", "bool", "_Bool", "float", "double", "typedef", "auto", "struct", "union", "enum",
			"noinline", "notrace", "asmlinkage", "noinstr", "typeof", "return",
		};
		if (noise.contains(word))
			return true;
		// __rcu, __percpu, __user, __iomem, __read_mostly, __must_check, __always_inline...
		return word.starts_with("__") && !word.starts_with("__u") && !word.starts_with("__s") && !word.starts_with("__le") &&
			!word.starts_with("__be") && !word.starts_with("__kernel_");
	}

	bool IsTagKeyword(std::string_view word) {
		return word == "struct" || word == "union" || word == "enum";
	}

	size_t SkipSpace(std::string_view text, size_t i) {
		while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n'))
			i++;
		return i;
	}

	// a call: name then '(' (spaces allowed), and not a member access before it
	bool IsCall(std::string_view text, size_t start, size_t length) {
		auto next = SkipSpace(text, start + length);
		if (next >= text.size() || text[next] != '(')
			return false;
		auto before = start;
		while (before > 0 && (text[before - 1] == ' ' || text[before - 1] == '\t' || text[before - 1] == '\r' || text[before - 1] == '\n'))
			before--;
		if (before > 0 && (text[before - 1] == '.' || (text[before - 1] == '>' && before > 1 && text[before - 2] == '-')))
			return false;
		// #define name( is the macro itself
		auto lineStart = text.rfind('\n', start);
		lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
		auto line = text.substr(lineStart, start - lineStart);
		auto hash = line.find_first_not_of(" \t");
		if (hash != std::string_view::npos && line[hash] == '#' && line.find("define") != std::string_view::npos)
			return false;
		return true;
	}
}

std::optional<TypeName> TypeFromDeclaration(std::string_view textBeforeName) {
	auto words = Identifiers(textBeforeName);
	// struct NAME (the last one: "struct a *(*f)(struct b" isn't something this reads anyway)
	for (size_t i = words.size(); i-- > 0;) {
		if (IsTagKeyword(words[i]) && i + 1 < words.size())
			return TypeName{ std::string(words[i + 1]), true };
	}
	for (size_t i = words.size(); i-- > 0;) {
		if (!IsTypeNoise(words[i]))
			return TypeName{ std::string(words[i]), false };
	}
	return std::nullopt;
}

std::optional<TypeName> TypedefTarget(std::string_view typedefText) {
	auto at = typedefText.find("typedef");
	if (at == std::string_view::npos)
		return std::nullopt;
	auto rest = typedefText.substr(at + 7);
	// typedef struct NAME { ... } or typedef struct NAME alias;
	auto words = Identifiers(rest.substr(0, rest.find_first_of("{;")));
	if (words.size() >= 2 && IsTagKeyword(words[0]))
		return TypeName{ std::string(words[1]), true };
	if (!words.empty() && IsTagKeyword(words[0]))
		return std::nullopt;    // anonymous
	// typedef other_t alias;: the type is the words before the alias
	if (words.size() >= 2) {
		words.pop_back();
		for (size_t i = words.size(); i-- > 0;) {
			if (!IsTypeNoise(words[i]))
				return TypeName{ std::string(words[i]), false };
		}
	}
	return std::nullopt;
}

bool IsDeclarationAt(std::string_view text, size_t i, size_t length) {
	auto after = i + length;
	auto skipSpaces = [&] {
		while (after < text.size() && (text[after] == ' ' || text[after] == '\t'))
			after++;
	};
	skipSpaces();
	// attributes after the name: __free(kfree), __aligned(8), __maybe_unused
	while (after + 1 < text.size() && text[after] == '_' && text[after + 1] == '_') {
		while (after < text.size() && IsIdentChar(text[after]))
			after++;
		skipSpaces();
		if (after < text.size() && text[after] == '(') {
			int depth = 0;
			for (; after < text.size(); after++) {
				if (text[after] == '(')
					depth++;
				else if (text[after] == ')' && --depth == 0) {
					after++;
					break;
				}
			}
			skipSpaces();
		}
	}
	if (after >= text.size())
		return false;
	char next = text[after];
	bool assignment = next == '=' && (after + 1 >= text.size() || text[after + 1] != '=');
	if (next != ';' && next != ',' && next != ')' && next != '[' && !assignment)
		return false;

	auto skipBack = [&](size_t& j, std::string_view chars) {
		while (j > 0 && chars.find(text[j - 1]) != std::string_view::npos)
			j--;
	};
	size_t j = i;
	skipBack(j, " \t\r\n");
	// DEFINE_WAIT(wait), DECLARE_BITMAP(mask, ...)
	if (j > 0 && text[j - 1] == '(') {
		size_t k = j - 1;
		skipBack(k, " \t");
		auto end = k;
		while (k > 0 && IsIdentChar(text[k - 1]))
			k--;
		auto macro = text.substr(k, end - k);
		return macro.starts_with("DEFINE_") || macro.starts_with("DECLARE_");
	}
	skipBack(j, " \t\r\n*");
	if (j > 0 && text[j - 1] == ',') {
		// a later name in a list (struct vm_area_struct *mpnt, *tmp;): the list's first name is declared, outside
		// parentheses (not a call's arguments), from the statement's start
		size_t k = j - 1, first = std::string_view::npos;
		int depth = 0;
		while (k > 0) {
			char c = text[k - 1];
			if (c == ')' || c == ']')
				depth++;
			else if (c == '(' || c == '[') {
				if (depth == 0)
					return false;   // within parentheses: a call's arguments, a parameter list
				depth--;
			}
			else if (depth == 0 && (c == ';' || c == '{' || c == '}'))
				break;
			else if (depth == 0 && c == ',')
				first = k - 1;
			k--;
		}
		auto end = first == std::string_view::npos ? j - 1 : first;   // the first ',' of the list
		auto segment = text.substr(k, end - k);
		if (auto assign = segment.find('='); assign != std::string_view::npos)
			segment = segment.substr(0, assign);
		while (!segment.empty() && (segment.back() == ' ' || segment.back() == '\t' || segment.back() == ']' || segment.back() == '['))
			segment.remove_suffix(1);
		auto nameEnd = segment.size();
		while (!segment.empty() && IsIdentChar(segment.back()))
			segment.remove_suffix(1);
		if (segment.size() == nameEnd)
			return false;
		auto nameStart = k + segment.size();
		return IsDeclarationAt(text.substr(0, end + 1), nameStart, nameEnd - segment.size());
	}
	auto typeEnd = j;
	while (j > 0 && IsIdentChar(text[j - 1]))
		j--;
	auto type = text.substr(j, typeEnd - j);
	if (type.empty() || !IsIdentStart(type[0]))
		return false;
	static constexpr std::string_view statements[] = { "return", "else", "case", "goto", "sizeof", "typeof", "do", "__typeof__" };
	if (std::ranges::find(statements, type) != std::end(statements))
		return false;
	// what's before the type: the start of a statement or parameter, or more of the type (struct, const...)
	skipBack(j, " \t\r\n");
	if (j == 0)
		return true;
	char before = text[j - 1];
	return before == '{' || before == '}' || before == ';' || before == '(' || before == ',' || before == ')' || IsIdentChar(before);
}

std::optional<size_t> FindDeclaration(std::string_view functionText, std::string_view name, size_t end) {
	if (name.empty())
		return std::nullopt;
	// the names starting before end; what follows one is seen too (the name itself may be the declaration: data in
	// "void *data)" is one only by the ')' after it)
	auto blanked = BlankCommentsAndStrings(functionText.substr(0, std::min(end + 256, functionText.size())));
	std::string_view text = blanked;
	std::optional<size_t> found;
	for (size_t i = text.find(name); i != std::string_view::npos && i < end; i = text.find(name, i + 1)) {
		bool whole = (i == 0 || !IsIdentChar(text[i - 1])) && (i + name.size() >= text.size() || !IsIdentChar(text[i + name.size()]));
		if (whole && IsDeclarationAt(text, i, name.size()))
			found = i;
	}
	return found;
}

std::string DeclarationPrefix(std::string_view text, size_t offset) {
	auto from = offset > 400 ? offset - 400 : 0;
	auto blanked = BlankCommentsAndStrings(text.substr(from, offset - from));
	auto start = blanked.find_last_of(";{}(,");
	auto prefix = blanked.substr(start == std::string::npos ? 0 : start + 1);
	if (start == std::string::npos || blanked[start] != ',' || std::ranges::any_of(prefix, [](char c) { return IsIdentChar(c); }))
		return prefix;
	// a later declarator ("struct vm_area_struct *mpnt, *tmp"): the statement's type, before its first declarator
	auto statement = blanked.find_last_of(";{}(", start);
	auto first = blanked.substr(statement == std::string::npos ? 0 : statement + 1, start - (statement == std::string::npos ? 0 : statement + 1));
	if (auto assign = first.find('='); assign != std::string::npos)
		first.resize(assign);
	while (!first.empty() && (first.back() == ' ' || first.back() == '\t' || first.back() == '\r' || first.back() == '\n' || first.back() == ']'))
		first.pop_back();   // an array's size isn't handled beyond its bracket; rare in a declaration list
	auto nameEnd = first.size();
	while (!first.empty() && IsIdentChar(first.back()))
		first.pop_back();
	if (first.size() == nameEnd)
		return prefix;
	return first;
}

std::vector<std::string> SplitArguments(std::string_view inside) {
	std::vector<std::string> arguments;
	int depth = 0;
	size_t start = 0;
	auto add = [&](size_t end) {
		auto argument = inside.substr(start, end - start);
		while (!argument.empty() && (argument.front() == ' ' || argument.front() == '\t' || argument.front() == '\n' || argument.front() == '\r'))
			argument.remove_prefix(1);
		while (!argument.empty() && (argument.back() == ' ' || argument.back() == '\t' || argument.back() == '\n' || argument.back() == '\r'))
			argument.remove_suffix(1);
		arguments.emplace_back(argument);
	};
	for (size_t i = 0; i < inside.size(); i++) {
		char c = inside[i];
		if (c == '(' || c == '[' || c == '{')
			depth++;
		else if (c == ')' || c == ']' || c == '}')
			depth--;
		else if (c == ',' && depth == 0) {
			add(i);
			start = i + 1;
		}
	}
	if (!inside.empty())
		add(inside.size());
	return arguments;
}

std::optional<TypeName> ContainerType(std::string_view macro, std::string_view arguments) {
	static const std::unordered_set<std::string_view> containers = {
		"container_of", "container_of_const", "container_of_safe", "list_entry", "list_first_entry", "list_last_entry",
		"list_first_entry_or_null", "list_last_entry_or_null", "list_entry_rcu", "list_first_or_null_rcu", "hlist_entry",
		"hlist_entry_safe", "hlist_nulls_entry", "rb_entry", "rb_entry_safe", "llist_entry",
	};
	if (!containers.contains(macro))
		return std::nullopt;
	auto parts = SplitArguments(arguments);
	if (parts.size() < 2)
		return std::nullopt;
	return TypeFromDeclaration(parts[1] + " ");
}

bool ReturnsFirstArgumentType(std::string_view macro) {
	return macro == "list_next_entry" || macro == "list_prev_entry" || macro == "list_next_entry_circular" ||
		macro == "list_prev_entry_circular" || macro == "list_next_or_null_rcu";
}

std::vector<CallSite> FindCallSites(std::string_view source, std::string_view name) {
	std::vector<CallSite> sites;
	if (name.empty())
		return sites;
	auto blanked = BlankCommentsAndStrings(source);
	std::string_view text = blanked;
	uint32_t line = 0;
	size_t counted = 0, lineStart = 0;
	for (size_t i = text.find(name); i != std::string_view::npos; i = text.find(name, i + name.size())) {
		bool whole = (i == 0 || !IsIdentChar(text[i - 1])) && (i + name.size() >= text.size() || !IsIdentChar(text[i + name.size()]));
		if (!whole || !IsCall(text, i, name.size()))
			continue;
		for (; counted < i; counted++) {
			if (text[counted] == '\n') {
				line++;
				lineStart = counted + 1;
			}
		}
		sites.push_back({ line, static_cast<uint32_t>(i - lineStart) });
	}
	return sites;
}

namespace {
	size_t SkipSpaceBack(std::string_view text, size_t p) {   // the index after the last non-space before p
		while (p > 0 && (text[p - 1] == ' ' || text[p - 1] == '\t' || text[p - 1] == '\r' || text[p - 1] == '\n'))
			p--;
		return p;
	}

	// the operator ending at p (exclusive): . or ->; 0 for none
	size_t OperatorBefore(std::string_view text, size_t p) {
		if (p > 0 && text[p - 1] == '.')
			return 1;
		if (p > 1 && text[p - 1] == '>' && text[p - 2] == '-')
			return 2;
		return 0;
	}
}

namespace {
	std::string_view Trim(std::string_view s) {
		constexpr std::string_view spaces = " \t\r\n";
		while (!s.empty() && spaces.find(s.front()) != std::string_view::npos)
			s.remove_prefix(1);
		while (!s.empty() && spaces.find(s.back()) != std::string_view::npos)
			s.remove_suffix(1);
		return s;
	}
}

bool IsMemberAccess(std::string_view text, size_t start) {
	return OperatorBefore(text, SkipSpaceBack(text, start)) != 0;
}

std::optional<AccessChain> AccessChainAt(std::string_view text, size_t start, size_t length) {
	auto p = SkipSpaceBack(text, start);
	auto op = OperatorBefore(text, p);
	if (!op)
		return std::nullopt;
	// back through the chain: names joined by . and ->, an index ([...]) skipped
	AccessChain result{ { std::string(text.substr(start, length)) }, start };
	p -= op;
	while (true) {
		p = SkipSpaceBack(text, p);
		while (p > 0 && text[p - 1] == ']') {
			int depth = 0;
			size_t q = p;
			while (q > 0) {
				q--;
				if (text[q] == ']')
					depth++;
				else if (text[q] == '[' && --depth == 0)
					break;
			}
			p = SkipSpaceBack(text, q);
		}
		if (p > 0 && text[p - 1] == ')') {
			// the root is a call's result, name(...), or a cast in parentheses, ((struct foo *)p)
			size_t close = p - 1, q = close;
			int depth = 0;
			while (true) {
				if (text[q] == ')')
					depth++;
				else if (text[q] == '(' && --depth == 0)
					break;
				if (q == 0)
					return std::nullopt;
				q--;
			}
			auto inside = Trim(text.substr(q + 1, close - q - 1));
			auto nameEnd = SkipSpaceBack(text, q), nameStart = nameEnd;
			while (nameStart > 0 && IsIdentChar(text[nameStart - 1]))
				nameStart--;
			if (nameStart < nameEnd) {
				auto name = text.substr(nameStart, nameEnd - nameStart);
				if (!IsIdentStart(name[0]) || IsCKeyword(name) || OperatorBefore(text, SkipSpaceBack(text, nameStart)))
					return std::nullopt;   // sizeof(...), a member's call (x->get()->y)
				result.Names.emplace_back(name);
				result.RootIsCall = true;
				result.RootArguments = std::string(inside);
				result.Start = nameStart;
				break;
			}
			if (!inside.starts_with('(')) {
				// (p)->x, (*pp)->x: the name in the parentheses (a macro's parameter, usually)
				auto name = inside;
				while (!name.empty() && (name.front() == '*' || name.front() == '&' || name.front() == ' '))
					name.remove_prefix(1);
				if (name.empty() || !IsIdentStart(name.front()) || !std::ranges::all_of(name, IsIdentChar) || IsCKeyword(name))
					return std::nullopt;
				result.Names.emplace_back(name);
				result.Start = q;
				break;
			}
			auto castEnd = inside.find(')');
			if (castEnd == std::string_view::npos)
				return std::nullopt;
			auto cast = inside.substr(1, castEnd - 1);
			auto type = cast.find('*') == std::string_view::npos ? std::nullopt : TypeFromDeclaration(cast.substr(0, cast.rfind('*')));
			if (!type)
				return std::nullopt;
			result.Names.emplace_back();
			result.CastType = type;
			result.Start = q;
			break;
		}
		auto end = p;
		while (p > 0 && IsIdentChar(text[p - 1]))
			p--;
		if (p == end || !IsIdentStart(text[p]))
			return std::nullopt;   // a parenthesized expression, an initializer's .member
		result.Names.emplace_back(text.substr(p, end - p));
		auto before = SkipSpaceBack(text, p);
		auto nextOp = OperatorBefore(text, before);
		if (!nextOp) {
			if (IsCKeyword(result.Names.back()))
				return std::nullopt;
			result.Start = p;
			break;
		}
		p = before - nextOp;
	}
	std::ranges::reverse(result.Names);
	return result;
}

std::vector<MemberCall> FindMemberCalls(std::string_view source) {
	std::vector<MemberCall> calls;
	auto blanked = BlankCommentsAndStrings(source);
	std::string_view text = blanked;
	for (size_t i = 0; i < text.size();) {
		if (!IsIdentStart(text[i]) || (i > 0 && IsIdentChar(text[i - 1]))) {
			i++;
			continue;
		}
		auto start = i;
		while (i < text.size() && IsIdentChar(text[i]))
			i++;
		auto next = text.find_first_not_of(" \t\r\n", i);
		if (next == std::string_view::npos || text[next] != '(')
			continue;
		if (auto chain = AccessChainAt(text, start, i - start))
			calls.push_back({ start, std::move(chain->Names), chain->RootIsCall, std::move(chain->RootArguments), chain->CastType });
	}
	return calls;
}
std::vector<std::string> FindCallees(std::string_view body) {
	auto blanked = BlankCommentsAndStrings(body);
	std::string_view text = blanked;
	std::vector<std::string> callees;
	std::unordered_set<std::string_view> seen;
	for (size_t i = 0; i < text.size();) {
		if (!IsIdentStart(text[i]) || (i > 0 && IsIdentChar(text[i - 1]))) {
			i++;
			continue;
		}
		auto start = i;
		while (i < text.size() && IsIdentChar(text[i]))
			i++;
		auto word = text.substr(start, i - start);
		if (IsCKeyword(word) || word == "__attribute__" || word == "defined" || word == "__builtin_expect")
			continue;
		if (IsCall(text, start, word.size()) && seen.insert(word).second)
			callees.emplace_back(word);
	}
	return callees;
}

std::optional<std::string> ExpandMacro(std::string_view definition, std::string_view arguments,
	std::function<std::string(std::string const&)> const& expandArguments) {
	// #define NAME(params) body: the continuations go, the name and its parameters are read
	std::string text;
	text.reserve(definition.size());
	for (size_t i = 0; i < definition.size(); i++) {
		if (definition[i] == '\\' && i + 1 < definition.size() && (definition[i + 1] == '\n' || definition[i + 1] == '\r')) {
			while (i + 1 < definition.size() && (definition[i + 1] == '\n' || definition[i + 1] == '\r'))
				i++;
			text += ' ';
			continue;
		}
		text += definition[i] == '\n' || definition[i] == '\r' || definition[i] == '\t' ? ' ' : definition[i];
	}
	auto define = text.find("define");
	if (define == std::string::npos)
		return std::nullopt;
	size_t i = define + 6;
	while (i < text.size() && text[i] == ' ')
		i++;
	while (i < text.size() && IsIdentChar(text[i]))
		i++;
	if (i >= text.size() || text[i] != '(')
		return std::nullopt;     // object-like: nothing to fill in
	auto close = text.find(')', i);
	if (close == std::string::npos)
		return std::nullopt;
	auto parameters = SplitArguments(std::string_view(text).substr(i + 1, close - i - 1));
	if (parameters.size() == 1 && parameters[0].empty())
		parameters.clear();
	std::string variadic;     // the name the rest of the arguments go by
	if (!parameters.empty() && parameters.back().ends_with("...")) {
		variadic = parameters.back() == "..." ? "__VA_ARGS__" : parameters.back().substr(0, parameters.back().size() - 3);
		parameters.pop_back();
	}
	auto values = SplitArguments(arguments);
	if (values.size() == 1 && values[0].empty())
		values.clear();
	if (values.size() < parameters.size() || (variadic.empty() && values.size() > parameters.size()))
		return std::nullopt;
	std::string rest;
	for (size_t v = parameters.size(); v < values.size(); v++)
		rest += (v > parameters.size() ? ", " : "") + values[v];
	auto valueOf = [&](std::string_view name) -> std::optional<std::string> {
		for (size_t p = 0; p < parameters.size(); p++)
			if (parameters[p] == name)
				return values[p];
		if (!variadic.empty() && name == variadic)
			return rest;
		return std::nullopt;
	};

	// the body, a token at a time: names replaced, #name quoted, ## joining what's on either side
	std::string_view body = std::string_view(text).substr(close + 1);
	std::string out;
	bool paste = false;
	auto append = [&](std::string const& piece) {
		if (paste) {
			while (!out.empty() && out.back() == ' ')
				out.pop_back();
			auto start = piece.find_first_not_of(' ');
			out += start == std::string::npos ? std::string() : piece.substr(start);
			paste = false;
		}
		else
			out += piece;
	};
	for (size_t j = 0; j < body.size();) {
		char c = body[j];
		if (c == '"' || c == '\'') {
			auto end = j + 1;
			while (end < body.size() && body[end] != c)
				end += body[end] == '\\' ? 2 : 1;
			end = std::min(end + 1, body.size());
			append(std::string(body.substr(j, end - j)));
			j = end;
		}
		else if (c == '#' && j + 1 < body.size() && body[j + 1] == '#') {
			while (!out.empty() && out.back() == ' ')
				out.pop_back();
			paste = true;
			j += 2;
			while (j < body.size() && body[j] == ' ')
				j++;
		}
		else if (c == '#') {
			// #param: the argument as a string
			auto k = j + 1;
			while (k < body.size() && body[k] == ' ')
				k++;
			auto start = k;
			while (k < body.size() && IsIdentChar(body[k]))
				k++;
			if (auto value = valueOf(body.substr(start, k - start))) {
				std::string quoted = "\"";
				for (char ch : *value) {
					if (ch == '"' || ch == '\\')
						quoted += '\\';
					quoted += ch;
				}
				append(quoted + "\"");
				j = k;
			}
			else {
				append("#");
				j++;
			}
		}
		else if (IsIdentStart(c)) {
			auto k = j;
			while (k < body.size() && IsIdentChar(body[k]))
				k++;
			auto name = body.substr(j, k - j);
			if (name == "__VA_OPT__" && !variadic.empty()) {
				// __VA_OPT__(content): the content, filled in the same way, when there are more arguments; else nothing
				auto open = body.find_first_not_of(' ', k);
				if (open != std::string_view::npos && body[open] == '(') {
					int nesting = 0;
					auto end = open;
					for (; end < body.size(); end++) {
						if (body[end] == '(')
							nesting++;
						else if (body[end] == ')' && --nesting == 0)
							break;
					}
					if (end < body.size()) {
						bool any = rest.find_first_not_of(" \t") != std::string::npos;
						if (any && expandArguments)
							any = expandArguments(rest).find_first_not_of(" \t") != std::string::npos;
						if (any) {
							auto inner = ExpandMacro("#define VA_OPT(" + text.substr(i + 1, close - i - 1) + ") " +
								std::string(body.substr(open + 1, end - open - 1)), arguments, expandArguments);
							if (inner && !inner->empty())
								append((out.empty() || !IsIdentChar(out.back()) || paste ? "" : " ") + *inner);
						}
						paste = false;
						j = end + 1;
						// nothing put after a '(' (FIRST(__VA_OPT__(a,) b)): the space after it goes too
						if (!any && (out.empty() || out.back() == '(' || out.back() == ' '))
							while (j < body.size() && body[j] == ' ')
								j++;
						continue;
					}
				}
			}
			auto value = valueOf(name);
			if (paste && !variadic.empty() && name == variadic) {
				// GNU's ", ## __VA_ARGS__": the comma stays when there are more arguments, else it goes
				while (!out.empty() && out.back() == ' ')
					out.pop_back();
				if (!out.empty() && out.back() == ',') {
					if (rest.empty())
						out.pop_back();
					else
						out += ' ' + rest;
					paste = false;
					j = k;
					continue;
				}
			}
			append(value ? *value : std::string(name));
			j = k;
		}
		else {
			if (c == ' ' && (out.empty() || out.back() == ' ')) {
				j++;
				continue;
			}
			append(std::string(1, c));
			j++;
		}
	}
	while (!out.empty() && out.back() == ' ')
		out.pop_back();
	auto start = out.find_first_not_of(' ');
	return start == std::string::npos ? std::string() : out.substr(start);
}

std::string ExpandNested(std::string text, std::function<std::optional<std::string>(std::string const& name,
	std::string const& arguments)> const& expand, int depth) {
	if (depth <= 0 || !expand)
		return text;
	std::string more;
	for (size_t i = 0; i < text.size();) {
		if (!IsIdentStart(text[i]) || (i > 0 && IsIdentChar(text[i - 1]))) {
			i++;
			continue;
		}
		auto start = i;
		while (i < text.size() && IsIdentChar(text[i]))
			i++;
		auto open = i;
		while (open < text.size() && text[open] == ' ')
			open++;
		if (open >= text.size() || text[open] != '(')
			continue;
		int nesting = 0;
		size_t close = open;
		for (; close < text.size(); close++) {
			if (text[close] == '(')
				nesting++;
			else if (text[close] == ')' && --nesting == 0)
				break;
		}
		if (close >= text.size())
			break;
		if (auto expansion = expand(text.substr(start, i - start), text.substr(open + 1, close - open - 1)))
			more += " " + ExpandNested(std::move(*expansion), expand, depth - 1);
		i = close + 1;
	}
	return text + more;
}
