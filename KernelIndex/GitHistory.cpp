#include "pch.h"
#include "GitHistory.h"
#include "CParser.h"
#include "CodeText.h"
#include <git2.h>
#include <ctime>

namespace {
	struct Repository {
		git_repository* Repo{ nullptr };
		explicit Repository(std::string const& path) {
			static int init = git_libgit2_init();
			(void)init;
			git_repository_open(&Repo, path.c_str());
		}
		~Repository() {
			if (Repo)
				git_repository_free(Repo);
		}
		Repository(Repository const&) = delete;
		Repository& operator=(Repository const&) = delete;
	};

	std::string OidText(git_oid const* oid) {
		char buffer[GIT_OID_MAX_HEXSIZE + 1];
		git_oid_tostr(buffer, sizeof(buffer), oid);
		return buffer;
	}

	std::optional<git_oid> CommitOf(git_repository* repo, std::string const& version) {
		git_object* object = nullptr;
		if (git_revparse_single(&object, repo, (version + "^{commit}").c_str()) != 0)
			return std::nullopt;
		auto oid = *git_object_id(object);
		git_object_free(object);
		return oid;
	}

	std::string LastError() {
		auto error = git_error_last();
		return error && error->message ? error->message : "libgit2 failed";
	}
}

std::vector<std::string> GitFileKeys(std::string const& repository, std::vector<std::string> const& versions,
	std::string const& path) {
	std::vector<std::string> keys(versions.size());
	Repository r(repository);
	if (!r.Repo)
		return keys;
	for (size_t i = 0; i < versions.size(); i++) {
		git_object* tree = nullptr;
		if (git_revparse_single(&tree, r.Repo, (versions[i] + "^{tree}").c_str()) != 0)
			continue;
		git_tree_entry* entry = nullptr;
		if (git_tree_entry_bypath(&entry, reinterpret_cast<git_tree*>(tree), path.c_str()) == 0) {
			if (git_tree_entry_type(entry) == GIT_OBJECT_BLOB)
				keys[i] = OidText(git_tree_entry_id(entry));
			git_tree_entry_free(entry);
		}
		git_object_free(tree);
	}
	return keys;
}

std::vector<FileChange> FileChanges(std::vector<std::string> const& versions, std::vector<std::string> const& keys) {
	// oldest to newest, each version against the one before it
	std::vector<FileChange> changes;
	auto count = std::min(versions.size(), keys.size());
	for (size_t i = count; i-- > 0;) {
		auto older = i + 1 < count ? i + 1 : count;
		auto const& before = older < count ? keys[older] : std::string();
		auto const& now = keys[i];
		if (now == before)
			continue;
		auto previous = older < count ? versions[older] : std::string();
		if (before.empty())
			changes.push_back({ versions[i], previous, FileChange::Kind::Added });
		else if (now.empty())
			changes.push_back({ versions[i], previous, FileChange::Kind::Removed });
		else
			changes.push_back({ versions[i], previous, FileChange::Kind::Changed });
	}
	std::ranges::reverse(changes);   // newest first, as the versions
	return changes;
}

std::vector<FileChange> FileChanges(std::vector<std::string> const& versions, std::vector<std::string> const& keys,
	std::vector<std::string> const& paths, bool renames) {
	std::vector<FileChange> changes;
	auto count = std::min({ versions.size(), keys.size(), paths.size() });
	for (size_t i = count; i-- > 0;) {
		auto older = i + 1;
		auto const& before = older < count ? keys[older] : std::string();
		auto const& beforePath = older < count ? paths[older] : std::string();
		auto const& now = keys[i];
		bool moved = renames && !before.empty() && !now.empty() && beforePath != paths[i];
		if (now == before && !moved)
			continue;
		auto previous = older < count ? versions[older] : std::string();
		auto kind = before.empty() ? FileChange::Kind::Added : now.empty() ? FileChange::Kind::Removed :
			moved ? FileChange::Kind::Renamed : FileChange::Kind::Changed;
		changes.push_back({ versions[i], previous, kind, now.empty() ? beforePath : paths[i], beforePath });
	}
	std::ranges::reverse(changes);
	return changes;
}

