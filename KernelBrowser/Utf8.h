#pragma once

#include <string>
#include <string_view>

// The index and Scintilla speak UTF-8; Windows speaks UTF-16
inline std::wstring ToWide(std::string_view s) {
	if (s.empty())
		return {};
	auto len = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	std::wstring result(len, L'\0');
	::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), result.data(), len);
	return result;
}

inline std::string ToUtf8(std::wstring_view s) {
	if (s.empty())
		return {};
	auto len = ::WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
	std::string result(len, '\0');
	::WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), result.data(), len, nullptr, nullptr);
	return result;
}
