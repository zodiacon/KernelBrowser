#include "pch.h"
#include "Rst.h"
#include "CodeText.h"

namespace {
	struct Line {
		std::string_view Text;      // without the line break
		size_t Offset;
	};

	std::vector<Line> SplitLines(std::string_view text) {
		std::vector<Line> lines;
		for (size_t start = 0; start <= text.size();) {
			auto end = text.find('\n', start);
			auto line = text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
			if (line.ends_with('\r'))
				line.remove_suffix(1);
			lines.push_back({ line, start });
			if (end == std::string_view::npos)
				break;
			start = end + 1;
		}
		return lines;
	}

	std::string_view TrimRight(std::string_view s) {
		while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
			s.remove_suffix(1);
		return s;
	}

	bool IsBlank(std::string_view s) {
		return s.find_first_not_of(" \t") == std::string_view::npos;
	}

	size_t Indent(std::string_view s) {
		auto i = s.find_first_not_of(" \t");
		return i == std::string_view::npos ? s.size() : i;
	}

	// ===== ----- ~~~~~: a section adornment (one punctuation character, repeated, from the start of the line)
	char Adornment(std::string_view s) {
		s = TrimRight(s);
		if (s.size() < 2)
			return 0;
		char c = s[0];
		static constexpr std::string_view marks = "=-~^\"'`#*+:._";
		if (marks.find(c) == std::string_view::npos)
			return 0;
		return s.find_first_not_of(c) == std::string_view::npos ? c : 0;
	}

	struct Heading {
		size_t Title;       // the title's line
		size_t Under;       // the underline's
		bool Over;          // an overline too (on Title - 1)
		char Mark;
	};

	std::vector<Heading> FindHeadings(std::vector<Line> const& lines) {
		std::vector<Heading> headings;
		for (size_t i = 0; i + 1 < lines.size(); i++) {
			auto const& title = lines[i].Text;
			if (IsBlank(title) || Adornment(title) || Indent(title) > 0)
				continue;
			char mark = Adornment(lines[i + 1].Text);
			if (!mark || TrimRight(lines[i + 1].Text).size() + 1 < TrimRight(title).size() / 2)
				continue;
			// the title starts a paragraph (a blank line or an overline above it)
			bool over = i > 0 && Adornment(lines[i - 1].Text) == mark;
			if (i > 0 && !over && !IsBlank(lines[i - 1].Text))
				continue;
			headings.push_back({ i, i + 1, over, mark });
			i++;
		}
		return headings;
	}

	void Fill(std::vector<RstStyle>& styles, size_t from, size_t to, RstStyle style) {
		for (auto i = from; i < to && i < styles.size(); i++)
			styles[i] = style;
	}

	// ``literal``, :role:`target`, `link`_, **strong**, *emphasis*, and a :field: at the start
	void StyleInline(std::string_view text, size_t offset, std::vector<RstStyle>& styles) {
		size_t i = 0;
		auto first = text.find_first_not_of(" \t");
		if (first != std::string_view::npos && text[first] == ':' && first + 1 < text.size() && text[first + 1] != ' ') {
			auto close = text.find(':', first + 1);
			if (close != std::string_view::npos && (close + 1 == text.size() || text[close + 1] == ' ')) {
				Fill(styles, offset + first, offset + close + 1, RstStyle::Field);
				i = close + 1;
			}
		}
		while (i < text.size()) {
			auto rest = text.substr(i);
			if (rest.starts_with("``")) {
				auto end = text.find("``", i + 2);
				if (end != std::string_view::npos) {
					Fill(styles, offset + i, offset + end + 2, RstStyle::Literal);
					i = end + 2;
					continue;
				}
			}
			if (rest[0] == ':' && i + 1 < text.size() && IsIdentStart(text[i + 1])) {
				// :role:`target` (c:func, doc, ref...)
				auto j = i + 1;
				while (j < text.size() && (IsIdentChar(text[j]) || text[j] == ':' || text[j] == '-'))
					j++;
				if (j < text.size() && text[j] == '`' && text[j - 1] == ':') {
					auto end = text.find('`', j + 1);
					if (end != std::string_view::npos) {
						Fill(styles, offset + i, offset + j, RstStyle::Role);
						Fill(styles, offset + j, offset + end + 1, RstStyle::RoleTarget);
						i = end + 1;
						continue;
					}
				}
			}
			if (rest[0] == '`') {
				auto end = text.find('`', i + 1);
				if (end != std::string_view::npos) {
					auto stop = end + 1;
					if (stop < text.size() && text[stop] == '_')
						stop++;
					if (stop < text.size() && text[stop] == '_')
						stop++;
					Fill(styles, offset + i, offset + stop, stop > end + 1 ? RstStyle::Link : RstStyle::Literal);
					i = stop;
					continue;
				}
			}
			if (rest.starts_with("**")) {
				auto end = text.find("**", i + 2);
				if (end != std::string_view::npos && end > i + 2) {
					Fill(styles, offset + i, offset + end + 2, RstStyle::Strong);
					i = end + 2;
					continue;
				}
			}
			if (rest[0] == '*' && i + 1 < text.size() && text[i + 1] != ' ' && text[i + 1] != '*' && (i == 0 || !IsIdentChar(text[i - 1]))) {
				auto end = text.find('*', i + 1);
				if (end != std::string_view::npos && end > i + 1 && text[end - 1] != ' ') {
					Fill(styles, offset + i, offset + end + 1, RstStyle::Emphasis);
					i = end + 1;
					continue;
				}
			}
			if (rest.starts_with("http://") || rest.starts_with("https://")) {
				auto end = text.find_first_of(" \t>)", i);
				end = end == std::string_view::npos ? text.size() : end;
				Fill(styles, offset + i, offset + end, RstStyle::Link);
				i = end;
				continue;
			}
			i++;
		}
	}

