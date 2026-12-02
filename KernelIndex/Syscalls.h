#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//
// System calls and ioctl commands.
//
// A syscall table (arch/x86/entry/syscalls/syscall_64.tbl, scripts/syscall.tbl...): "<number> <abi> <name>
// [<entry point> [<compat entry point>]]" a line, '#' comments.
//
struct SyscallEntry {
	uint32_t Number{ 0 };
	std::string Abi, Name, Entry, Compat;    // Entry "" for a reserved number
	uint32_t Line{ 0 };                       // 0-based, in the table
};
std::vector<SyscallEntry> ParseSyscallTable(std::string_view text);

// Where an architecture's table is, most likely first (its 64-bit one, then its only one, then the generic table
// scripts/syscall.tbl that arm64, riscv and the newer ones use)
std::vector<std::string> SyscallTablePaths(std::string const& arch);

// An ioctl command's definition: #define NAME _IO(type, nr), _IOR / _IOW / _IOWR(type, nr, argument type)
struct IoctlDefine {
	std::string Name;
	std::string Direction;      // "none", "read", "write", "read/write" (as the user program sees it: _IOR reads)
	std::string Type, Number, Argument;
};
std::optional<IoctlDefine> ParseIoctlDefine(std::string_view line);

// The regular expression (PCRE2, a line) that finds them
constexpr char const* IoctlDefinePattern = R"(^[ \t]*#[ \t]*define[ \t]+\w+[ \t]+_IO(R|W|WR)?[ \t]*\()";   // not \s: it goes across lines
