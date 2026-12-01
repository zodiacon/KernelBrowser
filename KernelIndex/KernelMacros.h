#pragma once

#include "Symbols.h"
#include <string_view>

//
// What the indexer knows about the kernel's macros, so a parser that doesn't run the preprocessor
// still finds the definitions. The definer list follows the kernel's own scripts/tags.sh.
//
namespace KernelMacros {
	// Attributes and annotations that are blanked out before parsing (__init, __user, __rcu...)
	bool IsAnnotation(std::string_view name) noexcept;
	// The same, with an argument list that's blanked out with them (__aligned(8), __printf(1, 2)...)
	bool IsFunctionLikeAnnotation(std::string_view name) noexcept;

	// A macro whose invocation defines a symbol: SYSCALL_DEFINE3(openat, ...) defines sys_openat
	struct DefinerRule {
		std::string_view Macro;
		int Argument;               // which argument is the name
		SymbolKind Kind;
		std::string_view Prefix;    // prepended to the name
		bool FileScopeOnly;         // DEFINE_MUTEX in a function is a local
	};

	DefinerRule const* FindDefiner(std::string_view name) noexcept;
}
