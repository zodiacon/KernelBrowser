#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <StructLayout.h>
#include <functional>
#include <vector>

//
// A tab among the editors with a struct's two layouts side by side (another version, architecture or .config on the
// left, the current one on the right): the members matched by name (CompareLayouts), each one's offset and size on
// either side and what changed (added, removed, moved, grew or shrank, its type), holes on the side that has them.
// A header sorts by its column; the right-click menu shows only the changes; Enter or a double click goes to the
// member's declaration on the right (the current version's).
//
class CLayoutComparePage : public CWindowImpl<CLayoutComparePage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_LayoutComparePage", CS_HREDRAW | CS_VREDRAW, -1)

	std::function<void(CLayoutComparePage*)> OnDestroyed;
	// a row's member on each side (nullptr where that side hasn't it)
	std::function<void(LayoutField const* left, LayoutField const* right)> OnOpen;
	std::function<void(LayoutField const* left, LayoutField const* right, POINT screen)> OnContextMenu;
	std::string Key;

	HWND Create(HWND parent, std::wstring title, std::wstring summary, StructLayout left, StructLayout right,
		std::wstring leftName, std::wstring rightName, HFONT font) {
		m_Title = std::move(title);
		m_Summary = std::move(summary);
		m_Left = std::move(left);
		m_Right = std::move(right);
		m_Diff = CompareLayouts(m_Left, m_Right);
		m_Font = font;
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_List.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | LVS_REPORT | LVS_OWNERDATA |
			LVS_SINGLESEL | LVS_SHOWSELALWAYS);
		m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
		m_List.SetFont(font);
		m_List.InsertColumn(ColumnMember, L"Member", LVCFMT_LEFT, Scale(280));
		m_List.InsertColumn(ColumnType, L"Type", LVCFMT_LEFT, Scale(300));
		m_List.InsertColumn(ColumnLeftOffset, std::format(L"Offset ({})", leftName).c_str(), LVCFMT_LEFT, Scale(130));
		m_List.InsertColumn(ColumnLeftSize, std::format(L"Size ({})", leftName).c_str(), LVCFMT_LEFT, Scale(100));
		m_List.InsertColumn(ColumnRightOffset, std::format(L"Offset ({})", rightName).c_str(), LVCFMT_LEFT, Scale(130));
		m_List.InsertColumn(ColumnRightSize, std::format(L"Size ({})", rightName).c_str(), LVCFMT_LEFT, Scale(100));
		m_List.InsertColumn(ColumnChange, L"Change", LVCFMT_LEFT, Scale(260));
		Fill();
		return m_hWnd;
	}

	std::wstring const& Title() const noexcept { return m_Title; }
	LayoutDiff const& Diff() const noexcept { return m_Diff; }
	bool ChangesOnly() const noexcept { return m_ChangesOnly; }
	void SetChangesOnly(bool only) {
		m_ChangesOnly = only;
		Fill();
	}

	void SetFont(HFONT font) {
		m_Font = font;
		m_List.SetFont(font);
		Layout();
		Invalidate();
	}

	// the rows as text, a line each (Copy)
	std::wstring Text() {
		std::wstring text = m_Title + L"\n" + m_Summary + L"\n";
		for (int i = 0; i < static_cast<int>(m_Rows.size()); i++) {
			for (int c = ColumnMember; c <= ColumnChange; c++) {
				text += CellText(m_Diff.Rows[m_Rows[i]], c);
				text += c == ColumnChange ? L"\n" : L"\t";
			}
		}
		return text;
	}

	// the rows under the columns' names, tab-separated (Save As CSV)
	std::wstring Table() const {
		std::wstring text;
		for (int c = ColumnMember; c <= ColumnChange; c++) {
			wchar_t header[128]{};
			LVCOLUMNW column{ LVCF_TEXT };
			column.pszText = header;
			column.cchTextMax = _countof(header);
			m_List.GetColumn(c, &column);
			text += std::wstring(header) + (c == ColumnChange ? L"\n" : L"\t");
		}
		for (auto index : m_Rows)
			for (int c = ColumnMember; c <= ColumnChange; c++) {
				auto cell = CellText(m_Diff.Rows[index], c);
				cell.erase(0, cell.find_first_not_of(L' '));
				// an offset as a number ("16 (0x10)": 16)
				if (c == ColumnLeftOffset || c == ColumnRightOffset)
					if (auto hex = cell.find(L" (0x"); hex != std::wstring::npos)
						cell.erase(hex);
				text += cell + (c == ColumnChange ? L"\n" : L"\t");
			}
		return text;
	}

	BEGIN_MSG_MAP(CLayoutComparePage)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		NOTIFY_CODE_HANDLER(LVN_GETDISPINFO, OnGetDispInfo)
		NOTIFY_CODE_HANDLER(LVN_COLUMNCLICK, OnColumnClick)
		NOTIFY_CODE_HANDLER(LVN_ITEMACTIVATE, OnItemActivate)
		NOTIFY_CODE_HANDLER(NM_RCLICK, OnRightClick)
		NOTIFY_CODE_HANDLER(NM_CUSTOMDRAW, OnCustomDraw)
	END_MSG_MAP()

