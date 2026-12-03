#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <StructLayout.h>
#include <functional>
#include <vector>

//
// A tab among the editors with a struct's layout, as pahole shows it: each member's offset and size (anonymous
// structs' and unions' members indented), the holes (in another color), where cache lines start, and over it the
// size, holes and padding. A header sorts by its column (the cache lines show in offset order); Enter or a double
// click goes to a member's declaration.
//
class CLayoutPage : public CWindowImpl<CLayoutPage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_LayoutPage", CS_HREDRAW | CS_VREDRAW, -1)

	std::function<void(CLayoutPage*)> OnDestroyed;
	std::function<void(std::string const& path, uint32_t line)> OnOpen;
	std::string Key;            // which (version, model, type): an open one is shown again rather than another made

	HWND Create(HWND parent, std::wstring title, std::wstring summary, StructLayout layout, HFONT font) {
		m_Title = std::move(title);
		m_Summary = std::move(summary);
		m_Layout = std::move(layout);
		m_Font = font;
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_List.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | LVS_REPORT | LVS_OWNERDATA |
			LVS_SINGLESEL | LVS_SHOWSELALWAYS);
		m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
		m_List.SetFont(font);
		m_List.InsertColumn(ColumnOffset, L"Offset", LVCFMT_LEFT, Scale(110));
		m_List.InsertColumn(ColumnSize, L"Size", LVCFMT_LEFT, Scale(70));
		m_List.InsertColumn(ColumnMember, L"Member", LVCFMT_LEFT, Scale(320));
		m_List.InsertColumn(ColumnType, L"Type", LVCFMT_LEFT, Scale(420));
		Fill();
		return m_hWnd;
	}

	std::function<void(LayoutField const* field, POINT screen)> OnContextMenu;

	std::wstring const& Title() const noexcept { return m_Title; }
	StructLayout const& Fields() const noexcept { return m_Layout; }

	// the members in the order shown (not the cache lines), tab-separated under a header: Copy All, Save As CSV
	std::wstring Table() const {
		std::wstring text = L"Offset\tSize\tMember\tType\tDepth\n";
		for (auto const& row : m_Rows) {
			if (row.Field < 0)
				continue;
			auto const& field = m_Layout.Fields[row.Field];
			auto member = MemberText(field);
			member.erase(0, member.find_first_not_of(L' '));
			text += std::format(L"{}\t{}\t{}\t{}\t{}\n", field.Offset, field.Size, member, ToWideText(field.Type), field.Depth);
		}
		return text;
	}

	void SetFont(HFONT font) {
		m_Font = font;
		m_List.SetFont(font);
		Layout();
		Invalidate();
	}

	BEGIN_MSG_MAP(CLayoutPage)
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
	enum Column { ColumnOffset, ColumnSize, ColumnMember, ColumnType };

	// a row: a field (an index into the layout's), or a cache line's start (Cacheline)
	struct Row {
		int Field{ -1 };
		uint64_t Cacheline{ 0 };
	};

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

	// the rows in the order chosen: in offset order with the cache lines between, else the fields sorted
	void Fill() {
		std::vector<int> fields(m_Layout.Fields.size());
		for (int i = 0; i < static_cast<int>(fields.size()); i++)
			fields[i] = i;
		auto const& all = m_Layout.Fields;
		auto ascending = m_Ascending;
		auto column = m_SortColumn;
		if (column > ColumnOffset || (column == ColumnOffset && !ascending)) {
			std::ranges::stable_sort(fields, [&](int a, int b) {
				auto const& x = all[a];
				auto const& y = all[b];
				switch (column) {
					case ColumnOffset: return SortHelper::Sort(x.Offset, y.Offset, ascending);
					case ColumnSize: return SortHelper::Sort(x.Size, y.Size, ascending);
					case ColumnMember: return SortHelper::Sort(MemberText(x), MemberText(y), ascending);
					case ColumnType: return SortHelper::Sort(x.Type, y.Type, ascending);
					default: return false;
				}
				});
		}
		m_Rows.clear();
		bool markers = column < 0 || (column == ColumnOffset && ascending);
		uint64_t next = 1;
		for (auto index : fields) {
			auto const& field = all[index];
			if (markers && field.Offset >= next * 64) {
				m_Rows.push_back({ -1, field.Offset / 64 });
				next = field.Offset / 64 + 1;
			}
			m_Rows.push_back({ index });
		}
		m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
		m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), 0);
		m_List.Invalidate();
	}

	static std::wstring MemberText(LayoutField const& field) {
		if (field.Hole)
			return std::wstring(field.Depth * 3, L' ') + L"/* hole */";
		auto name = ToWideText(field.Name.empty() ? std::string("(unnamed)") : field.Name);
		if (field.Bits)
			name += std::format(L" :{}", field.Bits);
		return std::wstring(field.Depth * 3, L' ') + name;
	}

	static std::wstring ToWideText(std::string const& text) {
		std::wstring wide(text.size(), L'\0');
		auto n = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()));
		wide.resize(std::max(n, 0));
		return wide;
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

	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& handled) {
		Invalidate();
		handled = FALSE;
		return 0;
	}

	LRESULT OnGetDispInfo(int, LPNMHDR hdr, BOOL&) {
		auto& item = reinterpret_cast<NMLVDISPINFOW*>(hdr)->item;
		if (!(item.mask & LVIF_TEXT) || item.iItem < 0 || item.iItem >= static_cast<int>(m_Rows.size()))
			return 0;
		auto const& row = m_Rows[item.iItem];
		m_Buffer.clear();
		if (row.Field < 0) {
			if (item.iSubItem == ColumnOffset)
				m_Buffer = std::format(L"{}", row.Cacheline * 64);
			else if (item.iSubItem == ColumnMember)
				m_Buffer = std::format(L"--- cacheline {} boundary ({} bytes) ---", row.Cacheline, row.Cacheline * 64);
		}
		else {
			auto const& field = m_Layout.Fields[row.Field];
			switch (item.iSubItem) {
				case ColumnOffset: m_Buffer = std::format(L"{} (0x{:x})", field.Offset, field.Offset); break;
				case ColumnSize: m_Buffer = std::to_wstring(field.Size); break;
				case ColumnMember: m_Buffer = MemberText(field); break;
				case ColumnType: m_Buffer = ToWideText(field.Type); break;
			}
		}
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
				auto const& row = m_Rows[index];
				auto dark = WTLHelper::IsDarkMode();
				if (row.Field < 0)
					cd->clrText = dark ? DarkMode::getDisabledTextColor() : ::GetSysColor(COLOR_GRAYTEXT);
				else if (m_Layout.Fields[row.Field].Hole)
					cd->clrText = dark ? RGB(0xE8, 0xA8, 0x40) : RGB(0xB0, 0x60, 0x00);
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
		if (index < 0 || index >= static_cast<int>(m_Rows.size()) || m_Rows[index].Field < 0 || !OnOpen)
			return 0;
		auto const& field = m_Layout.Fields[m_Rows[index].Field];
		if (!m_Layout.Path.empty())
			OnOpen(m_Layout.Path, field.Line);
		return 0;
	}

	LRESULT OnRightClick(int, LPNMHDR hdr, BOOL& handled) {
		if (hdr->hwndFrom != m_List || !OnContextMenu) {
			handled = FALSE;
			return 0;
		}
		auto info = reinterpret_cast<NMITEMACTIVATE*>(hdr);
		LayoutField const* field = nullptr;
		if (info->iItem >= 0 && info->iItem < static_cast<int>(m_Rows.size()) && m_Rows[info->iItem].Field >= 0) {
			field = &m_Layout.Fields[m_Rows[info->iItem].Field];
			m_List.SetItemState(info->iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		}
		POINT pt = info->ptAction;
		m_List.ClientToScreen(&pt);
		OnContextMenu(field, pt);
		return 0;
	}

	CListViewCtrl m_List;
	HFONT m_Font{ nullptr };
	StructLayout m_Layout;
	std::vector<Row> m_Rows;
	std::wstring m_Title, m_Summary, m_Buffer;
	int m_SortColumn{ -1 };
	bool m_Ascending{ true };
};
