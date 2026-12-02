#pragma once

#include <Symbols.h>
#include <CodeText.h>
#include <WTLHelper.h>

//
// The outline of the active file: its functions, macros, types and variables in order, members and enumerators
// under their struct, union or enum, colored by kind. Selecting an item shows it in the editor (the focus stays
// here); Enter or a double click goes there. The item the caret is in is selected as the caret moves.
//
class COutlineView : public CWindowImpl<COutlineView> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_Outline", CS_HREDRAW | CS_VREDRAW, -1)

	using NavigateHandler = std::function<void(SymbolDef const& def, bool focusEditor)>;

	HWND Create(HWND parent, HFONT font, NavigateHandler onNavigate);

	// a file's definitions (sorted by line); declarations are listed only in headers
	// exports: the file's EXPORT_SYMBOL...s, marked on their functions and variables
	void Show(std::wstring title, std::vector<SymbolDef> const& defs, bool header, std::vector<ExportInfo> const& exports = {});
	void Clear();
	void SyncToLine(int line);
	void SetFont(HFONT font) {
		m_Font = font;
		m_Tree.SetFont(font);
		CRect rc;
		GetClientRect(&rc);
		SendMessage(WM_SIZE, 0, MAKELPARAM(rc.Width(), rc.Height()));
		Invalidate();
	}

	BEGIN_MSG_MAP(COutlineView)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		NOTIFY_CODE_HANDLER(TVN_SELCHANGED, OnSelChanged)
		NOTIFY_CODE_HANDLER(NM_DBLCLK, OnActivate)
		NOTIFY_CODE_HANDLER(TVN_KEYDOWN, OnKeyDown)
		NOTIFY_CODE_HANDLER(NM_CUSTOMDRAW, OnCustomDraw)
	END_MSG_MAP()

private:
	LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSelChanged(int, LPNMHDR, BOOL&);
	LRESULT OnActivate(int, LPNMHDR, BOOL&);
	LRESULT OnKeyDown(int, LPNMHDR, BOOL&);
	LRESULT OnCustomDraw(int, LPNMHDR, BOOL&);

	int Scale(int value) const;
	int CaptionHeight() const;
	SymbolDef const* DefAt(HTREEITEM item) const;

	CTreeViewCtrl m_Tree;
	HFONT m_Font{ nullptr };
	NavigateHandler m_OnNavigate;
	std::wstring m_Title;
	std::vector<SymbolDef> m_Defs;
	std::vector<HTREEITEM> m_Items;     // by index in m_Defs; null when not listed
	bool m_Syncing{ false };
};
