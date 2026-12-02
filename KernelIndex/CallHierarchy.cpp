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

CallersResult FindCallersAndStores(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	std::string const& name, std::stop_token stop) {
	std::mutex lock;
	CallersResult result;
	auto callers = ForEachFile<CallerInfo>(readers, files, stop, [&](std::string const& text, std::string const& path, CParser& parser) {
		std::optional<std::vector<SymbolDef>> definitions;
		auto parsed = [&]() -> std::vector<SymbolDef> const& {
			if (!definitions)
				definitions = parser.Parse(text);
			return *definitions;
		};
		std::vector<CallerInfo> callers;
		if (!FindCallSites(text, name).empty())
			callers = FindCallersInText(text, path, name, parsed());
		// stored somewhere: "= name" in the text first, cheaply
		auto stored = FindFunctionStoresInText(text, path, name, {});
		if (!stored.empty()) {
			stored = FindFunctionStoresInText(text, path, name, parsed());
			std::lock_guard guard(lock);
			std::ranges::move(stored, std::back_inserter(result.Stores));
		}
		return callers;
		});
	result.Callers = std::move(callers);
	SortByPlace(result.Callers);
	SortByPlace(result.Stores);
	return result;
}

std::vector<MemberUse> FindMemberUses(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	std::string const& member, std::stop_token stop) {
	auto all = ForEachFile<MemberUse>(readers, files, stop, [&](std::string const& text, std::string const& path, CParser& parser) {
		if (FindMemberUsesInText(text, path, member, {}).empty())
			return std::vector<MemberUse>{};
		return FindMemberUsesInText(text, path, member, parser.Parse(text));
		});
	SortByPlace(all);
	return all;
}
std::vector<TypeUse> FindTypeUses(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	std::string const& type, std::stop_token stop) {
	auto all = ForEachFile<TypeUse>(readers, files, stop, [&](std::string const& text, std::string const& path, CParser& parser) {
		if (text.find(type) == std::string::npos)
			return std::vector<TypeUse>{};
		return FindTypeUsesInText(text, path, type, parser.Parse(text));
		});
	SortByPlace(all);
	return all;
}
