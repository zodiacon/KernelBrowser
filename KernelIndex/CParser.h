#pragma once

#include "Symbols.h"
#include <string>
#include <string_view>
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

	std::vector<SymbolDef> Parse(std::string_view source);

	struct PrescanResult {
		std::string Text;                       // same length and lines as the source
		std::vector<SymbolDef> Definitions;     // from definer macros
	};
	static PrescanResult Prescan(std::string_view source);

private:
	TSParser* m_Parser;
};
