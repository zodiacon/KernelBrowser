#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <SymbolDb.h>
#include <functional>
#include <vector>

//
// A tab among the editors with every struct and union of the version laid out (the padding report): size, holes,
// the bytes in them, the padding at the end, what's wasted (both) and its share of the size, the cache lines it
// takes, and where it's defined. Most wasted first; a header sorts by its column; the box on top filters by name or
// path. Enter or a double click goes to the definition; the right-click menu also opens its layout. The structs that
// couldn't be laid out (a member's size isn't known) are listed instead with ShowIncomplete: where each stops.
//
class CPaddingPage : public CWindowImpl<CPaddingPage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_PaddingPage", CS_HREDRAW | CS_VREDRAW, -1)

	struct Row {
		DefinitionLocation Definition;
		uint64_t Size{ 0 }, Holes{ 0 }, HoleBytes{ 0 }, Padding{ 0 };
		uint32_t Members{ 0 };              // an incomplete one's: those before where it stops
		bool Complete{ true };
		std::string Unknown;                // an incomplete one's: what it stops at
		uint64_t Wasted() const noexcept { return HoleBytes + Padding; }
		double Share() const noexcept { return Size ? 100.0 * static_cast<double>(Wasted()) / static_cast<double>(Size) : 0; }
		uint64_t Cachelines() const noexcept { return (Size + 63) / 64; }
	};

	std::function<void(CPaddingPage*)> OnDestroyed;
	std::function<void(Row const&)> OnOpen;
	std::function<void(Row const*, POINT screen)> OnContextMenu;     // no row: below the rows
	std::string Key;
	// what it was made with (Compare With: the other side's choices start from these)
	std::string Version, Arch, ConfigPath;
	std::wstring ModelName;
	std::vector<Row> const& Rows() const noexcept { return m_Rows; }

	HWND Create(HWND parent, std::wstring title, std::wstring summary, std::vector<Row> rows, HFONT font) {
		m_Title = std::move(title);
		m_Summary = std::move(summary);
		m_Rows = std::move(rows);
		m_Font = font;
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_Filter.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, FilterId);
		m_Filter.SetFont(font);
		m_Filter.SetCueBannerText(L"Filter by name or path (drivers/net, sk_)");
		m_List.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
			LVS_SINGLESEL | LVS_SHOWSELALWAYS);
		m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
		m_List.SetFont(font);
		m_List.InsertColumn(ColumnName, L"Name", LVCFMT_LEFT, Scale(260));
		m_List.InsertColumn(ColumnSize, L"Size", LVCFMT_RIGHT, Scale(70));
		m_List.InsertColumn(ColumnMembers, L"Members", LVCFMT_RIGHT, Scale(75));
		m_List.InsertColumn(ColumnHoles, L"Holes", LVCFMT_RIGHT, Scale(60));
		m_List.InsertColumn(ColumnHoleBytes, L"In holes", LVCFMT_RIGHT, Scale(75));
		m_List.InsertColumn(ColumnPadding, L"Padding", LVCFMT_RIGHT, Scale(70));
		m_List.InsertColumn(ColumnWasted, L"Wasted", LVCFMT_RIGHT, Scale(70));
		m_List.InsertColumn(ColumnShare, L"Wasted %", LVCFMT_RIGHT, Scale(80));
		m_List.InsertColumn(ColumnCachelines, L"Cache lines", LVCFMT_RIGHT, Scale(90));
		m_List.InsertColumn(ColumnStops, L"Stops at", LVCFMT_LEFT, 0);
		m_List.InsertColumn(ColumnLocation, L"Defined in", LVCFMT_LEFT, Scale(460));
		m_SortColumn = ColumnWasted;
		m_Ascending = false;
		Sort();
		return m_hWnd;
	}

	// the incomplete ones (where each stops) or the ones laid out
	bool ShowingIncomplete() const noexcept { return m_Incomplete; }
	size_t IncompleteCount() const {
		return static_cast<size_t>(std::ranges::count(m_Rows, false, &Row::Complete));
	}
	void ShowIncomplete(bool incomplete) {
		if (incomplete == m_Incomplete)
			return;
		m_Incomplete = incomplete;
		// the columns that say something: the numbers, or where it stops
		for (int c = ColumnSize; c <= ColumnCachelines; c++) {
			if (c == ColumnMembers)
				continue;
			if (incomplete)
				m_Widths[c] = m_List.GetColumnWidth(c);
			m_List.SetColumnWidth(c, incomplete ? 0 : (m_Widths[c] ? m_Widths[c] : Scale(70)));
		}
		m_List.SetColumnWidth(ColumnStops, incomplete ? Scale(320) : 0);
		m_SortColumn = incomplete ? ColumnStops : ColumnWasted;
		m_Ascending = incomplete;
		Sort();
	}

	std::wstring const& Title() const noexcept { return m_Title; }

	void SetFont(HFONT font) {
		m_Font = font;
		m_List.SetFont(font);
		m_Filter.SetFont(font);
		Layout();
		Invalidate();
	}

	// the rows shown, as text (Copy All)
	std::wstring Text() const {
		std::wstring text = m_Incomplete ? L"Name\tMembers\tStops at\tDefined in\n" :
			L"Name\tSize\tMembers\tHoles\tIn holes\tPadding\tWasted\tWasted %\tCache lines\tDefined in\n";
		for (auto index : m_Visible)
			for (int c = ColumnName; c <= ColumnLocation; c++) {
				if (m_Incomplete ? (c != ColumnName && c != ColumnMembers && c != ColumnStops && c != ColumnLocation) : c == ColumnStops)
					continue;
				text += CellText(m_Rows[index], c) + (c == ColumnLocation ? L"\n" : L"\t");
			}
		return text;
	}

	BEGIN_MSG_MAP(CPaddingPage)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WM_CTLCOLOREDIT, OnCtlColor)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		COMMAND_HANDLER(FilterId, EN_CHANGE, OnFilterChanged)
		NOTIFY_CODE_HANDLER(LVN_GETDISPINFO, OnGetDispInfo)
		NOTIFY_CODE_HANDLER(LVN_COLUMNCLICK, OnColumnClick)
		NOTIFY_CODE_HANDLER(LVN_ITEMACTIVATE, OnItemActivate)
		NOTIFY_CODE_HANDLER(NM_RCLICK, OnRightClick)
	END_MSG_MAP()

