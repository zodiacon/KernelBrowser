#pragma once

#include <WTLHelper.h>
#include <SortHelper.h>
#include <functional>
#include <vector>

//
// A tab among the editors with an architecture's system calls: number, ABI, name, entry point and where it's defined.
// A header sorts by its column (again: the other way); Enter or a double click opens the definition.
//
class CSyscallsPage : public CWindowImpl<CSyscallsPage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_SyscallsPage", CS_HREDRAW | CS_VREDRAW, -1)

	struct Row {
		uint32_t Number{ 0 };
		std::wstring Abi, Name, Entry, Location;    // Location: path:line, or the table's line when not found
		std::string Path;
		uint32_t Line{ 0 }, Column{ 0 };
	};

	std::function<void(CSyscallsPage*)> OnDestroyed;
	std::function<void(Row const&)> OnOpen;
	std::string Key;            // which table (version and path): an open one is shown again rather than another made

	HWND Create(HWND parent, std::wstring title, std::vector<Row> rows, HFONT font) {
		m_Title = std::move(title);
		m_Rows = std::move(rows);
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_List.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | LVS_REPORT | LVS_OWNERDATA |
			LVS_SINGLESEL | LVS_SHOWSELALWAYS);
		m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
		m_List.SetFont(font);
		m_List.InsertColumn(ColumnNumber, L"Number", LVCFMT_LEFT, Scale(70));
		m_List.InsertColumn(ColumnAbi, L"ABI", LVCFMT_LEFT, Scale(80));
		m_List.InsertColumn(ColumnName, L"Name", LVCFMT_LEFT, Scale(220));
		m_List.InsertColumn(ColumnEntry, L"Entry point", LVCFMT_LEFT, Scale(280));
		m_List.InsertColumn(ColumnLocation, L"Defined in", LVCFMT_LEFT, Scale(420));
		m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), 0);
		return m_hWnd;
	}

	std::wstring const& Title() const noexcept { return m_Title; }

	void SetFont(HFONT font) {
		m_List.SetFont(font);
	}

	BEGIN_MSG_MAP(CSyscallsPage)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		NOTIFY_CODE_HANDLER(LVN_GETDISPINFO, OnGetDispInfo)
		NOTIFY_CODE_HANDLER(LVN_COLUMNCLICK, OnColumnClick)
		NOTIFY_CODE_HANDLER(LVN_ITEMACTIVATE, OnItemActivate)
	END_MSG_MAP()

private:
	enum Column { ColumnNumber, ColumnAbi, ColumnName, ColumnEntry, ColumnLocation };

	int Scale(int value) const {
		return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96);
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
		auto const& row = m_Rows[item.iItem];
		switch (item.iSubItem) {
			case ColumnNumber: m_Buffer = std::to_wstring(row.Number); break;
			case ColumnAbi: m_Buffer = row.Abi; break;
			case ColumnName: m_Buffer = row.Name; break;
			case ColumnEntry: m_Buffer = row.Entry; break;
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
		// the selected row stays selected
		auto selected = m_List.GetSelectedIndex();
		auto keep = selected >= 0 && selected < static_cast<int>(m_Rows.size()) ? std::optional<Row>(m_Rows[selected]) : std::nullopt;
		auto ascending = m_Ascending;
		std::ranges::stable_sort(m_Rows, [column, ascending](Row const& a, Row const& b) {
			switch (column) {
				case ColumnNumber: return SortHelper::Sort(a.Number, b.Number, ascending);
				case ColumnAbi: return SortHelper::Sort(a.Abi, b.Abi, ascending);
				case ColumnName: return SortHelper::Sort(a.Name, b.Name, ascending);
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

	CListViewCtrl m_List;
	std::vector<Row> m_Rows;
	std::wstring m_Title, m_Buffer;
	int m_SortColumn{ -1 };
	bool m_Ascending{ true };
};
