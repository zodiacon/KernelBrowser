#include "pch.h"
#include "TextSearch.h"
#include "CodeText.h"

#define PCRE2_STATIC
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

using namespace std::chrono_literals;

namespace {
	char Lower(char c) noexcept {
		return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
	}

	std::string_view Trim(std::string_view s) noexcept {
		while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
			s.remove_prefix(1);
		while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
			s.remove_suffix(1);
		return s;
	}
}

struct TextMatcher::Regex {
	pcre2_code* Code{ nullptr };
	~Regex() {
		if (Code)
			pcre2_code_free(Code);
	}
};

TextMatcher::TextMatcher() = default;
TextMatcher::~TextMatcher() = default;

bool TextMatcher::Compile(SearchOptions const& options, std::string& error) {
	m_Options = options;
	m_Regex.reset();
	if (options.Pattern.empty()) {
		error = "Nothing to search for";
		return false;
	}
	if (!options.Regex) {
		m_Needle = options.Pattern;
		if (!options.MatchCase)
			std::ranges::transform(m_Needle, m_Needle.begin(), Lower);
		return true;
	}

	auto pattern = options.WholeWord ? std::format("\\b(?:{})\\b", options.Pattern) : options.Pattern;
	uint32_t flags = PCRE2_MULTILINE | (options.MatchCase ? 0 : PCRE2_CASELESS);
	int code = 0;
	PCRE2_SIZE offset = 0;
	auto compiled = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pattern.data()), pattern.size(), flags, &code, &offset, nullptr);
	if (!compiled) {
		PCRE2_UCHAR message[256];
		pcre2_get_error_message(code, message, sizeof(message));
		error = std::format("{} (at {})", reinterpret_cast<char const*>(message), offset);
		return false;
	}
	pcre2_jit_compile(compiled, PCRE2_JIT_COMPLETE);   // interpreted if there's no JIT
	m_Regex = std::make_unique<Regex>();
	m_Regex->Code = compiled;
	return true;
}

void TextMatcher::FindAll(std::string_view text, std::function<bool(size_t, size_t)> const& found) const {
	if (m_Regex) {
		auto data = pcre2_match_data_create_from_pattern(m_Regex->Code, nullptr);
		PCRE2_SIZE start = 0;
		while (start <= text.size()) {
			int rc = pcre2_match(m_Regex->Code, reinterpret_cast<PCRE2_SPTR>(text.data()), text.size(), start,
				0, data, nullptr);
			if (rc < 0)
				break;
			auto ovector = pcre2_get_ovector_pointer(data);
			auto begin = ovector[0], end = ovector[1];
			if (end < begin)   // \K tricks
				break;
			if (end > begin && !found(begin, end - begin))
				break;
			// past this match; an empty one moves on a character (and to the next line, not across a match)
			start = end > begin ? end : end + 1;
		}
		pcre2_match_data_free(data);
		return;
	}

	std::string lowered;
	auto haystack = text;
	if (!m_Options.MatchCase) {
		lowered.resize(text.size());
		std::ranges::transform(text, lowered.begin(), Lower);
		haystack = lowered;
	}
	size_t pos = 0;
	while ((pos = haystack.find(m_Needle, pos)) != std::string_view::npos) {
		auto end = pos + m_Needle.size();
		bool word = !m_Options.WholeWord ||
			((pos == 0 || !IsIdentChar(text[pos - 1])) && (end >= text.size() || !IsIdentChar(text[end])));
		if (word) {
			if (!found(pos, m_Needle.size()))
				return;
			pos = end;
		}
		else {
			pos++;
		}
	}
}

bool WildcardMatch(std::string_view text, std::string_view pattern) noexcept {
	// greedy with backtracking to the last '*'
	size_t t = 0, p = 0, starP = std::string_view::npos, starT = 0;
	while (t < text.size()) {
		if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
			t++;
			p++;
		}
		else if (p < pattern.size() && pattern[p] == '*') {
			starP = p++;
			starT = t;
		}
		else if (starP != std::string_view::npos) {
			p = starP + 1;
			t = ++starT;
		}
		else {
			return false;
		}
	}
	while (p < pattern.size() && pattern[p] == '*')
		p++;
	return p == pattern.size();
}