private:
	enum Column { ColumnName, ColumnSize, ColumnMembers, ColumnHoles, ColumnHoleBytes, ColumnPadding, ColumnWasted, ColumnShare,
		ColumnCachelines, ColumnStops, ColumnLocation, ColumnCount };
	enum { FilterId = 100 };

	int Scale(int value) const {
		return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96);
	}

	int BarHeight() const {
		CClientDC dc(m_hWnd);
		auto old = dc.SelectFont(m_Font);
		TEXTMETRIC tm{};
		dc.GetTextMetrics(&tm);
		dc.SelectFont(old);
		return tm.tmHeight + Scale(14);
	}

	void Layout() {
		if (!m_List)
			return;
		CRect rc;
		GetClientRect(&rc);
		auto bar = BarHeight();
		m_Filter.SetWindowPos(nullptr, Scale(6), Scale(4), std::min(Scale(360), std::max(0, static_cast<int>(rc.Width()) - Scale(12))), bar - Scale(8),
			SWP_NOZORDER | SWP_NOACTIVATE);
		m_List.SetWindowPos(nullptr, 0, bar, rc.Width(), std::max(0, static_cast<int>(rc.Height()) - bar), SWP_NOZORDER | SWP_NOACTIVATE);
	}

	static std::wstring Wide(std::string const& text) {
		std::wstring wide(text.size(), L'\0');
		auto n = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()));
		wide.resize(std::max(n, 0));
		return wide;
	}

	static std::wstring Lower(std::wstring text) {
		for (auto& c : text)
			c = static_cast<wchar_t>(::towlower(c));
		return text;
	}

	std::wstring CellText(Row const& row, int column) const {
		switch (column) {
			case ColumnName:
				return (row.Definition.Kind == SymbolKind::Union ? L"union " : L"") + Wide(row.Definition.Name);
			case ColumnSize: return std::to_wstring(row.Size);
			case ColumnMembers: return std::to_wstring(row.Members);
			case ColumnHoles: return std::to_wstring(row.Holes);
			case ColumnHoleBytes: return std::to_wstring(row.HoleBytes);
			case ColumnPadding: return std::to_wstring(row.Padding);
			case ColumnWasted: return std::to_wstring(row.Wasted());
			case ColumnShare: return std::format(L"{:.1f}", row.Share());
			case ColumnCachelines: return std::to_wstring(row.Cachelines());
			case ColumnStops: return Wide(row.Unknown);
			case ColumnLocation: return std::format(L"{}:{}", Wide(row.Definition.Path), row.Definition.Line + 1);
		}
		return {};
	}

	Row const* RowAt(int item) const {
		return item >= 0 && item < static_cast<int>(m_Visible.size()) ? &m_Rows[m_Visible[item]] : nullptr;
	}

	void Sort() {
		auto column = m_SortColumn;
		auto ascending = m_Ascending;
		std::ranges::stable_sort(m_Rows, [&](Row const& a, Row const& b) {
			switch (column) {
				case ColumnName: return SortHelper::Sort(a.Definition.Name, b.Definition.Name, ascending);
				case ColumnSize: return SortHelper::Sort(a.Size, b.Size, ascending);
				case ColumnMembers: return SortHelper::Sort(a.Members, b.Members, ascending);
				case ColumnHoles: return SortHelper::Sort(a.Holes, b.Holes, ascending);
				case ColumnHoleBytes: return SortHelper::Sort(a.HoleBytes, b.HoleBytes, ascending);
				case ColumnPadding: return SortHelper::Sort(a.Padding, b.Padding, ascending);
				case ColumnWasted: return SortHelper::Sort(a.Wasted(), b.Wasted(), ascending);
				case ColumnShare: return SortHelper::Sort(a.Share(), b.Share(), ascending);
				case ColumnCachelines: return SortHelper::Sort(a.Cachelines(), b.Cachelines(), ascending);
				case ColumnStops: return a.Unknown != b.Unknown ? SortHelper::Sort(a.Unknown, b.Unknown, ascending) :
					SortHelper::Sort(a.Definition.Name, b.Definition.Name, true);
				case ColumnLocation: return a.Definition.Path != b.Definition.Path ? SortHelper::Sort(a.Definition.Path, b.Definition.Path, ascending) :
					SortHelper::Sort(a.Definition.Line, b.Definition.Line, ascending);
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
		ApplyFilter();
	}

	void ApplyFilter() {
		CString text;
		m_Filter.GetWindowText(text);
		auto filter = Lower(std::wstring(text.Trim().GetString()));
		m_Visible.clear();
		size_t mode = 0;        // the rows of the kind shown
		for (int i = 0; i < static_cast<int>(m_Rows.size()); i++) {
			if (m_Rows[i].Complete == m_Incomplete)
				continue;
			mode++;
			if (!filter.empty()) {
				// (an incomplete one's also by what it stops at)
				auto const& d = m_Rows[i].Definition;
				if (Lower(Wide(d.Name)).find(filter) == std::wstring::npos && Lower(Wide(d.Path)).find(filter) == std::wstring::npos &&
					(!m_Incomplete || Lower(Wide(m_Rows[i].Unknown)).find(filter) == std::wstring::npos))
					continue;
			}
			m_Visible.push_back(i);
		}
		m_Shown = filter.empty() ? std::wstring() : std::format(L"{} of {}", m_Visible.size(), mode);
		if (m_Incomplete)
			m_Shown = std::format(L"Couldn't be laid out: {}", m_Shown.empty() ? std::to_wstring(mode) : m_Shown);
		m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
		m_List.SetItemCountEx(static_cast<int>(m_Visible.size()), 0);
		m_List.Invalidate();
		Invalidate(FALSE);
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
		CRect edit;
		m_Filter.GetWindowRect(&edit);
		ScreenToClient(&edit);
		rc.left = edit.right + Scale(12);
		dc.SetBkMode(TRANSPARENT);
		auto old = dc.SelectFont(m_Font);
		dc.SetTextColor(dark ? DarkMode::getTextColor() : ::GetSysColor(COLOR_BTNTEXT));
		auto text = m_Shown.empty() ? m_Summary : m_Shown + L"    " + m_Summary;
		dc.DrawText(text.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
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

	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& handled) {
		Invalidate();
		m_Filter.Invalidate();
		handled = FALSE;
		return 0;
	}

	LRESULT OnFilterChanged(WORD, WORD, HWND, BOOL&) {
		ApplyFilter();
		return 0;
	}

	LRESULT OnGetDispInfo(int, LPNMHDR hdr, BOOL&) {
		auto& item = reinterpret_cast<NMLVDISPINFOW*>(hdr)->item;
		auto row = RowAt(item.iItem);
		if (!(item.mask & LVIF_TEXT) || !row)
			return 0;
		m_Buffer = CellText(*row, item.iSubItem);
		item.pszText = m_Buffer.data();
		return 0;
	}

	LRESULT OnColumnClick(int, LPNMHDR hdr, BOOL&) {
		auto column = reinterpret_cast<NMLISTVIEW*>(hdr)->iSubItem;
		// numbers start from the biggest, text from A
		m_Ascending = column == m_SortColumn ? !m_Ascending : (column == ColumnName || column == ColumnLocation);
		m_SortColumn = column;
		Sort();
		return 0;
	}

	LRESULT OnItemActivate(int, LPNMHDR hdr, BOOL&) {
		if (auto row = RowAt(reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem); row && OnOpen)
			OnOpen(*row);
		return 0;
	}

	LRESULT OnRightClick(int, LPNMHDR hdr, BOOL&) {
		auto info = reinterpret_cast<NMITEMACTIVATE*>(hdr);
		auto row = RowAt(info->iItem);
		if (!OnContextMenu)
			return 0;
		if (row)
			m_List.SetItemState(info->iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		POINT pt = info->ptAction;
		m_List.ClientToScreen(&pt);
		OnContextMenu(row, pt);
		return 0;
	}

	CListViewCtrl m_List;
	CEdit m_Filter;
	HFONT m_Font{ nullptr };
	std::vector<Row> m_Rows;
	std::vector<int> m_Visible;
	std::wstring m_Title, m_Summary, m_Shown, m_Buffer;
	int m_SortColumn{ -1 };
	bool m_Ascending{ true };
	bool m_Incomplete{ false };
	int m_Widths[ColumnCount]{};
};