namespace {
	// how much two texts have in common: the lines they share (as many times as both have them), of the longer's
	double Similarity(std::string_view a, std::string_view b) {
		auto lines = [](std::string_view text) {
			std::unordered_map<std::string_view, int> counts;
			size_t total = 0;
			for (size_t start = 0; start < text.size();) {
				auto end = text.find('\n', start);
				if (end == std::string_view::npos)
					end = text.size();
				counts[text.substr(start, end - start)]++;
				total++;
				start = end + 1;
			}
			return std::pair{ counts, total };
		};
		auto [ca, ta] = lines(a);
		auto [cb, tb] = lines(b);
		size_t common = 0;
		for (auto const& [line, n] : ca)
			if (auto it = cb.find(line); it != cb.end())
				common += std::min(n, it->second);
		auto longest = std::max(ta, tb);
		return longest ? double(common) / longest : 1.0;
	}

	std::string BlobText(git_repository* repo, git_oid const* oid) {
		git_blob* blob = nullptr;
		if (git_blob_lookup(&blob, repo, oid) != 0)
			return {};
		std::string text(static_cast<char const*>(git_blob_rawcontent(blob)), static_cast<size_t>(git_blob_rawsize(blob)));
		git_blob_free(blob);
		return text;
	}

	// the file in the older tree the newer one's path came from: among the files the newer tree doesn't have, one with
	// the same name or in the same folder, and (at least half) the same lines; the closest
	std::optional<std::pair<std::string, std::string>> RenameSource(git_repository* repo, git_tree* older, git_tree* newer,
		std::string const& path, std::string const& key) {
		git_diff* diff = nullptr;
		if (git_diff_tree_to_tree(&diff, repo, older, newer, nullptr) != 0)
			return std::nullopt;
		std::vector<RenameCandidate> removed;
		for (size_t i = 0, n = git_diff_num_deltas(diff); i < n; i++) {
			auto delta = git_diff_get_delta(diff, i);
			if (delta->status == GIT_DELTA_DELETED)
				removed.push_back({ delta->old_file.path, OidText(&delta->old_file.id) });
		}
		git_diff_free(diff);
		std::string newText;
		git_oid newOid;
		if (git_oid_fromstr(&newOid, key.c_str()) == 0)
			newText = BlobText(repo, &newOid);
		auto pick = PickRenameSource(path, key, newText, removed, [&](RenameCandidate const& c) {
			git_oid oid;
			return git_oid_fromstr(&oid, c.Key.c_str()) == 0 ? BlobText(repo, &oid) : std::string();
			});
		if (!pick)
			return std::nullopt;
		return std::pair{ removed[*pick].Path, removed[*pick].Key };
	}
}

double TextSimilarity(std::string_view a, std::string_view b) {
	return Similarity(a, b);
}

std::optional<size_t> PickRenameSource(std::string const& path, std::string const& key, std::string_view newText,
	std::vector<RenameCandidate> const& removed, std::function<std::string(RenameCandidate const&)> const& textOf) {
	auto split = [](std::string const& p) {
		auto slash = p.rfind('/');
		auto folder = slash == std::string::npos ? std::string() : p.substr(0, slash + 1);
		return std::pair{ folder, p.substr(folder.size()) };
	};
	auto extension = [](std::string const& name) {
		auto dot = name.rfind('.');
		return dot == std::string::npos ? std::string() : name.substr(dot);
	};
	// the same content, wherever it was
	for (size_t i = 0; i < removed.size(); i++)
		if (removed[i].Key == key)
			return i;
	auto [folder, name] = split(path);
	auto best = [&](auto&& eligible, double threshold) -> std::optional<size_t> {
		std::optional<size_t> found;
		for (size_t i = 0; i < removed.size(); i++) {
			if (!eligible(removed[i]))
				continue;
			if (auto score = Similarity(textOf(removed[i]), newText); score > threshold) {
				threshold = score;
				found = i;
			}
		}
		return found;
	};
	if (auto found = best([&](RenameCandidate const& c) {
		auto [f, n] = split(c.Path);
		return n == name || f == folder;
		}, 0.5))
		return found;
	// moved and renamed at once
	auto ext = extension(name);
	auto sameKind = [&](RenameCandidate const& c) { return extension(split(c.Path).second) == ext; };
	if (std::ranges::count_if(removed, sameKind) > 300)
		return std::nullopt;
	return best(sameKind, 0.6);
}

