#include "pch.h"
#include "CallHierarchy.h"
#include "CParser.h"
#include "CTypes.h"
#include "CodeText.h"

namespace {
	// the calls grouped by the innermost function or macro they're in (not the name's own definition)
	std::vector<CallerInfo> GroupByCaller(std::vector<CallSite> const& sites, std::string const& path, std::string const& name,
		std::vector<SymbolDef> const& definitions) {
		std::vector<CallerInfo> callers;
		for (auto site : sites) {
			SymbolDef const* container = nullptr;
			for (auto const& d : definitions) {
				if ((d.Kind == SymbolKind::Function || d.Kind == SymbolKind::Macro) && d.Line <= site.Line && site.Line <= d.EndLine &&
					(!container || d.Line >= container->Line))
					container = &d;
			}
			if (!container)
				continue;   // a prototype, a file-scope initializer...
			if (container->Name == name && container->Line == site.Line)
				continue;   // the function's own definition
			auto it = std::ranges::find_if(callers, [&](auto const& c) { return c.Name == container->Name && c.Line == container->Line; });
			if (it != callers.end()) {
				it->Calls++;
				continue;
			}
			callers.push_back({ container->Name, container->Kind, path, container->Line, container->Column, site.Line, site.Column, 1 });
		}
		return callers;
	}

