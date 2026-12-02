#pragma once

#include "SourceProvider.h"
#include "Symbols.h"
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

//
// Who calls a function: its call sites in the given files (those the index says use the name), grouped by the
// function (or macro) they're in.
//
struct CallerInfo {
	std::string Name;           // the calling function or macro
	SymbolKind Kind{ SymbolKind::Function };
	std::string Path;
	uint32_t Line{ 0 }, Column{ 0 };        // the caller's definition (its name)
	uint32_t SiteLine{ 0 }, SiteColumn{ 0 }; // its first call
	uint32_t Calls{ 0 };
};

// one thread per reader; by path, then line
std::vector<CallerInfo> FindCallers(std::vector<std::unique_ptr<IContentReader>> readers,
	std::vector<SourceFile> const& files, std::string const& name, std::stop_token stop);

// the callers in one file's text (what FindCallers does for each file)
std::vector<CallerInfo> FindCallersInText(std::string_view text, std::string const& path, std::string const& name,
	std::vector<SymbolDef> const& definitions);
