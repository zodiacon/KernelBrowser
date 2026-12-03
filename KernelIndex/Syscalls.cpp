#include "pch.h"
#include "Syscalls.h"
#include "CodeText.h"

namespace {
	std::string_view Trim(std::string_view s) {
		constexpr std::string_view spaces = " \t\r\n";
		auto start = s.find_first_not_of(spaces);
		if (start == std::string_view::npos)
			return {};
		return s.substr(start, s.find_last_not_of(spaces) + 1 - start);
	}
}

std::vector<SyscallEntry> ParseSyscallTable(std::string_view text) {
	std::vector<SyscallEntry> entries;
	uint32_t line = 0;
	for (size_t start = 0; start < text.size(); line++) {
		auto end = text.find('\n', start);
		if (end == std::string_view::npos)
			end = text.size();
		auto l = text.substr(start, end - start);
		start = end + 1;
		if (auto hash = l.find('#'); hash != std::string_view::npos)
			l = l.substr(0, hash);
		// the fields, apart by spaces and tabs
		std::vector<std::string_view> fields;
		for (size_t i = 0; i < l.size();) {
			while (i < l.size() && (l[i] == ' ' || l[i] == '\t' || l[i] == '\r'))
				i++;
			auto from = i;
			while (i < l.size() && l[i] != ' ' && l[i] != '\t' && l[i] != '\r')
				i++;
			if (i > from)
				fields.push_back(l.substr(from, i - from));
		}
		if (fields.size() < 3)
			continue;
		uint32_t number = 0;
		auto [ptr, error] = std::from_chars(fields[0].data(), fields[0].data() + fields[0].size(), number);
		if (error != std::errc() || ptr != fields[0].data() + fields[0].size())
			continue;
		SyscallEntry entry{ number, std::string(fields[1]), std::string(fields[2]) };
		// "sys_foo/ptregs" (older x86 tables): the function's name
		auto entryPoint = [](std::string_view f) { return f == "-" ? std::string() : std::string(f.substr(0, f.find('/'))); };
		if (fields.size() > 3)
			entry.Entry = entryPoint(fields[3]);
		if (fields.size() > 4)
			entry.Compat = entryPoint(fields[4]);
		entry.Line = line;
		entries.push_back(std::move(entry));
	}
	return entries;
}

std::vector<std::string> SyscallTablePaths(std::string const& arch) {
	auto a = "arch/" + arch;
	return { a + "/entry/syscalls/syscall_64.tbl", a + "/tools/syscall_64.tbl", a + "/kernel/syscalls/syscall_n64.tbl",
		a + "/tools/syscall.tbl", a + "/kernel/syscalls/syscall.tbl", a + "/entry/syscalls/syscall_32.tbl",
		a + "/tools/syscall_32.tbl", a + "/kernel/syscalls/syscall_n32.tbl", a + "/kernel/syscalls/syscall_o32.tbl",
		"scripts/syscall.tbl" };
}

std::optional<std::string> SyscallParameters(std::string_view text) {
	auto define = text.find("SYSCALL_DEFINE");
	auto open = text.find('(', define == std::string_view::npos ? 0 : define);
	if (open == std::string_view::npos)
		return std::nullopt;
	// the arguments, apart at the commas outside parentheses
	std::vector<std::string> arguments;
	std::string current;
	int depth = 0;
	bool closed = false;
	for (size_t i = open + 1; i < text.size(); i++) {
		char c = text[i];
		if (c == '(')
			depth++;
		else if (c == ')' && depth-- == 0) {
			closed = true;
			break;
		}
		if (c == ',' && depth == 0) {
			arguments.emplace_back(Trim(current));
			current.clear();
			continue;
		}
		current += c == '\t' || c == '\n' || c == '\r' ? ' ' : c;
	}
	if (!closed)
		return std::nullopt;
	arguments.emplace_back(Trim(current));
	// spaces collapsed
	for (auto& a : arguments) {
		std::string collapsed;
		for (char c : a)
			if (c != ' ' || (!collapsed.empty() && collapsed.back() != ' '))
				collapsed += c;
		a = collapsed;
	}
	if (define == std::string_view::npos) {
		// a plain function: its parameters as written
		std::string list;
		for (auto const& a : arguments)
			list += (list.empty() ? "" : ", ") + a;
		return list.empty() ? std::string("void") : list;
	}
	// SYSCALL_DEFINEn(name, type, arg, type, arg...)
	if (arguments.empty() || (arguments.size() - 1) % 2 != 0)
		return std::nullopt;
	if (arguments.size() == 1)
		return std::string("void");
	std::string list;
	for (size_t i = 1; i + 1 < arguments.size(); i += 2) {
		auto const& type = arguments[i];
		list += (list.empty() ? "" : ", ") + type + (type.ends_with('*') ? "" : " ") + arguments[i + 1];
	}
	return list;
}

IoctlEncoding IoctlEncodingFor(std::string const& arch) {
	if (arch == "alpha" || arch == "mips" || arch == "powerpc" || arch == "sparc")
		return { 13, 3, 1, 4, 2 };
	if (arch == "parisc")
		return { 14, 2, 0, 2, 1 };
	return {};
}

uint64_t EncodeIoctl(IoctlEncoding const& encoding, std::string const& direction, uint64_t type, uint64_t number, uint64_t size) {
	uint64_t dir = direction == "read" ? encoding.Read : direction == "write" ? encoding.Write :
		direction == "read/write" ? (encoding.Read | encoding.Write) : encoding.None;
	auto sizeShift = 16u;
	auto dirShift = sizeShift + encoding.SizeBits;
	return (dir << dirShift) | ((size & ((1ull << encoding.SizeBits) - 1)) << sizeShift) | ((type & 0xff) << 8) | (number & 0xff);
}

std::optional<IoctlDefine> ParseIoctlDefine(std::string_view line) {
	line = Trim(line);
	if (!line.starts_with('#'))
		return std::nullopt;
	line = Trim(line.substr(1));
	if (!line.starts_with("define"))
		return std::nullopt;
	line = Trim(line.substr(6));
	size_t i = 0;
	while (i < line.size() && IsIdentChar(line[i]))
		i++;
	IoctlDefine define{ std::string(line.substr(0, i)) };
	auto rest = Trim(line.substr(i));
	static constexpr std::pair<std::string_view, std::string_view> kinds[] = {
		{ "_IOWR", "read/write" }, { "_IOR", "read" }, { "_IOW", "write" }, { "_IO", "none" } };
	for (auto [macro, direction] : kinds) {
		if (!rest.starts_with(macro))
			continue;
		auto open = Trim(rest.substr(macro.size()));
		if (!open.starts_with('('))
			continue;
		define.Direction = direction;
		// the arguments, apart at the commas outside parentheses
		std::vector<std::string> arguments;
		std::string current;
		int depth = 0;
		for (size_t j = 1; j < open.size(); j++) {
			char c = open[j];
			if (c == '(')
				depth++;
			else if (c == ')' && depth-- == 0)
				break;
			if (c == ',' && depth == 0) {
				arguments.emplace_back(Trim(current));
				current.clear();
				continue;
			}
			current += c;
		}
		arguments.emplace_back(Trim(current));
		if (arguments.size() < 2 || define.Name.empty())
			return std::nullopt;
		define.Type = arguments[0];
		define.Number = arguments[1];
		if (arguments.size() > 2)
			define.Argument = arguments[2];
		return define;
	}
	return std::nullopt;
}
