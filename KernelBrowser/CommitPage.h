#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <GitHistory.h>
#include "Utf8.h"
#include <ctime>
#include <functional>
#include <vector>

//
// A tab among the editors with a commit: its id, author, dates and whole message on top (read-only text, the code
// font), and the files it changed under it, with the lines added and removed. Enter or a double click on a file shows
// what the commit changed in it (the frame's OnOpenFile); a header sorts by its column.
//
class CCommitPage : public CWindowImpl<CCommitPage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_CommitPage", CS_HREDRAW | CS_VREDRAW, -1)

	std::function<void(CCommitPage*)> OnDestroyed;
	std::function<void(CommitFile const&)> OnOpenFile;
	std::function<void(CommitFile const*, POINT screen)> OnContextMenu;
	std::string Key;

	HWND Create(HWND parent, CommitInfo info, HFONT font, HFONT codeFont) {
		m_Info = std::move(info);
		m_Font = font;
		m_CodeFont = codeFont;
		m_Title = L"Commit " + ToWide(m_Info.Id.substr(0, 12));
		uint64_t added = 0, removed = 0;
		for (auto const& file : m_Info.Files) {
			added += file.Added;
			removed += file.Removed;
		}
		m_Summary = std::format(L"{} file{} changed, +{} \x2212{}", m_Info.Files.size(), m_Info.Files.size() == 1 ? L"" : L"s", added, removed);
		if (m_Info.Files.size() > MaxStatFiles)
			m_Summary += std::format(L" (lines counted in the first {})", MaxStatFiles);
		if (m_Info.Parents.size() > 1)
			m_Summary += L"; a merge: against its first parent";

		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_Text.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_VSCROLL | WS_TABSTOP |
			ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL, 0);     // long lines wrap
		m_Text.SetFont(codeFont);
		m_Text.SetLimitText(0);
		m_Text.SetWindowText(MessageText().c_str());
		m_List.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
			LVS_SINGLESEL | LVS_SHOWSELALWAYS);
		m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
		m_List.SetFont(font);
		m_List.InsertColumn(ColumnChange, L"Change", LVCFMT_LEFT, Scale(90));
		m_List.InsertColumn(ColumnPath, L"Path", LVCFMT_LEFT, Scale(560));
		m_List.InsertColumn(ColumnAdded, L"Added", LVCFMT_RIGHT, Scale(70));
		m_List.InsertColumn(ColumnRemoved, L"Removed", LVCFMT_RIGHT, Scale(80));
		m_Rows.resize(m_Info.Files.size());
		for (int i = 0; i < static_cast<int>(m_Rows.size()); i++)
			m_Rows[i] = i;
		m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), 0);
		if (!m_Rows.empty())
			m_List.SetItemState(0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		return m_hWnd;
	}

	std::wstring const& Title() const noexcept { return m_Title; }
	CommitInfo const& Info() const noexcept { return m_Info; }

	void SetFont(HFONT font, HFONT codeFont) {
		m_Font = font;
		m_CodeFont = codeFont;
		m_List.SetFont(font);
		m_Text.SetFont(codeFont);
		Layout();
		Invalidate();
	}

	BEGIN_MSG_MAP(CCommitPage)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WM_CTLCOLORSTATIC, OnCtlColor)
		MESSAGE_HANDLER(WM_CTLCOLOREDIT, OnCtlColor)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		NOTIFY_CODE_HANDLER(LVN_GETDISPINFO, OnGetDispInfo)
		NOTIFY_CODE_HANDLER(LVN_COLUMNCLICK, OnColumnClick)
		NOTIFY_CODE_HANDLER(LVN_ITEMACTIVATE, OnItemActivate)
		NOTIFY_CODE_HANDLER(NM_RCLICK, OnRightClick)
	END_MSG_MAP()

	static std::wstring KindText(TreeChange::Kind kind) {
		switch (kind) {
			case TreeChange::Kind::Added: return L"added";
			case TreeChange::Kind::Removed: return L"removed";
			case TreeChange::Kind::Renamed: return L"renamed";
			default: return L"changed";
		}
	}

	static std::wstring DateText(int64_t time) {
		std::time_t when = time;
		std::tm tm{};
		gmtime_s(&tm, &when);
		wchar_t date[40];
		std::wcsftime(date, _countof(date), L"%Y-%m-%d %H:%M UTC", &tm);
		return date;
	}

