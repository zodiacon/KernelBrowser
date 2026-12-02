#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

//
// Reading C types and calls out of source text, without a full parse: enough to follow p->member to its struct and
// to list who calls a function.
//

// The struct, union or typedef a declaration's type names, from the text before the declared name:
// "const struct task_struct __rcu *" -> task_struct (a tag); "spinlock_t " -> spinlock_t (a typedef, maybe);
// "unsigned long " -> none.
struct TypeName {
	std::string Name;
	bool Tag{ false };          // struct/union/enum NAME, not a typedef
	bool operator==(TypeName const&) const = default;
};
std::optional<TypeName> TypeFromDeclaration(std::string_view textBeforeName);

// What a typedef names: "typedef struct foo foo_t;" -> foo (a tag); "typedef u32 my_t;" -> u32; an anonymous
// "typedef struct { ... } foo_t;" -> none (its members are the typedef's)
std::optional<TypeName> TypedefTarget(std::string_view typedefText);

// The calls to name in the text (name followed by '(' in code, not p->name( or p.name( ), 0-based
struct CallSite {
	uint32_t Line{ 0 }, Column{ 0 };
};
std::vector<CallSite> FindCallSites(std::string_view text, std::string_view name);

// The functions (and function-like macros) a body calls, each once, in order of their first call
std::vector<std::string> FindCallees(std::string_view body);