FileVersions GitFileVersions(std::string const& repository, std::vector<std::string> const& versions, std::string const& path) {
	FileVersions result{ std::vector<std::string>(versions.size()), std::vector<std::string>(versions.size()) };
	Repository r(repository);
	if (!r.Repo)
		return result;
	std::string current = path;
	git_object* newer = nullptr;      // the previous (newer) version's tree
	for (size_t i = 0; i < versions.size(); i++) {
		git_object* tree = nullptr;
		if (git_revparse_single(&tree, r.Repo, (versions[i] + "^{tree}").c_str()) != 0)
			continue;
		git_tree_entry* entry = nullptr;
		if (git_tree_entry_bypath(&entry, reinterpret_cast<git_tree*>(tree), current.c_str()) == 0) {
			if (git_tree_entry_type(entry) == GIT_OBJECT_BLOB) {
				result.Paths[i] = current;
				result.Keys[i] = OidText(git_tree_entry_id(entry));
			}
			git_tree_entry_free(entry);
		}
		else if (newer && i > 0 && !result.Keys[i - 1].empty()) {
			// not here, but in the next newer version: renamed from something?
			if (auto source = RenameSource(r.Repo, reinterpret_cast<git_tree*>(tree), reinterpret_cast<git_tree*>(newer),
				result.Paths[i - 1], result.Keys[i - 1])) {
				current = source->first;
				result.Paths[i] = source->first;
				result.Keys[i] = source->second;
			}
		}
		git_object_free(newer);
		newer = tree;
	}
	git_object_free(newer);
	return result;
}

BlameResult GitBlame(std::string const& repository, std::string const& version, std::string const& path,
	std::string const& oldestVersion) {
	auto start = std::chrono::steady_clock::now();
	BlameResult result;
	Repository r(repository);
	if (!r.Repo) {
		result.Error = "Cannot open the repository";
		return result;
	}
	git_blame_options options = GIT_BLAME_OPTIONS_INIT;
	auto newest = CommitOf(r.Repo, version);
	if (!newest) {
		result.Error = "Cannot find the version's commit";
		return result;
	}
	options.newest_commit = *newest;
	if (!oldestVersion.empty()) {
		if (auto oldest = CommitOf(r.Repo, oldestVersion))
			options.oldest_commit = *oldest;
	}
	git_blame* blame = nullptr;
	if (git_blame_file(&blame, r.Repo, path.c_str(), &options) != 0) {
		result.Error = LastError();
		return result;
	}
	std::unordered_map<std::string, std::string> summaries;
	auto count = git_blame_get_hunk_count(blame);
	for (size_t i = 0; i < count; i++) {
		auto hunk = git_blame_get_hunk_byindex(blame, static_cast<uint32_t>(i));
		if (!hunk)
			continue;
		BlameHunk h;
		h.FirstLine = static_cast<uint32_t>(hunk->final_start_line_number > 0 ? hunk->final_start_line_number - 1 : 0);
		h.Lines = static_cast<uint32_t>(hunk->lines_in_hunk);
		h.Commit = OidText(&hunk->final_commit_id);
		h.Boundary = hunk->boundary != 0;
		if (hunk->orig_path)
			h.Path = hunk->orig_path;
		if (hunk->final_signature) {
			h.Author = hunk->final_signature->name ? hunk->final_signature->name : "";
			h.Time = hunk->final_signature->when.time;
		}
		auto [it, added] = summaries.try_emplace(h.Commit);
		if (added) {
			git_commit* commit = nullptr;
			if (git_commit_lookup(&commit, r.Repo, &hunk->final_commit_id) == 0) {
				if (auto summary = git_commit_summary(commit))
					it->second = summary;
				git_commit_free(commit);
			}
		}
		h.Summary = it->second;
		result.Hunks.push_back(std::move(h));
	}
	git_blame_free(blame);
	result.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	return result;
}

