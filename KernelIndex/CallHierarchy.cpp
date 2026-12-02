#include "pch.h"
#include "CallHierarchy.h"
#include "CParser.h"
#include "CTypes.h"

std::vector<CallerInfo> FindCallersInText(std::string_view text, std::string const& path, std::string const& name,
	std::vector<SymbolDef> const& definitions) {
	std::vector<CallerInfo> callers;
	for (auto site : FindCallSites(text, name)) {
		// the innermost function or macro the call is in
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

std::vector<CallerInfo> FindCallers(std::vector<std::unique_ptr<IContentReader>> readers,
	std::vector<SourceFile> const& files, std::string const& name, std::stop_token stop) {
	std::mutex lock;
	std::vector<CallerInfo> all;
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
					// a cheap look first: most files that use the name don't call it
					if (!text || FindCallSites(*text, name).empty())
						continue;
					auto callers = FindCallersInText(*text, files[i].Path, name, parser.Parse(*text));
					std::lock_guard guard(lock);
					std::ranges::move(callers, std::back_inserter(all));
				}
				});
		}
	}
	std::ranges::sort(all, [](auto const& a, auto const& b) { return std::tie(a.Path, a.Line) < std::tie(b.Path, b.Line); });
	return all;
}
