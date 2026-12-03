#pragma once

#include "Symbols.h"
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct TSParser;

//
// Finds the definitions in one C source or header, without preprocessing:
// 1. Prescan: kernel annotations (__init, __user, __aligned(8)...) are blanked out, keeping every byte offset
//    and line where it was, and definer macros (SYSCALL_DEFINE3(openat, ...), DEFINE_MUTEX(x)...) are collected.
// 2. tree-sitter parses the cleaned text, which recovers from what's left (other macros) locally.
// Not thread safe: each indexing thread has its own.
//
class CParser {
public:
	CParser();
	~CParser();
	CParser(CParser const&) = delete;
	CParser& operator=(CParser const&) = delete;

	// macros that make types (a #define pasting a struct's or typedef's name: SEQCOUNT_LOCKNAME, DEFINE_CLASS): their
	// #define's text by name: every distinct one (DECLARE_EVENT_CLASS is defined again at each stage of the tracing
	// headers), sorted (the same index whatever order the headers are read in). A file's own are found as it's
	// parsed; others' (the headers') are given.
	using Generators = std::unordered_map<std::string, std::vector<std::string>>;
	static void SortGenerators(Generators& generators);
	// a file's function-like #defines, all of them (by name); then those making types: pasting a struct's or typedef's
	// name, or calling one that does (DEFINE_LOCK_GUARD_1 calls __DEFINE_UNLOCK_GUARD)
	static void FindMacros(std::string_view source, Generators& macros);
	static Generators SelectGenerators(Generators macros);
	// both, for one file's text
	static void FindGenerators(std::string_view source, Generators& generators);

	std::vector<SymbolDef> Parse(std::string_view source, Generators const* generators = nullptr);

	struct PrescanResult {
		std::string Text;                       // same length and lines as the source
		std::vector<SymbolDef> Definitions;     // from definer macros, and the types generators make
	};
	static PrescanResult Prescan(std::string_view source, Generators const* generators = nullptr);

private:
	TSParser* m_Parser;
};
