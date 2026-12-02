#include "pch.h"
#include "MemberUses.h"
#include "CodeText.h"
#include "Resolver.h"

namespace {
	// line starts in a text, for offset -> line and column
	class LineIndex {
	public:
		explicit LineIndex(std::string_view text) {
			m_Starts.push_back(0);
			for (size_t i = 0; i < text.size(); i++)
				if (text[i] == '\n')
					m_Starts.push_back(i + 1);
		}
		uint32_t Line(size_t offset) const {
			return static_cast<uint32_t>(std::ranges::upper_bound(m_Starts, offset) - m_Starts.begin() - 1);
		}
		uint32_t Column(size_t offset) const {
			return static_cast<uint32_t>(offset - m_Starts[Line(offset)]);
		}
		size_t Start(uint32_t line) const {
			return line < m_Starts.size() ? m_Starts[line] : m_Starts.back();
		}
	private:
		std::vector<size_t> m_Starts;
	};

	SymbolDef const* Enclosing(std::vector<SymbolDef> const& definitions, uint32_t line) {
		SymbolDef const* container = nullptr;
		for (auto const& d : definitions) {
			if ((d.Kind == SymbolKind::Function || d.Kind == SymbolKind::Macro) && d.Line <= line && line <= d.EndLine &&
				(!container || d.Line >= container->Line))
				container = &d;
		}
		return container;
	}

	std::string LineText(std::string_view source, LineIndex const& lines, uint32_t line) {
		auto start = lines.Start(line);
		auto end = source.find('\n', start);
		auto text = source.substr(start, (end == std::string_view::npos ? source.size() : end) - start);
		if (!text.empty() && text.back() == '\r')
			text.remove_suffix(1);
		return std::string(text.substr(0, 512));
	}

	// a stored value: [&]name followed by end (one of ends), from offset i; "" when it's an expression
	std::string_view StoredName(std::string_view text, size_t i, std::string_view ends) {
		while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n' || text[i] == '&'))
			i++;
		auto start = i;
		while (i < text.size() && IsIdentChar(text[i]))
			i++;
		auto name = text.substr(start, i - start);
		if (name.empty() || !IsIdentStart(name[0]) || IsCKeyword(name))
			return {};
		auto end = text.find_first_not_of(" \t\r\n", i);
		if (end == std::string_view::npos || ends.find(text[end]) == std::string_view::npos)
			return {};
		return name;
	}

	// designated initializers: struct TYPE [qualifiers] object[[...]] = { ... .member = value ... }
	struct Initializer {
		std::string_view Struct, Object, Member, Value;
		size_t MemberOffset;
	};
	template<typename F>
	void ScanInitializers(std::string_view text, std::string_view member, F&& onMember) {
		auto identifierAt = [&](size_t& i) {
			while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n'))
				i++;
			auto start = i;
			if (i < text.size() && IsIdentStart(text[i])) {
				while (i < text.size() && IsIdentChar(text[i]))
					i++;
			}
			return text.substr(start, i - start);
		};
		for (size_t at = text.find("struct"); at != std::string_view::npos; at = text.find("struct", at + 6)) {
			if ((at > 0 && IsIdentChar(text[at - 1])) || (at + 6 < text.size() && IsIdentChar(text[at + 6])))
				continue;
			size_t i = at + 6;
			auto type = identifierAt(i);
			if (type.empty())
				continue;
			// the words up to '=': qualifiers and annotations, then the object's name (the last one), maybe [] for an array
			std::string_view object;
			while (true) {
				auto word = identifierAt(i);
				if (!word.empty()) {
					object = word;
					continue;
				}
				if (i < text.size() && text[i] == '[') {
					auto close = text.find(']', i);
					if (close == std::string_view::npos)
						break;
					i = close + 1;
					continue;
				}
				break;
			}
			if (object.empty() || i >= text.size() || text[i] != '=')
				continue;
			auto open = text.find_first_not_of(" \t\r\n", i + 1);
			if (open == std::string_view::npos || text[open] != '{')
				continue;
			int depth = 0;
			size_t close = open;
			for (; close < text.size(); close++) {
				if (text[close] == '{')
					depth++;
				else if (text[close] == '}' && --depth == 0)
					break;
			}
			// .member = value, the '.' after { , or the start of a line
			for (size_t dot = text.find('.', open); dot != std::string_view::npos && dot < close; dot = text.find('.', dot + 1)) {
				auto before = text.find_last_not_of(" \t\r\n", dot - 1);
				if (before == std::string_view::npos || (text[before] != '{' && text[before] != ','))
					continue;
				size_t j = dot + 1;
				auto start = j;
				while (j < close && IsIdentChar(text[j]))
					j++;
				auto name = text.substr(start, j - start);
				if (name.empty() || !IsIdentStart(name[0]) || (!member.empty() && name != member))
					continue;
				while (j < close && (text[j] == ' ' || text[j] == '\t'))
					j++;
				if (j >= close || text[j] != '=' || (j + 1 < close && text[j + 1] == '='))
					continue;
				onMember(Initializer{ type, object, name, StoredName(text.substr(0, close + 1), j + 1, ",}"), start });
			}
			at = close;
		}
	}

