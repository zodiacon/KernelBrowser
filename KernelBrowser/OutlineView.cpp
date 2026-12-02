#include "pch.h"
#include "OutlineView.h"
#include "Utf8.h"

namespace {
	bool IsContainer(SymbolKind kind) noexcept {
		return kind == SymbolKind::Struct || kind == SymbolKind::Union || kind == SymbolKind::Enum || kind == SymbolKind::Heading;
	}

	std::wstring ItemText(SymbolDef const& d) {
		auto name = ToWide(d.Name);
		switch (d.Kind) {
			case SymbolKind::Function: return name + L"()";
			case SymbolKind::Declaration: return name + L";";
			case SymbolKind::Struct: return L"struct " + name;
			case SymbolKind::Union: return L"union " + name;
			case SymbolKind::Enum: return L"enum " + name;
			case SymbolKind::Typedef: return L"typedef " + name;
			case SymbolKind::Config: return L"config " + name.substr(name.starts_with(L"CONFIG_") ? 7 : 0);
			default: return name;
		}
	}

	COLORREF KindColor(SymbolKind kind, bool dark) {
		switch (kind) {
			case SymbolKind::Function: return dark ? RGB(220, 220, 170) : RGB(116, 83, 31);
			case SymbolKind::Macro: return dark ? RGB(197, 134, 192) : RGB(111, 0, 138);
			case SymbolKind::Struct:
			case SymbolKind::Union:
			case SymbolKind::Enum:
			case SymbolKind::Typedef: return dark ? RGB(78, 201, 176) : RGB(38, 127, 153);
			case SymbolKind::Member:
			case SymbolKind::Variable: return dark ? RGB(156, 220, 254) : RGB(0, 16, 128);
			case SymbolKind::Enumerator: return dark ? RGB(79, 193, 255) : RGB(0, 112, 193);
			case SymbolKind::Declaration: return dark ? RGB(140, 140, 140) : RGB(110, 110, 110);
			case SymbolKind::Config:
			case SymbolKind::Heading: return dark ? RGB(86, 156, 214) : RGB(0, 0, 255);
		}
		return CLR_DEFAULT;
	}
}

HWND COutlineView::Create(HWND parent, HFONT font, NavigateHandler onNavigate) {
	m_Font = font;
	m_OnNavigate = std::move(onNavigate);
	CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_Tree.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TVS_HASBUTTONS | TVS_LINESATROOT |
		TVS_SHOWSELALWAYS | TVS_FULLROWSELECT);
	m_Tree.SetExtendedStyle(TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
	m_Tree.SetFont(font);
	return m_hWnd;
}

int COutlineView::Scale(int value) const {
	return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96);
}

int COutlineView::CaptionHeight() const {
	CClientDC dc(m_hWnd);
	auto old = dc.SelectFont(m_Font);
	TEXTMETRIC tm{};
	dc.GetTextMetrics(&tm);
	dc.SelectFont(old);
	return tm.tmHeight + Scale(8);
}

void COutlineView::Clear() {
	m_Syncing = true;
	m_Tree.DeleteAllItems();
	m_Syncing = false;
	m_Defs.clear();
	m_Items.clear();
	m_Title = L"Outline";
	Invalidate();
}

void COutlineView::Show(std::wstring title, std::vector<SymbolDef> const& defs, bool header, std::vector<ExportInfo> const& exports) {
	m_Syncing = true;
	m_Tree.SetRedraw(FALSE);
	m_Tree.DeleteAllItems();
	m_Defs = defs;
	m_Items.assign(m_Defs.size(), nullptr);
	m_Title = L"Outline: " + std::move(title);

	// containers open while their lines go on: what starts inside one goes under it
	std::vector<size_t> open;
	for (size_t i = 0; i < m_Defs.size(); i++) {
		auto const& d = m_Defs[i];
		if (d.Kind == SymbolKind::Declaration && !header)
			continue;
		while (!open.empty() && !(d.Line >= m_Defs[open.back()].Line && d.Line <= m_Defs[open.back()].EndLine))
			open.pop_back();
		HTREEITEM parent = TVI_ROOT;
		if (!open.empty() && (d.Kind == SymbolKind::Member || d.Kind == SymbolKind::Enumerator || IsContainer(d.Kind)) &&
			(d.Kind != SymbolKind::Heading || m_Defs[open.back()].Kind == SymbolKind::Heading))
			parent = m_Items[open.back()];
		auto text = ItemText(d);
		if (d.Kind == SymbolKind::Function || d.Kind == SymbolKind::Variable) {
			auto exported = std::ranges::find(exports, d.Name, &ExportInfo::Name);
			if (exported != exports.end())
				text += exported->Gpl ? L"  [export GPL]" : L"  [export]";
		}
		m_Items[i] = m_Tree.InsertItem(TVIF_TEXT | TVIF_PARAM, text.c_str(), 0, 0, 0, 0, static_cast<LPARAM>(i), parent, TVI_LAST);
		if (IsContainer(d.Kind) && d.EndLine > d.Line)
			open.push_back(i);
	}
	m_Tree.SetRedraw(TRUE);
	m_Syncing = false;
	Invalidate();
}