std::optional<std::string> GitCommitText(std::string const& repository, std::string const& commitId) {
	Repository r(repository);
	git_oid oid;
	if (!r.Repo || git_oid_fromstr(&oid, commitId.c_str()) != 0)
		return std::nullopt;
	git_commit* commit = nullptr;
	if (git_commit_lookup(&commit, r.Repo, &oid) != 0)
		return std::nullopt;
	auto author = git_commit_author(commit);
	std::string text = "commit " + commitId + "\n";
	if (author) {
		std::time_t when = author->when.time;
		std::tm tm{};
		gmtime_s(&tm, &when);
		char date[32];
		std::strftime(date, sizeof(date), "%Y-%m-%d", &tm);
		text += std::format("Author: {} <{}>\nDate:   {}\n", author->name ? author->name : "", author->email ? author->email : "", date);
	}
	text += "\n";
	if (auto message = git_commit_message(commit))
		text += message;
	git_commit_free(commit);
	while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
		text.pop_back();
	return text;
}

TreeDiffResult GitTreeDiff(std::string const& repository, std::string const& olderVersion, std::string const& newerVersion,
	std::string const& folder) {
	TreeDiffResult result;
	auto start = std::chrono::steady_clock::now();
	Repository r(repository);
	if (!r.Repo) {
		result.Error = LastError();
		return result;
	}
	git_object* older = nullptr;
	git_object* newer = nullptr;
	git_diff* diff = nullptr;
	auto cleanup = [&] {
		git_diff_free(diff);
		git_object_free(older);
		git_object_free(newer);
	};
	if (git_revparse_single(&older, r.Repo, (olderVersion + "^{tree}").c_str()) != 0 ||
		git_revparse_single(&newer, r.Repo, (newerVersion + "^{tree}").c_str()) != 0) {
		result.Error = LastError();
		cleanup();
		return result;
	}
	git_diff_options options = GIT_DIFF_OPTIONS_INIT;
	std::string spec = folder.empty() ? std::string() : (folder.ends_with('/') ? folder : folder + "/");
	char* specs[] = { spec.data() };
	if (!spec.empty()) {
		options.pathspec.strings = specs;
		options.pathspec.count = 1;
		options.flags |= GIT_DIFF_DISABLE_PATHSPEC_MATCH;     // a prefix, not a pattern
	}
	if (git_diff_tree_to_tree(&diff, r.Repo, reinterpret_cast<git_tree*>(older), reinterpret_cast<git_tree*>(newer), &options) != 0) {
		result.Error = LastError();
		cleanup();
		return result;
	}
	git_diff_find_options find = GIT_DIFF_FIND_OPTIONS_INIT;
	find.flags = GIT_DIFF_FIND_RENAMES;
	git_diff_find_similar(diff, &find);
	auto count = git_diff_num_deltas(diff);
	result.Changes.reserve(count);
	for (size_t i = 0; i < count; i++) {
		auto delta = git_diff_get_delta(diff, i);
		TreeChange change;
		switch (delta->status) {
		case GIT_DELTA_ADDED: change.Type = TreeChange::Kind::Added; break;
		case GIT_DELTA_DELETED: change.Type = TreeChange::Kind::Removed; break;
		case GIT_DELTA_RENAMED: change.Type = TreeChange::Kind::Renamed; break;
		case GIT_DELTA_MODIFIED: change.Type = TreeChange::Kind::Changed; break;
		default: continue;
		}
		change.Path = delta->status == GIT_DELTA_DELETED ? delta->old_file.path : delta->new_file.path;
		if (delta->status == GIT_DELTA_RENAMED)
			change.OldPath = delta->old_file.path;
		result.Changes.push_back(std::move(change));
	}
	std::ranges::sort(result.Changes, {}, &TreeChange::Path);
	cleanup();
	result.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	return result;
}

