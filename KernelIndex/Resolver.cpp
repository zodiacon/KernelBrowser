#include "pch.h"
#include "Resolver.h"

namespace {
	int KindScore(SymbolKind kind) noexcept {
		switch (kind) {
			case SymbolKind::Function: return 100;
			case SymbolKind::Macro: return 90;
			case SymbolKind::Config: return 95;
			case SymbolKind::Struct:
			case SymbolKind::Union:
			case SymbolKind::Enum: return 85;
			case SymbolKind::Typedef: return 80;
			case SymbolKind::Variable:
			case SymbolKind::Enumerator: return 75;
			case SymbolKind::Member: return 40;
			case SymbolKind::Declaration: return 30;
		}
		return 0;
	}

	bool IsTag(SymbolKind kind) noexcept {
		return kind == SymbolKind::Struct || kind == SymbolKind::Union || kind == SymbolKind::Enum;
	}

	std::string_view Directory(std::string_view path) noexcept {
		auto slash = path.find_last_of('/');
		return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
	}

	int PathScore(std::string_view path, LookupContext const& context) {
		int score = 0;
		if (path == context.CurrentPath)
			score += 50;
		else if (Directory(path) == Directory(context.CurrentPath))
			score += 25;

		if (path.starts_with("arch/")) {
			auto prefix = std::format("arch/{}/", context.PreferredArch);
			score += path.starts_with(prefix) ? 15 : -40;
		}
		// tools/ and the like carry their own copies of kernel headers: below anything in the kernel proper
		if (path.starts_with("tools/") || path.starts_with("samples/") || path.starts_with("scripts/"))
			score -= 100;
		// the fallback for architectures without their own header: the preferred architecture's wins
		if (path.starts_with("include/asm-generic/") || path.starts_with("include/uapi/asm-generic/"))
			score -= 30;
		else if (path.starts_with("include/") || path.starts_with("kernel/") || path.starts_with("mm/"))
			score += 5;
		return score;
	}
}

std::vector<RankedDefinition> RankDefinitions(std::vector<DefinitionLocation> definitions, LookupContext const& context) {
	auto keepIf = [&](auto pred) {
		if (std::ranges::any_of(definitions, pred))
			std::erase_if(definitions, [&](auto const& d) { return !pred(d); });
	};

	switch (context.Hint) {
		case LookupHint::Tag:
			keepIf([](auto const& d) { return IsTag(d.Kind); });
			break;
		case LookupHint::Member:
			keepIf([](auto const& d) { return d.Kind == SymbolKind::Member; });
			break;
		default:
			keepIf([](auto const& d) { return d.Kind != SymbolKind::Member; });
			break;
	}

	std::vector<RankedDefinition> ranked;
	ranked.reserve(definitions.size());
	for (auto& d : definitions) {
		auto score = KindScore(d.Kind) + PathScore(d.Path, context);
		ranked.push_back({ std::move(d), score });
	}
	std::ranges::stable_sort(ranked, [](auto const& a, auto const& b) {
		if (a.Score != b.Score)
			return a.Score > b.Score;
		if (a.Location.Path != b.Location.Path)
			return a.Location.Path < b.Location.Path;
		return a.Location.Line < b.Location.Line;
		});
	return ranked;
}

bool IsConfident(std::vector<RankedDefinition> const& ranked) noexcept {
	return ranked.size() == 1 || (ranked.size() > 1 && ranked[0].Score - ranked[1].Score >= 40);
}