SymbolDef const* COutlineView::DefAt(HTREEITEM item) const {
	if (!item)
		return nullptr;
	auto index = static_cast<size_t>(m_Tree.GetItemData(item));
	return index < m_Defs.size() ? &m_Defs[index] : nullptr;
}

void COutlineView::SyncToLine(int line) {
	// the innermost listed definition the line is in: the latest one starting at or before it that covers it
	size_t best = SIZE_MAX;
	for (size_t i = 0; i < m_Defs.size(); i++) {
		auto const& d = m_Defs[i];
		if (static_cast<int>(d.Line) > line)
			break;
		if (m_Items[i] && line <= static_cast<int>(std::max(d.EndLine, d.Line)))
			best = i;
	}
	if (best == SIZE_MAX || m_Tree.GetSelectedItem() == m_Items[best])
		return;
	m_Syncing = true;
	m_Tree.SelectItem(m_Items[best]);
	m_Tree.EnsureVisible(m_Items[best]);
	m_Syncing = false;
}

LRESULT COutlineView::OnSelChanged(int, LPNMHDR hdr, BOOL&) {
	auto tv = reinterpret_cast<NMTREEVIEW*>(hdr);
	if (m_Syncing || tv->action == TVC_UNKNOWN)
		return 0;
	if (auto def = DefAt(tv->itemNew.hItem); def && m_OnNavigate)
		m_OnNavigate(*def, false);
	return 0;
}

LRESULT COutlineView::OnActivate(int, LPNMHDR, BOOL&) {
	if (auto def = DefAt(m_Tree.GetSelectedItem()); def && m_OnNavigate)
		m_OnNavigate(*def, true);
	return 0;
}

LRESULT COutlineView::OnKeyDown(int, LPNMHDR hdr, BOOL&) {
	if (reinterpret_cast<NMTVKEYDOWN*>(hdr)->wVKey == VK_RETURN) {
		if (auto def = DefAt(m_Tree.GetSelectedItem()); def && m_OnNavigate)
			m_OnNavigate(*def, true);
	}
	return 0;
}

LRESULT COutlineView::OnCustomDraw(int, LPNMHDR hdr, BOOL& bHandled) {
	auto cd = reinterpret_cast<NMTVCUSTOMDRAW*>(hdr);
	if (hdr->hwndFrom != m_Tree) {
		bHandled = FALSE;
		return CDRF_DODEFAULT;
	}
	switch (cd->nmcd.dwDrawStage) {
		case CDDS_PREPAINT:
			return CDRF_NOTIFYITEMDRAW;
		case CDDS_ITEMPREPAINT: {
			if (cd->nmcd.uItemState & CDIS_SELECTED)
				return CDRF_DODEFAULT;
			auto index = static_cast<size_t>(cd->nmcd.lItemlParam);
			if (index < m_Defs.size())
				cd->clrText = KindColor(m_Defs[index].Kind, WTLHelper::IsDarkMode());
			return CDRF_DODEFAULT;
		}
	}
	return CDRF_DODEFAULT;
}

LRESULT COutlineView::OnPaint(UINT, WPARAM, LPARAM, BOOL&) {
	CPaintDC dc(m_hWnd);
	CRect rc;
	GetClientRect(&rc);
	rc.bottom = CaptionHeight();
	auto dark = WTLHelper::IsDarkMode();
	dc.FillSolidRect(&rc, dark ? DarkMode::getBackgroundColor() : ::GetSysColor(COLOR_BTNFACE));
	dc.SetBkMode(TRANSPARENT);
	dc.SetTextColor(dark ? DarkMode::getTextColor() : ::GetSysColor(COLOR_BTNTEXT));
	auto old = dc.SelectFont(m_Font);
	rc.left += Scale(6);
	dc.DrawText(m_Title.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
	dc.SelectFont(old);
	return 0;
}

LRESULT COutlineView::OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&) {
	return 1;
}

LRESULT COutlineView::OnSize(UINT, WPARAM, LPARAM, BOOL&) {
	if (m_Tree) {
		CRect rc;
		GetClientRect(&rc);
		rc.top = std::min<LONG>(rc.bottom, CaptionHeight());
		m_Tree.SetWindowPos(nullptr, &rc, SWP_NOZORDER | SWP_NOACTIVATE);
	}
	return 0;
}

LRESULT COutlineView::OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
	m_Tree.SetFocus();
	return 0;
}

LRESULT COutlineView::OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& bHandled) {
	Invalidate();
	m_Tree.Invalidate();
	bHandled = FALSE;
	return 0;
}
