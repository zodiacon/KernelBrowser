#include "pch.h"
#include "MemberUses.h"
#include "KernelMacros.h"
#include "Kconfig.h"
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
		use.Line = use.CallLine = lines.Line(offset);
		use.Column = use.CallColumn = lines.Column(offset);
		use.Text = LineText(source, lines, use.Line);
		if (auto function = Enclosing(definitions, use.Line)) {
			use.Function = function->Name;
			use.FunctionKind = function->Kind;
			use.FunctionLine = function->Line;
			use.FunctionColumn = function->Column;
		}
		return use;
	}

	// a parameter's or local's type, declared in the function before offset
	std::optional<TypeName> LocalType(std::string_view source, LineIndex const& lines, SymbolDef const* function,
		std::string_view name, size_t offset) {
		if (!function || name.empty())
			return std::nullopt;
		auto from = lines.Start(function->Line);
		if (from > offset)
			return std::nullopt;
		auto text = source.substr(from);
		if (auto declaration = FindDeclaration(text, name, offset - from))
			return TypeFromDeclaration(DeclarationPrefix(text, *declaration));
		return std::nullopt;
	}

	// x->a->member: the chain, the text as written, and the root's type when the text tells (a declaration in the
	// function, a cast, container_of()); a call's result is left to the resolver
	void SetChain(MemberUse& use, AccessChain chain, size_t end, std::string_view source, LineIndex const& lines,
		std::vector<SymbolDef> const& definitions) {
		use.Object = std::string(source.substr(chain.Start, end - chain.Start));
		std::erase_if(use.Object, [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
		auto function = Enclosing(definitions, use.Line);
		if (chain.CastType)
			use.RootType = chain.CastType;
		else if (chain.RootIsCall) {
			if (auto type = ContainerType(chain.Names.front(), chain.RootArguments))
				use.RootType = type;
			else if (ReturnsFirstArgumentType(chain.Names.front())) {
				// list_next_entry(pos, member): pos's type
				auto parts = SplitArguments(chain.RootArguments);
				if (!parts.empty() && !parts[0].empty() && IsIdentStart(parts[0][0])) {
					chain.Names.front() = parts[0];
					use.RootType = LocalType(source, lines, function, parts[0], chain.Start);
				}
			}
			else {
				use.RootIsCall = true;
				for (auto argument : SplitArguments(chain.RootArguments)) {
					std::string_view name = argument;
					while (!name.empty() && (name.front() == '&' || name.front() == '*' || name.front() == '(' || name.front() == ' '))
						name.remove_prefix(1);
					while (!name.empty() && (name.back() == ')' || name.back() == ' '))
						name.remove_suffix(1);
					if (name.empty() || !IsIdentStart(name.front()) || !std::ranges::all_of(name, IsIdentChar))
						continue;
					if (auto type = LocalType(source, lines, function, name, chain.Start))
						use.ArgumentTypes.emplace_back(std::string(name), *type);
				}
				use.RootArguments = std::move(chain.RootArguments);
			}
		}
		else if (chain.Names.size() >= 2)
			use.RootType = LocalType(source, lines, function, chain.Names.front(), chain.Start);
		use.Chain = std::move(chain.Names);
	}

	// fn = x->member; ... fn(...): the call of the local the member is copied to, in the same function
	std::optional<size_t> CallThroughLocal(std::string_view text, size_t accessStart, size_t accessEnd, LineIndex const& lines,
		SymbolDef const* function) {
		if (!function)
			return std::nullopt;
		auto after = text.find_first_not_of(" \t\r\n", accessEnd);
		if (after == std::string_view::npos || text[after] != ';')
			return std::nullopt;
		auto p = text.find_last_not_of(" \t\r\n", accessStart == 0 ? 0 : accessStart - 1);
		if (p == std::string_view::npos || p == 0 || text[p] != '=' || std::string_view("=!<>+-*/%&|^").find(text[p - 1]) != std::string_view::npos)
			return std::nullopt;
		auto localEnd = text.find_last_not_of(" \t\r\n", p - 1);
		if (localEnd == std::string_view::npos || !IsIdentChar(text[localEnd]))
			return std::nullopt;
		auto localStart = localEnd + 1;
		while (localStart > 0 && IsIdentChar(text[localStart - 1]))
			localStart--;
		if (IsMemberAccess(text, localStart) || !IsIdentStart(text[localStart]))
			return std::nullopt;     // stored in another member, not a local
		auto local = text.substr(localStart, localEnd + 1 - localStart);
		auto end = std::min(text.size(), lines.Start(function->EndLine + 1));
		for (auto i = text.find(local, after); i != std::string_view::npos && i < end; i = text.find(local, i + local.size())) {
			auto e = i + local.size();
			if ((i > 0 && IsIdentChar(text[i - 1])) || (e < text.size() && IsIdentChar(text[e])) || IsMemberAccess(text, i))
				continue;
			auto next = text.find_first_not_of(" \t\r\n", e);
			if (next != std::string_view::npos && text[next] == '(')
				return i;
		}
		return std::nullopt;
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
		auto chain = AccessChainAt(text, i, member.size());
		auto accessStart = chain ? chain->Start : i;
		if (chain)
			SetChain(use, std::move(*chain), end, source, lines, definitions);
		else
			use.Chain = { std::string(member) };   // on something that isn't a name: its type isn't known
		if (kind == MemberUseKind::Access) {
			if (auto call = CallThroughLocal(text, accessStart, end, lines, Enclosing(definitions, use.Line))) {
				use.Kind = MemberUseKind::Call;
				use.CallLine = lines.Line(*call);
				use.CallColumn = lines.Column(*call);
			}
		}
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

MemberResolver::MemberResolver(SymbolDb& db, std::string version, ReadFile readFile, std::string arch)
	: m_Db(db), m_Version(std::move(version)), m_Arch(std::move(arch)), m_ReadFile(std::move(readFile)) {
}

void MemberResolver::TrimCaches() {
	if (m_Texts.size() > 200)
		m_Texts.clear();
	if (m_Definitions.size() > 20000)
		m_Definitions.clear();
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
	std::optional<std::string> text;
	if (m_ReadFile)
		text = m_ReadFile(path);
	else if (auto source = m_Files.find(path); source != m_Files.end() && m_Reader)
		text = m_Reader->Read(source->second);
	{
		if (text) {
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
	// too deep (typedefs of typedefs): none, but not kept, or the type would stay unknown when asked directly
	if (depth > 4) {
		static std::vector<DefinitionLocation> const none;
		return none;
	}
	{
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
			if (file->Lines[d.Line].find(d.Name) == std::string_view::npos) {
				containers.push_back(d);    // a macro's: Layout reads its expansion
				continue;
			}
			auto start = d.Line;
			while (start > 0 && d.Line - start < 400 && file->Lines[start].find("typedef") == std::string_view::npos)
				start--;
			auto target = TypedefTarget(file->Lines[start]);
			if (!target) {
				// typedef struct { ... } name: the members are between the two (a typedef of a type that isn't a
				// struct, typedef u64 pgprotval_t, has no brace: none, or the next line's struct would be taken)
				bool brace = false;
				for (auto i = start; i <= d.Line && !brace; i++)
					brace = file->Lines[i].find('{') != std::string_view::npos;
				if (!brace)
					continue;
				auto anonymous = d;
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

std::optional<TypeName> MemberResolver::GlobalType(std::string const& name, int depth) {
	if (name == "current")
		return TypeName{ "task_struct", true };     // get_current(), in every architecture
	if (auto it = m_Globals.find(name); it != m_Globals.end())
		return it->second;
	if (depth > 3)
		return std::nullopt;
	m_Globals[name] = std::nullopt;     // while it's worked out: a macro naming itself
	std::optional<TypeName> type;
	LookupContext context{ name, {}, LookupHint::None, m_Arch };
	for (auto const& ranked : RankDefinitions(Definitions(name), context)) {
		auto const& d = ranked.Location;
		if (d.Kind == SymbolKind::Macro) {
			if ((type = MacroType(d, depth + 1)))
				break;
			continue;
		}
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

std::optional<TypeName> MemberResolver::CallType(std::string const& name, std::string const& arguments, int depth,
	Locals const& locals) {
	auto local = [&](std::string const& n) -> std::optional<TypeName> {
		for (auto const& [argument, type] : locals)
			if (argument == n)
				return type;
		return std::nullopt;
	};
	// container_of(ptr, struct foo, member) and the like name the type; list_next_entry(pos, member) is pos's
	if (auto type = ContainerType(name, arguments))
		return type;
	if (ReturnsFirstArgumentType(name)) {
		auto parts = SplitArguments(arguments);
		if (!parts.empty() && !parts[0].empty() && IsIdentStart(parts[0][0])) {
			if (auto type = local(parts[0]))
				return type;
			return GlobalType(parts[0], depth + 1);
		}
		return std::nullopt;
	}
	if (depth > 3)
		return std::nullopt;
	// a function's return type (kept by name); a macro's expansion with these arguments, else what its body names
	auto key = "()" + name;
	if (auto it = m_Globals.find(key); it != m_Globals.end() && it->second)
		return it->second;
	std::optional<TypeName> type;
	LookupContext context{ name, {}, LookupHint::None, m_Arch };
	for (auto const& ranked : RankDefinitions(Definitions(name), context)) {
		auto const& d = ranked.Location;
		if (d.Kind == SymbolKind::Function || d.Kind == SymbolKind::Declaration) {
			if ((type = TypeFromDeclaration(TextBeforeName(d)))) {
				m_Globals[key] = type;
				break;
			}
		}
		else if (d.Kind == SymbolKind::Macro) {
			if (auto expansion = ExpandMacro(MacroText(d), arguments))
				type = ExpressionType(*expansion, locals, depth + 1);
			if (!type)
				type = MacroType(d, depth + 1);
			if (type)
				break;
		}
	}
	return type;
}

std::string MemberResolver::MacroText(DefinitionLocation const& macro) {
	auto file = File(macro.Path);
	std::string text;
	if (!file)
		return text;
	for (auto i = macro.Line; i < file->Lines.size() && i < macro.Line + 80; i++) {
		text += file->Lines[i];
		text += '\n';
		auto line = file->Lines[i];
		while (!line.empty() && (line.back() == ' ' || line.back() == '\t'))
			line.remove_suffix(1);
		if (line.empty() || line.back() != '\\')
			break;
	}
	return text;
}

std::optional<TypeName> MemberResolver::ExpressionType(std::string_view expression, Locals const& locals, int depth) {
	if (depth > 5)
		return std::nullopt;
	auto blanked = BlankCommentsAndStrings(expression);
	std::string_view e = blanked;
	auto trim = [](std::string_view s) {
		while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r'))
			s.remove_prefix(1);
		while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r' || s.back() == ';'))
			s.remove_suffix(1);
		return s;
	};
	auto matching = [](std::string_view s, size_t open) -> size_t {   // the ')' closing s[open]
		int nesting = 0;
		for (size_t i = open; i < s.size(); i++) {
			if (s[i] == '(')
				nesting++;
			else if (s[i] == ')' && --nesting == 0)
				return i;
		}
		return std::string_view::npos;
	};
	// & and * (the pointer-ness doesn't matter for a member), and parentheses around the whole of it
	for (bool more = true; more;) {
		e = trim(e);
		more = false;
		if (!e.empty() && (e.front() == '&' || e.front() == '*')) {
			e.remove_prefix(1);
			more = true;
		}
		else if (!e.empty() && e.front() == '(' && matching(e, 0) == e.size() - 1) {
			e = e.substr(1, e.size() - 2);
			more = true;
		}
	}
	if (e.empty() || e.starts_with("({"))
		return std::nullopt;   // a statement expression
	// (struct foo *)p: the cast's type (not (p)->x, a chain)
	auto castClose = e.front() == '(' ? matching(e, 0) : std::string_view::npos;
	auto afterCast = castClose == std::string_view::npos ? std::string_view::npos : e.find_first_not_of(" \t", castClose + 1);
	if (afterCast != std::string_view::npos && e[afterCast] != '-' && e[afterCast] != '.') {
		auto cast = e.substr(1, castClose - 1);
		if (cast.find('*') == std::string_view::npos)
			return std::nullopt;
		return TypeFromDeclaration(cast.substr(0, cast.rfind('*')));
	}
	auto local = [&](std::string_view n) -> std::optional<TypeName> {
		for (auto const& [argument, type] : locals)
			if (argument == n)
				return type;
		return std::nullopt;
	};
	// it ends with a call, f(...)
	if (e.back() == ')') {
		auto depthCount = 0;
		size_t open = e.size();
		for (size_t i = e.size(); i-- > 0;) {
			if (e[i] == ')')
				depthCount++;
			else if (e[i] == '(' && --depthCount == 0) {
				open = i;
				break;
			}
		}
		auto nameEnd = open;
		while (nameEnd > 0 && e[nameEnd - 1] == ' ')
			nameEnd--;
		auto nameStart = nameEnd;
		while (nameStart > 0 && IsIdentChar(e[nameStart - 1]))
			nameStart--;
		if (nameStart == nameEnd || IsMemberAccess(e, nameStart))
			return std::nullopt;
		return CallType(std::string(e.substr(nameStart, nameEnd - nameStart)), std::string(e.substr(open + 1, e.size() - open - 2)),
			depth + 1, locals);
	}
	// a name, or a chain of members ending in one
	auto end = e.size();
	auto start = end;
	while (start > 0 && IsIdentChar(e[start - 1]))
		start--;
	if (start == end || !IsIdentStart(e[start]))
		return std::nullopt;
	auto chain = AccessChainAt(e, start, end - start);
	if (!chain) {
		if (start != 0)
			return std::nullopt;   // something else before the name
		auto name = std::string(e.substr(start));
		if (auto type = local(name))
			return type;
		return GlobalType(name, depth + 1);
	}
	std::optional<TypeName> rootType = chain->CastType;
	if (!rootType && chain->RootIsCall)
		rootType = CallType(chain->Names.front(), chain->RootArguments, depth + 1, locals);
	if (!rootType && !chain->RootIsCall)
		rootType = local(chain->Names.front());
	auto member = ResolveChain(chain->Names, rootType, chain->RootIsCall && !rootType, chain->RootArguments, locals);
	if (!member)
		return std::nullopt;
	return TypeFromDeclaration(TextBeforeName(*member));
}

std::optional<TypeName> MemberResolver::MacroType(DefinitionLocation const& macro, int depth) {
	// what a macro's body is made of: #define this_rq() this_cpu_ptr(&runqueues) is runqueues' type,
	// #define to_foo(x) container_of(x, struct foo, node) struct foo
	if (depth > 3)
		return std::nullopt;
	auto file = File(macro.Path);
	if (!file || macro.Line >= file->Lines.size())
		return std::nullopt;
	std::string text;
	for (auto i = macro.Line; i <= std::min<uint32_t>(std::max(macro.EndLine, macro.Line), static_cast<uint32_t>(file->Lines.size() - 1)); i++) {
		auto line = file->Lines[i];
		while (!line.empty() && (line.back() == '\\' || line.back() == ' ' || line.back() == '\t'))
			line.remove_suffix(1);
		text += line;
		text += ' ';
	}
	auto at = text.find(macro.Name, std::min<size_t>(macro.Column, text.size()));
	if (at == std::string::npos)
		return std::nullopt;
	std::string_view body(text);
	body.remove_prefix(at + macro.Name.size());
	std::vector<std::string> parameters;
	if (body.starts_with('(')) {
		auto close = body.find(')');
		if (close == std::string_view::npos)
			return std::nullopt;
		parameters = SplitArguments(body.substr(1, close - 1));
		body.remove_prefix(close + 1);
	}
	struct Name {
		std::string Text;
		bool Call;
		std::string Arguments;
	};
	std::vector<Name> names;
	for (size_t i = 0; i < body.size();) {
		if (!IsIdentStart(body[i]) || (i > 0 && IsIdentChar(body[i - 1]))) {
			i++;
			continue;
		}
		auto start = i;
		while (i < body.size() && IsIdentChar(body[i]))
			i++;
		std::string word(body.substr(start, i - start));
		if (IsCKeyword(word) || std::ranges::find(parameters, word) != parameters.end() || word == macro.Name)
			continue;
		auto next = body.find_first_not_of(" \t", i);
		Name name{ word, next != std::string_view::npos && body[next] == '(', {} };
		if (name.Call) {
			int nesting = 0;
			for (auto j = next; j < body.size(); j++) {
				if (body[j] == '(')
					nesting++;
				else if (body[j] == ')' && --nesting == 0) {
					name.Arguments = std::string(body.substr(next + 1, j - next - 1));
					break;
				}
			}
		}
		names.push_back(std::move(name));
	}
	// a container_of() first, then the variables (this_cpu_ptr(&runqueues) is about runqueues), then the calls
	for (auto const& name : names)
		if (name.Call)
			if (auto type = ContainerType(name.Text, name.Arguments))
				return type;
	for (auto const& name : names)
		if (!name.Call)
			if (auto type = GlobalType(name.Text, depth + 1))
				return type;
	for (auto const& name : names)
		if (name.Call)
			if (auto type = CallType(name.Text, name.Arguments, depth + 1))
				return type;
	return std::nullopt;
}

std::optional<DefinitionLocation> MemberResolver::ResolveChain(std::vector<std::string> const& chain, std::optional<TypeName> rootType,
	bool rootIsCall, std::string const& rootArguments, Locals const& locals) {
	if (chain.size() < 2)
		return std::nullopt;
	auto type = rootType ? rootType : rootIsCall ? CallType(chain.front(), rootArguments, 0, locals) : GlobalType(chain.front());
	if (!type)
		return std::nullopt;
	// the first member by the root's type (kept), then each through the containers of the one before
	auto member = MemberOf(*type, chain[1]);
	for (size_t i = 2; member && i < chain.size(); i++)
		member = FindMember(MemberContainers(*member), chain[i]);
	return member;
}

std::optional<DefinitionLocation> MemberResolver::FindMember(std::vector<DefinitionLocation> const& containers, std::string const& member) {
	if (containers.empty())
		return std::nullopt;
	auto const& defs = Definitions(member);
	for (auto const& container : containers) {
		auto it = std::ranges::find_if(defs, [&](DefinitionLocation const& d) {
			return d.Kind == SymbolKind::Member && d.Path == container.Path && d.Line >= container.Line && d.Line <= container.EndLine;
			});
		if (it != defs.end()) {
			auto found = *it;
			if (found.Scope.empty())
				found.Scope = container.Name;
			return found;
		}
	}
	return std::nullopt;
}

std::vector<DefinitionLocation> MemberResolver::MemberContainers(DefinitionLocation const& member) {
	auto before = TextBeforeName(member);
	if (auto type = TypeFromDeclaration(before))
		return Containers(*type);
	// union { ... } c;: the block the member is declared with, from its '{' back up the file
	auto trimmed = TrimLine(before);
	auto file = File(member.Path);
	if (!file || !trimmed.ends_with('}') || member.Line >= file->Lines.size())
		return {};
	int nesting = 0;
	for (auto line = static_cast<int64_t>(member.Line); line >= 0 && member.Line - line < 400; line--) {
		auto text = file->Lines[static_cast<size_t>(line)];
		if (static_cast<uint32_t>(line) == member.Line)
			text = text.substr(0, std::min<size_t>(member.Column, text.size()));
		for (size_t i = text.size(); i-- > 0;) {
			if (text[i] == '}')
				nesting++;
			else if (text[i] == '{' && --nesting == 0) {
				auto anonymous = member;
				anonymous.Name = member.Scope.empty() ? member.Name : member.Scope;
				anonymous.Kind = SymbolKind::Struct;
				anonymous.Line = static_cast<uint32_t>(line);
				anonymous.EndLine = member.Line;
				return { anonymous };
			}
		}
	}
	return {};
}

std::optional<DefinitionLocation> MemberResolver::Resolve(MemberUse const& use) {
	if (use.Kind == MemberUseKind::Initializer)
		return MemberOf(TypeName{ use.Struct, true }, use.Member);
	return ResolveChain(use.Chain, use.RootType, use.RootIsCall, use.RootArguments, use.ArgumentTypes);
}

std::vector<TypeUse> FindTypeUsesInText(std::string_view source, std::string const& path, std::string_view type,
	std::vector<SymbolDef> const& definitions) {
	std::vector<TypeUse> uses;
	LineIndex lines(source);
	// the struct's own definitions here: a member within one is its, in a nested anonymous struct or union too
	std::vector<std::pair<uint32_t, uint32_t>> own;
	for (auto const& d : definitions)
		if ((d.Kind == SymbolKind::Struct || d.Kind == SymbolKind::Union) && d.Name == type)
			own.emplace_back(d.Line, d.EndLine);
	for (auto const& d : definitions) {
		if (d.Kind != SymbolKind::Member)
			continue;
		bool inside = d.Scope == type || std::ranges::any_of(own, [&](auto const& r) { return d.Line > r.first && d.Line <= r.second; });
		auto offset = lines.Start(d.Line) + d.Column;
		if (offset > source.size())
			continue;
		// the type before the name on its line (the line above when the name starts its line); a later name in a list
		// from the list's start (an #ifdef above the member isn't part of it)
		auto prefix = std::string(source.substr(lines.Start(d.Line), d.Column));
		if (TrimLine(prefix).empty() && d.Line > 0)
			prefix = std::string(source.substr(lines.Start(d.Line - 1), lines.Start(d.Line) - lines.Start(d.Line - 1)));
		if (prefix.find(',') != std::string::npos)
			prefix = DeclarationPrefix(source, offset);
		if (prefix.find('(') != std::string::npos)
			continue;   // a function pointer: what it returns isn't the member's type
		auto memberType = TypeFromDeclaration(prefix);
		if (!memberType || (!inside && memberType->Name != type))
			continue;
		if (inside && memberType->Name == type && !memberType->Tag)
			continue;
		uses.push_back({ path, d.Line, d.Column, inside ? std::string(type) : d.Scope, d.Name, *memberType, prefix.find('*') != std::string::npos,
			LineText(source, lines, d.Line) });
	}
	return uses;
}

//
// Layouts
//

std::optional<StructLayout> MemberResolver::Layout(DefinitionLocation const& definition) {
	return Layout(definition, 0);
}

std::optional<StructLayout> MemberResolver::LayoutText(std::string_view text, bool isUnion) {
	// from the first '{' to its '}'; __packed after it
	auto blanked = BlankCommentsAndStrings(text);
	auto open = blanked.find('{');
	if (open == std::string::npos)
		return std::nullopt;
	int nesting = 0;
	size_t close = open;
	for (; close < blanked.size(); close++) {
		if (blanked[close] == '{')
			nesting++;
		else if (blanked[close] == '}' && --nesting == 0)
			break;
	}
	if (close >= blanked.size())
		return std::nullopt;
	auto after = std::string_view(blanked).substr(close + 1);
	after = after.substr(0, after.find(';'));
	LayoutOracle oracle;
	oracle.Model = Model;
	oracle.SizeOf = [&](std::string const& name, bool tag) { return SizeOf(name, tag, 1); };
	oracle.ValueOf = [&](std::string const& name) { return MacroValue(name, 0); };
	oracle.Expand = [&](std::string const& name, std::string const& arguments) { return ExpandCall(name, arguments); };
	oracle.ObjectMacro = [&](std::string const& name) { return ObjectMacro(name); };
	return LayOut(text.substr(open + 1, close - open - 1), isUnion, oracle, after.find("packed") != std::string_view::npos);
}

bool IsPaddingCandidate(std::string_view path, std::string_view arch, std::string_view name) {
	// the tracing headers' (TRACE_EVENT's), whose members are macros each stage defines its own way
	if (name.starts_with("trace_event_raw_") || name.starts_with("trace_event_data_offsets_"))
		return false;
	for (auto prefix : { "tools/", "samples/", "scripts/", "Documentation/", "usr/" })
		if (path.starts_with(prefix))
			return false;
	if (path.starts_with("arch/")) {
		auto rest = path.substr(5);
		return rest.starts_with(arch) && rest.size() > arch.size() && rest[arch.size()] == '/';
	}
	return true;
}

std::optional<StructLayout> MemberResolver::Layout(DefinitionLocation const& definition, int depth) {
	if (depth > MaxTypeDepth) {
		m_DepthLimited = true;
		return std::nullopt;
	}
	auto file = File(definition.Path);
	if (!file || definition.Line >= file->Lines.size())
		return std::nullopt;
	// the body: from the first '{' on the definition's lines to its '}'; a generated one's in its macro's expansion
	auto generated = GeneratedText(definition);
	std::string_view text;
	if (generated) {
		text = *generated;
	}
	else {
		auto startOffset = static_cast<size_t>(file->Lines[definition.Line].data() - file->Text.data());
		auto lastLine = std::min<size_t>(std::max(definition.EndLine, definition.Line) + 1, file->Lines.size() - 1);
		auto endOffset = static_cast<size_t>(file->Lines[lastLine].data() - file->Text.data()) + file->Lines[lastLine].size();
		text = std::string_view(file->Text).substr(startOffset, endOffset - startOffset);
	}
	auto blanked = BlankCommentsAndStrings(text);
	size_t open = std::string::npos;
	if (generated) {
		// struct NAME { ... }, or typedef ... { ... } NAME;
		auto named = blanked.find("struct " + definition.Name);
		if (named == std::string::npos)
			named = blanked.find("union " + definition.Name);
		if (named != std::string::npos)
			open = blanked.find('{', named);
		else if (auto alias = blanked.find("} " + definition.Name); alias != std::string::npos) {
			int nesting = 0;
			for (size_t i = alias + 1; i-- > 0;) {
				if (blanked[i] == '}')
					nesting++;
				else if (blanked[i] == '{' && --nesting == 0) {
					open = i;
					break;
				}
			}
		}
	}
	else
		open = blanked.find('{');
	if (open == std::string::npos)
		return std::nullopt;
	int nesting = 0;
	size_t close = open;
	for (; close < blanked.size(); close++) {
		if (blanked[close] == '{')
			nesting++;
		else if (blanked[close] == '}' && --nesting == 0)
			break;
	}
	if (close >= blanked.size())
		return std::nullopt;
	// a union: by its kind, or the word before the brace (typedef union { ... } name)
	bool isUnion = definition.Kind == SymbolKind::Union;
	for (auto head = std::string_view(blanked).substr(0, open); !isUnion && !head.empty();) {
		auto at = head.find("union");
		if (at == std::string_view::npos)
			break;
		isUnion = (at == 0 || !IsIdentChar(head[at - 1])) && (at + 5 == head.size() || !IsIdentChar(head[at + 5]));
		head = head.substr(at + 5);
	}
	auto after = std::string_view(blanked).substr(close + 1);
	after = after.substr(0, after.find(';'));
	bool packed = after.find("packed") != std::string_view::npos;
	if (generated)      // the word before the brace
		isUnion = blanked.rfind("union", open) != std::string::npos && blanked.rfind("union", open) > blanked.rfind("struct", open);

	LayoutOracle oracle;
	oracle.Model = Model;
	oracle.SizeOf = [&](std::string const& name, bool tag) { return SizeOf(name, tag, depth + 1); };
	oracle.ValueOf = [&](std::string const& name) { return MacroValue(name, 0); };
	oracle.Expand = [&](std::string const& name, std::string const& arguments) { return ExpandCall(name, arguments); };
	oracle.ObjectMacro = [&](std::string const& name) { return ObjectMacro(name); };
	std::vector<std::pair<uint32_t, uint32_t>> inactive;
	if (InactiveLines && !generated)
		inactive = InactiveLines(definition.Path, file->Text);
	auto bodyLine = definition.Line + static_cast<uint32_t>(std::count(blanked.begin(), blanked.begin() + open, '\n'));
	if (!inactive.empty()) {
		oracle.Active = [&](uint32_t line) {
			auto absolute = bodyLine + line;
			return std::ranges::none_of(inactive, [&](auto const& r) { return absolute >= r.first && absolute <= r.second; });
		};
	}
	auto layout = LayOut(text.substr(open + 1, close - open - 1), isUnion, oracle, packed);
	// the members' lines in the file (a generated struct's: its macro's call)
	for (auto& field : layout.Fields)
		field.Line = generated ? definition.Line : bodyLine + field.Line;
	layout.Path = definition.Path;
	return layout;
}

namespace {
	std::string StripComments(std::string_view text);
}

std::optional<std::string> MemberResolver::ExpandCall(std::string const& name, std::string const& arguments) {
	// the macro's comments out: struct_group's __struct_group(/* no tag */, NAME, /* no attrs */, ...) would put them
	// where a declarator's name goes
	if (auto found = ExpandCallDefinition(name, arguments, Definitions(name)))
		return std::move(found->first);
	return std::nullopt;
}

std::optional<std::string> MemberResolver::ObjectMacro(std::string const& name) {
	if (auto found = ObjectMacroDefinition(name, Definitions(name)))
		return std::move(found->first);
	return std::nullopt;
}

std::optional<std::pair<std::string, DefinitionLocation>> MemberResolver::ObjectMacroDefinition(std::string const& name,
	std::vector<DefinitionLocation> const& definitions) {
	for (auto const& d : definitions) {
		if (d.Kind != SymbolKind::Macro)
			continue;
		// #define NAME body (not NAME(...)), the continuations joined
		auto text = StripComments(MacroText(d));
		auto define = text.find("define");
		auto at = define == std::string::npos ? std::string::npos : text.find(name, define);
		if (at == std::string::npos || text.compare(at + name.size(), 1, "(") == 0)
			continue;
		std::string body;
		for (char c : std::string_view(text).substr(at + name.size()))
			body += c == '\\' || c == '\n' || c == '\r' || c == '\t' ? ' ' : c;
		return std::pair{ std::move(body), d };
	}
	return std::nullopt;
}

std::optional<std::pair<std::string, DefinitionLocation>> MemberResolver::ExpandCallDefinition(std::string const& name,
	std::string const& arguments, std::vector<DefinitionLocation> const& definitions,
	std::function<std::string(std::string const&)> const& expandArguments) {
	for (auto const& d : definitions) {
		if (d.Kind != SymbolKind::Macro)
			continue;
		if (auto expansion = ExpandMacro(StripComments(MacroText(d)), arguments, expandArguments))
			return std::pair{ std::move(*expansion), d };
	}
	return std::nullopt;
}

std::vector<DefinitionLocation> const& MemberResolver::ExpansionMacros(std::string const& name) {
	if (auto it = m_ExpansionMacros.find(name); it != m_ExpansionMacros.end())
		return it->second;
	static constexpr std::string_view keywords[] = { "auto", "break", "case", "char", "const", "continue", "default", "do", "double",
		"else", "enum", "extern", "float", "for", "goto", "if", "inline", "int", "long", "register", "restrict", "return", "short",
		"signed", "sizeof", "static", "struct", "switch", "typedef", "union", "unsigned", "void", "volatile", "while", "_Bool",
		"bool", "true", "false", "typeof", "__typeof__", "asm", "__asm__", "__attribute__", "_Static_assert", "static_assert" };
	auto& found = m_ExpansionMacros[name];
	if (std::ranges::find(keywords, name) != std::end(keywords))
		return found;
	// the file's own first, then include/ (and the architecture's), then other headers, then .c files
	auto score = [&](DefinitionLocation const& d) -> int {
		std::string_view p = d.Path;
		if (p == m_ExpandFrom)
			return 0;
		if (p.starts_with("include/") || p.starts_with("arch/" + m_Arch + "/include/"))
			return 1;
		return p.ends_with(".h") ? 2 : 3;
	};
	for (auto const& d : Definitions(name)) {
		if (d.Kind != SymbolKind::Macro)
			continue;
		std::string_view p = d.Path;
		bool elsewhere = p.starts_with("tools/") || p.starts_with("scripts/") || p.starts_with("samples/") ||
			p.starts_with("Documentation/") || p.starts_with("usr/") || (p.starts_with("arch/") && !p.starts_with("arch/" + m_Arch + "/"));
		if (!elsewhere)
			found.push_back(d);
	}
	// those the #ifs leave out last (unlikely()'s branch profiling one, CONFIG_TRACE_BRANCH_PROFILING's)
	std::ranges::stable_sort(found, [&](DefinitionLocation const& a, DefinitionLocation const& b) {
		auto ka = std::pair{ LineActive(a.Path, a.Line) ? 0 : 1, score(a) };
		auto kb = std::pair{ LineActive(b.Path, b.Line) ? 0 : 1, score(b) };
		return ka < kb;
		});
	return found;
}

bool MemberResolver::LineActive(std::string const& path, uint32_t line) {
	auto it = m_ActiveLines.find(path);
	if (it == m_ActiveLines.end()) {
		std::vector<bool> active;
		if (auto file = File(path)) {
			active.assign(file->Lines.size(), true);
			if (InactiveLines) {
				for (auto [first, last] : InactiveLines(path, file->Text))
					for (auto l = first; l <= last && l < active.size(); l++)
						active[l] = false;
			}
			else {
				// each #if: its first branch, or the next when it's on debugging options only (DebugOnlyCondition)
				struct Level {
					bool Parent, Taken, Active;
				};
				std::vector<Level> levels;
				auto current = [&] { return levels.empty() || levels.back().Active; };
				for (size_t l = 0; l < file->Lines.size(); l++) {
					std::string joined(file->Lines[l]);
					std::string_view text = joined;
					auto hash = text.find_first_not_of(" \t");
					if (hash != std::string_view::npos && text[hash] == '#') {
						// the directive with its continuation lines (#if a \ && b)
						for (auto next = l + 1; !joined.empty() && joined.back() == '\\' && next < file->Lines.size(); next++) {
							joined.pop_back();
							joined += " " + std::string(file->Lines[next]);
						}
						text = joined;
						auto rest = text.substr(text.find_first_not_of(" \t", hash + 1) == std::string_view::npos ? text.size() :
							text.find_first_not_of(" \t", hash + 1));
						if (rest.starts_with("if")) {
							bool first = !DebugOnlyCondition(rest).value_or(false);
							levels.push_back({ current(), first, current() && first });
						}
						else if (rest.starts_with("elif") && !levels.empty()) {
							auto& top = levels.back();
							bool take = !top.Taken && !DebugOnlyCondition(std::string("if") + std::string(rest.substr(4))).value_or(false);
							top.Taken = top.Taken || take;
							top.Active = top.Parent && take;
						}
						else if (rest.starts_with("else") && !levels.empty()) {
							auto& top = levels.back();
							top.Active = top.Parent && !top.Taken;
							top.Taken = true;
						}
						else if (rest.starts_with("endif") && !levels.empty())
							levels.pop_back();
					}
					active[l] = current();
				}
			}
		}
		it = m_ActiveLines.emplace(path, std::move(active)).first;
	}
	return line >= it->second.size() || it->second[line];
}

MemberResolver::MacroExpansion MemberResolver::ExpandMacros(std::string_view text, std::string const& from) {
	m_ExpandFrom = from;
	m_ExpansionMacros.clear();
	m_ActiveLines.clear();
	MacroExpansion result;
	auto code = StripComments(text);
	std::vector<std::string> hidden;
	size_t budget = 400'000;    // the expansion's length, at most
	MacroExpansion once;
	result.OneLevel = ExpandText(code, hidden, 0, budget, true, once);
	budget = 400'000;
	result.Full = ExpandText(code, hidden, 0, budget, false, result);
	return result;
}

std::string MemberResolver::ExpandText(std::string_view text, std::vector<std::string>& hidden, int depth, size_t& budget, bool once,
	MacroExpansion& result) {
	std::string out;
	for (size_t i = 0; i < text.size();) {
		char c = text[i];
		// a literal as it is
		if (c == '"' || c == '\'') {
			auto end = i + 1;
			while (end < text.size() && text[end] != c) {
				if (text[end] == '\\')
					end++;
				end++;
			}
			end = std::min(end + 1, text.size());
			out += text.substr(i, end - i);
			i = end;
			continue;
		}
		if (!IsIdentStart(c) || (i > 0 && IsIdentChar(text[i - 1]))) {
			// (a number's 0x1f or 15e3 isn't a name)
			out += c;
			i++;
			continue;
		}
		auto end = i;
		while (end < text.size() && IsIdentChar(text[end]))
			end++;
		std::string name(text.substr(i, end - i));
		bool blocked = depth > 64 || budget == 0 || std::ranges::find(hidden, name) != hidden.end();
		if (depth > 64 || budget == 0)
			result.Truncated = true;
		// a call: the arguments to its ')'
		auto open = end;
		while (open < text.size() && (text[open] == ' ' || text[open] == '\t' || text[open] == '\n' || text[open] == '\r'))
			open++;
		std::optional<std::pair<std::string, DefinitionLocation>> expansion;
		size_t after = end;
		if (!blocked && open < text.size() && text[open] == '(') {
			int nesting = 0;
			size_t close = std::string_view::npos;
			char quote = 0;
			for (auto k = open; k < text.size(); k++) {
				if (quote) {
					if (text[k] == '\\')
						k++;
					else if (text[k] == quote)
						quote = 0;
				}
				else if (text[k] == '"' || text[k] == '\'')
					quote = text[k];
				else if (text[k] == '(')
					nesting++;
				else if (text[k] == ')' && --nesting == 0) {
					close = k;
					break;
				}
			}
			if (close != std::string_view::npos) {
				// __VA_OPT__ asks whether the variable arguments are empty once expanded (IF_ARGS(a, b, NO_ARGS))
				auto expandArguments = [&](std::string const& arguments) {
					size_t scratchBudget = std::min<size_t>(budget, 20'000);
					MacroExpansion scratch;
					return ExpandText(arguments, hidden, depth + 1, scratchBudget, false, scratch);
				};
				expansion = ExpandCallDefinition(name, std::string(text.substr(open + 1, close - open - 1)), ExpansionMacros(name), expandArguments);
				if (expansion)
					after = close + 1;
			}
		}
		if (!blocked && !expansion)
			expansion = ObjectMacroDefinition(name, ExpansionMacros(name));
		if (!expansion) {
			out += name;
			i = end;
			continue;
		}
		if (std::ranges::none_of(result.Macros, [&](DefinitionLocation const& d) { return d.Name == name; }))
			result.Macros.push_back(expansion->second);
		auto const& body = expansion->first;
		budget = budget > body.size() ? budget - body.size() : 0;
		if (once)
			out += body;
		else {
			// rescanned, the macro hidden in it
			hidden.push_back(name);
			out += ExpandText(body, hidden, depth + 1, budget, false, result);
			hidden.pop_back();
		}
		i = after;
	}
	return out;
}

std::string FormatExpandedCode(std::string_view code) {
	// spaces collapsed (not in literals); a line after each ';' outside parentheses, and around braces
	std::string out;
	int indent = 0, parens = 0;
	std::vector<int> outerParens;   // a block's (a statement expression's: ({ ... })) parentheses outside it
	bool lineStart = true;
	auto newline = [&] {
		while (!out.empty() && out.back() == ' ')
			out.pop_back();
		if (!out.empty() && out.back() != '\n')
			out += '\n';
		lineStart = true;
	};
	auto put = [&](std::string_view s) {
		if (lineStart) {
			out.append(static_cast<size_t>(std::max(indent, 0)), '\t');
			lineStart = false;
		}
		out += s;
	};
	for (size_t i = 0; i < code.size(); i++) {
		char c = code[i];
		if (c == '"' || c == '\'') {
			auto end = i + 1;
			while (end < code.size() && code[end] != c) {
				if (code[end] == '\\')
					end++;
				end++;
			}
			end = std::min(end + 1, code.size());
			put(code.substr(i, end - i));
			i = end - 1;
			continue;
		}
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
			if (!lineStart && !out.empty() && out.back() != ' ' && out.back() != '(')
				out += ' ';
			continue;
		}
		if (c == '(')
			parens++;
		else if (c == ')')
			parens = std::max(0, parens - 1);
		if (c == '{') {
			if (!lineStart && !out.empty() && out.back() != ' ' && out.back() != '(')
				out += ' ';
			put("{");
			outerParens.push_back(parens);
			parens = 0;
			indent++;
			newline();
			continue;
		}
		if (c == '}') {
			newline();
			indent--;
			put("}");
			if (!outerParens.empty()) {
				parens = outerParens.back();
				outerParens.pop_back();
			}
			// } else, } while (0), }; stay on the line; otherwise a new one
			auto next = code.find_first_not_of(" \t\r\n", i + 1);
			if (next == std::string_view::npos || (code[next] != ';' && code[next] != ',' && code[next] != ')' &&
				!code.substr(next).starts_with("while") && !code.substr(next).starts_with("else")))
				newline();
			continue;
		}
		if (c == ')' && !out.empty() && out.back() == ' ')
			out.pop_back();
		put(std::string_view(&code[i], 1));
		if (c == ';' && parens == 0)
			newline();
	}
	while (!out.empty() && (out.back() == ' ' || out.back() == '\n'))
		out.pop_back();
	return out;
}

std::optional<std::string> MemberResolver::GeneratedText(DefinitionLocation const& definition) {
	auto file = File(definition.Path);
	if (!file || definition.Line >= file->Lines.size())
		return std::nullopt;
	auto line = file->Lines[definition.Line];
	if (auto at = line.find(definition.Name); at != std::string_view::npos) {
		// a tagged struct group's tag (CParser's: struct_group_tagged(TAG, NAME, MEMBERS...), __struct_group(TAG, NAME,
		// ATTRS, MEMBERS...)): struct TAG { MEMBERS } ATTRS
		auto tagAt = std::min<size_t>(definition.Column, line.size());
		auto before = line.substr(0, tagAt);
		while (!before.empty() && (before.back() == ' ' || before.back() == '\t'))
			before.remove_suffix(1);
		if (definition.Kind == SymbolKind::Struct && before.ends_with('(')) {
			before.remove_suffix(1);
			while (!before.empty() && (before.back() == ' ' || before.back() == '\t'))
				before.remove_suffix(1);
			bool tagged = before.ends_with("struct_group_tagged");
			if (tagged || before.ends_with("__struct_group")) {
				// the call's text (to its end line, the parser's), comments out, from its '(' to the matching ')'
				std::string raw(line.substr(before.size()));
				for (auto i = definition.Line + 1; i <= definition.EndLine && i < file->Lines.size(); i++)
					raw += "\n" + std::string(file->Lines[i]);
				auto whole = StripComments(raw);
				int nesting = 0;
				bool closed = false;
				for (size_t c = 0; c < whole.size(); c++) {
					if (whole[c] == '(')
						nesting++;
					else if (whole[c] == ')' && --nesting == 0) {
						whole.resize(c);
						closed = true;
						break;
					}
				}
				if (!closed || whole.empty())
					return std::nullopt;
				auto arguments = SplitArguments(std::string_view(whole).substr(1));
				size_t first = tagged ? 2 : 3;
				if (arguments.size() <= first)
					return std::nullopt;
				std::string members;
				for (auto a = first; a < arguments.size(); a++)
					members += (a > first ? ", " : "") + arguments[a];
				return "struct " + definition.Name + " { " + members + " } " + (tagged ? std::string() : arguments[2]) + ";";
			}
		}
		// struct kfifo __STRUCT_KFIFO_PTR(unsigned char, 0, void);: the body is the call's expansion (when the line has
		// no brace and the name's followed by a call)
		if ((definition.Kind != SymbolKind::Struct && definition.Kind != SymbolKind::Union) || line.find('{') != std::string_view::npos)
			return std::nullopt;
		auto nameAt = line.compare(std::min<size_t>(definition.Column, line.size()), definition.Name.size(), definition.Name) == 0 ? definition.Column : at;
		auto rest = line.substr(std::min<size_t>(nameAt + definition.Name.size(), line.size()));
		auto start = rest.find_first_not_of(" \t");
		if (start == std::string_view::npos || !IsIdentStart(rest[start]))
			return std::nullopt;
		auto end = start;
		while (end < rest.size() && IsIdentChar(rest[end]))
			end++;
		auto open = rest.find_first_not_of(" \t", end);
		auto close = open == std::string_view::npos ? open : rest.rfind(')');
		if (open == std::string_view::npos || rest[open] != '(' || close == std::string_view::npos || close < open)
			return std::nullopt;
		auto expansion = ExpandCall(std::string(rest.substr(start, end - start)), std::string(rest.substr(open + 1, close - open - 1)));
		// (the macros it calls in the body are the layout's to expand, as members')
		if (!expansion || expansion->find('{') == std::string::npos)
			return std::nullopt;
		return std::string(definition.Kind == SymbolKind::Union ? "union " : "struct ") + definition.Name + " " + *expansion;
	}
	// the macro called before the definition's column: NAME(..., with the call's text to its ')' (a few lines)
	auto column = std::min<size_t>(definition.Column, line.size());
	auto open = line.rfind('(', column);
	if (open == std::string_view::npos)
		return std::nullopt;
	auto nameEnd = open;
	while (nameEnd > 0 && (line[nameEnd - 1] == ' ' || line[nameEnd - 1] == '\t'))
		nameEnd--;
	auto nameStart = nameEnd;
	while (nameStart > 0 && IsIdentChar(line[nameStart - 1]))
		nameStart--;
	auto macro = std::string(line.substr(nameStart, nameEnd - nameStart));
	std::string call(line.substr(open));
	for (auto i = definition.Line + 1; i < file->Lines.size() && i < definition.Line + 20; i++)
		call += "\n" + std::string(file->Lines[i]);
	int nesting = 0;
	for (size_t i = 0; i < call.size(); i++) {
		if (call[i] == '(')
			nesting++;
		else if (call[i] == ')' && --nesting == 0) {
			// with the macros it calls (__DEFINE_UNLOCK_GUARD's typedef struct { } class_mutex_t); of the macro's
			// definitions, one whose expansion names it (DECLARE_EVENT_CLASS's tracing stages make other things)
			std::optional<std::string> first;
			for (auto const& d : Definitions(macro)) {
				if (d.Kind != SymbolKind::Macro)
					continue;
				auto expansion = ExpandMacro(StripComments(MacroText(d)), call.substr(1, i - 1));
				if (!expansion)
					continue;
				auto all = ExpandNested(std::move(*expansion), [&](std::string const& name, std::string const& arguments) {
					return ExpandCall(name, arguments); });
				for (size_t at = all.find(definition.Name); at != std::string::npos; at = all.find(definition.Name, at + 1))
					if ((at == 0 || !IsIdentChar(all[at - 1])) && (at + definition.Name.size() >= all.size() || !IsIdentChar(all[at + definition.Name.size()])))
						return all;
				if (!first)
					first = std::move(all);
			}
			return first;
		}
	}
	return std::nullopt;
}

std::optional<int64_t> MemberResolver::ConfigNumber(std::string const& name, int depth) {
	// a number as Kconfig gives it: y is 1 (as the preprocessor sees CONFIG_FOO), n or not set isn't one
	auto number = [&](std::string text) -> std::optional<int64_t> {
		if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
			text = text.substr(1, text.size() - 2);
		if (text == "y")
			return 1;
		if (text.empty() || text == "n" || text == "m")
			return std::nullopt;
		// a default can name another option: FOO is CONFIG_FOO's value
		return EvaluateConstant(text, [&](std::string const& n) { return MacroValue("CONFIG_" + n, depth + 1); });
	};
	if (ConfigValue)
		if (auto value = ConfigValue(name))
			return number(*value);
	// the option's Kconfig default: the first one without a condition, else the first
	for (auto const& d : Definitions(name)) {
		if (d.Kind != SymbolKind::Config)
			continue;
		auto file = File(d.Path);
		if (!file || d.Line >= file->Lines.size())
			continue;
		std::string text;
		for (auto i = d.Line; i <= d.EndLine && i < file->Lines.size(); i++)
			text += std::string(file->Lines[i]) + "\n";
		auto entry = ParseKconfigEntry(text);
		if (entry.Defaults.empty())
			continue;
		auto chosen = entry.Defaults.front();
		for (auto const& def : entry.Defaults)
			if (def.find(" if ") == std::string::npos) {
				chosen = def;
				break;
			}
		if (auto condition = chosen.find(" if "); condition != std::string::npos)
			chosen = chosen.substr(0, condition);
		while (!chosen.empty() && (chosen.back() == ' ' || chosen.back() == '\t'))
			chosen.pop_back();
		return number(chosen);
	}
	return std::nullopt;
}

EvalContext MemberResolver::Evaluation(int depth) {
	EvalContext context;
	context.ValueOf = [this, depth](std::string const& n) { return MacroValue(n, depth + 1); };
	context.Expand = [this](std::string const& name, std::string const& arguments) { return ExpandCall(name, arguments); };
	context.SizeOf = [this](std::string const& type) -> std::optional<uint64_t> {
		std::string_view t = type;
		bool tag = false;
		for (auto keyword : { std::string_view("struct "), std::string_view("union ") })
			if (t.starts_with(keyword)) {
				t.remove_prefix(keyword.size());
				tag = true;
			}
		if (t.find('*') != std::string_view::npos)
			return Model.Pointer;
		auto size = TypeSizeOf({ std::string(t), tag });
		return size ? std::optional<uint64_t>(size->Size) : std::nullopt;
	};
	return context;
}

std::optional<TypeSize> MemberResolver::SizeOf(std::string const& name, bool tag, int depth) {
	auto key = (tag ? "s:" : "t:") + name;
	if (auto it = m_Sizes.find(key); it != m_Sizes.end())
		return it->second;
	// being worked out further up (a chain of members back to it, through a type taken for another): not known
	// here, and like the depth limit, not this type's failure, so the types between don't keep it
	if (depth > MaxTypeDepth || m_SizesInProgress.contains(key)) {
		m_DepthLimited = true;
		return std::nullopt;
	}
	// a failure because of the depth limit isn't this type's: not kept (asked less deep, it may be known)
	bool outerLimited = std::exchange(m_DepthLimited, false);
	m_SizesInProgress.insert(key);
	std::optional<TypeSize> size;
	auto const& defs = Definitions(name);
	bool defined = false;           // a struct or union of the name with a body: its size or none (no other's)
	if (tag && std::ranges::any_of(defs, [](DefinitionLocation const& d) { return d.Kind == SymbolKind::Enum; }))
		size = TypeSize{ 4, 4 };
	else if (!tag && IsPointerTypedef(name))
		size = TypeSize{ Model.Pointer, Model.Pointer };   // typedef struct foo *(*fn_t)(...): not struct foo's
	else if (!tag && IsEnumTypedef(name))
		size = TypeSize{ 4, 4 };                            // typedef enum [tag] { ... } name;
	else {
		// a struct or union (a typedef's too, an anonymous one's): the best-ranked with a body
		for (auto const& container : Containers(TypeName{ name, tag })) {
			if (auto layout = Layout(container, depth)) {
				if (layout->Complete)
					size = TypeSize{ layout->Size, layout->Align };
				defined = true;
				break;
			}
		}
		// a typedef of something else: typedef unsigned long foo_t; typedef u32 bar_t;
		if (!size && !tag && !defined) {
			for (auto const& d : defs) {
				if (d.Kind != SymbolKind::Typedef)
					continue;
				auto typedefType = TypedefType(d);
				if (!typedefType)
					continue;
				auto type = std::move(*typedefType);
				std::erase(type, '\t');
				while (!type.empty() && type.front() == ' ')
					type.erase(0, 1);
				if (type.find('(') != std::string::npos || type.find('*') != std::string::npos) {
					size = TypeSize{ Model.Pointer, Model.Pointer };   // a pointer, or a function pointer
					break;
				}
				if ((size = BuiltinSize(type, Model)))
					break;
				auto words = std::string_view(type);
				while (!words.empty() && words.back() == ' ')
					words.remove_suffix(1);
				auto last = std::string(words.substr(words.find_last_of(' ') == std::string_view::npos ? 0 : words.find_last_of(' ') + 1));
				bool lastTag = words.starts_with("struct ") || words.starts_with("union ") || words.starts_with("enum ");
				if (!last.empty() && last != name && (size = SizeOf(last, lastTag, depth + 1)))
					break;
			}
		}
		// a macro naming another type: #define rcu_head callback_head; #define __aligned_u64 __u64 __attribute__((aligned(8)))
		if (!size && !defined) {
			for (auto const& d : defs) {
				if (d.Kind != SymbolKind::Macro)
					continue;
				auto text = BlankCommentsAndStrings(MacroText(d));
				auto at = text.find(name);
				if (at == std::string::npos || text.compare(at + name.size(), 1, "(") == 0)
					continue;
				std::string body;
				for (char c : std::string_view(text).substr(at + name.size()))
					if (c != '\\' && c != '\n' && c != '\r')
						body += c;
				// its __attribute__((aligned(n))) aside
				uint32_t aligned = 0;
				if (auto attribute = body.find("__attribute__"); attribute != std::string::npos) {
					if (auto a = body.find("aligned(", attribute); a != std::string::npos) {
						auto close = body.find(')', a);
						if (close != std::string::npos)
							aligned = static_cast<uint32_t>(EvaluateConstant(body.substr(a + 8, close - a - 8),
								[&](std::string const& n) { return MacroValue(n, 0); }).value_or(0));
					}
					body = body.substr(0, attribute);
				}
				auto type = std::string_view(body);
				while (!type.empty() && (type.front() == ' ' || type.front() == '\t'))
					type.remove_prefix(1);
				while (!type.empty() && (type.back() == ' ' || type.back() == '\t'))
					type.remove_suffix(1);
				if (type.empty() || type == name)
					continue;
				std::optional<TypeSize> found;
				if (type.find('*') != std::string_view::npos)
					found = TypeSize{ Model.Pointer, Model.Pointer };
				else if (type.starts_with("enum "))
					found = TypeSize{ 4, 4 };      // #define bfa_status_t enum bfa_status
				else if (auto builtin = BuiltinSize(type, Model))
					found = builtin;
				else {
					bool aliasTag = type.starts_with("struct ") || type.starts_with("union ");
					auto alias = std::string(aliasTag ? type.substr(type.find(' ') + 1) : type);
					if (std::ranges::all_of(alias, [](char c) { return IsIdentChar(c); }) && alias != name)
						found = SizeOf(alias, aliasTag || tag, depth + 1);
				}
				if (found) {
					if (aligned)
						found->Align = aligned;
					size = found;
					break;
				}
			}
		}
	}
	m_SizesInProgress.erase(key);
	if (!size && m_DepthLimited)
		m_Sizes.erase(key);
	else
		m_Sizes[key] = size;
	m_DepthLimited = outerLimited || m_DepthLimited;
	return size;
}

namespace {
	// comments out (literals kept, unlike BlankCommentsAndStrings: a macro's value can be 'M')
	std::string StripComments(std::string_view text) {
		std::string out;
		char quote = 0;
		for (size_t i = 0; i < text.size(); i++) {
			char c = text[i];
			if (quote) {
				out += c;
				if (c == '\\' && i + 1 < text.size())
					out += text[++i];
				else if (c == quote)
					quote = 0;
				continue;
			}
			if (c == '"' || c == '\'') {
				quote = c;
				out += c;
			}
			else if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
				auto end = text.find("*/", i + 2);
				i = end == std::string_view::npos ? text.size() : end + 1;
				out += ' ';
			}
			else if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
				while (i < text.size() && text[i] != '\n')
					i++;
				out += '\n';
			}
			else
				out += c;
		}
		return out;
	}
}

std::optional<int64_t> MemberResolver::MacroValue(std::string const& name, int depth) {
	if (auto it = m_Values.find(name); it != m_Values.end())
		return it->second;
	if (depth > 4)
		return std::nullopt;
	m_Values[name] = std::nullopt;
	std::optional<int64_t> value;
	if (name.starts_with("CONFIG_"))
		return m_Values[name] = ConfigNumber(name, depth);
	for (auto const& d : Definitions(name)) {
		if (d.Kind == SymbolKind::Enumerator) {
			if ((value = EnumeratorValue(d, depth)))
				break;
			continue;
		}
		if (d.Kind != SymbolKind::Macro)
			continue;
		// #define NAME value (not a function-like one)
		auto text = StripComments(MacroText(d));
		auto at = text.find(name);
		if (at == std::string::npos)
			continue;
		auto body = std::string_view(text).substr(at + name.size());
		if (body.starts_with('('))
			continue;
		std::string joined;
		for (char c : body)
			if (c != '\\' && c != '\n' && c != '\r')
				joined += c;
		if ((value = EvaluateConstant(joined, Evaluation(depth))))
			break;
	}
	return m_Values[name] = value;
}

std::optional<TypeSize> MemberResolver::TypeSizeOf(TypeName const& type) {
	if (!type.Tag)
		if (auto size = BuiltinSize(type.Name, Model))
			return size;
	return SizeOf(type.Name, type.Tag, 0);
}

std::optional<StructLayout> MemberResolver::TypeLayout(TypeName const& type) {
	// the best-ranked with a body (another of the name, in tools/ say, is another struct); a pointer typedef has none
	if (!type.Tag && IsPointerTypedef(type.Name))
		return std::nullopt;
	for (auto const& container : Containers(type))
		if (auto layout = Layout(container))
			return layout;
	return std::nullopt;
}

namespace {
	// a type's text without the kernel's annotations (typedef u8 __bitwise blk_status_t: u8)
	std::string WithoutAnnotations(std::string_view type) {
		std::string out;
		for (size_t i = 0; i < type.size();) {
			if (IsIdentStart(type[i]) && (i == 0 || !IsIdentChar(type[i - 1]))) {
				auto end = i;
				while (end < type.size() && IsIdentChar(type[end]))
					end++;
				auto word = type.substr(i, end - i);
				if (!KernelMacros::IsAnnotation(word))
					out += word;
				i = end;
				continue;
			}
			out += type[i++];
		}
		return out;
	}
}

std::optional<std::string> MemberResolver::TypedefType(DefinitionLocation const& d) {
	auto file = File(d.Path);
	if (!file || d.Line >= file->Lines.size())
		return std::nullopt;
	auto line = file->Lines[d.Line];
	if (line.find(d.Name) != std::string_view::npos) {
		auto start = line.find("typedef");
		auto end = std::min<size_t>(d.Column, line.size());
		if (start == std::string_view::npos || start + 7 > end)
			return std::nullopt;
		return WithoutAnnotations(line.substr(start + 7, end - start - 7));
	}
	// made by a macro: the typedef statement naming it in the expansion
	auto expansion = GeneratedText(d);
	if (!expansion)
		return std::nullopt;
	std::string_view text = *expansion;
	for (size_t at = text.find("typedef"); at != std::string_view::npos; at = text.find("typedef", at + 7)) {
		auto end = text.find(';', at);
		auto statement = text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
		for (size_t name = statement.find(d.Name); name != std::string_view::npos; name = statement.find(d.Name, name + 1)) {
			bool whole = (name == 0 || !IsIdentChar(statement[name - 1])) &&
				(name + d.Name.size() >= statement.size() || !IsIdentChar(statement[name + d.Name.size()]));
			if (whole)
				return WithoutAnnotations(statement.substr(7, name - 7));
		}
	}
	return std::nullopt;
}

bool MemberResolver::IsEnumTypedef(std::string const& name) {
	// the best-ranked typedef of the name: its statement (from the "typedef" line, up to 400 lines above the name for
	// a spelled-out one) names an enum
	LookupContext context{ name, {}, LookupHint::None, m_Arch };
	for (auto const& ranked : RankDefinitions(Definitions(name), context)) {
		auto const& d = ranked.Location;
		if (d.Kind != SymbolKind::Typedef)
			continue;
		auto file = File(d.Path);
		if (!file || d.Line >= file->Lines.size())
			return false;
		auto start = d.Line;
		while (start > 0 && d.Line - start < 400 && file->Lines[start].find("typedef") == std::string_view::npos)
			start--;
		auto line = file->Lines[start];
		auto at = line.find("typedef");
		if (at == std::string_view::npos)
			return false;
		auto rest = line.substr(at + 7);
		auto word = rest.find_first_not_of(" \t");
		return word != std::string_view::npos && rest.substr(word).starts_with("enum") &&
			(rest.size() == word + 4 || !IsIdentChar(rest[word + 4]));
	}
	return false;
}

bool MemberResolver::IsPointerTypedef(std::string const& name) {
	// the best-ranked typedef of the name: a '*' or '(' between "typedef" and the name
	for (auto const& d : Definitions(name)) {
		if (d.Kind != SymbolKind::Typedef)
			continue;
		if (auto type = TypedefType(d))
			return type->find('*') != std::string::npos || type->find('(') != std::string::npos;
	}
	return false;
}

std::optional<int64_t> MemberResolver::EnumeratorValue(DefinitionLocation const& enumerator, int depth) {
	// the enum's text from its '{' to the enumerator: each one's value, the one before's + 1 when not given
	auto file = File(enumerator.Path);
	if (!file || enumerator.Line >= file->Lines.size())
		return std::nullopt;
	std::string text;
	auto first = enumerator.Line;
	for (uint32_t back = 0; back < 1000; back++) {
		if (file->Lines[first].find('{') != std::string_view::npos)
			break;
		if (first == 0)
			return std::nullopt;
		first--;
	}
	for (auto i = first; i <= enumerator.Line; i++)
		text += std::string(file->Lines[i]) + "\n";
	text = BlankCommentsAndStrings(text);
	text = text.substr(text.find('{') + 1);
	// to the end of the enumerator's item
	int64_t value = -1;
	int nesting = 0;
	size_t start = 0;
	for (size_t i = 0; i <= text.size(); i++) {
		char c = i < text.size() ? text[i] : ',';
		if (c == '(')
			nesting++;
		else if (c == ')')
			nesting--;
		if ((c != ',' && c != '}') || nesting > 0)
			continue;
		auto item = std::string_view(text).substr(start, i - start);
		start = i + 1;
		auto name = item.find_first_not_of(" \t\r\n");
		if (name == std::string_view::npos)
			continue;
		item = item.substr(name);
		size_t end = 0;
		while (end < item.size() && IsIdentChar(item[end]))
			end++;
		auto itemName = item.substr(0, end);
		// preprocessor lines inside the enum aren't items
		if (itemName.empty())
			continue;
		if (auto equals = item.find('=', end); equals != std::string_view::npos) {
			auto given = EvaluateConstant(item.substr(equals + 1), Evaluation(depth));
			if (!given)
				return std::nullopt;
			value = *given;
		}
		else
			value++;
		if (itemName == enumerator.Name)
			return value;
	}
	return std::nullopt;
}

std::optional<MemberResolver::MemberPlacement> MemberResolver::PlaceMember(DefinitionLocation const& member) {
	if (member.Scope.empty())
		return std::nullopt;
	for (auto const& d : Definitions(member.Scope)) {
		if ((d.Kind != SymbolKind::Struct && d.Kind != SymbolKind::Union) || d.Path != member.Path || member.Line < d.Line ||
			member.Line > d.EndLine)
			continue;
		auto layout = Layout(d);
		if (!layout)
			continue;
		for (auto const& field : layout->Fields)
			if (!field.Hole && field.Name == member.Name)
				return MemberPlacement{ field, d, layout->Complete ? layout->Size : 0 };
	}
	return std::nullopt;
}
