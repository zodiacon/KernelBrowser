#pragma once

#include <FrameView.h>
#include <WTLHelper.h>
#include <Symbols.h>
#include <CodeText.h>
#include <TextSearch.h>
#include "Interfaces.h"
#include "FindBar.h"
#include "OverviewRuler.h"

struct KernelConfig;

//
// A read-only source file in Scintilla, with the lexer for its language (C, Makefile, Kconfig, Rust; reStructuredText
// styled by StyleRst; plain text otherwise).
// - Ctrl+hover underlines what can be followed (identifiers with a definition in the index, #include paths, a
//   Makefile's foo.o and dir/, a Kconfig's symbols and source "path"); Ctrl+click or F12 follows it through the frame.
// - Hovering an identifier shows its definition in a call tip.
// - Ctrl+F shows the find bar (the view's "tool bar").
// - With a .config loaded, code its #if's leave out is dimmed (FindInactiveLines, an indicator over the lines).
//
class CSourceView : public CFrameView<CSourceView, IMainFrame>, public CFindBar::IHost {
public:
	CSourceView(IMainFrame* frame, std::string path);

	std::string const& Path() const noexcept { return m_Path; }
	SourceLanguage Language() const noexcept { return m_Language; }
	void SetText(std::string const& text);
	// what the file defines, by line (parsed when the text is set: no index needed)
	std::vector<SymbolDef> const& Definitions() const noexcept { return m_Definitions; }
	// what the file exports to modules (EXPORT_SYMBOL...)
	std::vector<ExportInfo> const& Exports() const noexcept { return m_Exports; }

	// 0-based line and byte column; selects length bytes there (the definition's name)
	void GoTo(int line, int column, int length = 0);
	int CurrentLine() const;
	int FirstVisibleLine() const;
	void RestorePosition(int line, int firstVisible);
	// a tab reopened by the session: its text not read yet, only where it was (SetText loads it)
	// before Create: the editor window is made then too (SetText), so a deferred tab costs little
	void SetDeferred(int line, int firstVisible) { m_Loaded = false; m_DeferredLine = line; m_DeferredFirst = firstVisible; }
	bool IsLoaded() const noexcept { return m_Loaded; }
	std::pair<int, int> DeferredPosition() const noexcept { return { m_DeferredLine, m_DeferredFirst }; }

	// the identifier at the caret and what precedes it (F12)
	std::pair<std::string, LookupHint> WordAtCaret() const;
	// the selection if it's within a line, else ""
	std::string SelectedText() const;
	// what Expand Macro expands: the selection (any lines), else the word at the caret with its call's arguments
	std::string ExpansionSource() const;
	// a view of text that isn't a file (a macro's expansion): its path starts with '<'
	static bool IsVirtualPath(std::string_view path) noexcept { return path.starts_with('<'); }
	// an expansion tab's: what was expanded and the file it was in (expanded again in another version)
	std::string Expanded, ExpandedFrom;
	bool HasSelection() const;
	// the search results' lines in this file, for the overview ruler
	void SetResultLines(std::vector<uint32_t> lines);
	// the editor and, right of it, the overview ruler (the frame's size handler calls this)
	void UpdateLayout(BOOL resizeBars = TRUE);
	int LineCount() const;
	// F12: follows the link at the caret (an #include, a Makefile target, a Kconfig symbol...); false if none
	bool FollowLinkAtCaret();

	// blame: who changed each line last, in the margin; empty: none (the margin goes)
	struct BlameMark {
		uint32_t FirstLine{ 0 }, Lines{ 0 };
		std::string Label;      // shown on the first line: commit, author, date
		std::string Commit;
		std::string Path;       // the file's path in that commit
	};
	// the blame mark the line is in, if blame's shown
	BlameMark const* BlameAt(int line) const;
	void SetBlame(std::vector<BlameMark> marks);
	bool HasBlame() const noexcept { return !m_Blame.empty(); }
	// bookmarks: a mark in the margin on each of these (0-based) lines
	void SetBookmarks(std::vector<uint32_t> const& lines);
	// a call tip at the start of a line (a commit's message)
	void ShowTipAtLine(int line, std::string const& text);

	// the hover's tip for the word at the caret (Ctrl+I)
	void ShowQuickInfo();

	// p->a.b with b at memberStart; nullopt if what's before the members isn't a name or a call
	std::optional<MemberAccess> MemberAccessAt(Sci_Position memberStart) const;
	// the same for the word at the caret, when it follows -> or .
	std::optional<MemberAccess> MemberAccessAtCaret() const;
	// a parameter's or local's declaration up to its name ("struct task_struct *"), if word at wordStart is one
	std::optional<std::string> LocalDeclarationPrefix(Sci_Position wordStart, std::string const& word) const;
	// the word at the caret when it's a parameter or local: its uses in its function, the declaration first
	struct LocalUses {
		std::string Word, Function;
		bool Parameter{ false };
		uint32_t DeclarationLine{ 0 };
		std::vector<SearchHit> Hits;
	};
	std::optional<LocalUses> LocalUsesAtCaret() const;

	// find in the file
	void ShowFind();
	void FindNext(int direction);       // F3 / Shift+F3: with the last text, or the bar if there's none
	bool IsFindVisible() const;

	// the code font, every view's: a face and a size in tenths of a point; RefreshStyles applies it to a view
	static void SetCodeFont(std::string face, int tenths);
	static std::string const& CodeFontFace() noexcept { return s_CodeFontFace; }
	static int CodeFontSize() noexcept { return s_CodeFontSize; }
	static constexpr char const* DefaultCodeFont = "Cascadia Mono";
	static constexpr int DefaultCodeFontSize = 105;
	void RefreshStyles();
	// the tab width, every view's (columns); RefreshStyles applies it too
	static void SetTabWidth(int columns) { s_TabWidth = std::clamp(columns, 1, 16); }
	static int TabWidth() noexcept { return s_TabWidth; }
	static constexpr int DefaultTabWidth = 4;
	// the interface font changed (the find bar's)
	void SetUIFont(HFONT font);

