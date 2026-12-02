#include "pch.h"
#include "GitHistory.h"
#include "CParser.h"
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
	auto keys = GitFileKeys(repository, versions, path);
	Repository r(repository);
	if (!r.Repo)
		return {};
	// each distinct blob read and parsed once: the function's definitions' text, or "" where it isn't defined
	std::unordered_map<std::string, std::string> texts;
	CParser parser;
	std::vector<std::string> bodies(keys.size());
	for (size_t i = 0; i < keys.size(); i++) {
		if (keys[i].empty())
			continue;
		auto it = texts.find(keys[i]);
		if (it == texts.end()) {
			std::string body;
			git_oid oid;
			git_blob* blob = nullptr;
			if (git_oid_fromstr(&oid, keys[i].c_str()) == 0 && git_blob_lookup(&blob, r.Repo, &oid) == 0) {
				std::string text(static_cast<char const*>(git_blob_rawcontent(blob)), static_cast<size_t>(git_blob_rawsize(blob)));
				git_blob_free(blob);
				std::vector<size_t> starts{ 0 };
				for (size_t c = 0; c < text.size(); c++)
					if (text[c] == '\n')
						starts.push_back(c + 1);
				for (auto const& d : parser.Parse(text)) {
					if (d.Kind != SymbolKind::Function || d.Name != function || d.Line >= starts.size())
						continue;
					auto from = starts[d.Line];
					auto to = d.EndLine + 1 < starts.size() ? starts[d.EndLine + 1] : text.size();
					body += text.substr(from, to - from);
					body += '\0';
				}
			}
			it = texts.emplace(keys[i], std::move(body)).first;
		}
		bodies[i] = it->second;
	}
	// FileChanges compares keys: the bodies are the keys (a short hash, so equal text is an equal key)
	for (auto& body : bodies)
		if (!body.empty())
			body = std::format("{:016x}", std::hash<std::string>{}(body));
	return FileChanges(versions, bodies);
}
