#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <functional>
#include <vector>

//
// A tab among the editors with an architecture's system calls: number, ABI, name, parameters, entry point and where
// it's defined, from one of its tables (the bar on top picks which: x86's 64- and 32-bit ones, say). A header sorts
// by its column (again: the other way); Enter or a double click opens the definition.
//
class CSyscallsPage : public CWindowImpl<CSyscallsPage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_SyscallsPage", CS_HREDRAW | CS_VREDRAW, -1)

	struct Row {
		uint32_t Number{ 0 };
		std::wstring Abi, Name, Parameters, Entry, Location;    // Location: path:line, or the table's line when not found
		std::string Path;
		uint32_t Line{ 0 }, Column{ 0 };
	};

	std::function<void(CSyscallsPage*)> OnDestroyed;
	std::function<void(Row const&)> OnOpen;
	// a table's rows (an index into the tables given to Create)
	std::function<std::vector<Row>(size_t table)> Loader;
	std::string Key;            // which (version and architecture): an open one is shown again rather than another made

	HWND Create(HWND parent, std::wstring title, std::vector<std::wstring> tables, std::vector<Row> rows, HFONT font) {
		m_Title = std::move(title);
		m_Rows = std::move(rows);
		m_Font = font;
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_Tables.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST, 0, IdTables);
		m_Tables.SetFont(font);
		for (auto const& table : tables)
			m_Tables.AddString(table.c_str());
		m_Tables.SetCurSel(0);
		m_List.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | LVS_REPORT | LVS_OWNERDATA |
			LVS_SINGLESEL | LVS_SHOWSELALWAYS);
		m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
		m_List.SetFont(font);
		m_List.InsertColumn(ColumnNumber, L"Number", LVCFMT_LEFT, Scale(70));
		m_List.InsertColumn(ColumnAbi, L"ABI", LVCFMT_LEFT, Scale(70));
		m_List.InsertColumn(ColumnName, L"Name", LVCFMT_LEFT, Scale(180));
		m_List.InsertColumn(ColumnParameters, L"Parameters", LVCFMT_LEFT, Scale(460));
		m_List.InsertColumn(ColumnEntry, L"Entry point", LVCFMT_LEFT, Scale(220));
		m_List.InsertColumn(ColumnLocation, L"Defined in", LVCFMT_LEFT, Scale(320));
		m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), 0);
		return m_hWnd;
	}

	std::wstring const& Title() const noexcept { return m_Title; }

	void SetFont(HFONT font) {
		m_Font = font;
		m_Tables.SetFont(font);
		m_List.SetFont(font);
		Layout();
		Invalidate();
	}

	BEGIN_MSG_MAP(CSyscallsPage)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		COMMAND_HANDLER(IdTables, CBN_SELCHANGE, OnTableChanged)
		NOTIFY_CODE_HANDLER(LVN_GETDISPINFO, OnGetDispInfo)
		NOTIFY_CODE_HANDLER(LVN_COLUMNCLICK, OnColumnClick)
		NOTIFY_CODE_HANDLER(LVN_ITEMACTIVATE, OnItemActivate)
	END_MSG_MAP()

