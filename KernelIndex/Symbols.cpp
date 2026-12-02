#include "pch.h"
#include "Symbols.h"

std::string_view SymbolKindName(SymbolKind kind) noexcept {
	switch (kind) {
		case SymbolKind::Function: return "function";
		case SymbolKind::Declaration: return "declaration";
		case SymbolKind::Macro: return "macro";
		case SymbolKind::Struct: return "struct";
		case SymbolKind::Union: return "union";
		case SymbolKind::Enum: return "enum";
		case SymbolKind::Enumerator: return "enumerator";
		case SymbolKind::Typedef: return "typedef";
		case SymbolKind::Variable: return "variable";
		case SymbolKind::Member: return "member";
		case SymbolKind::Config: return "config";
		case SymbolKind::Heading: return "heading";
		case SymbolKind::Label: return "label";
	}
	return "?";
}

namespace {
	bool EndsWith(std::string_view s, std::string_view suffix) noexcept {
		return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
	}
}

SourceLanguage LanguageFromPath(std::string_view path) noexcept {
	auto slash = path.find_last_of('/');
	auto name = slash == std::string_view::npos ? path : path.substr(slash + 1);

	if (name == "Makefile" || name == "Kbuild" || name.starts_with("Makefile.") || EndsWith(name, ".mk"))
		return SourceLanguage::Makefile;
	if (name.starts_with("Kconfig"))
		return SourceLanguage::Kconfig;

	auto dot = name.find_last_of('.');
	if (dot == std::string_view::npos)
		return SourceLanguage::Unknown;
	auto ext = name.substr(dot + 1);

	if (ext == "c" || ext == "h")
		return SourceLanguage::C;
	if (ext == "S" || ext == "s")
		return SourceLanguage::Asm;
	if (ext == "dts" || ext == "dtsi")
		return SourceLanguage::DeviceTree;
	if (ext == "rs")
		return SourceLanguage::Rust;
	if (ext == "rst")
		return SourceLanguage::Rst;
	if (ext == "txt")
		return SourceLanguage::Text;
	return SourceLanguage::Unknown;
}