	MemberUse MakeUse(MemberUseKind kind, std::string_view member, std::string const& path, size_t offset, std::string_view source,
		LineIndex const& lines, std::vector<SymbolDef> const& definitions) {
		MemberUse use;
		use.Kind = kind;
		use.Member = member;
		use.Path = path;
		use.Line = lines.Line(offset);
		use.Column = lines.Column(offset);
		use.Text = LineText(source, lines, use.Line);
		if (auto function = Enclosing(definitions, use.Line)) {
			use.Function = function->Name;
			use.FunctionKind = function->Kind;
			use.FunctionLine = function->Line;
			use.FunctionColumn = function->Column;
		}
		return use;
	}

	// x->a->member: the chain, the text as written, and the root's type if the function declares it
	void SetChain(MemberUse& use, AccessChain chain, size_t end, std::string_view source, LineIndex const& lines,
		std::vector<SymbolDef> const& definitions) {
		use.Object = std::string(source.substr(chain.Start, end - chain.Start));
		std::erase_if(use.Object, [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
		if (chain.Names.size() >= 2) {
			if (auto function = Enclosing(definitions, use.Line)) {
				auto from = lines.Start(function->Line);
				auto text = source.substr(from);
				if (auto declaration = FindDeclaration(text, chain.Names.front(), chain.Start - from))
					use.RootType = TypeFromDeclaration(DeclarationPrefix(text, *declaration));
			}
		}
		use.Chain = std::move(chain.Names);
	}
}

std::vector<MemberUse> FindMemberUsesInText(std::string_view source, std::string const& path, std::string_view member,
	std::vector<SymbolDef> const& definitions) {
	std::vector<MemberUse> uses;
	if (member.empty())
		return uses;
	auto blanked = BlankCommentsAndStrings(source);
	std::string_view text = blanked;
	LineIndex lines(text);

	std::vector<size_t> initialized;
	ScanInitializers(text, member, [&](Initializer const& in) {
		auto use = MakeUse(MemberUseKind::Initializer, member, path, in.MemberOffset, source, lines, definitions);
		use.Struct = in.Struct;
		use.Object = in.Object;
		use.Value = in.Value;
		uses.push_back(std::move(use));
		initialized.push_back(in.MemberOffset);
		});

	for (size_t i = text.find(member); i != std::string_view::npos; i = text.find(member, i + member.size())) {
		auto end = i + member.size();
		if ((i > 0 && IsIdentChar(text[i - 1])) || (end < text.size() && IsIdentChar(text[end])))
			continue;
		if (!IsMemberAccess(text, i) || std::ranges::find(initialized, i) != initialized.end())
			continue;
		auto next = text.find_first_not_of(" \t\r\n", end);
		auto kind = MemberUseKind::Access;
		std::string_view value;
		if (next != std::string_view::npos && text[next] == '(')
			kind = MemberUseKind::Call;
		else if (next != std::string_view::npos && text[next] == '=' && (next + 1 >= text.size() || text[next + 1] != '=')) {
			kind = MemberUseKind::Store;
			value = StoredName(text, next + 1, ";");
		}
		auto use = MakeUse(kind, member, path, i, source, lines, definitions);
		use.Value = value;
		if (auto chain = AccessChainAt(text, i, member.size()))
			SetChain(use, std::move(*chain), end, source, lines, definitions);
		else
			use.Chain = { std::string(member) };   // on something that isn't a name: its type isn't known
		uses.push_back(std::move(use));
	}
	std::ranges::sort(uses, {}, [](MemberUse const& u) { return std::pair(u.Line, u.Column); });
	return uses;
}

std::vector<MemberUse> FindFunctionStoresInText(std::string_view source, std::string const& path, std::string_view function,
	std::vector<SymbolDef> const& definitions) {
	std::vector<MemberUse> uses;
	if (function.empty())
		return uses;
	auto blanked = BlankCommentsAndStrings(source);
	std::string_view text = blanked;
	LineIndex lines(text);

	ScanInitializers(text, {}, [&](Initializer const& in) {
		if (in.Value != function)
			return;
		auto use = MakeUse(MemberUseKind::Initializer, in.Member, path, in.MemberOffset, source, lines, definitions);
		use.Struct = in.Struct;
		use.Object = in.Object;
		use.Value = in.Value;
		uses.push_back(std::move(use));
		});

	// x->member = [&]function;
	for (size_t i = text.find(function); i != std::string_view::npos; i = text.find(function, i + function.size())) {
		auto end = i + function.size();
		if ((i > 0 && IsIdentChar(text[i - 1])) || (end < text.size() && IsIdentChar(text[end])))
			continue;
		auto after = text.find_first_not_of(" \t\r\n", end);
		if (after == std::string_view::npos || text[after] != ';')
			continue;
		auto p = text.find_last_not_of(" \t\r\n", i == 0 ? 0 : i - 1);
		if (p != std::string_view::npos && text[p] == '&')
			p = p == 0 ? std::string_view::npos : text.find_last_not_of(" \t\r\n", p - 1);
		if (p == std::string_view::npos || p == 0 || text[p] != '=' || std::string_view("=!<>+-*/%&|^").find(text[p - 1]) != std::string_view::npos)
			continue;
		auto memberEnd = text.find_last_not_of(" \t\r\n", p - 1);
		if (memberEnd == std::string_view::npos || !IsIdentChar(text[memberEnd]))
			continue;
		auto memberStart = memberEnd + 1;
		while (memberStart > 0 && IsIdentChar(text[memberStart - 1]))
			memberStart--;
		auto chain = AccessChainAt(text, memberStart, memberEnd + 1 - memberStart);
		if (!chain)
			continue;
		auto member = text.substr(memberStart, memberEnd + 1 - memberStart);
		auto use = MakeUse(MemberUseKind::Store, member, path, memberStart, source, lines, definitions);
		use.Value = function;
		SetChain(use, std::move(*chain), memberEnd + 1, source, lines, definitions);
		uses.push_back(std::move(use));
	}
	std::ranges::sort(uses, {}, [](MemberUse const& u) { return std::pair(u.Line, u.Column); });
	return uses;
}

//
// MemberResolver
//

MemberResolver::MemberResolver(SymbolDb& db, std::string version, std::vector<SourceFile> const& files,
	std::unique_ptr<IContentReader> reader, std::string arch)
	: m_Db(db), m_Version(std::move(version)), m_Arch(std::move(arch)), m_Reader(std::move(reader)) {
	for (auto const& file : files)
		m_Files.emplace(file.Path, file);
}

std::vector<DefinitionLocation> const& MemberResolver::Definitions(std::string const& name) {
	auto it = m_Definitions.find(name);
	if (it == m_Definitions.end())
		it = m_Definitions.emplace(name, m_Db.FindDefinitions(m_Version, name)).first;
	return it->second;
}

MemberResolver::FileText const* MemberResolver::File(std::string const& path) {
	auto it = m_Texts.find(path);
	if (it != m_Texts.end())
		return it->second.get();
	std::unique_ptr<FileText> file;
	if (auto source = m_Files.find(path); source != m_Files.end() && m_Reader) {
		if (auto text = m_Reader->Read(source->second)) {
			file = std::make_unique<FileText>();
			file->Text = std::move(*text);
			std::string_view all = file->Text;
			size_t start = 0;
			while (start <= all.size()) {
				auto end = all.find('\n', start);
				auto line = all.substr(start, (end == std::string_view::npos ? all.size() : end) - start);
				if (!line.empty() && line.back() == '\r')
					line.remove_suffix(1);
				file->Lines.push_back(line);
				if (end == std::string_view::npos)
					break;
				start = end + 1;
			}
		}
	}
	return m_Texts.emplace(path, std::move(file)).first->second.get();
}

std::string MemberResolver::TextBeforeName(DefinitionLocation const& d) {
	auto file = File(d.Path);
	if (!file || d.Line >= file->Lines.size())
		return {};
	auto line = file->Lines[d.Line];
	auto before = std::string(line.substr(0, std::min<size_t>(d.Column, line.size())));
	if (before.find_first_not_of(" \t\r") == std::string::npos && d.Line > 0)
		before = std::string(file->Lines[d.Line - 1]) + " ";
	return before;
}

std::vector<DefinitionLocation> const& MemberResolver::Containers(TypeName const& type, int depth) {
	auto key = (type.Tag ? "s:" : "t:") + type.Name;
	if (auto it = m_Containers.find(key); it != m_Containers.end())
		return it->second;
	std::vector<DefinitionLocation> containers;
	if (depth <= 4) {
		LookupContext context{ type.Name, {}, type.Tag ? LookupHint::Tag : LookupHint::None, m_Arch };
		for (auto const& ranked : RankDefinitions(Definitions(type.Name), context)) {
			auto const& d = ranked.Location;
			if (d.Kind == SymbolKind::Struct || d.Kind == SymbolKind::Union) {
				containers.push_back(d);
				continue;
			}
			if (type.Tag || d.Kind != SymbolKind::Typedef)
				continue;
			// a typedef: what it names, from its "typedef" line (above the alias when the struct is spelled out)
			auto file = File(d.Path);
			if (!file || d.Line >= file->Lines.size())
				continue;
			auto start = d.Line;
			while (start > 0 && d.Line - start < 400 && file->Lines[start].find("typedef") == std::string_view::npos)
				start--;
			auto target = TypedefTarget(file->Lines[start]);
			if (!target) {
				auto anonymous = d;     // typedef struct { ... } name: the members are between the two
				anonymous.Line = start;
				anonymous.EndLine = d.Line;
				containers.push_back(anonymous);
			}
			else if (target->Name != type.Name) {
				auto const& more = Containers(*target, depth + 1);
				containers.insert(containers.end(), more.begin(), more.end());
			}
		}
	}
	return m_Containers[key] = std::move(containers);
}

std::optional<DefinitionLocation> MemberResolver::MemberOf(TypeName const& type, std::string const& member) {
	auto key = (type.Tag ? "s:" : "t:") + type.Name + "." + member;
	if (auto it = m_Members.find(key); it != m_Members.end())
		return it->second;
	std::optional<DefinitionLocation> found;
	auto const& containers = Containers(type);
	if (!containers.empty()) {
		auto const& defs = Definitions(member);
		for (auto const& container : containers) {
			auto it = std::ranges::find_if(defs, [&](DefinitionLocation const& d) {
				return d.Kind == SymbolKind::Member && d.Path == container.Path && d.Line >= container.Line && d.Line <= container.EndLine;
				});
			if (it != defs.end()) {
				found = *it;
				if (found->Scope.empty())
					found->Scope = container.Name;
				break;
			}
		}
	}
	return m_Members[key] = found;
}

std::optional<TypeName> MemberResolver::GlobalType(std::string const& name) {
	if (name == "current")
		return TypeName{ "task_struct", true };     // get_current(), in every architecture
	if (auto it = m_Globals.find(name); it != m_Globals.end())
		return it->second;
	std::optional<TypeName> type;
	LookupContext context{ name, {}, LookupHint::None, m_Arch };
	for (auto const& ranked : RankDefinitions(Definitions(name), context)) {
		auto const& d = ranked.Location;
		if (d.Kind != SymbolKind::Variable && d.Kind != SymbolKind::Declaration)
			continue;
		// not a function's prototype (the name followed by '(')
		if (auto file = File(d.Path); file && d.Line < file->Lines.size()) {
			auto line = file->Lines[d.Line];
			auto after = line.substr(std::min<size_t>(d.Column + name.size(), line.size()));
			auto next = after.find_first_not_of(" \t");
			if (next != std::string_view::npos && after[next] == '(')
				continue;
		}
		if ((type = TypeFromDeclaration(TextBeforeName(d))))
			break;
	}
	return m_Globals[name] = type;
}

std::optional<DefinitionLocation> MemberResolver::ResolveChain(std::vector<std::string> const& chain, std::optional<TypeName> rootType) {
	if (chain.size() < 2)
		return std::nullopt;
	auto type = rootType ? rootType : GlobalType(chain.front());
	for (size_t i = 1; type && i < chain.size(); i++) {
		auto member = MemberOf(*type, chain[i]);
		if (!member || i + 1 == chain.size())
			return member;
		type = TypeFromDeclaration(TextBeforeName(*member));
	}
	return std::nullopt;
}

std::optional<DefinitionLocation> MemberResolver::Resolve(MemberUse const& use) {
	if (use.Kind == MemberUseKind::Initializer)
		return MemberOf(TypeName{ use.Struct, true }, use.Member);
	return ResolveChain(use.Chain, use.RootType);
}