std::vector<FileChange> FunctionChanges(std::string const& repository, std::vector<std::string> const& versions,
	std::string const& path, std::string const& function) {
	auto changes = DefinitionChanges(repository, versions, path, function, { SymbolKind::Function });
	for (auto& change : changes) {
		change.Text.clear();
		change.PreviousText.clear();
	}
	return changes;
}

namespace {
	// a file's definitions of the name (of those kinds), their lines '\0'-separated; "" when it has none
	std::string DefinitionsText(std::string_view text, std::string const& name, std::vector<SymbolKind> const& kinds, CParser& parser) {
		std::string body;
		if (text.find(name) == std::string_view::npos)
			return body;
		std::vector<size_t> starts{ 0 };
		for (size_t c = 0; c < text.size(); c++)
			if (text[c] == '\n')
				starts.push_back(c + 1);
		for (auto const& d : parser.Parse(text)) {
			if (d.Name != name || d.Line >= starts.size() || std::ranges::find(kinds, d.Kind) == kinds.end())
				continue;
			auto from = starts[d.Line];
			auto to = d.EndLine + 1 < starts.size() ? starts[d.EndLine + 1] : text.size();
			// (the same lines twice, a typedef struct's tag and name: once)
			auto piece = text.substr(from, to - from);
			if (body.find(piece) != std::string::npos)
				continue;
			if (!body.empty())
				body += '\0';
			body += piece;
		}
		return body;
	}

	bool HasWord(std::string_view text, std::string_view word) {
		for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1))
			if ((at == 0 || !IsIdentChar(text[at - 1])) && (at + word.size() >= text.size() || !IsIdentChar(text[at + word.size()])))
				return true;
		return false;
	}

	// Where a definition was in the older version, when the newer one's file (path) didn't have it there: among the
	// files that changed between the two (a tree diff without rename detection: quick) whose older text names it, one
	// defining it; those in the same folder first, then with the same extension, then C files (at most 300 parsed)
	std::optional<std::string> DefinitionSource(git_repository* repo, std::string const& olderVersion, std::string const& newerVersion,
		std::string const& path, std::string const& name, std::vector<SymbolKind> const& kinds, CParser& parser) {
		git_object* older = nullptr;
		git_object* newer = nullptr;
		if (git_revparse_single(&older, repo, (olderVersion + "^{tree}").c_str()) != 0)
			return std::nullopt;
		if (git_revparse_single(&newer, repo, (newerVersion + "^{tree}").c_str()) != 0) {
			git_object_free(older);
			return std::nullopt;
		}
		git_diff* diff = nullptr;
		auto ok = git_diff_tree_to_tree(&diff, repo, reinterpret_cast<git_tree*>(older), reinterpret_cast<git_tree*>(newer), nullptr) == 0;
		git_object_free(older);
		git_object_free(newer);
		if (!ok)
			return std::nullopt;
		auto split = [](std::string_view p) {
			auto slash = p.rfind('/');
			return std::pair{ slash == std::string_view::npos ? std::string_view() : p.substr(0, slash + 1),
				p.substr(slash == std::string_view::npos ? 0 : slash + 1) };
		};
		auto extension = [](std::string_view n) {
			auto dot = n.rfind('.');
			return dot == std::string_view::npos ? std::string_view() : n.substr(dot);
		};
		auto [folder, fileName] = split(path);
		auto ext = extension(fileName);
		struct Candidate {
			int Rank;
			std::string Path;
			git_oid Oid;
		};
		std::vector<Candidate> candidates;
		for (size_t i = 0, n = git_diff_num_deltas(diff); i < n; i++) {
			auto delta = git_diff_get_delta(diff, i);
			if (delta->status != GIT_DELTA_MODIFIED && delta->status != GIT_DELTA_DELETED)
				continue;
			std::string_view old = delta->old_file.path;
			if (old == path)
				continue;
			auto [f, nm] = split(old);
			auto e = extension(nm);
			if (e != ".c" && e != ".h" && e != ext)
				continue;
			int rank = f == folder ? 0 : e == ext ? 1 : 2;
			candidates.push_back({ rank, std::string(old), delta->old_file.id });
		}
		git_diff_free(diff);
		std::ranges::stable_sort(candidates, {}, &Candidate::Rank);
		size_t parsed = 0;
		for (auto const& c : candidates) {
			auto text = BlobText(repo, &c.Oid);
			if (!HasWord(text, name))
				continue;
			if (++parsed > 300)
				break;
			if (!DefinitionsText(text, name, kinds, parser).empty())
				return c.Path;
		}
		return std::nullopt;
	}
}

