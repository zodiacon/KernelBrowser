#pragma once

#include "SourceProvider.h"
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

struct SearchOptions {
	std::string Pattern;
	bool MatchCase{ false };
	bool WholeWord{ false };
	bool Regex{ false };            // PCRE2 syntax; ^ and $ match at lines
	bool CodeOnly{ false };         // not in comments, strings or #include paths
	size_t MaxHits{ 100'000 };      // the search stops there
};

struct SearchHit {
	std::string Path;
	uint32_t Line{ 0 };             // 0-based
	uint32_t Column{ 0 };           // bytes into the line
	uint32_t Length{ 0 };           // bytes
	std::string Text;               // the line (the first 512 bytes)
};

struct SearchStats {
	size_t Files{ 0 };              // to search
	size_t Searched{ 0 };
	size_t Hits{ 0 };
	bool Truncated{ false };        // MaxHits reached
	bool Cancelled{ false };
	double Seconds{ 0 };
	std::string Error;              // a bad regular expression
};

//
// Finds a literal or a regular expression in text.
//
class TextMatcher {
public:
	TextMatcher();
	~TextMatcher();
	TextMatcher(TextMatcher const&) = delete;
	TextMatcher& operator=(TextMatcher const&) = delete;

	// false with the error for a bad regular expression (or an empty pattern)
	bool Compile(SearchOptions const& options, std::string& error);
	// each match in order, as an offset and a length; found returns false to stop. Thread safe once compiled.
	void FindAll(std::string_view text, std::function<bool(size_t offset, size_t length)> const& found) const;

private:
	SearchOptions m_Options;
	std::string m_Needle;           // lower case unless MatchCase
	struct Regex;
	std::unique_ptr<Regex> m_Regex;
};

// A file filter: patterns separated by ';' or ','. One without '/' is matched with the file name ("*.c", "Kconfig*"),
// one with '/' with the path ("arch/*/kernel/*.c"), and one without wildcards is also a directory ("drivers/net").
// '!' before a pattern leaves those files out. Empty (or only exclusions): every file.
bool MatchesFileFilter(std::string_view path, std::string_view filter);

// '*' (any run, '/' included) and '?' (one character), case sensitive
bool WildcardMatch(std::string_view text, std::string_view pattern) noexcept;

//
// Searches files on a pool of threads, one per reader, which the caller creates (on its own thread: a provider
// isn't thread safe). Hits are handed over in batches, from any of the threads but one at a time, in no particular
// order. Runs on the calling thread until done or stopped.
//
class TextSearch {
public:
	using HitsCallback = std::function<void(std::vector<SearchHit>&& hits)>;
	using ProgressCallback = std::function<void(size_t done, size_t total)>;

	static SearchStats Run(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
		SearchOptions const& options, std::stop_token stop, HitsCallback const& onHits, ProgressCallback const& progress = {});

	// the hits in one file's text (also what Run does for each file)
	static std::vector<SearchHit> SearchText(TextMatcher const& matcher, SearchOptions const& options,
		std::string const& path, std::string_view text, size_t maxHits = SIZE_MAX);
};
