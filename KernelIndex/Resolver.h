#pragma once

#include "SymbolDb.h"
#include <string>
#include <vector>

//
// What's around the identifier that was clicked: it narrows and orders the candidate definitions.
//
enum class LookupHint {
	None,
	Tag,        // after struct/union/enum
	Member,     // after -> or .
};

struct LookupContext {
	std::string Word;
	std::string CurrentPath;
	LookupHint Hint{ LookupHint::None };
	std::string PreferredArch{ "x86" };
};

struct RankedDefinition {
	DefinitionLocation Location;
	int Score;
};

// Filters by the hint and orders by score: kind, same file/directory, the preferred architecture, tools/ last
std::vector<RankedDefinition> RankDefinitions(std::vector<DefinitionLocation> definitions, LookupContext const& context);

// Whether the best candidate is clearly the one meant (jump to it without asking)
bool IsConfident(std::vector<RankedDefinition> const& ranked) noexcept;
