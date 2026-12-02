#pragma once

#include <SourceProvider.h>

//
// The source tree of the current version, loaded a directory at a time as it's expanded.
//
class CFileTree {
public:
	HWND Create(HWND parent, UINT id);
	CTreeViewCtrl& Tree() noexcept { return m_Tree; }

	void Load(ISourceProvider const* source);
	void Clear();

	// TVN_ITEMEXPANDING
	void OnItemExpanding(NMTREEVIEW const* tv);
	// the file's path if the item is a file
	std::optional<std::string> FileAt(HTREEITEM item) const;
	// the folder's path if the item is a folder
	std::optional<std::string> FolderAt(HTREEITEM item) const;
	// expands down to a file and selects it
	bool Reveal(std::string_view path);

private:
	struct Node {
		std::string Path;
		bool IsDirectory;
		bool Loaded;
	};

	void Populate(HTREEITEM parent, size_t nodeIndex);
	int IconIndex(std::wstring const& name, bool directory, bool open);

	CTreeViewCtrl m_Tree;
	ISourceProvider const* m_Source{ nullptr };
	std::deque<Node> m_Nodes;
	std::unordered_map<std::wstring, int> m_Icons;
};
