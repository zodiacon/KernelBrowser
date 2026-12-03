#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <SymbolDb.h>
#include <functional>
#include <vector>

//
// Two padding reports side by side (another version, architecture or .config): the structs laid out completely on
// both sides, matched by name and file, with each side's size, waste and holes and how they changed. Those that
// changed first, the waste's growth first; a header sorts by its column, the box filters by name or path, the
// right-click menu shows all of them, the changed ones, or those whose waste changed by at least 4, 8, 16 or 64
// bytes. Enter goes to the definition (the report's side).
//
class CPaddingComparePage : public CWindowImpl<CPaddingComparePage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_PaddingComparePage", CS_HREDRAW | CS_VREDRAW, -1)

	struct Side {
		uint64_t Size{ 0 }, Wasted{ 0 }, Holes{ 0 };
	};
	struct Row {
		DefinitionLocation Definition;      // the report's (right) side's
		Side Left, Right;
		int64_t SizeChange() const noexcept { return static_cast<int64_t>(Right.Size) - static_cast<int64_t>(Left.Size); }
		int64_t WasteChange() const noexcept { return static_cast<int64_t>(Right.Wasted) - static_cast<int64_t>(Left.Wasted); }
		bool Changed() const noexcept { return SizeChange() != 0 || WasteChange() != 0 || Left.Holes != Right.Holes; }
	};

	std::function<void(CPaddingComparePage*)> OnDestroyed;
	std::function<void(Row const&)> OnOpen;
	std::function<void(Row const*, POINT screen)> OnContextMenu;
	std::string Key;

	HWND Create(HWND parent, std::wstring title, std::wstring summary, std::vector<Row> rows, std::wstring leftName,
		std::wstring rightName, HFONT font) {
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
		m_List.InsertColumn(ColumnName, L"Name", LVCFMT_LEFT, Scale(240));
		m_List.InsertColumn(ColumnLeftSize, (L"Size (" + leftName + L")").c_str(), LVCFMT_RIGHT, Scale(110));
		m_List.InsertColumn(ColumnRightSize, (L"Size (" + rightName + L")").c_str(), LVCFMT_RIGHT, Scale(110));
		m_List.InsertColumn(ColumnSizeChange, L"\x0394 Size", LVCFMT_RIGHT, Scale(70));
		m_List.InsertColumn(ColumnLeftWasted, (L"Wasted (" + leftName + L")").c_str(), LVCFMT_RIGHT, Scale(120));
		m_List.InsertColumn(ColumnRightWasted, (L"Wasted (" + rightName + L")").c_str(), LVCFMT_RIGHT, Scale(120));
		m_List.InsertColumn(ColumnWasteChange, L"\x0394 Wasted", LVCFMT_RIGHT, Scale(80));
		m_List.InsertColumn(ColumnHoles, L"Holes", LVCFMT_RIGHT, Scale(70));
		m_List.InsertColumn(ColumnLocation, L"Defined in", LVCFMT_LEFT, Scale(420));
		m_SortColumn = ColumnWasteChange;
		m_Ascending = false;
		Sort();
		return m_hWnd;
	}

	std::wstring const& Title() const noexcept { return m_Title; }
	// which rows show: all (ShowAll), the changed ones (0), or those whose waste changed by at least so many bytes
	// (another architecture changes most structs' sizes by its pointers', not their padding)
	static constexpr int ShowAll = -1;
	int Threshold() const noexcept { return m_Threshold; }
	void SetThreshold(int threshold) {
		m_Threshold = threshold;
		ApplyFilter();
	}

	void SetFont(HFONT font) {
		m_Font = font;
		m_List.SetFont(font);
		m_Filter.SetFont(font);
		Layout();
		Invalidate();
	}

	// the rows shown, as text (Copy All)
	std::wstring Text() const {
		std::wstring text;
		for (int c = ColumnName; c <= ColumnLocation; c++) {
			wchar_t header[128]{};
			LVCOLUMNW column{ LVCF_TEXT };
			column.pszText = header;
			column.cchTextMax = _countof(header);
			m_List.GetColumn(c, &column);
			text += std::wstring(header) + (c == ColumnLocation ? L"\n" : L"\t");
		}
		for (auto index : m_Visible)
			for (int c = ColumnName; c <= ColumnLocation; c++)
				text += CellText(m_Rows[index], c) + (c == ColumnLocation ? L"\n" : L"\t");
		return text;
	}

	BEGIN_MSG_MAP(CPaddingComparePage)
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
	enum Column { ColumnName, ColumnLeftSize, ColumnRightSize, ColumnSizeChange, ColumnLeftWasted, ColumnRightWasted, ColumnWasteChange,
		ColumnHoles, ColumnLocation };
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

	static std::wstring Signed(int64_t value) {
		return value > 0 ? std::format(L"+{}", value) : value < 0 ? std::format(L"\x2212{}", -value) : std::wstring(L"0");
	}

	std::wstring CellText(Row const& row, int column) const {
		switch (column) {
			case ColumnName:
				return (row.Definition.Kind == SymbolKind::Union ? L"union " : L"") + Wide(row.Definition.Name);
			case ColumnLeftSize: return std::to_wstring(row.Left.Size);
			case ColumnRightSize: return std::to_wstring(row.Right.Size);
			case ColumnSizeChange: return Signed(row.SizeChange());
			case ColumnLeftWasted: return std::to_wstring(row.Left.Wasted);
			case ColumnRightWasted: return std::to_wstring(row.Right.Wasted);
			case ColumnWasteChange: return Signed(row.WasteChange());
			case ColumnHoles: return row.Left.Holes == row.Right.Holes ? std::to_wstring(row.Right.Holes) :
				std::format(L"{} \x2192 {}", row.Left.Holes, row.Right.Holes);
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
				case ColumnLeftSize: return SortHelper::Sort(a.Left.Size, b.Left.Size, ascending);
				case ColumnRightSize: return SortHelper::Sort(a.Right.Size, b.Right.Size, ascending);
				case ColumnSizeChange: return SortHelper::Sort(a.SizeChange(), b.SizeChange(), ascending);
				case ColumnLeftWasted: return SortHelper::Sort(a.Left.Wasted, b.Left.Wasted, ascending);
				case ColumnRightWasted: return SortHelper::Sort(a.Right.Wasted, b.Right.Wasted, ascending);
				case ColumnWasteChange: return SortHelper::Sort(a.WasteChange(), b.WasteChange(), ascending);
				case ColumnHoles: return SortHelper::Sort(a.Right.Holes, b.Right.Holes, ascending);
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
		size_t changed = 0;
		for (int i = 0; i < static_cast<int>(m_Rows.size()); i++) {
			auto const& row = m_Rows[i];
			if (row.Changed())
				changed++;
			if (m_Threshold == 0 && !row.Changed())
				continue;
			if (m_Threshold > 0 && std::abs(row.WasteChange()) < m_Threshold)
				continue;
			if (!filter.empty() && Lower(Wide(row.Definition.Name)).find(filter) == std::wstring::npos &&
				Lower(Wide(row.Definition.Path)).find(filter) == std::wstring::npos)
				continue;
			m_Visible.push_back(i);
		}
		m_Shown = std::format(L"{} shown ({} of {} changed)", m_Visible.size(), changed, m_Rows.size());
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
		auto text = m_Shown + L"    " + m_Summary;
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
	int m_Threshold{ 0 };
};
