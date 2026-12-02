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
