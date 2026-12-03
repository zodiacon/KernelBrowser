#pragma once

#include <functional>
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

// A C declaration of the word at offset i in (blanked) text: a type before it ("struct rq *rq", "int cpu"), something
// like ; = , ) [ after it; or a DEFINE_X(word) / DECLARE_X(word) macro
bool IsDeclarationAt(std::string_view text, size_t i, size_t length);

// Where name is last declared (a parameter or a local) in a function's text, from its start through end; the offset
std::optional<size_t> FindDeclaration(std::string_view functionText, std::string_view name, size_t end);

// The declaration's text before the name at offset (its type: "struct task_struct *"), back to the previous ; { } ( ,
std::string DeclarationPrefix(std::string_view text, size_t offset);

// A call's arguments (the text between its parentheses), split at the commas outside nested brackets, trimmed
std::vector<std::string> SplitArguments(std::string_view inside);

// container_of(ptr, struct foo, member), list_entry(), rb_entry() and the like name their result's type: it, for one
// of them; nullopt for anything else
std::optional<TypeName> ContainerType(std::string_view macro, std::string_view arguments);

// list_next_entry(pos, member) and the like return what their first argument points to: true for those
bool ReturnsFirstArgumentType(std::string_view macro);

// The calls to name in the text (name followed by '(' in code, not p->name( or p.name( ), 0-based
struct CallSite {
	uint32_t Line{ 0 }, Column{ 0 };
};
std::vector<CallSite> FindCallSites(std::string_view text, std::string_view name);

// Calls through members in a body: f->f_op->open(...) is { "f", "f_op", "open" } at open's offset. Calls on
// something else (an expression in parentheses) aren't listed.
struct MemberCall {
	size_t Offset{ 0 };
	std::vector<std::string> Chain;     // the root, the members, the called member last
	bool RootIsCall{ false };           // the root is a call's result: Chain[0] is the function, these its arguments
	std::string RootArguments;
	std::optional<TypeName> CastType;   // the root is a cast's result (Chain[0] is "")
};
std::vector<MemberCall> FindMemberCalls(std::string_view body);

// In blanked text, the access chain ending in the name at start: f->f_op->open is { f, f_op, open }, from f; nullopt when
// no . or -> comes before the name, or what's before it isn't a name, a call (foo(x)->a) or a cast ((struct foo *)p)->a
struct AccessChain {
	std::vector<std::string> Names;
	size_t Start{ 0 };   // the root's offset
	// the root is a call's result (Names[0] is the function, these its arguments) or a cast's (Names[0] is "")
	bool RootIsCall{ false };
	std::string RootArguments;
	std::optional<TypeName> CastType;
};
std::optional<AccessChain> AccessChainAt(std::string_view text, size_t start, size_t length);
// whether . or -> comes before the name at start (blanked text)
bool IsMemberAccess(std::string_view text, size_t start);

// The functions (and function-like macros) a body calls, each once, in order of their first call
std::vector<std::string> FindCallees(std::string_view body);

// A function-like macro's call expanded one level: definition is the #define's text (continuation lines joined or
// not), arguments the text between the call's parentheses. Parameters are replaced by the arguments, #param by the
// argument quoted, a ## b pasted, ... and name... by the rest of the arguments (__VA_ARGS__ or name); white space
// is collapsed. nullopt when the macro takes no parameters or the arguments don't fit.
// __VA_OPT__(x) is x when there are more arguments: when expandArguments is given, once it has expanded them (a
// macro that expands to nothing counts as none), else as written.
std::optional<std::string> ExpandMacro(std::string_view definition, std::string_view arguments,
	std::function<std::string(std::string const&)> const& expandArguments = {});

// text, followed by the expansions of the calls in it that expand gives (a name and its arguments' text), and theirs,
// to depth levels: what a macro calling other macros comes to (DEFINE_LOCK_GUARD_1's typedefs are its callees')
std::string ExpandNested(std::string text, std::function<std::optional<std::string>(std::string const& name,
	std::string const& arguments)> const& expand, int depth = 3);