private:
	enum Column { ColumnNumber, ColumnAbi, ColumnName, ColumnParameters, ColumnEntry, ColumnLocation };
	enum { IdTables = 1 };
	static constexpr PCWSTR TableLabel = L"Table:";

	int Scale(int value) const {
		return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96);
	}

	int BarHeight() const {
		CRect rc;
		m_Tables.GetWindowRect(&rc);
		return rc.Height() + Scale(8);
	}

	int LabelWidth() const {
		CClientDC dc(m_hWnd);
		auto old = dc.SelectFont(m_Font);
		CSize size;
		dc.GetTextExtent(TableLabel, -1, &size);
		dc.SelectFont(old);
		return size.cx;
	}

	void Layout() {
		if (!m_List)
			return;
		CRect rc;
		GetClientRect(&rc);
		auto bar = BarHeight();
		m_Tables.SetWindowPos(nullptr, Scale(8) + LabelWidth() + Scale(6), Scale(4), Scale(420), Scale(300), SWP_NOZORDER | SWP_NOACTIVATE);
		m_List.SetWindowPos(nullptr, 0, bar, rc.Width(), std::max(0, rc.Height() - bar), SWP_NOZORDER | SWP_NOACTIVATE);
	}

	void OnFinalMessage(HWND) override {
		if (OnDestroyed)
			OnDestroyed(this);
		delete this;
	}

	LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL&) {
		CPaintDC dc(m_hWnd);
		CRect rc;
		GetClientRect(&rc);
		rc.bottom = BarHeight();
		auto dark = WTLHelper::IsDarkMode();
		dc.FillSolidRect(&rc, dark ? DarkMode::getBackgroundColor() : ::GetSysColor(COLOR_BTNFACE));
		dc.SetBkMode(TRANSPARENT);
		dc.SetTextColor(dark ? DarkMode::getTextColor() : ::GetSysColor(COLOR_BTNTEXT));
		auto old = dc.SelectFont(m_Font);
		rc.left += Scale(8);
		dc.DrawText(TableLabel, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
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

	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& handled) {
		Invalidate();
		handled = FALSE;
		return 0;
	}

	LRESULT OnTableChanged(WORD, WORD, HWND, BOOL&) {
		auto index = m_Tables.GetCurSel();
		if (index < 0 || !Loader)
			return 0;
		CWaitCursor wait;
		m_Rows = Loader(static_cast<size_t>(index));
		m_SortColumn = -1;
		ShowSortArrow();
		m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
		m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), 0);
		m_List.Invalidate();
		if (!m_Rows.empty())
			m_List.EnsureVisible(0, FALSE);
		return 0;
	}

	LRESULT OnGetDispInfo(int, LPNMHDR hdr, BOOL&) {
		auto& item = reinterpret_cast<NMLVDISPINFOW*>(hdr)->item;
		if (!(item.mask & LVIF_TEXT) || item.iItem < 0 || item.iItem >= static_cast<int>(m_Rows.size()))
			return 0;
		auto const& row = m_Rows[item.iItem];
		switch (item.iSubItem) {
			case ColumnNumber: m_Buffer = std::to_wstring(row.Number); break;
			case ColumnAbi: m_Buffer = row.Abi; break;
			case ColumnName: m_Buffer = row.Name; break;
			case ColumnParameters: m_Buffer = row.Parameters; break;
			case ColumnEntry: m_Buffer = row.Entry; break;
			case ColumnLocation: m_Buffer = row.Location; break;
			default: m_Buffer.clear();
		}
		item.pszText = m_Buffer.data();
		return 0;
	}

	void ShowSortArrow() {
		auto header = m_List.GetHeader();
		for (int i = 0; i < header.GetItemCount(); i++) {
			HDITEMW h{ HDI_FORMAT };
			header.GetItem(i, &h);
			h.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
			if (i == m_SortColumn)
				h.fmt |= m_Ascending ? HDF_SORTUP : HDF_SORTDOWN;
			header.SetItem(i, &h);
		}
	}

	LRESULT OnColumnClick(int, LPNMHDR hdr, BOOL&) {
		auto column = reinterpret_cast<NMLISTVIEW*>(hdr)->iSubItem;
		m_Ascending = column == m_SortColumn ? !m_Ascending : true;
		m_SortColumn = column;
		// the selected row stays selected
		auto selected = m_List.GetSelectedIndex();
		auto keep = selected >= 0 && selected < static_cast<int>(m_Rows.size()) ? std::optional<Row>(m_Rows[selected]) : std::nullopt;
		auto ascending = m_Ascending;
		std::ranges::stable_sort(m_Rows, [column, ascending](Row const& a, Row const& b) {
			switch (column) {
				case ColumnNumber: return SortHelper::Sort(a.Number, b.Number, ascending);
				case ColumnAbi: return SortHelper::Sort(a.Abi, b.Abi, ascending);
				case ColumnName: return SortHelper::Sort(a.Name, b.Name, ascending);
				case ColumnParameters: return SortHelper::Sort(a.Parameters, b.Parameters, ascending);
				case ColumnEntry: return SortHelper::Sort(a.Entry, b.Entry, ascending);
				case ColumnLocation: return SortHelper::Sort(a.Location, b.Location, ascending);
				default: return false;
			}
			});
		m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
		if (keep) {
			auto it = std::ranges::find_if(m_Rows, [&](Row const& r) { return r.Number == keep->Number && r.Abi == keep->Abi; });
			if (it != m_Rows.end()) {
				auto index = static_cast<int>(it - m_Rows.begin());
				m_List.SetItemState(index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
				m_List.EnsureVisible(index, FALSE);
			}
		}
		ShowSortArrow();
		m_List.Invalidate();
		return 0;
	}

	LRESULT OnItemActivate(int, LPNMHDR hdr, BOOL&) {
		auto index = reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem;
		if (index >= 0 && index < static_cast<int>(m_Rows.size()) && OnOpen)
			OnOpen(m_Rows[index]);
		return 0;
	}

	CComboBox m_Tables;
	CListViewCtrl m_List;
	HFONT m_Font{ nullptr };
	std::vector<Row> m_Rows;
	std::wstring m_Title, m_Buffer;
	int m_SortColumn{ -1 };
	bool m_Ascending{ true };
};