	bool IsPathStart(std::string_view s) {
		static constexpr std::string_view tops[] = { "Documentation/", "include/", "kernel/", "drivers/", "arch/", "mm/", "fs/",
			"net/", "tools/", "scripts/", "lib/", "block/", "sound/", "security/", "samples/", "init/", "ipc/", "virt/",
			"crypto/", "rust/", "usr/", "io_uring/", "certs/" };
		return std::ranges::any_of(tops, [&](auto top) { return s.starts_with(top); });
	}

	bool IsPathChar(char c) {
		return IsIdentChar(c) || c == '/' || c == '.' || c == '-' || c == '+' || c == ',';
	}
}

std::vector<RstStyle> StyleRst(std::string_view text) {
	std::vector<RstStyle> styles(text.size(), RstStyle::Default);
	auto lines = SplitLines(text);
	std::vector<bool> heading(lines.size(), false);
	for (auto const& h : FindHeadings(lines)) {
		Fill(styles, lines[h.Title].Offset, lines[h.Title].Offset + lines[h.Title].Text.size(), RstStyle::Heading);
		Fill(styles, lines[h.Under].Offset, lines[h.Under].Offset + lines[h.Under].Text.size(), RstStyle::Adornment);
		heading[h.Title] = heading[h.Under] = true;
		if (h.Over) {
			Fill(styles, lines[h.Title - 1].Offset, lines[h.Title - 1].Offset + lines[h.Title - 1].Text.size(), RstStyle::Adornment);
			heading[h.Title - 1] = true;
		}
	}

	enum class Block { None, Literal, Comment };
	auto block = Block::None;
	size_t blockIndent = 0;
	bool literalNext = false;       // the paragraph ended with :: (or a code directive): an indented block follows
	size_t literalIndent = 0;
	for (size_t n = 0; n < lines.size(); n++) {
		auto const& line = lines[n];
		auto text = line.Text;
		if (heading[n])
			continue;
		auto indent = Indent(text);
		if (block != Block::None) {
			if (IsBlank(text))
				continue;
			if (indent > blockIndent) {
				Fill(styles, line.Offset, line.Offset + text.size(), block == Block::Literal ? RstStyle::Literal : RstStyle::Comment);
				continue;
			}
			block = Block::None;
		}
		if (IsBlank(text))
			continue;
		if (literalNext && indent > literalIndent) {
			// a literal block's first line; a directive's :options: aren't
			if (text.substr(indent).starts_with(':')) {
				StyleInline(text, line.Offset, styles);
				continue;
			}
			block = Block::Literal;
			blockIndent = literalIndent;
			literalNext = false;
			Fill(styles, line.Offset, line.Offset + text.size(), RstStyle::Literal);
			continue;
		}
		literalNext = false;

		auto body = text.substr(indent);
		if (body.starts_with("..") && (body.size() == 2 || body[2] == ' ')) {
			auto directive = body.find("::");
			if (body.starts_with(".. _")) {
				Fill(styles, line.Offset, line.Offset + text.size(), RstStyle::Link);
			}
			else if (directive != std::string_view::npos && body.find_first_of(" ", 3) >= directive) {
				Fill(styles, line.Offset + indent, line.Offset + indent + directive + 2, RstStyle::Directive);
				StyleInline(text.substr(indent + directive + 2), line.Offset + indent + directive + 2, styles);
				auto name = body.substr(3, directive - 3);
				if (name == "code-block" || name == "code" || name == "highlight" || name == "literalinclude" || name == "parsed-literal") {
					literalNext = name != "literalinclude";
					literalIndent = indent;
				}
			}
			else {
				// a comment: this line and the indented ones under it
				Fill(styles, line.Offset, line.Offset + text.size(), RstStyle::Comment);
				block = Block::Comment;
				blockIndent = indent;
			}
			continue;
		}
		StyleInline(text, line.Offset, styles);
		if (TrimRight(text).ends_with("::")) {
			literalNext = true;
			literalIndent = indent;
		}
	}
	return styles;
}

