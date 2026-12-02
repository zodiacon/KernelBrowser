#include "pch.h"
#include "FileTree.h"
#include "Utf8.h"

HWND CFileTree::Create(HWND parent, UINT id) {
	m_Tree.Create(parent, CWindow::rcDefault, nullptr,
		WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TVS_HASBUTTONS | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_TRACKSELECT,
		0, id);
	m_Tree.SetExtendedStyle(TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS, 0);

	// the system's small icons by file type: folders, .c, .h... as Explorer shows them
	SHFILEINFOW info{};
	auto images = reinterpret_cast<HIMAGELIST>(::SHGetFileInfoW(L"x.c", FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
		SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON));
	m_Tree.SetImageList(images, TVSIL_NORMAL);
	return m_Tree;
}

int CFileTree::IconIndex(std::wstring const& name, bool directory, bool open) {
	std::wstring key;
	if (directory)
		key = open ? L"<open>" : L"<dir>";
	else {
		auto dot = name.find_last_of(L'.');
		key = dot == std::wstring::npos ? L"<file>" : name.substr(dot);
	}
	if (auto it = m_Icons.find(key); it != m_Icons.end())
		return it->second;

	SHFILEINFOW info{};
	auto flags = SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON | (open ? SHGFI_OPENICON : 0);
	auto sample = directory ? std::wstring(L"folder") : (L"x" + (key[0] == L'<' ? std::wstring() : key));
	::SHGetFileInfoW(sample.c_str(), directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), flags);
	m_Icons.emplace(key, info.iIcon);
	return info.iIcon;
}

void CFileTree::Clear() {
	m_Tree.SetRedraw(FALSE);
	m_Tree.DeleteAllItems();
	m_Tree.SetRedraw(TRUE);
	m_Nodes.clear();
}

void CFileTree::Load(ISourceProvider const* source) {
	Clear();
	m_Source = source;
	if (!source)
		return;
	m_Nodes.push_back({ {}, true, false });
	Populate(TVI_ROOT, 0);
}

void CFileTree::Populate(HTREEITEM parent, size_t nodeIndex) {
	auto& node = m_Nodes[nodeIndex];
	if (node.Loaded)
		return;
	node.Loaded = true;
	auto dir = node.Path;

	m_Tree.SetRedraw(FALSE);
	for (auto const& entry : m_Source->ListDirectory(dir)) {
		auto path = dir.empty() ? entry.Name : dir + "/" + entry.Name;
		m_Nodes.push_back({ std::move(path), entry.IsDirectory, false });
		auto name = ToWide(entry.Name);

		TVINSERTSTRUCTW insert{};
		insert.hParent = parent;
		insert.hInsertAfter = TVI_LAST;
		insert.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_CHILDREN;
		insert.item.pszText = name.data();
		insert.item.lParam = static_cast<LPARAM>(m_Nodes.size() - 1);
		insert.item.iImage = IconIndex(name, entry.IsDirectory, false);
		insert.item.iSelectedImage = entry.IsDirectory ? IconIndex(name, true, true) : insert.item.iImage;
		insert.item.cChildren = entry.IsDirectory ? 1 : 0;
		m_Tree.InsertItem(&insert);
	}
	m_Tree.SetRedraw(TRUE);
}

void CFileTree::OnItemExpanding(NMTREEVIEW const* tv) {
	if (tv->action != TVE_EXPAND)
		return;
	auto index = static_cast<size_t>(tv->itemNew.lParam);
	if (index < m_Nodes.size() && m_Nodes[index].IsDirectory)
		Populate(tv->itemNew.hItem, index);
}

std::optional<std::string> CFileTree::FileAt(HTREEITEM item) const {
	if (!item)
		return std::nullopt;
	auto index = static_cast<size_t>(m_Tree.GetItemData(item));
	if (index >= m_Nodes.size() || m_Nodes[index].IsDirectory)
		return std::nullopt;
	return m_Nodes[index].Path;
}

std::optional<std::string> CFileTree::FolderAt(HTREEITEM item) const {
	if (!item)
		return std::nullopt;
	auto index = static_cast<size_t>(m_Tree.GetItemData(item));
	if (index >= m_Nodes.size() || !m_Nodes[index].IsDirectory)
		return std::nullopt;
	return m_Nodes[index].Path;
}

bool CFileTree::Reveal(std::string_view path) {
	HTREEITEM parent = TVI_ROOT;
	HTREEITEM found = nullptr;
	size_t start = 0;
	while (start <= path.size()) {
		auto slash = path.find('/', start);
		auto part = path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
		found = nullptr;
		for (auto item = m_Tree.GetChildItem(parent); item; item = m_Tree.GetNextSiblingItem(item)) {
			auto const& node = m_Nodes[static_cast<size_t>(m_Tree.GetItemData(item))];
			auto name = std::string_view(node.Path).substr(node.Path.find_last_of('/') == std::string::npos ? 0 : node.Path.find_last_of('/') + 1);
			if (name == part) {
				found = item;
				break;
			}
		}
		if (!found)
			return false;
		if (slash == std::string_view::npos)
			break;
		m_Tree.Expand(found, TVE_EXPAND);    // populates through TVN_ITEMEXPANDING
		parent = found;
		start = slash + 1;
	}
	m_Tree.SelectItem(found);
	m_Tree.EnsureVisible(found);
	return true;
}
