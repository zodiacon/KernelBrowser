#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <Syscalls.h>
#include <functional>
#include <optional>
#include <vector>

//
// A tab among the editors with the ioctl commands the user-space headers define (_IO, _IOR, _IOW, _IOWR): name,
// direction, type, number, argument, its size, the command's value as the architecture packs it, and where it's
// defined. A row's numbers are worked out when it's first shown (the frame's Decoder: macros, sizeof through the
// index). A header sorts by its column; Enter or a double click opens the definition; the right-click menu also
// finds the handlers. The box on top filters by name, or takes a command's value (0xC0186201): it's taken apart
// (direction, type, number, size, as Encoding packs them) and the commands with that value are shown, with those of
// the same type and number whose size isn't known.
//
class CIoctlsPage : public CWindowImpl<CIoctlsPage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_IoctlsPage", CS_HREDRAW | CS_VREDRAW, -1)

	struct Row {
		std::wstring Name, Direction, Type, Number, Argument, Location;
		std::string Path, NameUtf8, TypeText, NumberText, ArgumentText, DirectionText;
		uint32_t Line{ 0 };
		// worked out
		bool Decoded{ false };
		std::optional<int64_t> TypeValue, NumberValue;
		std::optional<uint64_t> Size, Command;
	};

	std::function<void(CIoctlsPage*)> OnDestroyed;
	std::function<void(Row const&)> OnOpen;
	std::function<void(Row&)> Decoder;
	std::function<void(Row const&, POINT screen)> OnContextMenu;
	std::string Key;
	IoctlEncoding Encoding;

	HWND Create(HWND parent, std::wstring title, std::vector<Row> rows, HFONT font) {
		m_Title = std::move(title);
		m_Rows = std::move(rows);
		m_Font = font;
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_Filter.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, FilterId);
		m_Filter.SetFont(font);
		m_Filter.SetCueBannerText(L"Filter by name, or a command's value (0x40104D00)");
		m_List.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | LVS_REPORT | LVS_OWNERDATA |
			LVS_SINGLESEL | LVS_SHOWSELALWAYS);
		m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
		m_List.SetFont(font);
		m_List.InsertColumn(ColumnName, L"Name", LVCFMT_LEFT, Scale(260));
		m_List.InsertColumn(ColumnDirection, L"Direction", LVCFMT_LEFT, Scale(80));
		m_List.InsertColumn(ColumnType, L"Type", LVCFMT_LEFT, Scale(150));
		m_List.InsertColumn(ColumnNumber, L"Nr", LVCFMT_LEFT, Scale(110));
		m_List.InsertColumn(ColumnArgument, L"Argument", LVCFMT_LEFT, Scale(240));
		m_List.InsertColumn(ColumnSize, L"Size", LVCFMT_LEFT, Scale(60));
		m_List.InsertColumn(ColumnCommand, L"Command", LVCFMT_LEFT, Scale(110));
		m_List.InsertColumn(ColumnLocation, L"Defined in", LVCFMT_LEFT, Scale(380));
		// the dark mode hook themes a window's children as the window is created, and these were made after that
		DarkMode::setChildCtrlsSubclassAndTheme(m_hWnd);
		// and a list view's selected rows are drawn by its theme, whose dark name only a mode switch gives it
		// (WTLHelper::ApplyMode): until then the first selection had dark text
		::SetWindowTheme(m_List, WTLHelper::IsDarkMode() ? L"DarkMode_Explorer" : L"Explorer", nullptr);
		ApplyFilter();
		return m_hWnd;
	}

	// a command's value to look up (the box's text)
	void SetFilter(std::wstring const& text) {
		m_Filter.SetWindowText(text.c_str());
		ApplyFilter();
	}

	std::wstring const& Title() const noexcept { return m_Title; }

	// Ctrl+F: the filter box, its text selected
	void FocusFilter() {
		m_Filter.SetFocus();
		m_Filter.SetSel(0, -1);
	}

	void SetFont(HFONT font) {
		m_Font = font;
		m_List.SetFont(font);
		m_Filter.SetFont(font);
		Layout();
		Invalidate();
	}

	BEGIN_MSG_MAP(CIoctlsPage)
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

	static std::wstring Hex(std::optional<uint64_t> value) {
		return value ? std::format(L"0x{:08X}", *value) : std::wstring(L"?");
	}

