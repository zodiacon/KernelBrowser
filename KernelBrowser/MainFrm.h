#pragma once

#include <NativeCustomTabView.h>
#include <CustomSplitterWindow.h>
#include <ToolbarHelper.h>
#include <SourceProvider.h>
#include <SymbolDb.h>
#include <Indexer.h>
#include <TextSearch.h>
#include <KernelConfig.h>
#include <Kconfig.h>
#include <CTypes.h>
#include <map>
#include <unordered_set>
#include <CommandPalette.h>
#include "Interfaces.h"
#include "FileTree.h"
#include "ResultsView.h"
#include "OutlineView.h"
#include "BottomPane.h"
#include "CallTreeView.h"
#include "DiffPage.h"
#include "HistoryView.h"
#include "SyscallsPage.h"
#include "LayoutPage.h"
#include "GraphPage.h"
#include "IoctlsPage.h"
#include "LayoutComparePage.h"
#include "CompareLayoutDlg.h"
#include "CommitPage.h"
#include "PaddingPage.h"
#include "PaddingComparePage.h"
#include <Syscalls.h>
#include "CloneDlg.h"
#include "IndexesDlg.h"
#include <GitHistory.h>
#include "ToolPanel.h"
#include "resource.h"

class CSourceView;

class CMainFrame :
	public CFrameWindowImpl<CMainFrame>,
	public CAutoUpdateUI<CMainFrame>,
	public CMessageFilter,
	public CIdleHandler,
	public IMainFrame,
	public CCallTreeView::IHost {
public:
	DECLARE_FRAME_WND_CLASS(nullptr, IDR_MAINFRAME)

	// a quick-open item: a symbol, a line
	struct PaletteItem {
		std::wstring Name, Category, Detail;
		std::string Path;
		int Line{ 0 }, Column{ 0 }, Length{ 0 };
	};

	// from the command line: a repository or folder to open, and a file[:line] in it
	void SetStartup(std::wstring location, std::string file, int line);

	BOOL PreTranslateMessage(MSG* pMsg) override;
	BOOL OnIdle() override;

	// IMainFrame
	bool HasDefinition(std::string_view word) override;
	void GoToDefinition(CSourceView* view, std::string const& word, LookupHint hint) override;
	void OpenInclude(CSourceView* view, std::string const& include, bool system) override;
	void SetStatusText(int pane, PCWSTR text) override;
	HFONT UIFont() const override { return m_UIFont.m_hFont; }
	void ShowContextMenu(CSourceView* view, POINT screen) override;
	// the other right-click menus: the file tree's, a tab's, the bottom panes'
	LRESULT OnTreeRightClick(int, LPNMHDR, BOOL&);
	LRESULT OnTabContextMenu(int, LPNMHDR hdr, BOOL&);
	LRESULT OnCloseOtherTabs(WORD, WORD, HWND, BOOL&);
	void ShowResultsMenu(POINT screen);
	void ShowCallTreeMenu(POINT screen);
	void ShowHistoryMenu(POINT screen);
	// a menu's items: an app command (its icon too) or a local choice; what's chosen (0 for nothing)
	struct MenuItem {
		UINT Id{ 0 };           // 0: a separator
		std::wstring Text;
		bool Enabled{ true };
		bool Checked{ false };
	};
	UINT TrackMenu(std::vector<MenuItem> const& items, POINT screen);
	void CompareTree(std::string folder);
	void ShowTreeMenu(HTREEITEM item, POINT screen);
	CContainedWindow m_TreeHook{ this, 1 };
	LRESULT OnContextMenu(UINT, WPARAM wParam, LPARAM lParam, BOOL& handled);
	bool m_ForceSide{ false };
	// the results' lines in each editor's overview ruler: again when the results change (OnIdle)
	void UpdateResultMarks();
	uint64_t m_ResultMarks{ 0 };      // the next list item opened goes to the other group (a menu's Open to the Side)
	void ShowCommit(CSourceView* view, std::string const& commit, int line) override;
	void ShowCommitChange(CSourceView* view, std::string const& commit, std::string const& path) override;
	void ShowBlameMenu(CSourceView* view, std::string const& commit, std::string const& path, int line, POINT screen) override;
	// a commit in a tab: its message and the files it changed (an open one shown); read on a thread of its own
	// (libgit2 can't be stopped: detached, as blame's), WM_COMMIT_DONE making the tab
	void OpenCommit(std::string const& commit);
	struct CommitDone {
		std::string Repository;
		CommitInfo Info;
	};
	LRESULT OnCommitDone(UINT, WPARAM, LPARAM, BOOL&);
	void ShowCommitPage(CommitInfo info);
	UINT_PTR m_CommitGeneration{ 0 };
	// what a commit (its short id) changed in a file: its parent's against it
	void OpenCommitFile(std::string const& commit, CommitFile const& file);
	// the History pane's release: the commits that changed the file in it (on m_HistoryJob)
	void ShowReleaseCommits(FileChange const& change);
	LRESULT OnFileCommitsDone(UINT, WPARAM, LPARAM, BOOL&);
	std::wstring m_ReleaseCommitsTitle;
	std::unordered_set<CCommitPage*> m_CommitPages;
	LRESULT OnHandlersDone(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnLineChange(WORD, WORD, HWND, BOOL&);
	// Go > Type Hierarchy: what a struct contains, the structs embedding it and those pointing to it
	LRESULT OnTypeHierarchy(WORD, WORD, HWND, BOOL&);
	void OpenRelatedPath(CSourceView* view, std::string const& target) override;
	std::string DescribeSize(CSourceView* view, std::string const& word, std::string const& arguments,
		std::optional<std::string> const& localPrefix) override;
	std::string DescribeSymbol(CSourceView* view, std::string const& word, LookupHint hint,
		std::optional<std::string> const& callArguments = {}, bool fullExpansion = false) override;
	void CaretLineChanged(CSourceView* view, int line) override;
	void NavigateTo(std::string const& path, int line, int column, int length);
	void OpenLocation(std::string const& path, int line, int column, int length) override;
	// a list's item opened with Ctrl held (Ctrl+Enter, Ctrl+double click): the other tab group, shown if it isn't
	void ToSideIfCtrl();
	std::optional<DefinitionLocation> ResolveMember(CSourceView* view, MemberAccess const& access) override;
	std::string DescribeDefinition(DefinitionLocation const& definition, size_t others) override;
	// whether (and how) a function or variable is exported to modules
	std::optional<ExportInfo> ExportOf(std::string const& name);
	std::unordered_map<std::string, std::optional<ExportInfo>> m_ExportCache;   // version|name
	std::string KconfigSummary(DefinitionLocation const& d);
	// what selects or implies each Kconfig option (FOO: (selector, imply)), for the version read (m_SelectorsVersion)
	using SelectorMap = std::unordered_map<std::string, std::vector<KconfigSelect>>;     // by the option selected
	struct SelectorsResult {
		std::string Version;
		SelectorMap Map;
	};
	std::unique_ptr<SelectorMap> m_Selectors;
	std::string m_SelectorsVersion, m_SelectorsPending;
	std::jthread m_SelectorsJob;
	void StartSelectors();
	void StopSelectors();
	LRESULT OnSelectorsDone(UINT, WPARAM, LPARAM lParam, BOOL&);

	// CCallTreeView::IHost (NavigateTo is IMainFrame's)
	void RequestChildren(UINT_PTR request, CCallTreeView::Node const& node) override;
	// File > Recent Repositories
	LRESULT OnOpenRecent(WORD, WORD id, HWND, BOOL&);
	LRESULT OnClearRecent(WORD, WORD, HWND, BOOL&);
	void AddRecent(std::wstring const& location);
	void UpdateRecentMenu();
	// bookmarks, per tree: path -> lines
	LRESULT OnToggleBookmark(WORD, WORD, HWND, BOOL&);
	LRESULT OnNextBookmark(WORD, WORD id, HWND, BOOL&);
	LRESULT OnListBookmarks(WORD, WORD, HWND, BOOL&);
	LRESULT OnClearBookmarks(WORD, WORD, HWND, BOOL&);
	void ApplyBookmarks(CSourceView* view);
	// moves a file's bookmarks to where their lines' text is in this version's file; true if any moved
	bool FollowBookmarks(std::string const& path);
	void LoadBookmarks();
	void SaveBookmarks() const;
	std::move_only_function<void(std::vector<MemberUse>& uses, std::stop_token stop)> MemberUseResolver();
	std::optional<DefinitionLocation> MemberAtCaret(CSourceView* view, std::string const& word, LookupHint hint);
	void FindMemberReferences(DefinitionLocation const& target);
	std::vector<CCallTreeView::Node> FindCallees(CCallTreeView::Node const& node) override;

	BEGIN_MSG_MAP(CMainFrame)
		MESSAGE_HANDLER(WM_CREATE, OnCreate)
		MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_INDEX_PROGRESS, OnIndexProgress)
		MESSAGE_HANDLER(WM_INDEX_DONE, OnIndexDone)
		MESSAGE_HANDLER(WM_OPEN_LAST, OnOpenLast)
		MESSAGE_HANDLER(WM_SEARCH_HITS, OnSearchHits)
		MESSAGE_HANDLER(WM_SEARCH_PROGRESS, OnSearchProgress)
		MESSAGE_HANDLER(WM_SEARCH_DONE, OnSearchDone)
		MESSAGE_HANDLER(WM_CALLERS_DONE, OnCallersDone)
		MESSAGE_HANDLER(WM_BLAME_DONE, OnBlameDone)
		MESSAGE_HANDLER(WM_HISTORY_DONE, OnHistoryDone)
		MESSAGE_HANDLER(WM_CLONE_PROGRESS, OnCloneProgress)
		MESSAGE_HANDLER(WM_CLONE_DONE, OnCloneDone)
		MESSAGE_HANDLER(WM_DPICHANGED, OnDpiChanged)
		MESSAGE_HANDLER(WM_TIMER, OnTimer)
		NOTIFY_HANDLER(IDC_PALETTE, CMDPN_EXECUTE, OnPaletteExecute)
		NOTIFY_HANDLER(IDC_PALETTE, CMDPN_QUERY, OnPaletteQuery)
		NOTIFY_HANDLER(IDC_PALETTE, CMDPN_CLOSED, OnPaletteClosed)
		NOTIFY_HANDLER(IDC_FILE_TREE, TVN_ITEMEXPANDING, OnTreeItemExpanding)
		NOTIFY_HANDLER(IDC_FILE_TREE, NM_DBLCLK, OnTreeOpen)
		NOTIFY_HANDLER(IDC_FILE_TREE, NM_RETURN, OnTreeOpen)
		NOTIFY_CODE_HANDLER(TBVN_PAGEACTIVATED, OnPageActivated)
		NOTIFY_CODE_HANDLER(TBVN_CONTEXTMENU, OnTabContextMenu)
		NOTIFY_HANDLER(IDC_FILE_TREE, NM_RCLICK, OnTreeRightClick)
		COMMAND_ID_HANDLER(ID_WINDOW_CLOSE_OTHERS, OnCloseOtherTabs)
		COMMAND_HANDLER(IDC_VERSION_COMBO, CBN_SELCHANGE, OnVersionChanged)
		COMMAND_HANDLER(IDC_ARCH_COMBO, CBN_SELCHANGE, OnArchChanged)
		COMMAND_ID_HANDLER(ID_FILE_OPEN_SOURCE, OnOpenSource)
		COMMAND_ID_HANDLER(ID_FILE_CLONE, OnClone)
		COMMAND_ID_HANDLER(ID_FILE_CANCEL_CLONE, OnCancelClone)
		COMMAND_RANGE_HANDLER(ID_FILE_RECENT_FIRST, ID_FILE_RECENT_LAST, OnOpenRecent)
		COMMAND_ID_HANDLER(ID_FILE_RECENT_CLEAR, OnClearRecent)
		COMMAND_ID_HANDLER(ID_BOOKMARK_TOGGLE, OnToggleBookmark)
		COMMAND_ID_HANDLER(ID_BOOKMARK_NEXT, OnNextBookmark)
		COMMAND_ID_HANDLER(ID_BOOKMARK_PREV, OnNextBookmark)
		COMMAND_ID_HANDLER(ID_BOOKMARK_LIST, OnListBookmarks)
		COMMAND_ID_HANDLER(ID_BOOKMARK_CLEAR, OnClearBookmarks)
		COMMAND_ID_HANDLER(ID_APP_EXIT, OnExit)
		COMMAND_ID_HANDLER(ID_GO_BACK, OnGoBack)
		COMMAND_ID_HANDLER(ID_GO_FORWARD, OnGoForward)
		COMMAND_ID_HANDLER(ID_GO_DEFINITION, OnGoToDefinition)
		COMMAND_ID_HANDLER(ID_GO_LOCATE_IN_TREE, OnLocateInTree)
		COMMAND_ID_HANDLER(ID_GO_REFERENCES, OnFindReferences)
		COMMAND_ID_HANDLER(ID_SEARCH_IN_FILES, OnFindInFiles)
		COMMAND_ID_HANDLER(ID_SEARCH_NEXT_RESULT, OnNextResult)
		COMMAND_ID_HANDLER(ID_SEARCH_PREV_RESULT, OnNextResult)
		COMMAND_ID_HANDLER(ID_SEARCH_CANCEL, OnSearchCancel)
		COMMAND_ID_HANDLER(ID_VIEW_RESULTS, OnViewResults)
		COMMAND_ID_HANDLER(ID_VIEW_OUTLINE, OnViewOutline)
		COMMAND_ID_HANDLER(ID_OPTIONS_CODE_FONT, OnCodeFont)
		COMMAND_ID_HANDLER(ID_OPTIONS_UI_FONT, OnInterfaceFont)
		COMMAND_ID_HANDLER(ID_OPTIONS_RESET_FONTS, OnResetFonts)
		COMMAND_RANGE_HANDLER(ID_OPTIONS_TAB_2, ID_OPTIONS_TAB_8, OnTabWidth)
		COMMAND_ID_HANDLER(ID_GO_QUICK_INFO, OnQuickInfo)
		COMMAND_ID_HANDLER(ID_GO_CALL_HIERARCHY, OnCallHierarchy)
		COMMAND_ID_HANDLER(ID_GO_FLOW_GRAPH, OnFlowGraph)
		COMMAND_ID_HANDLER(ID_GO_CALL_GRAPH, OnCallGraph)
		COMMAND_ID_HANDLER(ID_HISTORY_COMPARE, OnCompare)
		COMMAND_ID_HANDLER(ID_HISTORY_FILE, OnFileHistory)
		COMMAND_ID_HANDLER(ID_HISTORY_FUNCTION, OnSymbolHistory)
		COMMAND_ID_HANDLER(ID_HISTORY_LINE_CHANGE, OnLineChange)
		COMMAND_ID_HANDLER(ID_GO_TYPE_HIERARCHY, OnTypeHierarchy)
		COMMAND_ID_HANDLER(ID_EDIT_COPY_LAYOUT, OnCopyLayout)
		COMMAND_ID_HANDLER(ID_GO_SYSCALLS, OnSyscalls)
		COMMAND_ID_HANDLER(ID_GO_SYSCALLS_TAB, OnSyscallsTab)
		COMMAND_ID_HANDLER(ID_GO_LAYOUT, OnShowLayout)
		COMMAND_ID_HANDLER(ID_SEARCH_IOCTLS, OnIoctls)
		COMMAND_ID_HANDLER(ID_SEARCH_IOCTLS_TAB, OnIoctlsTab)
		COMMAND_ID_HANDLER(ID_GO_COMPARE_LAYOUT, OnCompareLayout)
		COMMAND_ID_HANDLER(ID_GO_PADDING, OnPaddingReport)
		COMMAND_ID_HANDLER(ID_GO_EXPAND_MACRO, OnExpandMacro)
		MESSAGE_HANDLER(WM_PADDING_PROGRESS, OnPaddingProgress)
		MESSAGE_HANDLER(WM_PADDING_DONE, OnPaddingDone)
		MESSAGE_HANDLER(WM_SYMBOL_HISTORY_DONE, OnSymbolHistoryDone)
		MESSAGE_HANDLER(WM_PADDING_COMPARE_DONE, OnPaddingCompareDone)
		MESSAGE_HANDLER(WM_FILE_COMMITS_DONE, OnFileCommitsDone)
		MESSAGE_HANDLER(WM_HANDLERS_DONE, OnHandlersDone)
		MESSAGE_HANDLER(WM_COMMIT_DONE, OnCommitDone)
		COMMAND_ID_HANDLER(ID_INDEX_MANAGE, OnManageIndexes)
		COMMAND_ID_HANDLER(ID_HISTORY_COMPARE_TREE, OnCompareTree)
		COMMAND_ID_HANDLER(ID_GO_HEADER_SOURCE, OnHeaderSource)
		COMMAND_ID_HANDLER(ID_WINDOW_SPLIT_EDITOR, OnSplitEditor)
		COMMAND_ID_HANDLER(ID_WINDOW_OTHER_GROUP, OnOtherGroup)
		COMMAND_ID_HANDLER(ID_WINDOW_MOVE_TO_GROUP, OnMoveToGroup)
		MESSAGE_HANDLER(WM_TREEDIFF_DONE, OnTreeDiffDone)
		MESSAGE_HANDLER(WM_SELECTORS_DONE, OnSelectorsDone)
		COMMAND_ID_HANDLER(ID_HISTORY_BLAME, OnBlame)
		COMMAND_ID_HANDLER(ID_EDIT_COPY, OnCopy)
		COMMAND_ID_HANDLER(ID_EDIT_COPY_PATH, OnCopyPath)
		COMMAND_ID_HANDLER(ID_EDIT_COPY_LOCATION, OnCopyPath)
		COMMAND_ID_HANDLER(ID_SEARCH_EXPORT, OnExportResults)
		COMMAND_ID_HANDLER(ID_VIEW_LOAD_CONFIG, OnLoadConfig)
		COMMAND_ID_HANDLER(ID_VIEW_CLEAR_CONFIG, OnClearConfig)
		COMMAND_ID_HANDLER(ID_SEARCH_FIND, OnFind)
		COMMAND_ID_HANDLER(ID_SEARCH_FIND_NEXT, OnFind)
		COMMAND_ID_HANDLER(ID_SEARCH_FIND_PREV, OnFind)
		COMMAND_ID_HANDLER(ID_GO_FILE, OnShowPalette)
		COMMAND_ID_HANDLER(ID_GO_SYMBOL, OnShowPalette)
		COMMAND_ID_HANDLER(ID_GO_FILE_SYMBOL, OnShowPalette)
		COMMAND_ID_HANDLER(ID_GO_LINE, OnShowPalette)
		COMMAND_ID_HANDLER(ID_VIEW_COMMAND_PALETTE, OnShowPalette)
		COMMAND_ID_HANDLER(ID_INDEX_START, OnIndexStart)
		COMMAND_ID_HANDLER(ID_INDEX_CANCEL, OnIndexCancel)
		COMMAND_ID_HANDLER(ID_VIEW_DARKMODE, OnToggleDarkMode)
		COMMAND_ID_HANDLER(ID_VIEW_STATUS_BAR, OnViewStatusBar)
		COMMAND_ID_HANDLER(ID_WINDOW_CLOSE_TAB, OnCloseTab)
		COMMAND_ID_HANDLER(ID_WINDOW_CLOSE_ALL_TABS, OnCloseAllTabs)
		COMMAND_ID_HANDLER(ID_APP_ABOUT, OnAbout)
		CHAIN_MSG_MAP(CAutoUpdateUI<CMainFrame>)
		CHAIN_MSG_MAP(CFrameWindowImpl<CMainFrame>)
	ALT_MSG_MAP(1)      // the file tree (m_TreeHook): its menu from the keyboard
		MESSAGE_HANDLER(WM_CONTEXTMENU, OnContextMenu)
	END_MSG_MAP()

private:
	static constexpr UINT IDC_FILE_TREE = 0x500;
	static constexpr UINT IDC_PALETTE = 0x501;
	static constexpr UINT WM_OPEN_LAST = WM_APP + 10;
	// posted by the search thread; wParam: the search's generation (older ones are dropped)
	static constexpr UINT WM_SEARCH_HITS = WM_APP + 11;       // lParam: std::vector<SearchHit>*
	static constexpr UINT WM_SEARCH_PROGRESS = WM_APP + 12;   // lParam: per mille done
	static constexpr UINT WM_SEARCH_DONE = WM_APP + 13;       // lParam: SearchStats*
	static constexpr UINT WM_CALLERS_DONE = WM_APP + 14;      // wParam: the request, lParam: std::shared_ptr<CallerJob>*

	// resolves member uses (which struct's member each is) on a job's thread
	using MemberUseResolve = std::move_only_function<void(std::vector<MemberUse>& uses, std::stop_token stop)>;
	struct CallerJob {
		CCallTreeView::Node Node;     // whose children
		std::vector<CallerInfo> Callers;
		std::vector<MemberUse> Uses;  // resolved: stores of the function, or the member's calls or stores
	};
	static constexpr UINT WM_BLAME_DONE = WM_APP + 15;        // lParam: BlameJob* (the frame deletes it)
	static constexpr UINT WM_HISTORY_DONE = WM_APP + 16;      // wParam: the generation, lParam: std::vector<FileChange>*
	static constexpr UINT WM_CLONE_PROGRESS = WM_APP + 17;    // lParam: std::wstring* (git's latest line)
	static constexpr UINT WM_TREEDIFF_DONE = WM_APP + 19;     // wParam: the generation, lParam: TreeDiffResult*
	static constexpr UINT WM_SELECTORS_DONE = WM_APP + 40;    // lParam: SelectorsResult*
	static constexpr UINT WM_FILE_COMMITS_DONE = WM_APP + 41; // wParam: the history generation, lParam: FileCommitsResult*
	static constexpr UINT WM_HANDLERS_DONE = WM_APP + 42;     // wParam: the search generation, lParam: HandlersResult*
	static constexpr UINT WM_COMMIT_DONE = WM_APP + 43;       // wParam: the commit generation, lParam: CommitDone*
	static constexpr UINT WM_PADDING_PROGRESS = WM_APP + 44;  // wParam: the padding generation, lParam: per mille done
	static constexpr UINT WM_PADDING_DONE = WM_APP + 45;      // wParam: the padding generation, lParam: PaddingResult*
	static constexpr UINT WM_SYMBOL_HISTORY_DONE = WM_APP + 46;   // wParam: the history generation, lParam: SymbolHistory*
	static constexpr UINT WM_PADDING_COMPARE_DONE = WM_APP + 47;  // wParam: the padding generation, lParam: PaddingCompareResult*
	static constexpr UINT WM_CLONE_DONE = WM_APP + 18;        // wParam: git's exit code, lParam: std::wstring* (its last lines)

	struct CloneState {
		std::atomic<HANDLE> Process{ nullptr };
		std::atomic<HANDLE> Job{ nullptr };     // the git running and what it started
		std::atomic<bool> Cancelled{ false };
		std::wstring Folder;
	};

	struct BlameJob {
		std::string Path, Version;
		BlameResult Result;
	};
	static constexpr UINT_PTR TimerSymbolSearch = 1;
	static constexpr UINT_PTR TimerStartIndexing = 2;     // a moment after a version opens: its tabs and paint first

	static constexpr int ToolBarImageSize = 20;   // at 96 DPI
	static constexpr ToolBarButtonInfo ToolBarButtons[] = {
		{ ID_FILE_OPEN_SOURCE, IDI_OPEN },
		{ ID_FILE_CLONE, IDI_CLONE },
		{ 0 },
		{ ID_GO_BACK, IDI_BACK },
		{ ID_GO_FORWARD, IDI_FORWARD },
		{ 0 },
		{ ID_SEARCH_IN_FILES, IDI_FIND },
		{ ID_GO_HEADER_SOURCE, IDI_HEADER_SOURCE },
		{ ID_GO_FLOW_GRAPH, IDI_FLOW_GRAPH },
	};

	struct Location {
		std::string Path;
		int Line;
		int FirstVisible;
	};

	LRESULT OnCreate(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnDestroy(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnIndexProgress(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnIndexDone(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnOpenLast(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSearchHits(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSearchProgress(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSearchDone(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnTimer(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnPaletteExecute(int, LPNMHDR, BOOL&);
	LRESULT OnPaletteQuery(int, LPNMHDR, BOOL&);
	LRESULT OnPaletteClosed(int, LPNMHDR, BOOL&);
	LRESULT OnFindReferences(WORD, WORD, HWND, BOOL&);
	LRESULT OnFindInFiles(WORD, WORD, HWND, BOOL&);
	LRESULT OnNextResult(WORD, WORD, HWND, BOOL&);
	LRESULT OnSearchCancel(WORD, WORD, HWND, BOOL&);
	LRESULT OnViewResults(WORD, WORD, HWND, BOOL&);
	LRESULT OnShowPalette(WORD, WORD, HWND, BOOL&);
	LRESULT OnViewOutline(WORD, WORD, HWND, BOOL&);
	LRESULT OnCodeFont(WORD, WORD, HWND, BOOL&);
	LRESULT OnInterfaceFont(WORD, WORD, HWND, BOOL&);
	LRESULT OnResetFonts(WORD, WORD, HWND, BOOL&);
	LRESULT OnTabWidth(WORD, WORD, HWND, BOOL&);
	static constexpr std::pair<UINT, int> TabWidths[] = { { ID_OPTIONS_TAB_2, 2 }, { ID_OPTIONS_TAB_3, 3 }, { ID_OPTIONS_TAB_4, 4 }, { ID_OPTIONS_TAB_6, 6 }, { ID_OPTIONS_TAB_8, 8 } };
	// the interface font: the message font, or the face and size chosen; ApplyUIFont gives it to every window
	LOGFONTW UIFontSpec() const;
	void ApplyUIFont();
	void RefreshCodeFont();
	LRESULT OnQuickInfo(WORD, WORD, HWND, BOOL&);
	LRESULT OnCallHierarchy(WORD, WORD, HWND, BOOL&);
	LRESULT OnClone(WORD, WORD, HWND, BOOL&);
	LRESULT OnCancelClone(WORD, WORD, HWND, BOOL&);
	LRESULT OnCloneProgress(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnCloneDone(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnDpiChanged(UINT, WPARAM, LPARAM, BOOL&);
	void SizeToolBarBand();
	// the palette's commands (the menus'), with their icons: built when it next opens (adding each one re-filters the
	// palette, which takes a while)
	void SetPaletteIcons() { m_PaletteStale = true; }
	void BuildPaletteCommands();
	bool m_PaletteStale{ true };
	void UpdatePaletteStates();
	LRESULT OnCompare(WORD, WORD, HWND, BOOL&);
	LRESULT OnFileHistory(WORD, WORD, HWND, BOOL&);
	LRESULT OnBlame(WORD, WORD, HWND, BOOL&);
	LRESULT OnBlameDone(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnHistoryDone(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnCopy(WORD, WORD, HWND, BOOL&);
	LRESULT OnCopyPath(WORD, WORD, HWND, BOOL&);
	LRESULT OnExportResults(WORD, WORD, HWND, BOOL&);
	// a list's Copy All text (tab-separated, a header first) saved as a .csv the user picks
	void SaveAsCsv(std::wstring const& table, std::wstring const& name);
	// a file name for it: what a name can't have made '_', ".csv" added
	static std::wstring CsvName(std::wstring name);
	// history: a diff tab between two versions of a file, and what's needed for it
	void OpenDiff(std::string const& path, std::string const& leftVersion, std::string const& rightVersion,
		std::string const& leftPath = {});
	// History > Compare Tree with Version: the files that changed, in the results pane
	LRESULT OnCompareTree(WORD, WORD, HWND, BOOL&);
	// History > Symbol History: the releases the definition at the caret changed in (a function, struct, union, enum,
	// typedef or macro this file defines), a struct's size in each (laid out on m_HistoryJob with this version's types)
	LRESULT OnSymbolHistory(WORD, WORD, HWND, BOOL&);
	LRESULT OnSymbolHistoryDone(UINT, WPARAM, LPARAM, BOOL&);
	struct SymbolHistory {
		std::string Path, Symbol, Name;     // Symbol as shown: "struct foo", "foo()"
		std::vector<FileChange> Changes;
		std::vector<std::optional<StructLayout>> Layouts, PreviousLayouts;     // a struct's in each change's two versions
		std::vector<bool> Exact, PreviousExact;     // laid out with its version's own index (else the current one's)
		std::string Model;
	};
	SymbolHistory m_SymbolHistory;      // the History pane's, while it shows that symbol's
	// a release's two layouts of the symbol shown, side by side
	void ShowHistoryLayouts(int change);
	// Index > Manage Indexes
	LRESULT OnManageIndexes(WORD, WORD, HWND, BOOL&);
	LRESULT OnTreeDiffDone(UINT, WPARAM generation, LPARAM lParam, BOOL&);
	void StartTreeDiff(std::string const& olderVersion);
	// Go > Header/Source File
	LRESULT OnHeaderSource(WORD, WORD, HWND, BOOL&);
	// the second tab group (Window > Split Editor)
	LRESULT OnSplitEditor(WORD, WORD, HWND, BOOL&);
	LRESULT OnOtherGroup(WORD, WORD, HWND, BOOL&);
	LRESULT OnMoveToGroup(WORD, WORD, HWND, BOOL&);
	CNativeCustomTabView& Tabs() const;     // the active group's
	bool SideVisible() const;
	void ShowSide(bool show);
	void SetGroup(int group);
	// every page in both groups: fn(view or nullptr, diff or nullptr)
	void ForEachPage(std::function<void(CSourceView*, CDiffPage*)> const& fn) const;
	CSourceView* ViewAt(int page) const;          // null for a diff tab
	CDiffPage* DiffAt(int page) const;
	bool HasHistory() const;                      // a git repository: other versions to compare with
	std::string BlameOldestVersion() const;       // 20 releases back: blame goes no further
	void UpdateCodeFontHandle();
	static void CALLBACK GetVersionItem(void* context, NMCMDPGETITEM* item);
	static bool CopyToClipboard(HWND owner, std::wstring const& text);
	LRESULT OnCallersDone(UINT, WPARAM, LPARAM, BOOL&);
	void StopCallers();
	LRESULT OnLoadConfig(WORD, WORD, HWND, BOOL&);
	LRESULT OnClearConfig(WORD, WORD, HWND, BOOL&);
	LRESULT OnFind(WORD, WORD, HWND, BOOL&);
	bool FilterPageActive(bool focus = false);

	// the outline of the active view
	void UpdateOutline();     // asks for it (done when idle)
	void RefreshOutline();
	// a .config: CONFIG_* definitions for the views' #if tracking; false if it can't be read
	bool LoadConfig(std::wstring const& path);
	void ApplyConfig(CSourceView* view) const;
	// the open tabs and their positions, saved for the next run / reopened
	// the version's files, read through a small cache, and the helpers for following p->member
	std::string const* FileText(std::string const& path);
	std::vector<std::string_view> FileLines(std::string const& path);
	// following p->a.b to its struct's member: the library's resolver (the open version's; null without an index)
	MemberResolver* Resolver();
	std::string FormatLayout(StructLayout const& layout) const;
	std::string LayoutAssumption() const;
	DataModel LayoutModel() const;
	static DataModel LayoutModelFor(std::string const& arch, KernelConfig const* config);
	// a resolver for another version, architecture or .config (the UI's connection: on this thread, for now)
	std::unique_ptr<MemberResolver> MakeResolver(std::string const& version, std::string const& arch,
		std::shared_ptr<KernelConfig const> config);
	// Go > Compare Layout: the struct at the caret against another version, architecture or .config
	LRESULT OnCompareLayout(WORD, WORD, HWND, BOOL&);
	std::unordered_set<CLayoutComparePage*> m_LayoutComparePages;
	// Go > Padding Report: every struct and union laid out (on m_PaddingJob, its own connection and reader), in a tab
	LRESULT OnPaddingReport(WORD, WORD, HWND, BOOL&);
	LRESULT OnPaddingProgress(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnPaddingDone(UINT, WPARAM, LPARAM, BOOL&);
	struct PaddingResult {
		std::string Key;
		std::vector<CPaddingPage::Row> Rows;
		size_t Candidates{ 0 }, Incomplete{ 0 };
		double Seconds{ 0 };
	};
	std::jthread m_PaddingJob;
	UINT_PTR m_PaddingGeneration{ 0 };
	std::string m_PaddingKey;           // the one being worked out ("" when none)
	std::unordered_set<CPaddingPage*> m_PaddingPages;
	// a padding report against another version, architecture or .config (on m_PaddingJob too), in a tab
	void ComparePadding(CPaddingPage* report);
	LRESULT OnPaddingCompareDone(UINT, WPARAM, LPARAM, BOOL&);
	struct PaddingCompareResult {
		std::string Version;                // the report's
		std::wstring LeftName, RightName;
		std::vector<CPaddingComparePage::Row> Rows;
		size_t OnlyLeft{ 0 }, OnlyRight{ 0 }, Incomplete{ 0 };
		bool Approximate{ false };
		double Seconds{ 0 };
	};
	// a struct's layout in a tab (an open one shown)
	void ShowLayoutPage(std::string const& name, StructLayout layout);
	LRESULT OnCopyLayout(WORD, WORD, HWND, BOOL&);
	LRESULT OnSyscalls(WORD, WORD, HWND, BOOL&);
	LRESULT OnSyscallsTab(WORD, WORD, HWND, BOOL&);
	// the architecture's syscall table with each call's definition (the table's line when not found)
	struct SyscallList {
		struct Call {
			SyscallEntry Entry;
			std::string Path;
			uint32_t Line{ 0 }, Column{ 0 };
			bool Found{ false };
			std::string Parameters;     // from its SYSCALL_DEFINEn
		};
		std::string Table;
		std::vector<Call> Calls;
		size_t Found{ 0 };
		bool Indexed{ false };
		std::wstring Status;
	};
	std::optional<SyscallList> LoadSyscalls(std::string table = {});
	std::vector<std::string> SyscallTables();
	std::vector<CSyscallsPage::Row> SyscallRows(SyscallList const& list);
	// tabs of lists (system calls, a struct's layout): not files, so ViewAt and DiffAt say null for them
	std::unordered_set<CSyscallsPage*> m_SyscallPages;
	std::unordered_set<CLayoutPage*> m_LayoutPages;
	// flow and call graphs (GraphPage.h); a call graph's background requests (callers) by request, numbered apart from
	// the call tree's
	std::unordered_set<CGraphPage*> m_GraphPages;
	std::map<UINT_PTR, CGraphPage*> m_GraphRequests;
	UINT_PTR m_NextGraphRequest{ UINT_PTR(1) << 40 };
	LRESULT OnFlowGraph(WORD, WORD, HWND, BOOL&);
	LRESULT OnCallGraph(WORD, WORD, HWND, BOOL&);
	// the function the caret's word names (with a body, for a flow graph), else the one the caret is in
	std::optional<DefinitionLocation> GraphFunctionAtCaret(bool flow);
	std::optional<DefinitionLocation> FunctionDefinition(std::string const& name, std::string const& path, uint32_t line);
	void ShowFlowGraph(DefinitionLocation const& function);
	void ShowCallGraph(CCallTreeView::Node root);
	void ShowGraphMenu(CGraphPage* page, int node, POINT screen);
	std::unordered_set<void*> m_ListPages;
	bool IsViewData(void* data) const {
		return !m_DiffPages.contains(data) && !m_ListPages.contains(data);
	}
	bool ShowListPage(void* page);
	std::optional<std::pair<std::string, StructLayout>> LayoutAtCaret(char const* command);
	LRESULT OnShowLayout(WORD, WORD, HWND, BOOL&);
	LRESULT OnIoctlsTab(WORD, WORD, HWND, BOOL&);
	// an ioctl command's definition in a user-space header: Line is the #define's, Text its lines joined (a
	// definition continued with \ is read whole)
	struct IoctlDefinition {
		IoctlDefine Define;
		std::string Path;
		uint32_t Line{ 0 };
		std::string Text;
	};
	// every _IO/_IOR/_IOW/_IOWR (and DRM_IO*) command in the user-space headers (IsUapiHeader); for both lists
	std::vector<IoctlDefinition> CollectIoctls();
	std::unordered_set<CIoctlsPage*> m_IoctlPages;
	void DecodeIoctl(CIoctlsPage::Row& row);
	// an ioctl command's handlers: the switch cases and comparisons on it, the tables naming it, and where the
	// functions with the cases are installed (.unlocked_ioctl = f) or called from; on m_SearchThread
	void FindIoctlHandlers(std::string const& name);
	bool IsUapiHeader(std::string const& path) const;
	// the call hierarchy of the function at the caret (or the one it's in); false if there's none
	bool ShowCallHierarchyAtCaret(bool beep);
	void OnBottomPageShown(int page);
	LRESULT OnIoctls(WORD, WORD, HWND, BOOL&);
	std::unique_ptr<MemberResolver> m_Resolver;
	void SaveSession();
	void RestoreSession();
	// a session's tab, its text read when it's first shown; loading a deferred one
	CSourceView* AddDeferredTab(std::string const& path, int line, int firstVisible);
	void EnsureLoaded(CSourceView* view);
	bool m_Restoring{ false };
	LRESULT OnTreeItemExpanding(int, LPNMHDR, BOOL&);
	LRESULT OnTreeOpen(int, LPNMHDR, BOOL&);
	LRESULT OnPageActivated(int, LPNMHDR, BOOL&);
	LRESULT OnVersionChanged(WORD, WORD, HWND, BOOL&);
	LRESULT OnArchChanged(WORD, WORD, HWND, BOOL&);
	LRESULT OnOpenSource(WORD, WORD, HWND, BOOL&);
	LRESULT OnExit(WORD, WORD, HWND, BOOL&);
	LRESULT OnGoBack(WORD, WORD, HWND, BOOL&);
	LRESULT OnGoForward(WORD, WORD, HWND, BOOL&);
	LRESULT OnGoToDefinition(WORD, WORD, HWND, BOOL&);
	LRESULT OnLocateInTree(WORD, WORD, HWND, BOOL&);
	LRESULT OnIndexStart(WORD, WORD, HWND, BOOL&);
	LRESULT OnIndexCancel(WORD, WORD, HWND, BOOL&);
	LRESULT OnToggleDarkMode(WORD, WORD, HWND, BOOL&);
	LRESULT OnViewStatusBar(WORD, WORD, HWND, BOOL&);
	LRESULT OnCloseTab(WORD, WORD, HWND, BOOL&);
	LRESULT OnCloseAllTabs(WORD, WORD, HWND, BOOL&);
	LRESULT OnAbout(WORD, WORD, HWND, BOOL&);

	bool OpenSourceLocation(std::wstring const& path, std::string const& preferredVersion);
	bool SwitchVersion(std::string const& version);
	void StartIndexing();
	void StopIndexing();
	void UpdateTitle();
	void UpdateStatusParts();
	void FillArchitectures();

	// searches
	// passes: more files searched with other options after the first (Find References' documents and Kconfig uses)
	void StartSearch(std::wstring title, std::vector<SourceFile> files, SearchOptions const& options,
		CResultsView::Classifier classify = {}, std::vector<std::pair<std::vector<SourceFile>, SearchOptions>> passes = {});
	void StopSearch();
	void ShowResults(bool show);
	std::vector<SourceFile> const& AllFiles();     // the version's, by path (cached)

	// quick open
	void CreatePalette();
	void ShowPalette(PCWSTR prefix);
	void QuerySymbols(std::wstring const& text, bool substrings);
	static void CALLBACK GetFileItem(void* context, NMCMDPGETITEM* item);
	static void CALLBACK GetSymbolItem(void* context, NMCMDPGETITEM* item);
	static void CALLBACK GetFileSymbolItem(void* context, NMCMDPGETITEM* item);
	static void CALLBACK GetLineItem(void* context, NMCMDPGETITEM* item);

	void CreateTabImages();
	void SetMenuIcons();
	CSourceView* ActiveView() const;
	// the active view when it's a file's (not a macro's expansion): history, blame, bookmarks
	CSourceView* FileView() const;
	// Go > Expand Macro: the macro at the caret (or the selection) expanded through the index, in a C view of its own
	// (its path "<expansion N>/NAME.h": not a file, so not in the session, closed by a version switch)
	LRESULT OnExpandMacro(WORD, WORD, HWND, BOOL&);
	// an expansion tab's text (expansion: what ExpandMacros found; no macros: a note); indexedOnly: not with a
	// version that isn't indexed yet (a note that it's expanded again when it is)
	std::string ExpansionText(std::string const& source, std::string const& from, MemberResolver::MacroExpansion& expansion,
		bool indexedOnly);
	// the expansion tabs again, with the current version's index (a version switch, its indexing done)
	void ReExpandMacros();
	int m_Expansions{ 0 };
	int FindTab(std::string_view path) const;
	CSourceView* OpenFile(std::string const& path);
	void PushHistory();
	std::optional<Location> CurrentLocation() const;
	void GoToLocation(Location const& location);

	void LoadSettings();
	void SaveSettings() const;

	std::unique_ptr<ISourceProvider> m_Source;
	std::vector<SourceFile> m_AllFiles;
	std::vector<std::wstring> m_AllFileNames;     // the paths, for the palette
	std::string m_AllFilesVersion;
	bool m_HaveAllFiles{ false };

	std::jthread m_SearchThread;
	UINT_PTR m_SearchGeneration{ 0 };
	bool m_Searching{ false };
	bool m_ResultsPlaced{ false };
	SearchOptions m_FindOptions;
	std::wstring m_FindFiles;
	std::vector<std::wstring> m_FindTextHistory, m_FindFilesHistory;

	CCommandPalettePopup m_Palette;
	int m_FilesProvider{ 0 }, m_SymbolsProvider{ 0 }, m_FileSymbolsProvider{ 0 }, m_LineProvider{ 0 };
	std::vector<PaletteItem> m_SymbolItems, m_FileSymbolItems, m_LineItems;
	std::wstring m_SymbolQuery;
	std::wstring m_PaletteRecent;
	SymbolDb m_Db;
	std::filesystem::path m_DbPath;
	std::jthread m_IndexThread;
	bool m_Indexing{ false };

	std::vector<Location> m_Back, m_Forward;
	std::string m_PreferredArch{ "x86" };
	std::wstring m_LastLocation;
	std::string m_LastVersion;
	std::wstring m_StartLocation;
	std::string m_StartFile;
	int m_StartLine{ 0 };

	CCustomSplitterWindow m_Splitter;
	CFileTree m_FileTree;
	CCustomHorSplitterWindow m_LeftSplitter;    // the file tree over the outline
	COutlineView m_Outline;
	bool m_OutlinePlaced{ false };
	std::wstring m_ConfigPath;
	std::wstring m_ConfigLocation;              // the tree it was loaded for
	std::optional<KernelConfig> m_Config;
	std::wstring m_SessionLocation, m_Session;   // the tabs last open (path\tline\tfirst visible, one per line)
	int m_SessionActive{ -1 };
	std::deque<std::pair<std::string, std::string>> m_FileCache;   // version|path, text
	CCustomHorSplitterWindow m_EditorSplitter;
	CNativeCustomTabView m_Tabs;
	CNativeCustomTabView m_SideTabs;                   // the second group, right of the first (hidden until split)
	CCustomSplitterWindow m_GroupSplitter;
	int m_Group{ 0 };                                  // the active group: 0 or 1
	// the tree comparison the results show (activating a file opens its diff)
	struct TreeDiffState {
		std::string Older, Newer;
		std::unordered_map<std::string, std::string> OldPaths;     // renamed files: new path -> old
		std::unordered_map<std::string, std::wstring> Kinds;       // path -> added, changed, removed, renamed
	};
	std::optional<TreeDiffState> m_TreeDiff;
	bool m_CompareTree{ false };                       // the palette's versions are for a tree comparison
	std::string m_CompareFolder;
	std::jthread m_TreeDiffJob;
	UINT_PTR m_TreeDiffGeneration{ 0 };
	CBottomPane m_BottomPane;
	CResultsView m_Results;
	CCallTreeView m_CallTree;
	std::map<UINT_PTR, std::jthread> m_CallerJobs;
	CHistoryView m_History;
	std::jthread m_HistoryJob;
	UINT_PTR m_HistoryGeneration{ 0 };
	std::unordered_set<void*> m_DiffPages;
	std::unordered_set<std::string> m_BlamePending;      // version|path
	CFont m_CodeFont;                                    // the code font, for the diff tabs
	int m_VersionsProvider{ 0 };
	std::vector<std::wstring> m_VersionItems;          // the palette's ~ list: the versions to compare with
	std::string m_CompareFile;
	std::shared_ptr<CloneState> m_Clone;               // while a clone runs
	std::jthread m_CloneThread;
	CImageList m_PaletteImages;
	bool m_OutlinePending{ false };                           // UpdateOutline asked for it: rebuilt when idle
	std::pair<void const*, void const*> m_OutlineShown{};    // the view and the definitions the outline shows
	std::vector<std::wstring> m_Recent;                         // repositories and folders opened, the last first
	// this tree's: path -> 0-based line -> its text (trimmed), which another version's file is searched for
	std::map<std::string, std::map<uint32_t, std::string>> m_Bookmarks;
	CToolPanel m_ToolPanel;
	CToolBarCtrl m_ToolBar;
	DWORD m_ToolBarButtonSize{ 0 };     // at m_ToolBarDpi (LOWORD the width)
	int m_ToolBarDpi{ 0 };
	std::vector<HBITMAP> m_MenuBitmaps;
	std::unordered_map<UINT, HBITMAP> m_CommandBitmaps;     // by command: the menus' icons, for the editor's menu too
	CFont m_UIFont;
	std::wstring m_UIFontFace;      // empty: the system's message font
	int m_UIFontSize{ 0 };          // tenths of a point
};
