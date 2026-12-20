#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <functional>
#include <vector>

//
// A tab among the editors with an architecture's system calls: number, ABI, name, parameters, entry point and where
// it's defined, from one of its tables (the bar on top picks which: x86's 64- and 32-bit ones, say). A header sorts
// by its column (again: the other way); Enter or a double click opens the definition. The filter box right of the
// table picker keeps the rows whose name, ABI, entry point, parameters or file have its text; digits are a number.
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
		m_Filter.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, IdFilter);
		m_Filter.SetFont(font);
		m_Filter.SetCueBannerText(L"Filter by name, entry point, parameter, file or number");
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
		// the dark mode hook themes a window's children as the window is created, and these were made after that
		DarkMode::setChildCtrlsSubclassAndTheme(m_hWnd);
		// and a list view's selected rows are drawn by its theme, whose dark name only a mode switch gives it
		// (WTLHelper::ApplyMode): until then the first selection had dark text
		::SetWindowTheme(m_List, WTLHelper::IsDarkMode() ? L"DarkMode_Explorer" : L"Explorer", nullptr);
		ApplyFilter();
		return m_hWnd;
	}

	std::wstring const& Title() const noexcept { return m_Title; }

	// Ctrl+F: the filter box, its text selected
	void FocusFilter() {
		m_Filter.SetFocus();
		m_Filter.SetSel(0, -1);
	}

	// the table shown, read again (the index is ready now: its rows were at their lines in the table), its sort and
	// selected row kept
	void Reload() {
		auto index = m_Tables.GetCurSel();
		if (index < 0 || !Loader)
			return;
		auto keep = Selected();
		auto top = m_List.GetTopIndex();
		m_Rows = Loader(static_cast<size_t>(index));
		SortRows();
		ApplyFilter(keep);
		if (!keep && top >= 0 && top < static_cast<int>(m_Visible.size()))
			m_List.EnsureVisible(top, FALSE);
	}

	void SetFont(HFONT font) {
		m_Font = font;
		m_Tables.SetFont(font);
		m_Filter.SetFont(font);
		m_List.SetFont(font);
		Layout();
		Invalidate();
	}

	BEGIN_MSG_MAP(CSyscallsPage)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WM_CTLCOLOREDIT, OnCtlColor)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		COMMAND_HANDLER(IdTables, CBN_SELCHANGE, OnTableChanged)
		COMMAND_HANDLER(IdFilter, EN_CHANGE, OnFilterChanged)
		NOTIFY_CODE_HANDLER(LVN_GETDISPINFO, OnGetDispInfo)
		NOTIFY_CODE_HANDLER(LVN_COLUMNCLICK, OnColumnClick)
		NOTIFY_CODE_HANDLER(LVN_ITEMACTIVATE, OnItemActivate)
	END_MSG_MAP()