private:
	enum Column { ColumnName, ColumnDirection, ColumnType, ColumnNumber, ColumnArgument, ColumnSize, ColumnCommand, ColumnLocation };
	enum { FilterId = 100 };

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
		m_Filter.SetWindowPos(nullptr, Scale(6), Scale(4), std::min(Scale(420), std::max(0, static_cast<int>(rc.Width()) - Scale(12))), bar - Scale(8),
			SWP_NOZORDER | SWP_NOACTIVATE);
		m_List.SetWindowPos(nullptr, 0, bar, rc.Width(), std::max(0, static_cast<int>(rc.Height()) - bar), SWP_NOZORDER | SWP_NOACTIVATE);
	}

	Row* RowAt(int item) {
		return item >= 0 && item < static_cast<int>(m_Visible.size()) ? &m_Rows[m_Visible[item]] : nullptr;
	}

	static std::wstring Lower(std::wstring text) {
		for (auto& c : text)
			c = static_cast<wchar_t>(::towlower(c));
		return text;
	}

	// the rows shown: those whose name has the text, or a command's value taken apart and its commands
	void ApplyFilter() {
		CString text;
		m_Filter.GetWindowText(text);
		std::wstring filter(text.Trim().GetString());
		m_Visible.clear();
		m_Decoded.clear();
		auto value = filter.empty() ? std::nullopt : ParseIoctlNumber(ToUtf8Text(filter));
		if (value && (*value > 0xff || filter.starts_with(L"0x") || filter.starts_with(L"0X"))) {
			auto fields = UnpackIoctl(Encoding, *value);
			auto type = static_cast<wchar_t>(fields.Type);
			m_Decoded = std::format(L"{}, type {}0x{:02X}, nr {} (0x{:02X}), size {}",
				fields.Direction.empty() ? std::wstring(L"bad direction") : ToWideText(fields.Direction),
				fields.Type >= 0x20 && fields.Type < 0x7f ? std::format(L"'{}' ", type) : std::wstring(), fields.Type,
				fields.Number, fields.Number, fields.Size);
			CWaitCursor wait;
			size_t exact = 0;
			for (int i = 0; i < static_cast<int>(m_Rows.size()); i++) {
				auto& row = m_Rows[i];
				Decode(row);
				if (row.Command == value) {
					m_Visible.push_back(i);
					exact++;
				}
				else if (!row.Command && row.TypeValue && row.NumberValue && static_cast<uint64_t>(*row.TypeValue) == fields.Type &&
					static_cast<uint64_t>(*row.NumberValue) == fields.Number)
					m_Visible.push_back(i);
			}
			m_Decoded += exact ? std::format(L": {} command{}", exact, exact == 1 ? L"" : L"s") : L": no command has it";
			if (m_Visible.size() > exact)
				m_Decoded += std::format(L" ({} more with that type and nr, size unknown)", m_Visible.size() - exact);
		}
		else {
			auto lower = Lower(filter);
			for (int i = 0; i < static_cast<int>(m_Rows.size()); i++)
				if (lower.empty() || Lower(m_Rows[i].Name).find(lower) != std::wstring::npos)
					m_Visible.push_back(i);
			if (!lower.empty())
				m_Decoded = std::format(L"{} of {}", m_Visible.size(), m_Rows.size());
		}
		m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
		m_List.SetItemCountEx(static_cast<int>(m_Visible.size()), 0);
		m_List.Invalidate();
		Invalidate(FALSE);
	}

	static std::wstring ToWideText(std::string const& text) {
		std::wstring wide(text.size(), L'\0');
		auto n = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()));
		wide.resize(std::max(n, 0));
		return wide;
	}
	static std::string ToUtf8Text(std::wstring const& text) {
		std::string out;
		for (auto c : text)
			out += c < 0x80 ? static_cast<char>(c) : '?';
		return out;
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
		dc.DrawText(m_Decoded.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		dc.SelectFont(old);
		return 0;
	}

	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&) {
		return 1;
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

	int Scale(int value) const {
		return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96);
	}

	void Decode(Row& row) {
		if (!row.Decoded && Decoder) {
			Decoder(row);
			row.Decoded = true;
		}
	}

	void OnFinalMessage(HWND) override {
		if (OnDestroyed)
			OnDestroyed(this);
		delete this;
	}

	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&) {
		Layout();
		return 0;
	}

	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
		m_List.SetFocus();
		return 0;
	}

	LRESULT OnGetDispInfo(int, LPNMHDR hdr, BOOL&) {
		auto& item = reinterpret_cast<NMLVDISPINFOW*>(hdr)->item;
		auto found = RowAt(item.iItem);
		if (!(item.mask & LVIF_TEXT) || !found)
			return 0;
		auto& row = *found;
		Decode(row);
		switch (item.iSubItem) {
			case ColumnName: m_Buffer = row.Name; break;
			case ColumnDirection: m_Buffer = row.Direction; break;
			case ColumnType: m_Buffer = row.Type; break;
			case ColumnNumber: m_Buffer = row.Number; break;
			case ColumnArgument: m_Buffer = row.Argument; break;
			case ColumnSize: m_Buffer = row.Size ? std::to_wstring(*row.Size) : (row.Argument.empty() ? L"0" : L"?"); break;
			case ColumnCommand: m_Buffer = Hex(row.Command); break;
			case ColumnLocation: m_Buffer = row.Location; break;
			default: m_Buffer.clear();
		}
		item.pszText = m_Buffer.data();
		return 0;
	}

	LRESULT OnColumnClick(int, LPNMHDR hdr, BOOL&) {
		auto column = reinterpret_cast<NMLISTVIEW*>(hdr)->iSubItem;
		m_Ascending = column == m_SortColumn ? !m_Ascending : true;
		m_SortColumn = column;
		// the worked-out columns need every row's numbers
		if (column == ColumnType || column == ColumnNumber || column == ColumnSize || column == ColumnCommand) {
			CWaitCursor wait;
			for (auto& row : m_Rows)
				Decode(row);
		}
		auto selectedRow = RowAt(m_List.GetSelectedIndex());
		auto keep = selectedRow ? selectedRow->Name + selectedRow->Location : std::wstring();
		auto ascending = m_Ascending;
		static constexpr auto unknown = std::numeric_limits<uint64_t>::max();
		std::ranges::stable_sort(m_Rows, [column, ascending](Row const& a, Row const& b) {
			switch (column) {
				case ColumnName: return SortHelper::Sort(a.Name, b.Name, ascending);
				case ColumnDirection: return SortHelper::Sort(a.Direction, b.Direction, ascending);
				case ColumnType: return SortHelper::Sort(a.TypeValue.value_or(INT64_MAX), b.TypeValue.value_or(INT64_MAX), ascending);
				case ColumnNumber: return SortHelper::Sort(a.NumberValue.value_or(INT64_MAX), b.NumberValue.value_or(INT64_MAX), ascending);
				case ColumnArgument: return SortHelper::Sort(a.Argument, b.Argument, ascending);
				case ColumnSize: return SortHelper::Sort(a.Size.value_or(unknown), b.Size.value_or(unknown), ascending);
				case ColumnCommand: return SortHelper::Sort(a.Command.value_or(unknown), b.Command.value_or(unknown), ascending);
				case ColumnLocation: return SortHelper::Sort(a.Location, b.Location, ascending);
				default: return false;
			}
			});
		ApplyFilter();
		if (!keep.empty()) {
			auto it = std::ranges::find_if(m_Visible, [&](int r) { return m_Rows[r].Name + m_Rows[r].Location == keep; });
			if (it != m_Visible.end()) {
				auto index = static_cast<int>(it - m_Visible.begin());
				m_List.SetItemState(index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
				m_List.EnsureVisible(index, FALSE);
			}
		}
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
		if (auto row = RowAt(reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem); row && OnOpen)
			OnOpen(*row);
		return 0;
	}

	LRESULT OnRightClick(int, LPNMHDR hdr, BOOL&) {
		auto info = reinterpret_cast<NMITEMACTIVATE*>(hdr);
		auto row = RowAt(info->iItem);
		if (!row || !OnContextMenu)
			return 0;
		m_List.SetItemState(info->iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		POINT pt = info->ptAction;
		m_List.ClientToScreen(&pt);
		OnContextMenu(*row, pt);
		return 0;
	}

	CListViewCtrl m_List;
	CEdit m_Filter;
	HFONT m_Font{ nullptr };
	std::vector<Row> m_Rows;
	std::vector<int> m_Visible;     // the rows shown (the filter's), indices into m_Rows
	std::wstring m_Title, m_Buffer, m_Decoded;
	int m_SortColumn{ -1 };
	bool m_Ascending{ true };
};
