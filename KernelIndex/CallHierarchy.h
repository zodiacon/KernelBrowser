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

// A function stored in a struct's member by a designated initializer: struct TYPE object = { ... .member = function ... }
struct PointerAssignment {
	std::string Function, Struct, Member, Object;
	std::string Path;
	uint32_t Line{ 0 }, Column{ 0 };    // the function's name in the initializer
};

// what a file's initializers store; an empty function, struct or member matches any
std::vector<PointerAssignment> FindAssignmentsInText(std::string_view text, std::string const& path, std::string_view function,
	std::string_view structName, std::string_view member);

// calls through a member, x->member(...) and x.member(...), grouped by the function (or macro) they're in
std::vector<CallerInfo> FindMemberCallersInText(std::string_view text, std::string const& path, std::string const& member,
	std::vector<SymbolDef> const& definitions);

// What calls a function, directly and through the members it's stored in, in the given files (on a thread per reader)
struct CallersResult {
	std::vector<CallerInfo> Callers;
	std::vector<PointerAssignment> Assignments;
};
CallersResult FindCallersAndAssignments(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	std::string const& name, std::stop_token stop);
std::vector<CallerInfo> FindMemberCallers(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	std::string const& member, std::stop_token stop);
std::vector<PointerAssignment> FindAssignments(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	std::string const& structName, std::string const& member, std::stop_token stop);

// one thread per reader; by path, then line
std::vector<CallerInfo> FindCallers(std::vector<std::unique_ptr<IContentReader>> readers,
	std::vector<SourceFile> const& files, std::string const& name, std::stop_token stop);

// the callers in one file's text (what FindCallers does for each file)
std::vector<CallerInfo> FindCallersInText(std::string_view text, std::string const& path, std::string const& name,
	std::vector<SymbolDef> const& definitions);