private:
	enum Column { ColumnNumber, ColumnAbi, ColumnName, ColumnParameters, ColumnEntry, ColumnLocation };
	enum { IdTables = 1, IdFilter };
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
		auto left = Scale(8) + LabelWidth() + Scale(6);
		m_Tables.SetWindowPos(nullptr, left, Scale(4), Scale(420), Scale(300), SWP_NOZORDER | SWP_NOACTIVATE);
		// the filter box right of the picker, as tall as it
		CRect combo;
		m_Tables.GetWindowRect(&combo);
		left += Scale(420) + Scale(12);
		m_Filter.SetWindowPos(nullptr, left, Scale(4), std::min(Scale(360), std::max(0, static_cast<int>(rc.Width()) - left - Scale(8))),
			combo.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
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
		if (!m_Count.empty()) {
			CRect edit;
			m_Filter.GetWindowRect(&edit);
			ScreenToClient(&edit);
			rc.left = edit.right + Scale(10);
			dc.DrawText(m_Count.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		}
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

	LRESULT OnCtlColor(UINT, WPARAM wParam, LPARAM, BOOL& handled) {
		if (!WTLHelper::IsDarkMode()) {
			handled = FALSE;
			return 0;
		}
		auto dc = reinterpret_cast<HDC>(wParam);
		::SetTextColor(dc, DarkMode::getTextColor());
		::SetBkColor(dc, DarkMode::getCtrlBackgroundColor());
		return reinterpret_cast<LRESULT>(DarkMode::getCtrlBackgroundBrush());
	}

	LRESULT OnFilterChanged(WORD, WORD, HWND, BOOL&) {
		ApplyFilter(Selected());
		return 0;
	}

	static std::wstring Lower(std::wstring text) {
		for (auto& c : text)
			c = static_cast<wchar_t>(::towlower(c));
		return text;
	}

	// the rows shown (indexes into m_Rows): those with the filter's text, or the number it is; a row kept selected
	void ApplyFilter(std::optional<Row> keep = std::nullopt) {
		CString text;
		m_Filter.GetWindowText(text);
		auto filter = Lower(std::wstring(text.Trim().GetString()));
		std::optional<uint32_t> number;
		if (!filter.empty() && filter.size() < 10 && std::ranges::all_of(filter, ::iswdigit))
			number = static_cast<uint32_t>(std::stoul(filter));
		m_Visible.clear();
		for (int i = 0; i < static_cast<int>(m_Rows.size()); i++) {
			auto const& row = m_Rows[i];
			// a number is the syscall's (not a line in the Defined in column)
			if (filter.empty() || (number ? row.Number == *number :
				std::ranges::any_of(std::initializer_list<std::wstring const*>{ &row.Name, &row.Entry, &row.Parameters, &row.Location, &row.Abi },
					[&](auto field) { return Lower(*field).find(filter) != std::wstring::npos; })))
				m_Visible.push_back(i);
		}
		m_Count = filter.empty() ? std::wstring() : std::format(L"{} of {}", m_Visible.size(), m_Rows.size());
		m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
		m_List.SetItemCountEx(static_cast<int>(m_Visible.size()), 0);
		if (keep)
			Select(*keep);
		m_List.Invalidate();
		Invalidate(FALSE);
	}

	Row const* RowAt(int item) const {
		return item >= 0 && item < static_cast<int>(m_Visible.size()) ? &m_Rows[m_Visible[item]] : nullptr;
	}

	std::optional<Row> Selected() const {
		auto row = RowAt(m_List.GetSelectedIndex());
		return row ? std::optional<Row>(*row) : std::nullopt;
	}

	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& handled) {
		Invalidate();
		m_Filter.Invalidate();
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
		ApplyFilter();
		if (!m_Visible.empty())
			m_List.EnsureVisible(0, FALSE);
		return 0;
	}

	LRESULT OnGetDispInfo(int, LPNMHDR hdr, BOOL&) {
		auto& item = reinterpret_cast<NMLVDISPINFOW*>(hdr)->item;
		auto row = RowAt(item.iItem);
		if (!(item.mask & LVIF_TEXT) || !row)
			return 0;
		switch (item.iSubItem) {
			case ColumnNumber: m_Buffer = std::to_wstring(row->Number); break;
			case ColumnAbi: m_Buffer = row->Abi; break;
			case ColumnName: m_Buffer = row->Name; break;
			case ColumnParameters: m_Buffer = row->Parameters; break;
			case ColumnEntry: m_Buffer = row->Entry; break;
			case ColumnLocation: m_Buffer = row->Location; break;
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

	void SortRows() {
		if (m_SortColumn < 0)
			return;
		auto column = m_SortColumn;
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
	}

	void Select(Row const& keep) {
		auto it = std::ranges::find_if(m_Visible, [&](int i) { return m_Rows[i].Number == keep.Number && m_Rows[i].Abi == keep.Abi; });
		if (it != m_Visible.end()) {
			auto index = static_cast<int>(it - m_Visible.begin());
			m_List.SetItemState(index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
			m_List.EnsureVisible(index, FALSE);
		}
	}

	LRESULT OnColumnClick(int, LPNMHDR hdr, BOOL&) {
		auto column = reinterpret_cast<NMLISTVIEW*>(hdr)->iSubItem;
		m_Ascending = column == m_SortColumn ? !m_Ascending : true;
		m_SortColumn = column;
		// the selected row stays selected
		auto keep = Selected();
		SortRows();
		ApplyFilter(keep);
		ShowSortArrow();
		return 0;
	}

	LRESULT OnItemActivate(int, LPNMHDR hdr, BOOL&) {
		if (auto row = RowAt(reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem); row && OnOpen)
			OnOpen(*row);
		return 0;
	}

	CComboBox m_Tables;
	CEdit m_Filter;
	std::vector<int> m_Visible;
	std::wstring m_Count;       // "12 of 406" while filtering
	CListViewCtrl m_List;
	HFONT m_Font{ nullptr };
	std::vector<Row> m_Rows;
	std::wstring m_Title, m_Buffer;
	int m_SortColumn{ -1 };
	bool m_Ascending{ true };
};