private:
	enum Column { ColumnChange, ColumnPath, ColumnAdded, ColumnRemoved };

	int Scale(int value) const {
		return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96);
	}

	// the edit control's text: the header lines, then the message (CR LF lines)
	std::wstring MessageText() const {
		std::string text = "commit " + m_Info.Id + "\n";
		for (auto const& parent : m_Info.Parents)
			text += "parent " + parent + "\n";
		text += std::format("Author:    {} <{}>\nDate:      {}\n", m_Info.Author, m_Info.Email, ToUtf8(DateText(m_Info.Time)));
		if (m_Info.Committer != m_Info.Author || m_Info.CommitTime != m_Info.Time)
			text += std::format("Committer: {}, {}\n", m_Info.Committer, ToUtf8(DateText(m_Info.CommitTime)));
		text += "\n" + m_Info.Message + "\n";
		std::wstring wide;
		for (auto c : ToWide(text)) {
			if (c == L'\n')
				wide += L'\r';
			wide += c;
		}
		return wide;
	}

	int CaptionHeight() const {
		CClientDC dc(m_hWnd);
		auto old = dc.SelectFont(m_Font);
		TEXTMETRIC tm{};
		dc.GetTextMetrics(&tm);
		dc.SelectFont(old);
		return tm.tmHeight + Scale(8);
	}

	// the message as tall as its lines, up to half the tab (at least a few lines)
	void Layout() {
		if (!m_List)
			return;
		CRect rc;
		GetClientRect(&rc);
		auto caption = CaptionHeight();
		CClientDC dc(m_hWnd);
		auto old = dc.SelectFont(m_CodeFont);
		TEXTMETRIC tm{};
		dc.GetTextMetrics(&tm);
		dc.SelectFont(old);
		auto lines = m_Text.GetLineCount() + 1;
		auto available = std::max(0, static_cast<int>(rc.Height()) - caption);
		auto textHeight = std::clamp(lines * static_cast<int>(tm.tmHeight) + Scale(8), std::min(available, 5 * static_cast<int>(tm.tmHeight)), available / 2);
		m_Text.SetWindowPos(nullptr, 0, caption, rc.Width(), textHeight, SWP_NOZORDER | SWP_NOACTIVATE);
		auto gap = Scale(4);
		m_List.SetWindowPos(nullptr, 0, caption + textHeight + gap, rc.Width(), std::max(0, available - textHeight - gap), SWP_NOZORDER | SWP_NOACTIVATE);
	}

	void OnFinalMessage(HWND) override {
		if (OnDestroyed)
			OnDestroyed(this);
		delete this;
	}

	LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL&) {
		CPaintDC dc(m_hWnd);
		CRect client;
		GetClientRect(&client);
		auto dark = WTLHelper::IsDarkMode();
		auto back = dark ? DarkMode::getBackgroundColor() : ::GetSysColor(COLOR_BTNFACE);
		dc.FillSolidRect(&client, back);     // the caption and the gap between the text and the list
		CRect rc(client);
		rc.bottom = CaptionHeight();
		dc.SetBkMode(TRANSPARENT);
		auto old = dc.SelectFont(m_Font);
		rc.left += Scale(8);
		dc.SetTextColor(dark ? DarkMode::getTextColor() : ::GetSysColor(COLOR_BTNTEXT));
		dc.DrawText(m_Title.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		CRect measure(rc);
		dc.DrawText(m_Title.c_str(), -1, &measure, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
		rc.left = measure.right + Scale(16);
		dc.SetTextColor(dark ? DarkMode::getDisabledTextColor() : ::GetSysColor(COLOR_GRAYTEXT));
		dc.DrawText(m_Summary.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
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

	// the read-only text in the theme's colors
	LRESULT OnCtlColor(UINT, WPARAM wParam, LPARAM, BOOL& handled) {
		auto dc = reinterpret_cast<HDC>(wParam);
		if (WTLHelper::IsDarkMode()) {
			::SetTextColor(dc, DarkMode::getTextColor());
			::SetBkColor(dc, DarkMode::getCtrlBackgroundColor());
			return reinterpret_cast<LRESULT>(DarkMode::getCtrlBackgroundBrush());
		}
		::SetTextColor(dc, ::GetSysColor(COLOR_WINDOWTEXT));
		::SetBkColor(dc, ::GetSysColor(COLOR_WINDOW));
		return reinterpret_cast<LRESULT>(::GetSysColorBrush(COLOR_WINDOW));
	}

	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& handled) {
		Invalidate();
		m_Text.Invalidate();
		handled = FALSE;
		return 0;
	}

	CommitFile const* FileAt(int item) const {
		return item >= 0 && item < static_cast<int>(m_Rows.size()) ? &m_Info.Files[m_Rows[item]] : nullptr;
	}

	static std::wstring CountText(CommitFile const& file, uint32_t count) {
		if (file.Binary)
			return L"binary";
		return file.Counted ? std::to_wstring(count) : std::wstring();
	}

	LRESULT OnGetDispInfo(int, LPNMHDR hdr, BOOL&) {
		auto& item = reinterpret_cast<NMLVDISPINFOW*>(hdr)->item;
		auto file = FileAt(item.iItem);
		if (!(item.mask & LVIF_TEXT) || !file)
			return 0;
		switch (item.iSubItem) {
			case ColumnChange: m_Buffer = KindText(file->Type); break;
			case ColumnPath:
				m_Buffer = ToWide(file->Path);
				if (!file->OldPath.empty())
					m_Buffer += L"  (from " + ToWide(file->OldPath) + L")";
				break;
			case ColumnAdded: m_Buffer = CountText(*file, file->Added); break;
			case ColumnRemoved: m_Buffer = CountText(*file, file->Removed); break;
			default: m_Buffer.clear();
		}
		item.pszText = m_Buffer.data();
		return 0;
	}

	LRESULT OnColumnClick(int, LPNMHDR hdr, BOOL&) {
		auto column = reinterpret_cast<NMLISTVIEW*>(hdr)->iSubItem;
		m_Ascending = column == m_SortColumn ? !m_Ascending : true;
		m_SortColumn = column;
		auto ascending = m_Ascending;
		auto const& files = m_Info.Files;
		std::ranges::stable_sort(m_Rows, [&](int a, int b) {
			auto const& x = files[a];
			auto const& y = files[b];
			switch (column) {
				case ColumnChange: return SortHelper::Sort(KindText(x.Type), KindText(y.Type), ascending);
				case ColumnPath: return SortHelper::Sort(x.Path, y.Path, ascending);
				case ColumnAdded: return SortHelper::Sort(x.Added, y.Added, ascending);
				case ColumnRemoved: return SortHelper::Sort(x.Removed, y.Removed, ascending);
				default: return false;
			}
			});
		auto header = m_List.GetHeader();
		for (int i = 0; i < header.GetItemCount(); i++) {
			HDITEMW h{ HDI_FORMAT };
			header.GetItem(i, &h);
			h.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
			if (i == m_SortColumn)
				h.fmt |= m_Ascending ? HDF_SORTUP : HDF_SORTDOWN;
			header.SetItem(i, &h);
		}
		m_List.Invalidate();
		return 0;
	}

	LRESULT OnItemActivate(int, LPNMHDR hdr, BOOL&) {
		if (auto file = FileAt(reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem); file && OnOpenFile)
			OnOpenFile(*file);
		return 0;
	}

	LRESULT OnRightClick(int, LPNMHDR hdr, BOOL&) {
		auto info = reinterpret_cast<NMITEMACTIVATE*>(hdr);
		if (!OnContextMenu)
			return 0;
		POINT pt = info->ptAction;
		m_List.ClientToScreen(&pt);
		auto file = FileAt(info->iItem);
		if (file)
			m_List.SetItemState(info->iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		OnContextMenu(file, pt);
		return 0;
	}

	CEdit m_Text;
	CListViewCtrl m_List;
	HFONT m_Font{ nullptr }, m_CodeFont{ nullptr };
	CommitInfo m_Info;
	std::vector<int> m_Rows;
	std::wstring m_Title, m_Summary, m_Buffer;
	int m_SortColumn{ -1 };
	bool m_Ascending{ true };
};
