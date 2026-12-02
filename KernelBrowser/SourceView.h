#pragma once

#include <FrameView.h>
#include <WTLHelper.h>
#include "Interfaces.h"

//
// A read-only source file in Scintilla with the C lexer.
// Ctrl+hover underlines identifiers that have a definition in the index (and #include paths);
// Ctrl+click goes there through the frame.
//
class CSourceView : public CFrameView<CSourceView, IMainFrame> {
public:
	CSourceView(IMainFrame* frame, std::string path);

	std::string const& Path() const noexcept { return m_Path; }
	void SetText(std::string const& text);

	// 0-based line and byte column; selects length bytes there (the definition's name)
	void GoTo(int line, int column, int length = 0);
	int CurrentLine() const;
	int FirstVisibleLine() const;
	void RestorePosition(int line, int firstVisible);

	// the identifier at the caret and what precedes it (F12)
	std::pair<std::string, LookupHint> WordAtCaret() const;
	// the selection if it's within a line, else ""
	std::string SelectedText() const;
	int LineCount() const;
	// F12 on an #include line opens the header; false if the caret isn't on one
	bool OpenIncludeAtCaret();

	BEGIN_MSG_MAP(CSourceView)
		MESSAGE_HANDLER(WM_CREATE, OnCreate)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		NOTIFY_CODE_HANDLER(SCN_UPDATEUI, OnUpdateUI)
		CHAIN_MSG_MAP(BaseFrame)
	ALT_MSG_MAP(1)  // Scintilla, subclassed
		MESSAGE_HANDLER(WM_MOUSEMOVE, OnSciMouseMove)
		MESSAGE_HANDLER(WM_LBUTTONDOWN, OnSciLButtonDown)
		MESSAGE_HANDLER(WM_SETCURSOR, OnSciSetCursor)
		MESSAGE_HANDLER(WM_KEYDOWN, OnSciKey)
		MESSAGE_HANDLER(WM_KEYUP, OnSciKey)
		MESSAGE_HANDLER(WM_MOUSELEAVE, OnSciMouseLeave)
		MESSAGE_HANDLER(WM_KILLFOCUS, OnSciMouseLeave)
	END_MSG_MAP()

private:
	LRESULT OnCreate(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnUpdateUI(int, LPNMHDR, BOOL&);
	LRESULT OnSciMouseMove(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSciLButtonDown(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSciSetCursor(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSciKey(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSciMouseLeave(UINT, WPARAM, LPARAM, BOOL&);

	sptr_t Sci(unsigned message, uptr_t wParam = 0, sptr_t lParam = 0) const;
	std::string TextRange(Sci_Position start, Sci_Position end) const;
	LookupHint HintBefore(Sci_Position start) const;
	void ApplyColors();
	void UpdateLineNumberMargin();

	enum class LinkKind { None, Identifier, Include };
	struct Link {
		LinkKind Kind{ LinkKind::None };
		Sci_Position Start{ -1 }, End{ -1 };
		bool SystemInclude{ false };
	};
	Link FindLinkAt(Sci_Position pos) const;
	void UpdateLink(POINT pt);
	void ClearLink();
	void FollowLink();

	std::string m_Path;
	CContainedWindow m_Sci;
	SciFnDirect m_SciFn{ nullptr };
	sptr_t m_SciPtr{ 0 };
	Link m_Link;
	bool m_TrackingMouse{ false };
};
