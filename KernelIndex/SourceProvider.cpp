#include "pch.h"
#include "SourceProvider.h"
#include "FolderSourceProvider.h"
#include "GitSourceProvider.h"

std::unique_ptr<ISourceProvider> OpenSource(std::filesystem::path const& path) {
	if (auto git = GitSourceProvider::Open(path))
		return git;
	return FolderSourceProvider::Open(path);
}

namespace {
	struct VersionKey {
		std::vector<int> Numbers;
		int Rc{ INT_MAX };     // a release sorts after its release candidates
		bool Valid{ false };
	};

	VersionKey ParseVersion(std::string_view s) noexcept {
		VersionKey key;
		if (s.size() < 2 || s[0] != 'v' || s[1] < '0' || s[1] > '9')
			return key;
		s.remove_prefix(1);
		while (!s.empty()) {
			int n = 0;
			auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
			if (ec != std::errc{})
				return key;
			key.Numbers.push_back(n);
			s.remove_prefix(p - s.data());
			if (s.empty())
				break;
			if (s[0] == '.') {
				s.remove_prefix(1);
				continue;
			}
			if (s.starts_with("-rc")) {
				s.remove_prefix(3);
				auto [p2, ec2] = std::from_chars(s.data(), s.data() + s.size(), key.Rc);
				if (ec2 != std::errc{} || p2 != s.data() + s.size())
					return key;
				break;
			}
			return key;     // v2.6.11-tree and the like
		}
		key.Valid = true;
		return key;
	}
}

bool KernelVersionLess(std::string_view a, std::string_view b) noexcept {
	auto ka = ParseVersion(a), kb = ParseVersion(b);
	if (ka.Valid != kb.Valid)
		return ka.Valid;    // versions first
	if (!ka.Valid)
		return a < b;
	if (ka.Numbers != kb.Numbers)
		return ka.Numbers < kb.Numbers;
	return ka.Rc < kb.Rc;
}
