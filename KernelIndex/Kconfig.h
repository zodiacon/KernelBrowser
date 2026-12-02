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

// The Makefile-ish text with '#' comments blanked (offsets kept), for collecting identifiers
std::string BlankMakefileComments(std::string_view text);