std::optional<DefinitionText> GitDefinitionAt(std::string const& repository, std::string const& version,
	std::string const& currentVersion, std::string const& path, std::string const& name, std::vector<SymbolKind> const& kinds) {
	// the file at version (through a rename since), else the file it moved from
	auto file = GitFileVersions(repository, { currentVersion, version }, path);
	Repository r(repository);
	if (!r.Repo)
		return std::nullopt;
	CParser parser;
	auto textAt = [&](std::string const& key) {
		git_oid oid;
		return git_oid_fromstr(&oid, key.c_str()) == 0 ? DefinitionsText(BlobText(r.Repo, &oid), name, kinds, parser) : std::string();
	};
	DefinitionText found;
	if (!file.Keys[1].empty()) {
		found.Path = file.Paths[1];
		found.Text = textAt(file.Keys[1]);
	}
	if (found.Text.empty()) {
		auto source = DefinitionSource(r.Repo, version, currentVersion, path, name, kinds, parser);
		if (!source)
			return std::nullopt;
		auto there = GitFileKeys(repository, { version }, *source);
		found.Path = *source;
		found.Text = textAt(there[0]);
		if (found.Text.empty())
			return std::nullopt;
	}
	std::ranges::replace(found.Text, '\0', '\n');
	return found;
}

std::vector<FileChange> DefinitionChanges(std::string const& repository, std::vector<std::string> const& versions,
	std::string const& path, std::string const& name, std::vector<SymbolKind> const& kinds) {
	auto file = GitFileVersions(repository, versions, path);
	Repository r(repository);
	if (!r.Repo)
		return {};
	// each distinct blob read and parsed once: the definitions' text, or "" where it isn't defined
	std::unordered_map<std::string, std::string> texts;
	CParser parser;
	auto bodyOf = [&](std::string const& key) -> std::string {
		if (key.empty())
			return {};
		auto it = texts.find(key);
		if (it == texts.end()) {
			git_oid oid;
			std::string body;
			if (git_oid_fromstr(&oid, key.c_str()) == 0)
				body = DefinitionsText(BlobText(r.Repo, &oid), name, kinds, parser);
			it = texts.emplace(key, std::move(body)).first;
		}
		return it->second;
	};
	std::vector<std::string> bodies(file.Keys.size());
	for (size_t i = 0; i < file.Keys.size(); i++)
		bodies[i] = bodyOf(file.Keys[i]);
	// where it first appears in a version (not the oldest), it may have moved from another file: followed from there
	// (a few times at most: each looks through a release's changed files)
	int searches = 0;
	for (size_t i = 0; i + 1 < bodies.size() && searches < 6; i++) {
		if (bodies[i].empty() || !bodies[i + 1].empty())
			continue;
		searches++;
		auto source = DefinitionSource(r.Repo, versions[i + 1], versions[i], file.Paths[i], name, kinds, parser);
		if (!source)
			continue;
		std::vector<std::string> older(versions.begin() + static_cast<ptrdiff_t>(i) + 1, versions.end());
		auto there = GitFileVersions(repository, older, *source);
		for (size_t j = 0; j < older.size(); j++) {
			file.Paths[i + 1 + j] = there.Paths[j];
			file.Keys[i + 1 + j] = there.Keys[j];
			bodies[i + 1 + j] = bodyOf(there.Keys[j]);
		}
	}
	// FileChanges compares keys: the bodies are the keys (a short hash, so equal text is an equal key)
	std::unordered_map<std::string, std::string> textOf;     // version -> its definitions' text
	for (size_t i = 0; i < bodies.size(); i++) {
		if (bodies[i].empty())
			continue;
		auto text = bodies[i];
		std::ranges::replace(text, '\0', '\n');
		textOf[versions[i]] = std::move(text);
		bodies[i] = std::format("{:016x}", std::hash<std::string>{}(bodies[i]));
	}
	// a move to another file (or the file's rename) is a change of its own (Renamed), the paths are for the diffs
	auto changes = FileChanges(versions, bodies, file.Paths, true);
	for (auto& change : changes) {
		if (auto t = textOf.find(change.Version); t != textOf.end())
			change.Text = t->second;
		if (auto t = textOf.find(change.Previous); t != textOf.end())
			change.PreviousText = t->second;
	}
	return changes;
}

