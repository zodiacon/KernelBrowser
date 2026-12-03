#pragma once

#include <GitHistory.h>
#include <WTLHelper.h>
#include "Utf8.h"

//
// The releases a file changed in (the bottom pane's History tab): newest first, each with how it changed and the
// release it's compared with. Enter or a double click shows that release's change in a diff. A release's commits
// (ShowCommits) replace the releases until Back to Releases (ShowReleases); Enter on one shows it (OnActivateCommit).
// A symbol's history (Begin with its name) is the releases its definition changed in, with a struct's size in each.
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
		m_List.InsertColumn(3, L"Size", LVCFMT_LEFT, 0);
		m_Title = L"History";
		return m_hWnd;
	}

	void SetFont(HFONT font) {
		m_Font = font;
		m_List.SetFont(font);
		Layout();
		Invalidate();
	}

	// a file's history, or (symbol given: "foo()", "struct foo") a definition's in it
	void Begin(std::string path, std::string const& symbol = {}) {
		m_Path = std::move(path);
		m_Symbol = symbol;
		m_Changes.clear();
		m_Sizes.clear();
		SetCommitsMode(false);
		m_List.DeleteAllItems();
		m_Title = ToWide(symbol.empty() ? "History: " + m_Path : "History of " + symbol + " in " + m_Path);
		m_Status = L"Going through the versions...";
		Invalidate();
	}

	// sizes: a struct's in each release (the Size column; none: no column)
	void Show(std::vector<FileChange> changes, std::wstring status, std::vector<std::wstring> sizes = {}) {
		m_Changes = std::move(changes);
		m_Sizes = std::move(sizes);
		SetCommitsMode(false);
		m_List.SetColumnWidth(3, m_Sizes.empty() ? 0 : Scale(300));
		m_List.DeleteAllItems();
		for (int i = 0; i < static_cast<int>(m_Changes.size()); i++) {
			auto const& c = m_Changes[i];
			m_List.InsertItem(i, ToWide(c.Version).c_str());
			m_List.SetItemText(i, 1, c.Type == FileChange::Kind::Added ? L"added" : c.Type == FileChange::Kind::Removed ? L"removed" :
				c.Type == FileChange::Kind::Renamed ? (m_Symbol.empty() ? L"renamed" : L"moved") : L"changed");
			// the older version, and the file's path there when it was another
			auto previous = c.Previous;
			if (!c.PreviousPath.empty() && !c.Path.empty() && c.PreviousPath != c.Path)
				previous += "  (" + c.PreviousPath + ")";
			m_List.SetItemText(i, 2, ToWide(previous).c_str());
			if (i < static_cast<int>(m_Sizes.size()))
				m_List.SetItemText(i, 3, m_Sizes[i].c_str());
		}
		m_Status = std::move(status);
		Invalidate();
	}

	std::string const& Path() const noexcept { return m_Path; }
	std::string const& Symbol() const noexcept { return m_Symbol; }     // "" for a file's history
	bool IsEmpty() const noexcept { return m_Path.empty(); }

	// the release row selected (in the releases)
	FileChange const* SelectedChange() const {
		auto index = m_List.GetSelectedIndex();
		return !m_Commits && index >= 0 && index < static_cast<int>(m_Changes.size()) ? &m_Changes[index] : nullptr;
	}
	int SelectedChangeIndex() const {
		auto change = SelectedChange();
		return change ? static_cast<int>(change - m_Changes.data()) : -1;
	}
	// the commit row selected (in a release's commits)
	CommitSummary const* SelectedCommit() const {
		auto index = m_List.GetSelectedIndex();
		return m_Commits && index >= 0 && index < static_cast<int>(m_CommitList.size()) ? &m_CommitList[index] : nullptr;
	}
	bool ShowingCommits() const noexcept { return m_Commits; }
	std::function<void(CommitSummary const&)> OnActivateCommit;

	// a release's commits, in place of the releases (kept for ShowReleases); commits empty: still looking (status)
	void ShowCommits(std::wstring title, std::vector<CommitSummary> commits, std::wstring status) {
		if (!m_Commits) {
			m_ReleasesTitle = m_Title;
			m_ReleasesStatus = m_Status;
			m_ReleasesSelected = m_List.GetSelectedIndex();
		}
		SetCommitsMode(true);
		m_CommitList = std::move(commits);
		m_List.DeleteAllItems();
		for (int i = 0; i < static_cast<int>(m_CommitList.size()); i++) {
			auto const& c = m_CommitList[i];
			std::time_t when = c.Time;
			std::tm tm{};
			gmtime_s(&tm, &when);
			wchar_t date[32];
			std::wcsftime(date, _countof(date), L"%Y-%m-%d", &tm);
			m_List.InsertItem(i, std::format(L"{}  {}", ToWide(c.Id.substr(0, 12)), date).c_str());
			m_List.SetItemText(i, 1, ToWide(c.Author).c_str());
			m_List.SetItemText(i, 2, ToWide(c.Summary).c_str());
		}
		if (!m_CommitList.empty())
			m_List.SetItemState(0, LVIS_FOCUSED, LVIS_FOCUSED);
		m_Title = std::move(title);
		m_Status = std::move(status);
		Invalidate();
	}

	// back from a release's commits
	void ShowReleases() {
		if (!m_Commits)
			return;
		auto title = m_ReleasesTitle;
		auto status = m_ReleasesStatus;
		auto selected = m_ReleasesSelected;
		Show(std::move(m_Changes), std::move(status), std::move(m_Sizes));
		m_Title = std::move(title);
		if (selected >= 0 && selected < m_List.GetItemCount()) {
			m_List.SetItemState(selected, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
			m_List.EnsureVisible(selected, FALSE);
		}
		Invalidate();
	}
	// nothing to show: a title and what would fill it
	void ShowMessage(std::wstring title, std::wstring status) {
		m_Path.clear();
		m_Symbol.clear();
		m_Changes.clear();
		m_Sizes.clear();
		SetCommitsMode(false);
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
		Activate(m_List.GetSelectedIndex());
	}
	bool HasSelection() const { return m_List.GetSelectedIndex() >= 0; }
	std::wstring SelectedText() const {
		auto index = m_List.GetSelectedIndex();
		std::wstring text;
		for (int column = 0; index >= 0 && column < (m_Commits || m_Sizes.empty() ? 3 : 4); column++) {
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

	void Activate(int index) {
		if (m_Commits) {
			if (index >= 0 && index < static_cast<int>(m_CommitList.size()) && OnActivateCommit)
				OnActivateCommit(m_CommitList[index]);
		}
		else if (index >= 0 && index < static_cast<int>(m_Changes.size()) && m_OnActivate)
			m_OnActivate(m_Path, m_Changes[index]);
	}

	// the columns' headers for the releases or a release's commits
	void SetCommitsMode(bool commits) {
		m_Commits = commits;
		if (!commits)
			m_CommitList.clear();
		PCWSTR headers[2][3] = { { L"Version", L"Change", L"Compared with" }, { L"Commit", L"Author", L"Summary" } };
		for (int i = 0; i < 3; i++) {
			LVCOLUMNW column{ LVCF_TEXT };
			column.pszText = const_cast<PWSTR>(headers[commits][i]);
			m_List.SetColumn(i, &column);
		}
		m_List.SetColumnWidth(0, Scale(commits ? 190 : 120));
		m_List.SetColumnWidth(1, Scale(commits ? 160 : 90));
		m_List.SetColumnWidth(2, Scale(commits ? 600 : 360));
		if (commits)
			m_List.SetColumnWidth(3, 0);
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
		Activate(reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem);
		return 0;
	}

	CListViewCtrl m_List;
	HFONT m_Font{ nullptr };
	ActivateHandler m_OnActivate;
	std::string m_Path, m_Symbol;
	std::vector<FileChange> m_Changes;
	std::vector<std::wstring> m_Sizes;
	std::wstring m_Title, m_Status;
	bool m_Commits{ false };
	std::vector<CommitSummary> m_CommitList;
	std::wstring m_ReleasesTitle, m_ReleasesStatus;
	int m_ReleasesSelected{ -1 };
};
