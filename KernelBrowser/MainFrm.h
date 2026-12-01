#pragma once

#include <NativeCustomTabView.h>
#include <CustomSplitterWindow.h>
#include <SourceProvider.h>
#include <SymbolDb.h>
#include <Indexer.h>
#include "Interfaces.h"
#include "FileTree.h"
#include "ToolPanel.h"
#include "resource.h"

class CSourceView;

class CMainFrame :
	public CFrameWindowImpl<CMainFrame>,
	public CAutoUpdateUI<CMainFrame>,
	public CMessageFilter,
	public CIdleHandler,
	public IMainFrame {
public:
	DECLARE_FRAME_WND_CLASS(nullptr, IDR_MAINFRAME)

	// from the command line: a repository or folder to open, and a file[:line] in it
	void SetStartup(std::wstring location, std::string file, int line);

	BOOL PreTranslateMessage(MSG* pMsg) override;
	BOOL OnIdle() override;

	// IMainFrame
	bool HasDefinition(std::string_view word) override;
	void GoToDefinition(CSourceView* view, std::string const& word, LookupHint hint) override;
	void OpenInclude(CSourceView* view, std::string const& include, bool system) override;
	void SetStatusText(int pane, PCWSTR text) override;

	BEGIN_MSG_MAP(CMainFrame)
		MESSAGE_HANDLER(WM_CREATE, OnCreate)
		MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_INDEX_PROGRESS, OnIndexProgress)
		MESSAGE_HANDLER(WM_INDEX_DONE, OnIndexDone)
		MESSAGE_HANDLER(WM_OPEN_LAST, OnOpenLast)
		NOTIFY_HANDLER(IDC_FILE_TREE, TVN_ITEMEXPANDING, OnTreeItemExpanding)
		NOTIFY_HANDLER(IDC_FILE_TREE, NM_DBLCLK, OnTreeOpen)
		NOTIFY_HANDLER(IDC_FILE_TREE, NM_RETURN, OnTreeOpen)
		NOTIFY_CODE_HANDLER(TBVN_PAGEACTIVATED, OnPageActivated)
		COMMAND_HANDLER(IDC_VERSION_COMBO, CBN_SELCHANGE, OnVersionChanged)
		COMMAND_HANDLER(IDC_ARCH_COMBO, CBN_SELCHANGE, OnArchChanged)
		COMMAND_ID_HANDLER(ID_FILE_OPEN_SOURCE, OnOpenSource)
		COMMAND_ID_HANDLER(ID_APP_EXIT, OnExit)
		COMMAND_ID_HANDLER(ID_GO_BACK, OnGoBack)
		COMMAND_ID_HANDLER(ID_GO_FORWARD, OnGoForward)
		COMMAND_ID_HANDLER(ID_GO_DEFINITION, OnGoToDefinition)
		COMMAND_ID_HANDLER(ID_GO_LOCATE_IN_TREE, OnLocateInTree)
		COMMAND_ID_HANDLER(ID_INDEX_START, OnIndexStart)
		COMMAND_ID_HANDLER(ID_INDEX_CANCEL, OnIndexCancel)
		COMMAND_ID_HANDLER(ID_VIEW_DARKMODE, OnToggleDarkMode)
		COMMAND_ID_HANDLER(ID_VIEW_STATUS_BAR, OnViewStatusBar)
		COMMAND_ID_HANDLER(ID_WINDOW_CLOSE_TAB, OnCloseTab)
		COMMAND_ID_HANDLER(ID_WINDOW_CLOSE_ALL_TABS, OnCloseAllTabs)
		COMMAND_ID_HANDLER(ID_APP_ABOUT, OnAbout)
		CHAIN_MSG_MAP(CAutoUpdateUI<CMainFrame>)
		CHAIN_MSG_MAP(CFrameWindowImpl<CMainFrame>)
	END_MSG_MAP()

private:
	static constexpr UINT IDC_FILE_TREE = 0x500;
	static constexpr UINT WM_OPEN_LAST = WM_APP + 10;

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

	CSourceView* ActiveView() const;
	int FindTab(std::string_view path) const;
	CSourceView* OpenFile(std::string const& path);
	void NavigateTo(std::string const& path, int line, int column, int length);
	void PushHistory();
	std::optional<Location> CurrentLocation() const;
	void GoToLocation(Location const& location);

	void LoadSettings();
	void SaveSettings() const;

	std::unique_ptr<ISourceProvider> m_Source;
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
	CNativeCustomTabView m_Tabs;
	CToolPanel m_ToolPanel;
	CFont m_UIFont;
};
