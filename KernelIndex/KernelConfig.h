#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

//
// A kernel configuration (.config): CONFIG_FOO=y / m / a number / "a string". Options not listed are off ("# CONFIG_FOO
// is not set" or not there at all), so a .config should be a configured build's, not a defconfig.
//
struct KernelConfig {
	std::unordered_map<std::string, std::string> Values;    // CONFIG_FOO -> y, m, 123, "text"

	static std::optional<KernelConfig> Load(std::filesystem::path const& path);
	static KernelConfig Parse(std::string_view text);
	std::string const* Find(std::string_view name) const;
};

//
// The lines of C source that a configuration's #if's leave out, evaluated like the preprocessor would for this
// .config: CONFIG_ options, IS_ENABLED() and friends (=m counts for IS_ENABLED and IS_MODULE, not for #ifdef), and the
// file's own #define / #undef. A condition on something it can't know (BITS_PER_LONG, an arch macro from a header)
// is "unknown": that branch isn't dimmed, nor the ones after it that are taken only if it isn't. Nested branches are
// still evaluated.
//
struct InactiveRange {
	uint32_t First, Last;       // 0-based lines, inclusive: the lines between the directives
};

std::vector<InactiveRange> FindInactiveLines(std::string_view text, KernelConfig const& config);

// a #if expression's value: nullopt when it can't be known (exposed for testing)
std::optional<long long> EvaluateCondition(std::string_view expression, KernelConfig const& config,
	std::unordered_map<std::string, std::optional<long long>> const& defines = {});