bool MatchesFileFilter(std::string_view path, std::string_view filter) {
	auto slash = path.find_last_of('/');
	auto name = slash == std::string_view::npos ? path : path.substr(slash + 1);
	auto matches = [&](std::string_view pattern) {
		while (pattern.starts_with("./") || pattern.starts_with('/'))
			pattern.remove_prefix(pattern[0] == '/' ? 1 : 2);
		while (pattern.ends_with('/'))
			pattern.remove_suffix(1);
		if (pattern.empty())
			return true;
		bool wild = pattern.find_first_of("*?") != std::string_view::npos;
		if (pattern.find('/') == std::string_view::npos) {
			if (WildcardMatch(name, pattern))
				return true;
		}
		else if (WildcardMatch(path, pattern)) {
			return true;
		}
		// a directory: everything under it (the top-level one, or any with that name when it has no '/')
		if (!wild) {
			if (path.size() > pattern.size() && path.starts_with(pattern) && path[pattern.size()] == '/')
				return true;
			if (pattern.find('/') == std::string_view::npos) {
				auto key = std::format("/{}/", pattern);
				return std::format("/{}", path).find(key) != std::string::npos;
			}
		}
		return false;
	};

	bool anyInclude = false, included = false;
	size_t start = 0;
	while (start <= filter.size()) {
		auto end = filter.find_first_of(";,", start);
		auto part = Trim(filter.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
		if (!part.empty()) {
			if (part[0] == '!') {
				if (matches(Trim(part.substr(1))))
					return false;
			}
			else {
				anyInclude = true;
				if (!included && matches(part))
					included = true;
			}
		}
		if (end == std::string_view::npos)
			break;
		start = end + 1;
	}
	return !anyInclude || included;
}

std::vector<SearchHit> TextSearch::SearchText(TextMatcher const& matcher, SearchOptions const& options,
	std::string const& path, std::string_view text, size_t maxHits) {
	std::vector<SearchHit> hits;
	std::string blanked;
	auto searched = text;
	if (options.CodeOnly) {
		blanked = BlankCommentsAndStrings(text);
		searched = blanked;
	}

	// lines counted as the matches come, in order
	size_t lineStart = 0, scanned = 0;
	uint32_t line = 0;
	matcher.FindAll(searched, [&](size_t offset, size_t length) {
		for (auto i = scanned; i < offset; i++) {
			if (text[i] == '\n') {
				line++;
				lineStart = i + 1;
			}
		}
		scanned = offset;
		auto lineEnd = text.find('\n', lineStart);
		if (lineEnd == std::string_view::npos)
			lineEnd = text.size();
		auto lineText = text.substr(lineStart, std::min<size_t>(lineEnd - lineStart, 512));
		while (lineText.ends_with('\r'))
			lineText.remove_suffix(1);
		// a match running past its line (a regex's \s) is shown to the line's end
		auto column = offset - lineStart;
		auto shown = std::min(length, lineEnd - offset);
		hits.push_back({ path, line, static_cast<uint32_t>(column), static_cast<uint32_t>(shown), std::string(lineText) });
		return hits.size() < maxHits;
		});
	return hits;
}

SearchStats TextSearch::Run(std::vector<std::unique_ptr<IContentReader>> readers, std::vector<SourceFile> const& files,
	SearchOptions const& options, std::stop_token stop, HitsCallback const& onHits, ProgressCallback const& progress) {
	auto start = std::chrono::steady_clock::now();
	SearchStats stats;
	stats.Files = files.size();

	TextMatcher matcher;
	if (!matcher.Compile(options, stats.Error))
		return stats;

	std::mutex lock;
	std::vector<SearchHit> pending;
	auto lastFlush = std::chrono::steady_clock::now();
	std::atomic<size_t> next{ 0 }, done{ 0 }, hitCount{ 0 };
	std::atomic<bool> full{ false };

	auto flush = [&](bool force) {
		// under the lock
		auto now = std::chrono::steady_clock::now();
		bool due = force || now - lastFlush >= 100ms;
		if (!pending.empty() && (due || pending.size() >= 1000)) {
			onHits(std::move(pending));
			pending = {};
		}
		if (due) {
			lastFlush = now;
			if (progress)
				progress(done, files.size());
		}
	};

	{
		std::vector<std::jthread> workers;
		for (auto& reader : readers) {
			workers.emplace_back([&, reader = reader.get()] {
				while (!stop.stop_requested() && !full) {
					auto i = next++;
					if (i >= files.size())
						break;
					std::vector<SearchHit> hits;
					if (auto text = reader->Read(files[i])) {
						// binary files aren't searched
						if (std::memchr(text->data(), 0, std::min<size_t>(text->size(), 8000)) == nullptr)
							hits = SearchText(matcher, options, files[i].Path, *text, options.MaxHits);
					}
					done++;
					std::lock_guard guard(lock);
					if (!hits.empty() && !full) {
						auto room = options.MaxHits - hitCount;
						if (hits.size() >= room) {
							hits.resize(room);
							full = true;
						}
						hitCount += hits.size();
						std::ranges::move(hits, std::back_inserter(pending));
					}
					flush(false);
				}
				});
		}
	}
	{
		std::lock_guard guard(lock);
		flush(true);
	}

	stats.Searched = done;
	stats.Hits = hitCount;
	stats.Truncated = full;
	stats.Cancelled = stop.stop_requested();
	stats.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	return stats;
}
