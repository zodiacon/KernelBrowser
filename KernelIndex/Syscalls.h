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

// Where an architecture's tables may be, most likely first (its 64-bit one, then its only one, its 32-bit and other
// ABIs' ones, then the generic scripts/syscall.tbl that riscv and the newer ones use)
std::vector<std::string> SyscallTablePaths(std::string const& arch);

// A system call's parameters from its definition's text (from the line SYSCALL_DEFINEn( or COMPAT_SYSCALL_DEFINEn(
// is on, to its ')' or further): "unsigned int fd, char __user *buf, size_t count"; "void" for none; a plain
// function's parameter list as written. nullopt when the text isn't either.
std::optional<std::string> SyscallParameters(std::string_view text);

// An ioctl command's definition: #define NAME _IO(type, nr), _IOR / _IOW / _IOWR(type, nr, argument type); DRM's
// DRM_IO(nr), DRM_IOR / DRM_IOW / DRM_IOWR(nr, argument type) are those with the type DRM_IOCTL_BASE
struct IoctlDefine {
	std::string Name;
	std::string Direction;      // "none", "read", "write", "read/write" (as the user program sees it: _IOR reads)
	std::string Type, Number, Argument;
};
// The text is the definition's line, with its continuation lines when it ends with \ (joined at them).
std::optional<IoctlDefine> ParseIoctlDefine(std::string_view text);

// How an architecture packs a command (_IOC): number in bits 0-7, type 8-15, size from 16 (14 bits, or 13), the
// direction above it (2 bits: none 0, write 1, read 2; alpha, mips, powerpc and sparc 3 bits: none 1, read 2,
// write 4; parisc 2 bits with read and write the other way)
struct IoctlEncoding {
	uint32_t SizeBits{ 14 }, DirBits{ 2 };
	uint32_t None{ 0 }, Write{ 1 }, Read{ 2 };
};
IoctlEncoding IoctlEncodingFor(std::string const& arch);
// direction: as ParseIoctlDefine gives it
uint64_t EncodeIoctl(IoctlEncoding const& encoding, std::string const& direction, uint64_t type, uint64_t number, uint64_t size);
// a command's value taken apart: the direction as ParseIoctlDefine gives it ("" for bits that aren't one), type,
// number, the argument's size
struct IoctlFields {
	std::string Direction;
	uint64_t Type{ 0 }, Number{ 0 }, Size{ 0 };
};
IoctlFields UnpackIoctl(IoctlEncoding const& encoding, uint64_t command);
// a command's value as typed: 0x40104d00, 0X..., 1074285824; nullopt for anything else
std::optional<uint64_t> ParseIoctlNumber(std::string_view text);

// Where a table names a command's handler: the command first in a macro's arguments or an initializer's braces, the
// handler after it (DRM_IOCTL_DEF(DRM_IOCTL_VERSION, drm_version, ...), { CMD, handler }); the caller checks that
// it's a function. Comments and strings are skipped; Line and Column are the command's, 0-based. macro: only in that
// macro's arguments (DRM_IOCTL_DEF_DRV, for a name as short as VERSION)
struct IoctlTableEntry {
	uint32_t Line{ 0 }, Column{ 0 };
	std::string Handler;
};
std::vector<IoctlTableEntry> FindIoctlTableEntries(std::string_view text, std::string_view name, std::string_view macro = {});

// The regular expression (PCRE2, a line) that finds them
constexpr char const* IoctlDefinePattern = R"(^[ \t]*#[ \t]*define[ \t]+\w+[ \t]+(DRM)?_IO(R|W|WR)?[ \t]*\()";   // not \s: it goes across lines
