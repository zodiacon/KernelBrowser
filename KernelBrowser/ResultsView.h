#pragma once

#include <TextSearch.h>
#include <WTLHelper.h>

//
// The pane under the editors with a search's results: a caption ("References to schedule: 820 in 449 files") over a
// virtual list of the hits (kind, file, line, text). Hits come in batches while the search runs, in no order; when
// it's done they're sorted: the classified ones (definitions) first, then by file and line.
//
class CResultsView : public CWindowImpl<CResultsView> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_Results", CS_HREDRAW | CS_VREDRAW, -1)

	using ActivateHandler = std::function<void(SearchHit const& hit)>;
	// the Kind column ("" for none) and the order of the classified hits, which come first (lower first)
	struct Class {
		std::wstring Kind;
		int Rank{ INT_MAX };
	};
	using Classifier = std::function<Class(SearchHit const& hit)>;

	HWND Create(HWND parent, HFONT font, ActivateHandler onActivate);

	// a new search: the list is emptied
	void Begin(std::wstring title, Classifier classify = {});
	void Add(std::vector<SearchHit>&& hits);
	void SetStatus(std::wstring status);
	// the search is done: sorted, nothing selected
	void Finish();

	size_t Count() const noexcept { return m_Rows.size(); }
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
	END_MSG_MAP()

private:
	struct Row {
		SearchHit Hit;
		Class Info;
	};

	enum Column { ColumnKind, ColumnFile, ColumnLine, ColumnText };

	LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnGetDispInfo(int, LPNMHDR, BOOL&);
	LRESULT OnItemActivate(int, LPNMHDR, BOOL&);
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
	std::vector<Row> m_Rows;
	std::wstring m_Title, m_Status;
	std::wstring m_Buffer;      // LVN_GETDISPINFO's text
};
