#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <functional>
#include <optional>
#include <vector>

//
// A tab among the editors with the ioctl commands the user-space headers define (_IO, _IOR, _IOW, _IOWR): name,
// direction, type, number, argument, its size, the command's value as the architecture packs it, and where it's
// defined. A row's numbers are worked out when it's first shown (the frame's Decoder: macros, sizeof through the
// index). A header sorts by its column; Enter or a double click opens the definition; the right-click menu also
// finds the handlers (the switch cases on it).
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

	HWND Create(HWND parent, std::wstring title, std::vector<Row> rows, HFONT font) {
		m_Title = std::move(title);
		m_Rows = std::move(rows);
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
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
		m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), 0);
		return m_hWnd;
	}

	std::wstring const& Title() const noexcept { return m_Title; }

	void SetFont(HFONT font) {
		m_List.SetFont(font);
	}

	BEGIN_MSG_MAP(CIoctlsPage)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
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

	LRESULT OnSize(UINT, WPARAM, LPARAM lParam, BOOL&) {
		if (m_List)
			m_List.SetWindowPos(nullptr, 0, 0, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), SWP_NOZORDER | SWP_NOACTIVATE);
		return 0;
	}

	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
		m_List.SetFocus();
		return 0;
	}

	LRESULT OnGetDispInfo(int, LPNMHDR hdr, BOOL&) {
		auto& item = reinterpret_cast<NMLVDISPINFOW*>(hdr)->item;
		if (!(item.mask & LVIF_TEXT) || item.iItem < 0 || item.iItem >= static_cast<int>(m_Rows.size()))
			return 0;
		auto& row = m_Rows[item.iItem];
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
		auto selected = m_List.GetSelectedIndex();
		auto keep = selected >= 0 && selected < static_cast<int>(m_Rows.size()) ? m_Rows[selected].Name + m_Rows[selected].Location : std::wstring();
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
		m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
		if (!keep.empty()) {
			auto it = std::ranges::find_if(m_Rows, [&](Row const& r) { return r.Name + r.Location == keep; });
			if (it != m_Rows.end()) {
				auto index = static_cast<int>(it - m_Rows.begin());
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
		auto index = reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem;
		if (index >= 0 && index < static_cast<int>(m_Rows.size()) && OnOpen)
			OnOpen(m_Rows[index]);
		return 0;
	}

	LRESULT OnRightClick(int, LPNMHDR hdr, BOOL&) {
		auto info = reinterpret_cast<NMITEMACTIVATE*>(hdr);
		if (info->iItem < 0 || info->iItem >= static_cast<int>(m_Rows.size()) || !OnContextMenu)
			return 0;
		m_List.SetItemState(info->iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		POINT pt = info->ptAction;
		m_List.ClientToScreen(&pt);
		OnContextMenu(m_Rows[info->iItem], pt);
		return 0;
	}

	CListViewCtrl m_List;
	std::vector<Row> m_Rows;
	std::wstring m_Title, m_Buffer;
	int m_SortColumn{ -1 };
	bool m_Ascending{ true };
};
