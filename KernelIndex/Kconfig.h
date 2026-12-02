#pragma once

#include "Symbols.h"
#include <string>
#include <string_view>
#include <vector>

//
// Kconfig: the symbols a Kconfig file defines (config FOO, menuconfig FOO) as Config definitions named CONFIG_FOO,
// each ending before the next entry (so a hover can show its type, dependencies and help).
//
std::vector<SymbolDef> ParseKconfig(std::string_view text);

// An entry's (its lines, from "config FOO" on) attributes: its "depends on" expressions (a "depends on" each, and the
// enclosing if's aren't seen), what it selects and implies (with their "if ..." conditions dropped)
struct KconfigEntry {
	std::vector<std::string> DependsOn, Selects, Implies;
};
KconfigEntry ParseKconfigEntry(std::string_view lines);

// The symbols an expression names (A && (B || !C) = m: A, B, C), not y, m, n or quoted strings
std::vector<std::string> KconfigSymbols(std::string_view expression);

// Every select and imply in a Kconfig file, and the entries of one that select or imply name (FOO, no CONFIG_):
// (the entry's name, true for imply)
struct KconfigSelect {
	std::string Selector, Target;
	bool Imply{ false };
};
std::vector<KconfigSelect> KconfigSelects(std::string_view text);
std::vector<std::pair<std::string, bool>> KconfigSelectors(std::string_view text, std::string_view name);

// The Makefile-ish text with '#' comments blanked (offsets kept), for collecting identifiers
std::string BlankMakefileComments(std::string_view text);