	// dims the lines the configuration's #if's leave out; nullptr: none dimmed
	void SetConfig(KernelConfig const* config);

	// CFindBar::IHost
	void OnFind(int direction) override;
	void OnFindClose() override;

	BEGIN_MSG_MAP(CSourceView)
		MESSAGE_HANDLER(WM_CREATE, OnCreate)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		NOTIFY_CODE_HANDLER(SCN_UPDATEUI, OnUpdateUI)
		NOTIFY_CODE_HANDLER(SCN_DWELLSTART, OnDwellStart)
		NOTIFY_CODE_HANDLER(SCN_DWELLEND, OnDwellEnd)
		NOTIFY_CODE_HANDLER(SCN_MARGINCLICK, OnMarginClick)
		CHAIN_MSG_MAP(BaseFrame)
	ALT_MSG_MAP(1)  // Scintilla, subclassed
		MESSAGE_HANDLER(WM_MOUSEMOVE, OnSciMouseMove)
		MESSAGE_HANDLER(WM_LBUTTONDOWN, OnSciLButtonDown)
		MESSAGE_HANDLER(WM_SETCURSOR, OnSciSetCursor)
		MESSAGE_HANDLER(WM_KEYDOWN, OnSciKey)
		MESSAGE_HANDLER(WM_KEYUP, OnSciKey)
		MESSAGE_HANDLER(WM_MOUSELEAVE, OnSciMouseLeave)
		MESSAGE_HANDLER(WM_KILLFOCUS, OnSciMouseLeave)
		MESSAGE_HANDLER(WM_CONTEXTMENU, OnSciContextMenu)
	END_MSG_MAP()

private:
	LRESULT OnCreate(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnUpdateUI(int, LPNMHDR, BOOL&);
	LRESULT OnDwellStart(int, LPNMHDR, BOOL&);
	LRESULT OnDwellEnd(int, LPNMHDR, BOOL&);
	LRESULT OnMarginClick(int, LPNMHDR, BOOL&);
	void UpdateBlameMargin();
	LRESULT OnSciMouseMove(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSciLButtonDown(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSciSetCursor(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSciKey(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSciMouseLeave(UINT, WPARAM, LPARAM, BOOL&);

	sptr_t Sci(unsigned message, uptr_t wParam = 0, sptr_t lParam = 0) const;
	std::string TextRange(Sci_Position start, Sci_Position end) const;
	LookupHint HintBefore(Sci_Position start) const;
	bool IsCLike() const noexcept;
	void SetupLexer();
	void ApplyColors();
	void UpdateLineNumberMargin();

	enum class LinkKind { None, Identifier, Include, Path };
	struct Link {
		LinkKind Kind{ LinkKind::None };
		Sci_Position Start{ -1 }, End{ -1 };
		bool SystemInclude{ false };
		std::string Target;     // what to look up or open, when it isn't the text itself (CONFIG_ + a Kconfig symbol)
		LookupHint Hint{ LookupHint::None };   // for a target that isn't in C code (a .rst's struct foo: a tag)
	};
	Link FindLinkAt(Sci_Position pos) const;
	Link FindMakefileLink(Sci_Position pos) const;
	Link FindKconfigLink(Sci_Position pos) const;
	Link FindRstLink(Sci_Position pos) const;
	void UpdateLink(POINT pt);
	void ClearLink();
	void FollowLink(Link link);

	bool ShowSymbolTip(Sci_Position pos, bool fullExpansion = false);
	// where word (at wordStart) is declared as a parameter or local of the function it's in, if it is
	std::optional<Sci_Position> FindLocalDeclaration(Sci_Position wordStart, std::string const& word) const;
	// the text between the parentheses after end (a call's arguments), and where it starts
	std::optional<std::pair<std::string, Sci_Position>> CallArgumentsAfter(Sci_Position end) const;
	bool CreateEditor();
	LRESULT OnSciContextMenu(UINT, WPARAM, LPARAM lParam, BOOL&);
	void RunFind(int direction);
	void ClearFindHighlights();

	std::string m_Path;
	SourceLanguage m_Language;
	std::vector<SymbolDef> m_Definitions;
	CContainedWindow m_Sci;
	SciFnDirect m_SciFn{ nullptr };
	sptr_t m_SciPtr{ 0 };
	Link m_Link;
	bool m_TrackingMouse{ false };
	int m_LastLine{ -1 };
	Sci_Position m_TipPosition{ -1 };     // the hover's tip shown for (Shift shows it again, fuller)

	inline static std::string s_CodeFontFace = DefaultCodeFont;
	inline static int s_CodeFontSize = DefaultCodeFontSize;
	inline static int s_TabWidth = DefaultTabWidth;

	std::vector<BlameMark> m_Blame;
	bool m_Loaded{ true };
	COverviewRuler m_Ruler;
	void UpdateRulerView();
	std::vector<ExportInfo> m_Exports;
	int m_DeferredLine{ 0 }, m_DeferredFirst{ 0 };
	bool m_HasMarginText{ false };      // blame's text is in the margin

	CFindBar m_FindBar;
	Sci_Position m_FindStart{ 0 };
	std::vector<std::pair<Sci_Position, Sci_Position>> m_FindMatches;   // start, length
	SearchOptions m_FindOptions;    // what m_FindMatches are for
	bool m_FindValid{ false };
};