CommitInfo GitCommitInfo(std::string const& repository, std::string const& commitId) {
	CommitInfo info;
	info.Id = commitId;
	Repository r(repository);
	if (!r.Repo) {
		info.Error = LastError();
		return info;
	}
	auto oid = CommitOf(r.Repo, commitId);
	git_commit* commit = nullptr;
	if (!oid || git_commit_lookup(&commit, r.Repo, &*oid) != 0) {
		info.Error = LastError();
		return info;
	}
	info.Id = OidText(git_commit_id(commit));
	if (auto author = git_commit_author(commit)) {
		info.Author = author->name ? author->name : "";
		info.Email = author->email ? author->email : "";
		info.Time = author->when.time;
	}
	if (auto committer = git_commit_committer(commit)) {
		info.Committer = committer->name ? committer->name : "";
		info.CommitTime = committer->when.time;
	}
	if (auto message = git_commit_message(commit))
		info.Message = message;
	while (!info.Message.empty() && (info.Message.back() == '\n' || info.Message.back() == '\r'))
		info.Message.pop_back();
	auto parents = git_commit_parentcount(commit);
	for (unsigned i = 0; i < parents; i++)
		info.Parents.push_back(OidText(git_commit_parent_id(commit, i)));

	// the files, against the first parent
	git_tree* tree = nullptr;
	git_tree* parentTree = nullptr;
	git_commit* parent = nullptr;
	git_diff* diff = nullptr;
	auto cleanup = [&] {
		git_diff_free(diff);
		git_tree_free(tree);
		git_tree_free(parentTree);
		git_commit_free(parent);
		git_commit_free(commit);
	};
	if (git_commit_tree(&tree, commit) != 0 ||
		(parents && (git_commit_parent(&parent, commit, 0) != 0 || git_commit_tree(&parentTree, parent) != 0))) {
		info.Error = LastError();
		cleanup();
		return info;
	}
	git_diff_options options = GIT_DIFF_OPTIONS_INIT;
	if (git_diff_tree_to_tree(&diff, r.Repo, parentTree, tree, &options) != 0) {
		info.Error = LastError();
		cleanup();
		return info;
	}
	git_diff_find_options find = GIT_DIFF_FIND_OPTIONS_INIT;
	find.flags = GIT_DIFF_FIND_RENAMES;
	git_diff_find_similar(diff, &find);
	auto count = git_diff_num_deltas(diff);
	for (size_t i = 0; i < count; i++) {
		auto delta = git_diff_get_delta(diff, i);
		CommitFile file;
		switch (delta->status) {
		case GIT_DELTA_ADDED: file.Type = TreeChange::Kind::Added; break;
		case GIT_DELTA_DELETED: file.Type = TreeChange::Kind::Removed; break;
		case GIT_DELTA_RENAMED: file.Type = TreeChange::Kind::Renamed; break;
		case GIT_DELTA_MODIFIED: file.Type = TreeChange::Kind::Changed; break;
		default: continue;
		}
		file.Path = delta->status == GIT_DELTA_DELETED ? delta->old_file.path : delta->new_file.path;
		if (delta->status == GIT_DELTA_RENAMED)
			file.OldPath = delta->old_file.path;
		file.Binary = (delta->flags & GIT_DIFF_FLAG_BINARY) != 0;
		if (i < MaxStatFiles) {
			git_patch* patch = nullptr;
			if (git_patch_from_diff(&patch, diff, i) == 0 && patch) {
				size_t context = 0, added = 0, removed = 0;
				if (git_patch_line_stats(&context, &added, &removed, patch) == 0) {
					file.Added = static_cast<uint32_t>(added);
					file.Removed = static_cast<uint32_t>(removed);
					file.Counted = true;
				}
				if (git_patch_get_delta(patch)->flags & GIT_DIFF_FLAG_BINARY)
					file.Binary = true;
				git_patch_free(patch);
			}
		}
		info.Files.push_back(std::move(file));
	}
	cleanup();
	return info;
}

