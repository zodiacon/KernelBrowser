#pragma once

#include <GitHistory.h>
#include <WTLHelper.h>
#include "Utf8.h"

//
// The releases a file changed in (the bottom pane's History tab): newest first, each with how it changed and the
// release it's compared with. Enter or a double click shows that release's change in a diff.
//
class CHistoryView : public CWindowImpl<CHistoryView> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_History", CS_HREDRAW | CS_VREDRAW, -1)

	using ActivateHandler = std::function<void(std::string const& path, FileChange const& change)>;

	HWND Create(HWND parent, HFONT font, ActivateHandler onActivate) {
		m_Font = font;
		m_OnActivate = std::move(onActivate);
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_List.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS);
		m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
		m_List.SetFont(font);
		m_List.InsertColumn(0, L"Version", LVCFMT_LEFT, Scale(120));
		m_List.InsertColumn(1, L"Change", LVCFMT_LEFT, Scale(90));
		m_List.InsertColumn(2, L"Compared with", LVCFMT_LEFT, Scale(360));
		m_Title = L"History";
		return m_hWnd;
	}

	void SetFont(HFONT font) {
		m_Font = font;
		m_List.SetFont(font);
		Layout();
		Invalidate();
	}

	// a file's history, or (function given) a function's in it
	void Begin(std::string path, std::string const& function = {}) {
		m_Path = std::move(path);
		m_Changes.clear();
		m_List.DeleteAllItems();
		m_Title = ToWide(function.empty() ? "History: " + m_Path : "History of " + function + "() in " + m_Path);
		m_Status = L"Going through the versions...";
		Invalidate();
	}

	void Show(std::vector<FileChange> changes, std::wstring status) {
		m_Changes = std::move(changes);
		m_List.DeleteAllItems();
		for (int i = 0; i < static_cast<int>(m_Changes.size()); i++) {
			auto const& c = m_Changes[i];
			m_List.InsertItem(i, ToWide(c.Version).c_str());
			m_List.SetItemText(i, 1, c.Type == FileChange::Kind::Added ? L"added" : c.Type == FileChange::Kind::Removed ? L"removed" :
				c.Type == FileChange::Kind::Renamed ? L"renamed" : L"changed");
			// the older version, and the file's path there when it was another
			auto previous = c.Previous;
			if (!c.PreviousPath.empty() && !c.Path.empty() && c.PreviousPath != c.Path)
				previous += "  (" + c.PreviousPath + ")";
			m_List.SetItemText(i, 2, ToWide(previous).c_str());
		}
		m_Status = std::move(status);
		Invalidate();
	}

	std::string const& Path() const noexcept { return m_Path; }
	bool IsEmpty() const noexcept { return m_Path.empty(); }
	// nothing to show: a title and what would fill it
	void ShowMessage(std::wstring title, std::wstring status) {
		m_Path.clear();
		m_Changes.clear();
		m_List.DeleteAllItems();
		m_Title = std::move(title);
		m_Status = std::move(status);
		Invalidate();
	}

	BEGIN_MSG_MAP(CHistoryView)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		NOTIFY_CODE_HANDLER(LVN_ITEMACTIVATE, OnItemActivate)
		NOTIFY_CODE_HANDLER(NM_RCLICK, OnRightClick)
	END_MSG_MAP()

	// a right-click: the row under it selected first (screen coordinates); showing it, its text
	std::function<void(POINT)> OnContextMenu;
	void ActivateSelected() {
		auto index = m_List.GetSelectedIndex();
		if (index >= 0 && index < static_cast<int>(m_Changes.size()) && m_OnActivate)
			m_OnActivate(m_Path, m_Changes[index]);
	}
	bool HasSelection() const { return m_List.GetSelectedIndex() >= 0; }
	std::wstring SelectedText() const {
		auto index = m_List.GetSelectedIndex();
		std::wstring text;
		for (int column = 0; index >= 0 && column < 3; column++) {
			CString cell;
			m_List.GetItemText(index, column, cell);
			text += (column ? L"\t" : L"") + std::wstring(cell);
		}
		return text;
	}

private:
	int Scale(int value) const {
		return ::MulDiv(value, m_hWnd ? ::GetDpiForWindow(m_hWnd) : ::GetDpiForSystem(), 96);
	}

	int CaptionHeight() const {
		CClientDC dc(m_hWnd);
		auto old = dc.SelectFont(m_Font);
		TEXTMETRIC tm{};
		dc.GetTextMetrics(&tm);
		dc.SelectFont(old);
		return tm.tmHeight + Scale(8);
	}

	void Layout() {
		if (!m_List)
			return;
		CRect rc;
		GetClientRect(&rc);
		rc.top = std::min<LONG>(rc.bottom, CaptionHeight());
		m_List.SetWindowPos(nullptr, &rc, SWP_NOZORDER | SWP_NOACTIVATE);
	}

	LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL&) {
		CPaintDC dc(m_hWnd);
		CRect rc;
		GetClientRect(&rc);
		rc.bottom = CaptionHeight();
		auto dark = WTLHelper::IsDarkMode();
		dc.FillSolidRect(&rc, dark ? DarkMode::getBackgroundColor() : ::GetSysColor(COLOR_BTNFACE));
		dc.SetBkMode(TRANSPARENT);
		auto old = dc.SelectFont(m_Font);
		rc.left += Scale(6);
		dc.SetTextColor(dark ? DarkMode::getTextColor() : ::GetSysColor(COLOR_BTNTEXT));
		dc.DrawText(m_Title.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		CRect measure(rc);
		dc.DrawText(m_Title.c_str(), -1, &measure, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
		rc.left = measure.right + Scale(16);
		dc.SetTextColor(dark ? DarkMode::getDisabledTextColor() : ::GetSysColor(COLOR_GRAYTEXT));
		dc.DrawText(m_Status.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		dc.SelectFont(old);
		return 0;
	}

	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&) {
		return 1;
	}

	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&) {
		Layout();
		return 0;
	}

	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
		m_List.SetFocus();
		return 0;
	}

	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& bHandled) {
		Invalidate();
		bHandled = FALSE;
		return 0;
	}

	LRESULT OnRightClick(int, LPNMHDR hdr, BOOL&) {
		auto item = reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem;
		if (item >= 0) {
			m_List.SetItemState(-1, 0, LVIS_SELECTED);
			m_List.SetItemState(item, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		}
		POINT pt;
		::GetCursorPos(&pt);
		if (OnContextMenu)
			OnContextMenu(pt);
		return TRUE;
	}

	LRESULT OnItemActivate(int, LPNMHDR hdr, BOOL&) {
		auto index = reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem;
		if (index >= 0 && index < static_cast<int>(m_Changes.size()) && m_OnActivate)
			m_OnActivate(m_Path, m_Changes[index]);
		return 0;
	}

	CListViewCtrl m_List;
	HFONT m_Font{ nullptr };
	ActivateHandler m_OnActivate;
	std::string m_Path;
	std::vector<FileChange> m_Changes;
	std::wstring m_Title, m_Status;
};