std::vector<SymbolDef> RstHeadings(std::string_view text) {
	auto lines = SplitLines(text);
	auto headings = FindHeadings(lines);
	// levels by the order the adornment styles first appear (an overlined = is another style than a plain =)
	std::vector<std::pair<char, bool>> styles;
	std::vector<SymbolDef> defs;
	for (auto const& h : headings) {
		auto key = std::make_pair(h.Mark, h.Over);
		auto it = std::ranges::find(styles, key);
		if (it == styles.end()) {
			styles.push_back(key);
			it = styles.end() - 1;
		}
		auto level = static_cast<uint32_t>(it - styles.begin());
		auto title = std::string(TrimRight(lines[h.Title].Text));
		defs.push_back({ title, SymbolKind::Heading, static_cast<uint32_t>(h.Title), level, static_cast<uint32_t>(lines.size() - 1), {} });
	}
	// a section ends before the next heading of its level or above
	for (size_t i = 0; i < defs.size(); i++) {
		for (auto j = i + 1; j < defs.size(); j++) {
			if (defs[j].Column <= defs[i].Column) {
				auto next = headings[j].Over ? headings[j].Title - 1 : headings[j].Title;
				defs[i].EndLine = static_cast<uint32_t>(next > 0 ? next - 1 : 0);
				break;
			}
		}
	}
	return defs;
}

std::string RstLabelKey(std::string_view label) {
	std::string key;
	bool space = false;
	for (char c : label) {
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
			space = !key.empty();
			continue;
		}
		if (space)
			key += ' ';
		space = false;
		key += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return key;
}

std::vector<SymbolDef> RstLabels(std::string_view text) {
	// .. _label:  (not the anonymous .. __:)
	std::vector<SymbolDef> labels;
	auto lines = SplitLines(text);
	for (uint32_t n = 0; n < lines.size(); n++) {
		auto line = lines[n].Text;
		auto start = line.find_first_not_of(" \t");
		if (start == std::string_view::npos || !line.substr(start).starts_with(".. _") || line.substr(start).starts_with(".. __"))
			continue;
		auto nameStart = start + 4;
		auto colon = line.find(':', nameStart);
		if (colon == std::string_view::npos || colon == nameStart)
			continue;
		auto label = line.substr(nameStart, colon - nameStart);
		if (label.starts_with('`') && label.ends_with('`') && label.size() > 2)
			label = label.substr(1, label.size() - 2);
		labels.push_back({ "ref:" + RstLabelKey(label), SymbolKind::Label, n, static_cast<uint32_t>(nameStart), n, {} });
	}
	return labels;
}