private:
	enum Column { ColumnMember, ColumnType, ColumnLeftOffset, ColumnLeftSize, ColumnRightOffset, ColumnRightSize, ColumnChange };

	int Scale(int value) const {
		return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96);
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
		auto caption = CaptionHeight();
		m_List.SetWindowPos(nullptr, 0, caption, rc.Width(), std::max(0, rc.Height() - caption), SWP_NOZORDER | SWP_NOACTIVATE);
	}

	LayoutField const* LeftOf(LayoutDiffRow const& row) const {
		return row.Before ? &m_Left.Fields[*row.Before] : nullptr;
	}
	LayoutField const* RightOf(LayoutDiffRow const& row) const {
		return row.After ? &m_Right.Fields[*row.After] : nullptr;
	}

	static bool IsHole(LayoutField const* left, LayoutField const* right) {
		return (left && left->Hole) || (right && right->Hole);
	}

	// the rows shown, in the order chosen: the comparison's (each side's order kept), else sorted by a column
	void Fill() {
		m_Rows.clear();
		for (int i = 0; i < static_cast<int>(m_Diff.Rows.size()); i++) {
			auto const& row = m_Diff.Rows[i];
			if (m_ChangesOnly && (!row.Changed() || IsHole(LeftOf(row), RightOf(row))))
				continue;
			m_Rows.push_back(i);
		}
		if (m_SortColumn >= 0) {
			auto column = m_SortColumn;
			auto ascending = m_Ascending;
			static constexpr auto none = std::numeric_limits<uint64_t>::max();
			auto offset = [](LayoutField const* f) { return f ? f->Offset : none; };
			auto size = [](LayoutField const* f) { return f ? f->Size : none; };
			std::ranges::stable_sort(m_Rows, [&](int a, int b) {
				auto const& x = m_Diff.Rows[a];
				auto const& y = m_Diff.Rows[b];
				switch (column) {
					case ColumnLeftOffset: return SortHelper::Sort(offset(LeftOf(x)), offset(LeftOf(y)), ascending);
					case ColumnLeftSize: return SortHelper::Sort(size(LeftOf(x)), size(LeftOf(y)), ascending);
					case ColumnRightOffset: return SortHelper::Sort(offset(RightOf(x)), offset(RightOf(y)), ascending);
					case ColumnRightSize: return SortHelper::Sort(size(RightOf(x)), size(RightOf(y)), ascending);
					default: return SortHelper::Sort(CellText(x, column), CellText(y, column), ascending);
				}
				});
		}
		m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
		m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), 0);
		m_List.Invalidate();
	}

	static std::wstring ToWideText(std::string const& text) {
		std::wstring wide(text.size(), L'\0');
		auto n = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()));
		wide.resize(std::max(n, 0));
		return wide;
	}

	static std::wstring SizeText(LayoutField const& field) {
		return field.Bits ? std::format(L"{} (:{})", field.Size, field.Bits) : std::to_wstring(field.Size);
	}

	std::wstring CellText(LayoutDiffRow const& row, int column) const {
		auto left = LeftOf(row);
		auto right = RightOf(row);
		auto either = right ? right : left;
		switch (column) {
			case ColumnMember: {
				if (either->Hole)
					return std::wstring(either->Depth * 3, L' ') + L"/* hole */";
				auto name = ToWideText(either->Name.empty() ? std::string("(unnamed)") : either->Name);
				return std::wstring(either->Depth * 3, L' ') + name;
			}
			case ColumnType:
				if (row.Retyped && left && right)
					return ToWideText(left->Type) + L" \x2192 " + ToWideText(right->Type);
				return ToWideText(either->Type);
			case ColumnLeftOffset: return left ? std::format(L"{} (0x{:x})", left->Offset, left->Offset) : std::wstring();
			case ColumnLeftSize: return left ? SizeText(*left) : std::wstring();
			case ColumnRightOffset: return right ? std::format(L"{} (0x{:x})", right->Offset, right->Offset) : std::wstring();
			case ColumnRightSize: return right ? SizeText(*right) : std::wstring();
			case ColumnChange: {
				if (either->Hole)
					return left ? L"hole on the left" : L"hole on the right";
				if (!left)
					return L"added";
				if (!right)
					return L"removed";
				std::wstring change;
				auto add = [&](std::wstring text) {
					if (!change.empty())
						change += L", ";
					change += text;
				};
				if (row.Moved) {
					auto delta = static_cast<int64_t>(right->Offset) - static_cast<int64_t>(left->Offset);
					add(std::format(L"moved {}{}", delta > 0 ? L"+" : L"", delta));
				}
				if (row.Resized)
					add(right->Size > left->Size || (right->Size == left->Size && right->Bits > left->Bits) ?
						std::format(L"grew {} \x2192 {}", SizeText(*left), SizeText(*right)) :
						std::format(L"shrank {} \x2192 {}", SizeText(*left), SizeText(*right)));
				if (row.Retyped)
					add(L"type changed");
				return change;
			}
		}
		return {};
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
		rc.bottom = CaptionHeight();
		auto dark = WTLHelper::IsDarkMode();
		dc.FillSolidRect(&rc, dark ? DarkMode::getBackgroundColor() : ::GetSysColor(COLOR_BTNFACE));
		dc.SetBkMode(TRANSPARENT);
		auto old = dc.SelectFont(m_Font);
		rc.left += Scale(8);
		dc.SetTextColor(dark ? DarkMode::getTextColor() : ::GetSysColor(COLOR_BTNTEXT));
		dc.DrawText(m_Title.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		CRect measure(rc);
		dc.DrawText(m_Title.c_str(), -1, &measure, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
		rc.left = measure.right + Scale(16);
		dc.SetTextColor(dark ? DarkMode::getDisabledTextColor() : ::GetSysColor(COLOR_GRAYTEXT));
		auto summary = m_ChangesOnly ? m_Summary + L"  (changes only)" : m_Summary;
		dc.DrawText(summary.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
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

	LRESULT OnGetDispInfo(int, LPNMHDR hdr, BOOL&) {
		auto& item = reinterpret_cast<NMLVDISPINFOW*>(hdr)->item;
		if (!(item.mask & LVIF_TEXT) || item.iItem < 0 || item.iItem >= static_cast<int>(m_Rows.size()))
			return 0;
		m_Buffer = CellText(m_Diff.Rows[m_Rows[item.iItem]], item.iSubItem);
		item.pszText = m_Buffer.data();
		return 0;
	}

	LRESULT OnCustomDraw(int, LPNMHDR hdr, BOOL& handled) {
		auto cd = reinterpret_cast<NMLVCUSTOMDRAW*>(hdr);
		if (hdr->hwndFrom != m_List) {
			handled = FALSE;
			return CDRF_DODEFAULT;
		}
		switch (cd->nmcd.dwDrawStage) {
			case CDDS_PREPAINT:
				return CDRF_NOTIFYITEMDRAW;
			case CDDS_ITEMPREPAINT: {
				auto index = static_cast<int>(cd->nmcd.dwItemSpec);
				if (index < 0 || index >= static_cast<int>(m_Rows.size()))
					return CDRF_DODEFAULT;
				auto const& row = m_Diff.Rows[m_Rows[index]];
				auto left = LeftOf(row);
				auto right = RightOf(row);
				auto dark = WTLHelper::IsDarkMode();
				if (IsHole(left, right))
					cd->clrText = dark ? DarkMode::getDisabledTextColor() : ::GetSysColor(COLOR_GRAYTEXT);
				else if (!left)
					cd->clrText = dark ? RGB(0x6C, 0xC8, 0x6C) : RGB(0x10, 0x80, 0x10);
				else if (!right)
					cd->clrText = dark ? RGB(0xF0, 0x70, 0x70) : RGB(0xC0, 0x20, 0x20);
				else if (row.Resized || row.Retyped)
					cd->clrText = dark ? RGB(0xE8, 0xA8, 0x40) : RGB(0xB0, 0x60, 0x00);
				else if (row.Moved)
					cd->clrText = dark ? RGB(0x70, 0xB0, 0xF0) : RGB(0x20, 0x50, 0xB0);
				else
					return CDRF_DODEFAULT;
				return CDRF_NEWFONT;
			}
		}
		return CDRF_DODEFAULT;
	}

	LRESULT OnColumnClick(int, LPNMHDR hdr, BOOL&) {
		auto column = reinterpret_cast<NMLISTVIEW*>(hdr)->iSubItem;
		m_Ascending = column == m_SortColumn ? !m_Ascending : true;
		m_SortColumn = column;
		Fill();
		auto header = m_List.GetHeader();
		for (int i = 0; i < header.GetItemCount(); i++) {
			HDITEMW h{ HDI_FORMAT };
			header.GetItem(i, &h);
			h.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
			if (i == m_SortColumn)
				h.fmt |= m_Ascending ? HDF_SORTUP : HDF_SORTDOWN;
			header.SetItem(i, &h);
		}
		return 0;
	}

	LRESULT OnItemActivate(int, LPNMHDR hdr, BOOL&) {
		auto index = reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem;
		if (index < 0 || index >= static_cast<int>(m_Rows.size()) || !OnOpen)
			return 0;
		auto const& row = m_Diff.Rows[m_Rows[index]];
		OnOpen(LeftOf(row), RightOf(row));
		return 0;
	}

	LRESULT OnRightClick(int, LPNMHDR hdr, BOOL&) {
		auto info = reinterpret_cast<NMITEMACTIVATE*>(hdr);
		if (!OnContextMenu)
			return 0;
		POINT pt = info->ptAction;
		m_List.ClientToScreen(&pt);
		if (info->iItem >= 0 && info->iItem < static_cast<int>(m_Rows.size())) {
			m_List.SetItemState(info->iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
			auto const& row = m_Diff.Rows[m_Rows[info->iItem]];
			OnContextMenu(LeftOf(row), RightOf(row), pt);
		}
		else
			OnContextMenu(nullptr, nullptr, pt);
		return 0;
	}

	CListViewCtrl m_List;
	HFONT m_Font{ nullptr };
	StructLayout m_Left, m_Right;
	LayoutDiff m_Diff;
	std::vector<int> m_Rows;
	std::wstring m_Title, m_Summary, m_Buffer;
	int m_SortColumn{ -1 };
	bool m_Ascending{ true };
	bool m_ChangesOnly{ false };
};