FileCommitsResult GitFileCommits(std::string const& repository, std::string const& newer, std::string const& older,
	std::vector<std::string> const& paths, std::stop_token stop) {
	FileCommitsResult result;
	auto start = std::chrono::steady_clock::now();
	Repository r(repository);
	if (!r.Repo) {
		result.Error = LastError();
		return result;
	}
	auto from = CommitOf(r.Repo, newer);
	if (!from) {
		result.Error = LastError();
		return result;
	}
	// the older one not found (a shallow clone's oldest tags): not the whole history instead
	std::optional<git_oid> to;
	if (!older.empty() && !(to = CommitOf(r.Repo, older))) {
		result.Error = older + " isn't in the repository: " + LastError();
		return result;
	}
	git_revwalk* walk = nullptr;
	if (git_revwalk_new(&walk, r.Repo) != 0) {
		result.Error = LastError();
		return result;
	}
	git_revwalk_sorting(walk, GIT_SORT_TOPOLOGICAL | GIT_SORT_TIME);
	git_revwalk_push(walk, &*from);
	if (to)
		git_revwalk_hide(walk, &*to);
	std::vector<std::string> wanted;
	for (auto const& path : paths)
		if (!path.empty() && std::ranges::find(wanted, path) == wanted.end())
			wanted.push_back(path);
	// the blob at a path in a tree (zero when it isn't there)
	auto blobAt = [](git_tree* tree, std::string const& path) {
		git_oid oid{};
		git_tree_entry* entry = nullptr;
		if (tree && git_tree_entry_bypath(&entry, tree, path.c_str()) == 0) {
			oid = *git_tree_entry_id(entry);
			git_tree_entry_free(entry);
		}
		return oid;
	};
	git_oid oid;
	while (!stop.stop_requested() && git_revwalk_next(&oid, walk) == 0) {
		result.Walked++;
		git_commit* commit = nullptr;
		if (git_commit_lookup(&commit, r.Repo, &oid) != 0)
			continue;
		auto parents = git_commit_parentcount(commit);
		if (parents > 1) {
			git_commit_free(commit);
			continue;
		}
		git_tree* tree = nullptr;
		git_tree* parentTree = nullptr;
		git_commit* parent = nullptr;
		git_commit_tree(&tree, commit);
		if (parents == 1 && git_commit_parent(&parent, commit, 0) == 0)
			git_commit_tree(&parentTree, parent);
		std::string changedPath;
		for (auto const& path : wanted) {
			auto now = blobAt(tree, path);
			auto before = blobAt(parentTree, path);
			if (!git_oid_equal(&now, &before)) {
				changedPath = path;
				break;
			}
		}
		if (!changedPath.empty()) {
			CommitSummary summary;
			summary.Id = OidText(&oid);
			if (auto author = git_commit_author(commit)) {
				summary.Author = author->name ? author->name : "";
				summary.Time = author->when.time;
			}
			if (auto text = git_commit_summary(commit))
				summary.Summary = text;
			summary.Path = std::move(changedPath);
			result.Commits.push_back(std::move(summary));
		}
		git_tree_free(tree);
		git_tree_free(parentTree);
		git_commit_free(parent);
		git_commit_free(commit);
	}
	git_revwalk_free(walk);
	result.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	return result;
}