std::optional<RstReference> RstReferenceAt(std::string_view line, size_t column) {
	if (column >= line.size())
		return std::nullopt;

	// :role:`target`
	for (size_t i = line.find(':'); i != std::string_view::npos; i = line.find(':', i + 1)) {
		auto j = i + 1;
		while (j < line.size() && (IsIdentChar(line[j]) || line[j] == ':' || line[j] == '-'))
			j++;
		if (j >= line.size() || line[j] != '`' || line[j - 1] != ':' || j - i < 3)
			continue;
		auto end = line.find('`', j + 1);
		if (end == std::string_view::npos)
			break;
		if (column < i || column > end) {
			i = end;
			continue;
		}
		auto role = line.substr(i + 1, j - i - 2);
		auto target = line.substr(j + 1, end - j - 1);
		// "text <target>", ~name, !name, name()
		if (auto open = target.rfind('<'); open != std::string_view::npos && target.ends_with('>'))
			target = target.substr(open + 1, target.size() - open - 2);
		while (!target.empty() && (target.front() == '~' || target.front() == '!' || target.front() == ' '))
			target.remove_prefix(1);
		if (target.ends_with("()"))
			target.remove_suffix(2);
		if (role == "doc")
			return RstReference{ RstReference::Kind::Document, std::string(target), j + 1, end };
		if (role == "ref" && !target.empty())
			return RstReference{ RstReference::Kind::Label, RstLabelKey(target), j + 1, end };
		if (!role.starts_with("c:") || target.empty())
			return std::nullopt;
		for (auto tag : { "struct ", "union ", "enum " }) {
			if (target.starts_with(tag))
				return RstReference{ RstReference::Kind::Tag, std::string(target.substr(strlen(tag))), j + 1, end };
		}
		if (role == "c:member") {
			// struct.member or struct->member: the member
			auto dot = target.find_last_of(".>");
			if (dot != std::string_view::npos)
				target = target.substr(dot + 1);
		}
		// :c:type: names a type (a struct's tag, or a typedef): the lookup leaves out variables of that name
		bool type = role == "c:type" || role == "c:struct" || role == "c:union" || role == "c:enum";
		return RstReference{ type ? RstReference::Kind::Tag : RstReference::Kind::Symbol,
			std::string(target), j + 1, end };
	}

	// .. kernel-doc:: path, .. include:: path
	auto first = line.find_first_not_of(" \t");
	if (first != std::string_view::npos) {
		auto body = line.substr(first);
		for (auto [directive, kind] : { std::pair{ ".. kernel-doc::", RstReference::Kind::Path }, std::pair{ ".. include::", RstReference::Kind::Document },
			std::pair{ ".. literalinclude::", RstReference::Kind::Document } }) {
			if (!body.starts_with(directive))
				continue;
			auto start = line.find_first_not_of(" \t", first + strlen(directive));
			if (start == std::string_view::npos)
				return std::nullopt;
			auto end = line.find_first_of(" \t", start);
			end = end == std::string_view::npos ? line.size() : end;
			if (column < start || column >= end)
				return std::nullopt;
			return RstReference{ kind, std::string(line.substr(start, end - start)), start, end };
		}
	}

	// a path in the text: Documentation/..., include/linux/...
	if (IsPathChar(line[column])) {
		auto start = column, end = column;
		while (start > 0 && IsPathChar(line[start - 1]))
			start--;
		while (end < line.size() && IsPathChar(line[end]))
			end++;
		auto token = line.substr(start, end - start);
		while (!token.empty() && (token.back() == '.' || token.back() == ',')) {
			token.remove_suffix(1);
			end--;
		}
		if (token.find('/') != std::string_view::npos && IsPathStart(token) && column < end)
			return RstReference{ RstReference::Kind::Path, std::string(token), start, end };
	}

	// foo() and struct foo, which the docs build links by itself
	if (!IsIdentChar(line[column]))
		return std::nullopt;
	auto start = column, end = column;
	while (start > 0 && IsIdentChar(line[start - 1]))
		start--;
	while (end < line.size() && IsIdentChar(line[end]))
		end++;
	auto word = line.substr(start, end - start);
	if (word.empty() || !IsIdentStart(word[0]))
		return std::nullopt;
	if (line.substr(end).starts_with("()"))
		return RstReference{ RstReference::Kind::Symbol, std::string(word), start, end };
	auto before = line.substr(0, start);
	while (!before.empty() && before.back() == ' ')
		before.remove_suffix(1);
	for (auto tag : { "struct", "union", "enum" }) {
		if (before.ends_with(tag) && (before.size() == strlen(tag) || !IsIdentChar(before[before.size() - strlen(tag) - 1])))
			return RstReference{ RstReference::Kind::Tag, std::string(word), start, end };
	}
	if (before.ends_with("typedef"))
		return RstReference{ RstReference::Kind::Symbol, std::string(word), start, end };
	return std::nullopt;
}