	// x->member( and x.member(, 0-based lines
	std::vector<CallSite> FindMemberCallSites(std::string_view source, std::string_view member) {
		std::vector<CallSite> sites;
		auto blanked = BlankCommentsAndStrings(source);
		std::string_view text = blanked;
		uint32_t line = 0;
		size_t counted = 0, lineStart = 0;
		for (size_t i = text.find(member); i != std::string_view::npos; i = text.find(member, i + member.size())) {
			bool whole = (i == 0 || !IsIdentChar(text[i - 1])) && (i + member.size() >= text.size() || !IsIdentChar(text[i + member.size()]));
			if (!whole)
				continue;
			auto next = text.find_first_not_of(" \t\r\n", i + member.size());
			if (next == std::string_view::npos || text[next] != '(')
				continue;
			auto before = i;
			while (before > 0 && (text[before - 1] == ' ' || text[before - 1] == '\t'))
				before--;
			if (!(before > 0 && (text[before - 1] == '.' || (text[before - 1] == '>' && before > 1 && text[before - 2] == '-'))))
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

	// runs fn(text, path, parser) for each C file, on a thread per reader
	template<typename Result, typename F>
	std::vector<Result> ForEachFile(std::vector<std::unique_ptr<IContentReader>>& readers, std::vector<SourceFile> const& files,
		std::stop_token stop, F fn) {
		std::mutex lock;
		std::vector<Result> all;
		std::atomic<size_t> next{ 0 };
		{
			std::vector<std::jthread> workers;
			for (auto& reader : readers) {
				workers.emplace_back([&, reader = reader.get()] {
					CParser parser;
					while (!stop.stop_requested()) {
						auto i = next++;
						if (i >= files.size())
							break;
						if (LanguageFromPath(files[i].Path) != SourceLanguage::C)
							continue;
						auto text = reader->Read(files[i]);
						if (!text)
							continue;
						auto found = fn(*text, files[i].Path, parser);
						if (found.empty())
							continue;
						std::lock_guard guard(lock);
						std::ranges::move(found, std::back_inserter(all));
					}
					});
			}
		}
		return all;
	}

	template<typename T>
	void SortByPlace(std::vector<T>& items) {
		std::ranges::sort(items, [](auto const& a, auto const& b) { return std::tie(a.Path, a.Line) < std::tie(b.Path, b.Line); });
	}
}

std::vector<CallerInfo> FindCallersInText(std::string_view text, std::string const& path, std::string const& name,
	std::vector<SymbolDef> const& definitions) {
	return GroupByCaller(FindCallSites(text, name), path, name, definitions);
}

std::vector<CallerInfo> FindMemberCallersInText(std::string_view text, std::string const& path, std::string const& member,
	std::vector<SymbolDef> const& definitions) {
	return GroupByCaller(FindMemberCallSites(text, member), path, member, definitions);
}

std::vector<PointerAssignment> FindAssignmentsInText(std::string_view source, std::string const& path, std::string_view function,
	std::string_view structName, std::string_view member) {
	std::vector<PointerAssignment> found;
	auto blanked = BlankCommentsAndStrings(source);
	std::string_view text = blanked;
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
	auto lineOf = [&](size_t offset) {
		auto line = static_cast<uint32_t>(std::count(text.begin(), text.begin() + offset, '\n'));
		auto start = text.rfind('\n', offset == 0 ? 0 : offset - 1);
		return std::pair{ line, static_cast<uint32_t>(start == std::string_view::npos ? offset : offset - start - 1) };
	};

	// struct TYPE [qualifiers] object[...] = {
	for (size_t at = text.find("struct"); at != std::string_view::npos; at = text.find("struct", at + 6)) {
		if ((at > 0 && IsIdentChar(text[at - 1])) || (at + 6 < text.size() && IsIdentChar(text[at + 6])))
			continue;
		size_t i = at + 6;
		auto type = identifierAt(i);
		if (type.empty() || (!structName.empty() && type != structName))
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
		// the initializer's block
		int depth = 0;
		size_t close = open;
		for (; close < text.size(); close++) {
			if (text[close] == '{')
				depth++;
			else if (text[close] == '}' && --depth == 0)
				break;
		}
		auto block = text.substr(open, close - open);
		// .member = [&]function followed by , or }
		for (size_t dot = block.find('.'); dot != std::string_view::npos; dot = block.find('.', dot + 1)) {
			size_t j = dot + 1;
			auto name = [&] {
				auto start = j;
				while (j < block.size() && IsIdentChar(block[j]))
					j++;
				return block.substr(start, j - start);
			}();
			if (name.empty() || !IsIdentStart(name[0]) || (!member.empty() && name != member))
				continue;
			while (j < block.size() && (block[j] == ' ' || block[j] == '\t'))
				j++;
			if (j >= block.size() || block[j] != '=' || (j + 1 < block.size() && block[j + 1] == '='))
				continue;
			j++;
			while (j < block.size() && (block[j] == ' ' || block[j] == '\t' || block[j] == '\r' || block[j] == '\n' || block[j] == '&'))
				j++;
			auto valueStart = j;
			while (j < block.size() && IsIdentChar(block[j]))
				j++;
			auto value = block.substr(valueStart, j - valueStart);
			if (value.empty() || !IsIdentStart(value[0]) || IsCKeyword(value) || (!function.empty() && value != function))
				continue;
			auto end = block.find_first_not_of(" \t\r\n", j);
			if (end != std::string_view::npos && block[end] != ',' && block[end] != '}')
				continue;   // an expression, not a function's name
			auto [line, column] = lineOf(open + valueStart);
			found.push_back({ std::string(value), std::string(type), std::string(name), std::string(object), path, line, column });
		}
		at = close;
	}
	return found;
}

std::vector<CallerInfo> FindCallers(std::vector<std::unique_ptr<IContentReader>> readers,
	std::vector<SourceFile> const& files, std::string const& name, std::stop_token stop) {
	auto all = ForEachFile<CallerInfo>(readers, files, stop, [&](std::string const& text, std::string const& path, CParser& parser) {
		// a cheap look first: most files that use the name don't call it
		if (FindCallSites(text, name).empty())
			return std::vector<CallerInfo>{};
		return FindCallersInText(text, path, name, parser.Parse(text));
		});
	SortByPlace(all);
	return all;
}

CallersResult FindCallersAndAssignments(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	std::string const& name, std::stop_token stop) {
	std::mutex lock;
	CallersResult result;
	auto callers = ForEachFile<CallerInfo>(readers, files, stop, [&](std::string const& text, std::string const& path, CParser& parser) {
		auto assignments = FindAssignmentsInText(text, path, name, {}, {});
		if (!assignments.empty()) {
			std::lock_guard guard(lock);
			std::ranges::move(assignments, std::back_inserter(result.Assignments));
		}
		if (FindCallSites(text, name).empty())
			return std::vector<CallerInfo>{};
		return FindCallersInText(text, path, name, parser.Parse(text));
		});
	result.Callers = std::move(callers);
	SortByPlace(result.Callers);
	SortByPlace(result.Assignments);
	return result;
}

std::vector<CallerInfo> FindMemberCallers(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	std::string const& member, std::stop_token stop) {
	auto all = ForEachFile<CallerInfo>(readers, files, stop, [&](std::string const& text, std::string const& path, CParser& parser) {
		if (FindMemberCallSites(text, member).empty())
			return std::vector<CallerInfo>{};
		return FindMemberCallersInText(text, path, member, parser.Parse(text));
		});
	SortByPlace(all);
	return all;
}

std::vector<PointerAssignment> FindAssignments(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	std::string const& structName, std::string const& member, std::stop_token stop) {
	auto all = ForEachFile<PointerAssignment>(readers, files, stop, [&](std::string const& text, std::string const& path, CParser&) {
		return FindAssignmentsInText(text, path, {}, structName, member);
		});
	SortByPlace(all);
	return all;
}
