#include "pch.h"
#include "CallTreeView.h"
#include "Utf8.h"

HWND CCallTreeView::Create(HWND parent, HFONT font, IHost* host) {
	m_Host = host;
	CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_Tree.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TVS_HASBUTTONS | TVS_HASLINES |
		TVS_LINESATROOT | TVS_SHOWSELALWAYS);
	m_Tree.SetExtendedStyle(TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
	m_Tree.SetFont(font);
	return m_hWnd;
}

std::wstring CCallTreeView::NodeText(Node const& node) {
	auto uncertain = node.Uncertain ? L"  (type not known)" : L"";
	if (node.Pointer) {
		auto where = std::format(L"{}:{}", ToWide(node.Path), (node.HasSite ? node.SiteLine : node.Line) + 1);
		auto structName = node.Struct.empty() ? std::wstring(L"?") : ToWide(node.Struct);
		if (node.Callers)
			return std::format(L"through .{} of struct {} ({})    {}{}", ToWide(node.Member), structName, ToWide(node.Object), where, uncertain);
		return std::format(L"->{}()  through struct {}    {}{}", ToWide(node.Member), structName, where, uncertain);
	}
	auto name = ToWide(node.Name) + (node.Kind == SymbolKind::Function || node.Kind == SymbolKind::Declaration ? L"()" : L"");
	auto where = node.HasSite ? std::format(L"{}:{}", ToWide(node.Path), node.SiteLine + 1) : std::format(L"{}:{}", ToWide(node.Path), node.Line + 1);
	auto calls = node.Calls > 1 ? std::format(L"  ({} calls)", node.Calls) : std::wstring();
	auto kind = node.Kind == SymbolKind::Macro ? L"  macro" : L"";
	return std::format(L"{}    {}{}{}{}", name, where, calls, kind, uncertain);
}

void CCallTreeView::Clear() {
	m_Tree.DeleteAllItems();
	m_Nodes.clear();
	m_Pending.clear();
}

void CCallTreeView::ShowMessage(PCWSTR text) {
	Clear();
	InsertMessage(TVI_ROOT, text);
}

HTREEITEM CCallTreeView::Insert(HTREEITEM parent, Node node, std::wstring const& text, bool expandable) {
	m_Nodes.push_back(std::move(node));
	auto item = m_Tree.InsertItem(TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN, text.c_str(), 0, 0, 0, 0,
		static_cast<LPARAM>(m_Nodes.size() - 1), parent, TVI_LAST);
	TVITEMW tvi{ TVIF_CHILDREN, item };
	tvi.cChildren = expandable ? 1 : 0;
	m_Tree.SetItem(&tvi);
	return item;
}

void CCallTreeView::InsertMessage(HTREEITEM parent, PCWSTR text) {
	m_Tree.InsertItem(TVIF_TEXT | TVIF_PARAM, text, 0, 0, 0, 0, NoNode, parent, TVI_LAST);
}

void CCallTreeView::ShowRoot(Node root) {
	Clear();
	root.Loaded = true;
	auto rootItem = Insert(TVI_ROOT, root, NodeText(root), true);
	auto name = ToWide(root.Name);
	auto to = root;
	to.Callers = true;
	to.Loaded = false;
	auto from = root;
	from.Callers = false;
	from.Loaded = false;
	auto toItem = Insert(rootItem, to, L"Calls to " + name, true);
	auto fromItem = Insert(rootItem, from, L"Calls from " + name, true);
	m_Tree.Expand(rootItem);
	m_Tree.Expand(toItem);
	m_Tree.Expand(fromItem);
	m_Tree.SelectItem(rootItem);
	m_Tree.EnsureVisible(rootItem);
}

void CCallTreeView::Load(HTREEITEM item) {
	auto index = m_Tree.GetItemData(item);
	if (index == static_cast<DWORD_PTR>(NoNode) || index >= m_Nodes.size() || m_Nodes[index].Loaded)
		return;
	m_Nodes[index].Loaded = true;
	auto node = m_Nodes[index];   // a copy: inserting may grow the deque (references stay valid, but be safe)
	if (node.Callers || node.Pointer) {
		InsertMessage(item, L"Searching...");
		auto request = ++m_NextRequest;
		m_Pending[request] = item;
		m_Host->RequestChildren(request, node);
		return;
	}
	auto callees = m_Host->FindCallees(node);
	if (callees.empty())
		InsertMessage(item, L"(no calls to known functions)");
	for (auto& callee : callees) {
		callee.Callers = false;
		auto text = NodeText(callee);
		Insert(item, std::move(callee), text, true);
	}
}

