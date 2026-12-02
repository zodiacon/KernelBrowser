#pragma once

#include "Symbols.h"
#include <functional>
#include <optional>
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
	std::string Type;                                   // bool, tristate, int, hex, string ("" if not said)
	std::vector<std::string> DependsOn, Selects, Implies;
	std::vector<std::string> Defaults;                  // "y", "m if FOO", "0x100" (def_bool's too)
};
KconfigEntry ParseKconfigEntry(std::string_view lines);

// What encloses a line of a Kconfig file: its if blocks' conditions, its menus' and choice's "depends on" (all of
// which the entries inside depend on), and a description of each ("if FOO", "menu \"Bar\"", "choice \"Baz\"").
// Only the file's own: what encloses the "source" of it isn't seen.
struct KconfigScope {
	std::vector<std::string> Conditions;
	std::vector<std::string> Blocks;
	std::string Choice;                                 // the choice's prompt, when in one
};
KconfigScope KconfigEnclosing(std::string_view text, uint32_t line);

// An expression's tristate value (0 n, 1 m, 2 y) with the symbols' values from value ("y", "m", "" or "n" when not
// set, or a number or string): ! && || = != < > <= >= and parentheses; nullopt when it can't be read
std::optional<int> EvaluateKconfig(std::string_view expression, std::function<std::string(std::string const&)> const& value);

// The symbols an expression names (A && (B || !C) = m: A, B, C), not y, m, n or quoted strings
std::vector<std::string> KconfigSymbols(std::string_view expression);

// Every select and imply in a Kconfig file, and the entries of one that select or imply name (FOO, no CONFIG_):
// (the entry's name, true for imply)
struct KconfigSelect {
	std::string Selector, Target;
	bool Imply{ false };
	std::string Condition;      // select FOO if BAR: BAR ("" when always)
};
std::vector<KconfigSelect> KconfigSelects(std::string_view text);
std::vector<std::pair<std::string, bool>> KconfigSelectors(std::string_view text, std::string_view name);

// The Makefile-ish text with '#' comments blanked (offsets kept), for collecting identifiers
std::string BlankMakefileComments(std::string_view text);
