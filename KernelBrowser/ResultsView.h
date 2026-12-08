#pragma once

#include <TextSearch.h>
#include <WTLHelper.h>

//
// The pane under the editors with a search's results: a caption ("References to schedule: 820 in 449 files") over a
// virtual list of the hits (kind, file, line, text; a number first for lists that have one, as the syscalls). Hits
// come in batches while the search runs, in no order; when it's done they're sorted: the classified ones (definitions)
// first, then by file and line. Clicking a column's header sorts by it (again: the other way).
//
class CResultsView : public CWindowImpl<CResultsView> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_Results", CS_HREDRAW | CS_VREDRAW, -1)

	using ActivateHandler = std::function<void(SearchHit const& hit)>;
	// the Kind column ("" for none) and the order of the classified hits, which come first (lower first)
	struct Class {
		std::wstring Kind;
		int Rank{ INT_MAX };
		std::optional<int64_t> Number;      // the Number column's (Begin's numberHeader names it)
	};
	using Classifier = std::function<Class(SearchHit const& hit)>;

	HWND Create(HWND parent, HFONT font, ActivateHandler onActivate);

	// a new search: the list is emptied; numberHeader: the Number column's title, shown when not empty (shown also
	// when a classifier isn't given, for Kind)
	void Begin(std::wstring title, Classifier classify = {}, std::wstring numberHeader = {}, int kindWidth = 90);
	void Add(std::vector<SearchHit>&& hits);
	// hits with their classes given (a list made all at once, not a search's)
	void Add(std::vector<std::pair<SearchHit, Class>>&& rows);
	void SetStatus(std::wstring status);
	// the search is done: sorted, nothing selected
	void Finish();

	size_t Count() const noexcept { return m_Rows.size(); }
	// the hits' lines in a file (each once, in order), and a count that changes whenever the hits do
	std::vector<uint32_t> LinesOf(std::string const& path) const {
		std::vector<uint32_t> lines;
		for (auto const& row : m_Rows)
			if (row.Hit.Path == path)
				lines.push_back(row.Hit.Line);
		std::ranges::sort(lines);
		lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
		return lines;
	}
	uint64_t Generation() const noexcept { return m_Generation; }
	// selects the next (1) or previous (-1) hit and goes there; false if there's none
	bool Step(int direction);
	CListViewCtrl& List() noexcept { return m_List; }
	// the hits as text, path:line: text, one per line: all of them, or the selected one
	std::string Text(bool selectedOnly) const;
	std::wstring const& Title() const noexcept { return m_Title; }
	void SetFont(HFONT font) {
		m_Font = font;
		m_List.SetFont(font);
		Layout();
		Invalidate();
	}

	BEGIN_MSG_MAP(CResultsView)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		NOTIFY_CODE_HANDLER(LVN_GETDISPINFO, OnGetDispInfo)
		NOTIFY_CODE_HANDLER(LVN_ITEMACTIVATE, OnItemActivate)
		NOTIFY_CODE_HANDLER(NM_CUSTOMDRAW, OnCustomDraw)
		NOTIFY_CODE_HANDLER(NM_RCLICK, OnRightClick)
		NOTIFY_CODE_HANDLER(LVN_COLUMNCLICK, OnColumnClick)
	END_MSG_MAP()

	// a right-click: the row under it selected first (screen coordinates); opening the selected row
	std::function<void(POINT)> OnContextMenu;
	void ActivateSelected() { Activate(m_List.GetSelectedIndex()); }
	bool HasSelection() const { return m_List.GetSelectedIndex() >= 0; }

private:
	struct Row {
		SearchHit Hit;
		Class Info;
	};

	enum Column { ColumnNumber, ColumnKind, ColumnFile, ColumnLine, ColumnText };
	// the order chosen by clicking a header (-1: the default one)
	int m_SortColumn{ -1 };
	int m_KindWidth{ 90 };      // Begin's, for rows added with their kinds
	bool m_SortAscending{ true };
	void SortRows();
	void ShowSortArrow();
	LRESULT OnColumnClick(int, LPNMHDR hdr, BOOL&);

	LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnGetDispInfo(int, LPNMHDR, BOOL&);
	LRESULT OnItemActivate(int, LPNMHDR, BOOL&);
	LRESULT OnRightClick(int, LPNMHDR hdr, BOOL&) {
		auto item = reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem;
		if (item >= 0) {
			m_List.SetItemState(-1, 0, LVIS_SELECTED);
			m_List.SetItemState(item, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		}
		POINT pt;
		::GetCursorPos(&pt);
		if (OnContextMenu)
			OnContextMenu(pt);
		return TRUE;
	}
	LRESULT OnCustomDraw(int, LPNMHDR, BOOL&);

	// the Text column as shown (no indentation, tabs as spaces) and where the match is in it
	struct Shown {
		std::wstring Text;
		size_t MatchStart{ 0 }, MatchLength{ 0 };
	};
	static Shown ShownText(SearchHit const& hit);

	int Scale(int value) const;
	int CaptionHeight() const;
	void Layout();
	void Activate(int index);

	CListViewCtrl m_List;
	HFONT m_Font{ nullptr };
	ActivateHandler m_OnActivate;
	Classifier m_Classify;
	uint64_t m_Generation{ 0 };
	std::vector<Row> m_Rows;
	std::wstring m_Title, m_Status;
	std::wstring m_Buffer;      // LVN_GETDISPINFO's text
};