void CCallTreeView::AddChildren(UINT_PTR request, std::vector<Node> children) {
	auto it = m_Pending.find(request);
	if (it == m_Pending.end())
		return;
	auto item = it->second;
	m_Pending.erase(it);
	// the "Searching..." line goes
	for (auto child = m_Tree.GetChildItem(item); child;) {
		auto next = m_Tree.GetNextSiblingItem(child);
		m_Tree.DeleteItem(child);
		child = next;
	}
	if (children.empty())
		InsertMessage(item, L"(none found)");
	for (auto& child : children) {
		auto text = NodeText(child);
		Insert(item, std::move(child), text, true);
	}
	m_Tree.Expand(item);
}

void CCallTreeView::Activate(HTREEITEM item) {
	if (!item)
		return;
	auto index = m_Tree.GetItemData(item);
	if (index == static_cast<DWORD_PTR>(NoNode) || index >= m_Nodes.size())
		return;
	auto const& node = m_Nodes[index];
	auto length = static_cast<int>(node.Name.size());
	if (node.HasSite)
		m_Host->OpenLocation(node.Path, static_cast<int>(node.SiteLine), static_cast<int>(node.SiteColumn), 0);
	else
		m_Host->OpenLocation(node.Path, static_cast<int>(node.Line), static_cast<int>(node.Column), length);
}

LRESULT CCallTreeView::OnRightClick(int, LPNMHDR, BOOL&) {
	POINT pt;
	::GetCursorPos(&pt);
	auto client = pt;
	m_Tree.ScreenToClient(&client);
	UINT flags = 0;
	if (auto item = m_Tree.HitTest(client, &flags); item && (flags & TVHT_ONITEM))
		m_Tree.SelectItem(item);
	if (OnContextMenu)
		OnContextMenu(pt);
	return TRUE;
}

bool CCallTreeView::HasLocation() const {
	auto item = m_Tree.GetSelectedItem();
	if (!item)
		return false;
	auto index = m_Tree.GetItemData(item);
	return index != static_cast<DWORD_PTR>(NoNode) && index < m_Nodes.size();
}

std::optional<CCallTreeView::Node> CCallTreeView::SelectedNode() const {
	auto item = m_Tree.GetSelectedItem();
	if (!item)
		return std::nullopt;
	auto index = m_Tree.GetItemData(item);
	if (index == static_cast<DWORD_PTR>(NoNode) || index >= m_Nodes.size())
		return std::nullopt;
	return m_Nodes[index];
}

std::wstring CCallTreeView::SelectedText() const {
	CString text;
	if (auto item = m_Tree.GetSelectedItem())
		m_Tree.GetItemText(item, text);
	return std::wstring(text);
}

LRESULT CCallTreeView::OnItemExpanding(int, LPNMHDR hdr, BOOL&) {
	auto tv = reinterpret_cast<NMTREEVIEW*>(hdr);
	if (tv->action & TVE_EXPAND)
		Load(tv->itemNew.hItem);
	return FALSE;
}

LRESULT CCallTreeView::OnActivate(int, LPNMHDR, BOOL&) {
	Activate(m_Tree.GetSelectedItem());
	return TRUE;    // no expanding on the double click as well
}

LRESULT CCallTreeView::OnKeyDown(int, LPNMHDR hdr, BOOL&) {
	if (reinterpret_cast<NMTVKEYDOWN*>(hdr)->wVKey == VK_RETURN)
		Activate(m_Tree.GetSelectedItem());
	return 0;
}

LRESULT CCallTreeView::OnSize(UINT, WPARAM, LPARAM lParam, BOOL&) {
	if (m_Tree)
		m_Tree.SetWindowPos(nullptr, 0, 0, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), SWP_NOZORDER | SWP_NOACTIVATE);
	return 0;
}

LRESULT CCallTreeView::OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
	m_Tree.SetFocus();
	return 0;
}
