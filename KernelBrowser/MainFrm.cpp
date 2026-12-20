#include "pch.h"
#include <Kconfig.h>
#include <Syscalls.h>
#include "MainFrm.h"
#include "SourceView.h"
#include "AboutDlg.h"
#include "FindInFilesDlg.h"
#include <CodeText.h>
#include <CParser.h>
#include <CallHierarchy.h>
#include <MemberUses.h>
#include <FlowGraph.h>
#include <KernelConfig.h>
#include <set>
#include <fstream>
#include <sstream>
#include <ctime>
#include "Utf8.h"
#include <WTLHelper.h>
#include <ToolbarHelper.h>

namespace {
	constexpr wchar_t SettingsKey[] = L"Software\\KernelBrowser";

	std::wstring FileName(std::string_view path) {
		auto slash = path.find_last_of('/');
		return ToWide(slash == std::string_view::npos ? path : path.substr(slash + 1));
	}

	std::string_view Directory(std::string_view path) {
		auto slash = path.find_last_of('/');
		return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
	}

	// a/b/../c -> a/c; ./x -> x
	std::string NormalizePath(std::string_view path) {
		std::vector<std::string_view> parts;
		size_t start = 0;
		while (start <= path.size()) {
			auto slash = path.find('/', start);
			auto part = path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
			if (part == "..") {
				if (!parts.empty())
					parts.pop_back();
			}
			else if (!part.empty() && part != ".")
				parts.push_back(part);
			if (slash == std::string_view::npos)
				break;
			start = slash + 1;
		}
		std::string result;
		for (auto part : parts) {
			if (!result.empty())
				result += '/';
			result += part;
		}
		return result;
	}

	// the tabs' icons, in the order CreateTabImages adds them
	enum TabImage { TabImageC, TabImageH, TabImageCpp, TabImageText, TabImageScript, TabImageXml, TabImageBinary, TabImageDocument,
		TabImageAsm };
	constexpr int TabImageIcons[] = { IDI_FILE_C, IDI_FILE_H, IDI_FILE_CPP, IDI_FILE_TEXT, IDI_FILE_SCRIPT, IDI_FILE_XML, IDI_FILE_BINARY, IDI_FILE_HELP,
		IDI_FILE_ASM };

	// the commands' icons: in the menus, the palette (and the tool bar's, ToolBarButtons)
	constexpr std::pair<UINT, int> CommandIcons[] = {
		{ ID_FILE_OPEN_SOURCE, IDI_OPEN }, { ID_FILE_CLONE, IDI_CLONE }, { ID_GO_BACK, IDI_BACK }, { ID_GO_FORWARD, IDI_FORWARD },
		{ ID_GO_DEFINITION, IDI_GOTO }, { ID_GO_REFERENCES, IDI_REFERENCE }, { ID_SEARCH_IN_FILES, IDI_FIND }, { ID_SEARCH_FIND, IDI_FIND },
		{ ID_EDIT_COPY, IDI_COPY }, { ID_SEARCH_EXPORT, IDI_EXPORT }, { ID_HISTORY_FILE, IDI_HISTORY }, { ID_APP_ABOUT, IDI_FILE_HELP },
		{ ID_GO_HEADER_SOURCE, IDI_HEADER_SOURCE },
		{ ID_GO_FLOW_GRAPH, IDI_FLOW_GRAPH },
	};

	int TabImageFor(std::string_view path) {
		auto slash = path.find_last_of('/');
		auto name = slash == std::string_view::npos ? path : path.substr(slash + 1);
		auto dot = name.find_last_of('.');
		auto ext = dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
		auto any = [&](std::initializer_list<std::string_view> list) { return std::ranges::find(list, ext) != list.end(); };
		if (ext == "c")
			return TabImageC;
		if (ext == "h")
			return TabImageH;
		if (any({ "cpp", "cc", "cxx", "hpp", "hh", "hxx" }))
			return TabImageCpp;
		if (any({ "S", "s", "asm" }))
			return TabImageAsm;
		if (any({ "sh", "bash", "py", "pl", "pm", "awk", "sed", "tc", "bpf", "rb", "lua" }))
			return TabImageScript;
		// markup and structured data: device trees, bindings, XML, JSON
		if (any({ "dts", "dtsi", "dtso", "xml", "yaml", "yml", "json", "html", "htm", "svg", "xsl" }))
			return TabImageXml;
		if (any({ "bin", "fw", "o", "ko", "a", "so", "gz", "xz", "bz2", "zst", "lz4", "tar", "zip", "png", "jpg",
			"jpeg", "gif", "bmp", "ico", "pdf", "ttf", "der", "cer", "wav", "ogg" }))
			return TabImageBinary;
		if (ext == "rst")
			return TabImageDocument;
		return TabImageText;   // Makefiles, Kconfig, .txt...
	}

	std::wstring FormatCount(size_t n) {
		if (n >= 1'000'000)
			return std::format(L"{:.1f}M", n / 1e6);
		if (n >= 10'000)
			return std::format(L"{}K", n / 1000);
		return std::to_wstring(n);
	}
}

BOOL CMainFrame::PreTranslateMessage(MSG* pMsg) {
	// the palette's keys are its own (Ctrl+W is no "close tab" while typing there)
	if (m_Palette.IsWindow() && (pMsg->hwnd == m_Palette || m_Palette.IsChild(pMsg->hwnd)))
		return FALSE;
	if (CFrameWindowImpl<CMainFrame>::PreTranslateMessage(pMsg))
		return TRUE;
	return Tabs().PreTranslateMessage(pMsg);
}

BOOL CMainFrame::OnIdle() {
	if (m_Results.Generation() != m_ResultMarks) {
		m_ResultMarks = m_Results.Generation();
		UpdateResultMarks();
	}
	if (m_OutlinePending)
		RefreshOutline();
	auto view = ActiveView();
	UIEnable(ID_GO_BACK, !m_Back.empty());
	UIEnable(ID_GO_FORWARD, !m_Forward.empty());
	UIEnable(ID_GO_DEFINITION, view != nullptr);
	UIEnable(ID_GO_LOCATE_IN_TREE, view != nullptr);
	UIEnable(ID_GO_REFERENCES, view != nullptr);
	UIEnable(ID_GO_FILE_SYMBOL, view != nullptr);
	UIEnable(ID_GO_LINE, view != nullptr);
	UIEnable(ID_GO_FILE, m_Source != nullptr);
	UIEnable(ID_GO_SYMBOL, m_Source != nullptr);
	UIEnable(ID_SEARCH_IN_FILES, m_Source != nullptr);
	UIEnable(ID_SEARCH_NEXT_RESULT, m_Results.Count() > 0);
	UIEnable(ID_SEARCH_PREV_RESULT, m_Results.Count() > 0);
	UIEnable(ID_SEARCH_CANCEL, m_Searching);
	UISetCheck(ID_VIEW_RESULTS, m_EditorSplitter.GetSinglePaneMode() == SPLIT_PANE_NONE);
	UIEnable(ID_INDEX_START, m_Source != nullptr && !m_Indexing);
	UIEnable(ID_INDEX_CANCEL, m_Indexing);
	UIEnable(ID_WINDOW_CLOSE_TAB, view != nullptr);
	UIEnable(ID_WINDOW_CLOSE_ALL_TABS, view != nullptr);
	UIEnable(ID_WINDOW_CLOSE_OTHERS, Tabs().GetPageCount() > 1);
	UISetCheck(ID_VIEW_DARKMODE, WTLHelper::IsDarkMode());
	UISetCheck(ID_VIEW_STATUS_BAR, ::IsWindowVisible(m_hWndStatusBar));
	UIEnable(ID_SEARCH_FIND, view != nullptr || FilterPageActive());
	UIEnable(ID_GO_QUICK_INFO, view != nullptr);
	UIEnable(ID_GO_CALL_HIERARCHY, view != nullptr);
	UIEnable(ID_GO_CALL_GRAPH, view != nullptr);
	UIEnable(ID_GO_FLOW_GRAPH, view != nullptr);
	// (a macro's expansion isn't a file: no history, blame or bookmarks)
	bool file = view != nullptr && !CSourceView::IsVirtualPath(view->Path());
	UIEnable(ID_HISTORY_COMPARE, file && HasHistory());
	UIEnable(ID_HISTORY_FILE, file && HasHistory());
	UIEnable(ID_HISTORY_BLAME, file && HasHistory());
	UISetCheck(ID_HISTORY_BLAME, view != nullptr && view->HasBlame());
	UIEnable(ID_EDIT_COPY_PATH, view != nullptr);
	UIEnable(ID_EDIT_COPY_LOCATION, view != nullptr);
	UIEnable(ID_SEARCH_EXPORT, m_Results.Count() > 0);
	UIEnable(ID_FILE_CLONE, m_Clone == nullptr);
	UIEnable(ID_GO_HEADER_SOURCE, file);
	UIEnable(ID_HISTORY_COMPARE_TREE, HasHistory());
	UIEnable(ID_HISTORY_FUNCTION, file && HasHistory());
	UIEnable(ID_HISTORY_LINE_CHANGE, file && HasHistory());
	UIEnable(ID_GO_EXPAND_MACRO, view != nullptr && m_Db.IsOpen());
	UIEnable(ID_GO_TYPE_HIERARCHY, view != nullptr);
	UIEnable(ID_EDIT_COPY_LAYOUT, view != nullptr);
	UIEnable(ID_GO_SYSCALLS, m_Source != nullptr);
	UIEnable(ID_GO_SYSCALLS_TAB, m_Source != nullptr);
	UIEnable(ID_GO_LAYOUT, view != nullptr);
	UIEnable(ID_GO_COMPARE_LAYOUT, view != nullptr);
	UIEnable(ID_GO_PADDING, m_Source != nullptr);
	UIEnable(ID_SEARCH_IOCTLS, m_Source != nullptr);
	UIEnable(ID_SEARCH_IOCTLS_TAB, m_Source != nullptr);
	UISetCheck(ID_WINDOW_SPLIT_EDITOR, SideVisible());
	UIEnable(ID_WINDOW_OTHER_GROUP, SideVisible());
	UIEnable(ID_WINDOW_MOVE_TO_GROUP, view != nullptr);
	if (SideVisible()) {
		if (m_SideTabs.GetPageCount() == 0)
			ShowSide(false);
		// the group with the focus is the active one (not a hidden page's: a tab view can leave the focus there)
		else if (auto focus = ::GetFocus(); focus && ::IsWindowVisible(focus) && m_SideTabs.IsChild(focus))
			SetGroup(1);
		else if (focus && ::IsWindowVisible(focus) && m_Tabs.IsChild(focus))
			SetGroup(0);
	}
	UIEnable(ID_BOOKMARK_TOGGLE, file);
	UIEnable(ID_BOOKMARK_NEXT, !m_Bookmarks.empty());
	UIEnable(ID_BOOKMARK_PREV, !m_Bookmarks.empty());
	UIEnable(ID_BOOKMARK_LIST, !m_Bookmarks.empty());
	UIEnable(ID_BOOKMARK_CLEAR, !m_Bookmarks.empty());
	UIEnable(ID_FILE_CANCEL_CLONE, m_Clone != nullptr);
	UIEnable(ID_SEARCH_FIND_NEXT, view != nullptr);
	UIEnable(ID_SEARCH_FIND_PREV, view != nullptr);
	UIEnable(ID_VIEW_CLEAR_CONFIG, m_Config.has_value());
	UISetCheck(ID_VIEW_OUTLINE, m_LeftSplitter.GetSinglePaneMode() == SPLIT_PANE_NONE);
	for (auto [command, columns] : TabWidths)
		UISetCheck(command, CSourceView::TabWidth() == columns);
	UIUpdateToolBar();
	return FALSE;
}

LRESULT CMainFrame::OnCreate(UINT, WPARAM, LPARAM, BOOL&) {
	LoadSettings();

	auto uiFont = UIFontSpec();
	m_UIFont.CreateFontIndirect(&uiFont);
	auto scale = [&](int value) { return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96); };

	// the tool bar, then the version and architecture pickers, in a rebar
	CreateSimpleReBar(ATL_SIMPLE_REBAR_NOBORDER_STYLE);
	m_ToolBar = ToolbarHelper::CreateAndInitToolBar(m_hWndToolBar, ToolBarButtons, _countof(ToolBarButtons), ToolBarImageSize);
	// its buttons' size at this DPI: another DPI's is scaled from it (the tool bar grows its buttons, but never shrinks them)
	m_ToolBarButtonSize = m_ToolBar.GetButtonSize();
	m_ToolBarDpi = static_cast<int>(::GetDpiForWindow(m_hWnd));
	AddSimpleReBarBand(m_ToolBar, nullptr, FALSE, 0, FALSE);
	SizeToolBarBand();
	UIAddToolBar(m_ToolBar);
	m_ToolPanel.Create(m_hWndToolBar, m_hWnd, m_UIFont, IDC_VERSION_COMBO, IDC_ARCH_COMBO);
	AddSimpleReBarBand(m_ToolPanel, nullptr, FALSE, 0, TRUE);
	CReBarCtrl(m_hWndToolBar).LockBands(true);

	CreateSimpleStatusBar();
	UpdateStatusParts();

	m_hWndClient = m_Splitter.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_Splitter.SetSplitterExtendedStyle(SPLIT_FIXEDBARSIZE);   // the tree keeps its width
	// the file tree over the outline, on the left
	m_LeftSplitter.Create(m_Splitter, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_LeftSplitter.SetSplitterExtendedStyle(SPLIT_BOTTOMALIGNED);   // the outline keeps its height
	m_FileTree.Create(m_LeftSplitter, IDC_FILE_TREE);
	m_TreeHook.SubclassWindow(m_FileTree.Tree());
	m_Outline.Create(m_LeftSplitter, m_UIFont, [this](SymbolDef const& def, bool focusEditor) {
		if (auto view = ActiveView()) {
			auto length = def.Kind == SymbolKind::Config && def.Name.starts_with("CONFIG_") ? def.Name.size() - 7 : def.Name.size();
			auto column = def.Kind == SymbolKind::Heading ? 0u : def.Column;   // a heading's Column is its level
			if (focusEditor)
				PushHistory();
			view->GoTo(static_cast<int>(def.Line), static_cast<int>(column), static_cast<int>(length));
			if (focusEditor)
				view->SetFocus();
		}
		});
	m_Outline.Clear();
	m_LeftSplitter.SetSplitterPanes(m_FileTree.Tree(), m_Outline);
	// the editors over the search results (hidden until a search)
	m_EditorSplitter.Create(m_Splitter, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_EditorSplitter.SetSplitterExtendedStyle(SPLIT_BOTTOMALIGNED);   // the results keep their height
	// the tab groups: the second one hidden until the editor is split
	m_GroupSplitter.Create(m_EditorSplitter, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_Tabs.Create(m_GroupSplitter, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_SideTabs.Create(m_GroupSplitter, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_GroupSplitter.SetSplitterPanes(m_Tabs, m_SideTabs);
	m_GroupSplitter.SetSinglePaneMode(SPLIT_PANE_LEFT);
	CreateTabImages();
	// under the editors: the search results and the call hierarchy, as tabs
	m_BottomPane.Create(m_EditorSplitter, m_UIFont);
	m_Results.Create(m_BottomPane, m_UIFont, [this](SearchHit const& hit) {
		ToSideIfCtrl();
		if (m_TreeDiff) {
			auto old = m_TreeDiff->OldPaths.find(hit.Path);
			OpenDiff(hit.Path, m_TreeDiff->Older, m_TreeDiff->Newer, old == m_TreeDiff->OldPaths.end() ? std::string() : old->second);
			return;
		}
		NavigateTo(hit.Path, static_cast<int>(hit.Line), static_cast<int>(hit.Column), static_cast<int>(hit.Length));
		});
	m_CallTree.Create(m_BottomPane, m_UIFont, this);
	m_Results.OnContextMenu = [this](POINT pt) { ShowResultsMenu(pt); };
	m_CallTree.OnContextMenu = [this](POINT pt) { ShowCallTreeMenu(pt); };
	m_History.OnContextMenu = [this](POINT pt) { ShowHistoryMenu(pt); };
	m_BottomPane.AddPage(m_Results, L"Results");
	m_BottomPane.AddPage(m_CallTree, L"Call Hierarchy");
	m_History.Create(m_BottomPane, m_UIFont, [this](std::string const& path, FileChange const& change) {
		ToSideIfCtrl();
		// each side at its own path (a rename's older one)
		OpenDiff(change.Path.empty() ? path : change.Path, change.Previous, change.Version, change.PreviousPath);
		});
	m_History.OnActivateCommit = [this](CommitSummary const& commit) { OpenCommit(commit.Id); };
	m_BottomPane.AddPage(m_History, L"History");
	m_BottomPane.OnPageShown = [this](int page) { OnBottomPageShown(page); };
	m_EditorSplitter.SetSplitterPanes(m_GroupSplitter, m_BottomPane);
	m_EditorSplitter.SetSinglePaneMode(SPLIT_PANE_TOP);
	m_Splitter.SetSplitterPanes(m_LeftSplitter, m_EditorSplitter);
	UpdateLayout();
	CReBarCtrl(m_hWndToolBar).MinimizeBand(0);   // the spare width goes to the pickers' band, not the tool bar's
	m_Splitter.SetSplitterPos(scale(300));
	UpdateRecentMenu();
	CreatePalette();
	ApplyUIFont();
	UpdateCodeFontHandle();      // the file tree, tabs and status bar too, which have the system's fonts until now

	auto loop = _Module.GetMessageLoop();
	loop->AddMessageFilter(this);
	loop->AddIdleHandler(this);
	UIAddMenu(GetMenu());
	SetMenuIcons();

	UpdateTitle();
	if (!m_StartLocation.empty())
		m_LastLocation = m_StartLocation;
	if (!m_LastLocation.empty())
		PostMessage(WM_OPEN_LAST);
	else
		SetStatusText(StatusMessage, L"Open a kernel git repository or source folder (Ctrl+O)");
	return 0;
}

LRESULT CMainFrame::OnDestroy(UINT, WPARAM, LPARAM, BOOL& bHandled) {
	StopIndexing();
	StopSearch();
	StopCallers();
	StopSelectors();
	if (m_Clone) {
		// a clone isn't left running without the app: it's stopped (the folder stays, incomplete)
		m_Clone->Cancelled = true;
		if (auto process = m_Clone->Process.load())
			::TerminateProcess(process, 1);
		if (m_CloneThread.joinable())
			m_CloneThread.join();
	}
	SaveSession();
	for (auto bitmap : m_MenuBitmaps)
		::DeleteObject(bitmap);
	m_MenuBitmaps.clear();
	if (m_Palette.IsWindow())
		m_PaletteRecent = m_Palette.Palette().GetRecent().GetString();
	SaveSettings();
	auto loop = _Module.GetMessageLoop();
	loop->RemoveMessageFilter(this);
	loop->RemoveIdleHandler(this);
	bHandled = FALSE;
	return 1;
}

LRESULT CMainFrame::OnSize(UINT, WPARAM, LPARAM, BOOL& bHandled) {
	UpdateStatusParts();
	if (!m_OutlinePlaced && m_LeftSplitter.IsWindow()) {
		// the first real size: the outline gets the lower 45% of the left pane (then keeps its height)
		UpdateLayout();
		CRect rc;
		m_LeftSplitter.GetClientRect(&rc);
		if (rc.Height() > 100) {
			m_LeftSplitter.SetSplitterPos(rc.Height() * 55 / 100);
			m_OutlinePlaced = true;
		}
	}
	bHandled = FALSE;
	return 0;
}

void CMainFrame::UpdateStatusParts() {
	if (!m_hWndStatusBar)
		return;
	CRect rc;
	GetClientRect(&rc);
	auto scale = [&](int value) { return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96); };
	int parts[4];
	parts[3] = -1;
	parts[2] = rc.Width() - scale(130);
	parts[1] = parts[2] - scale(330);
	parts[0] = parts[1] - scale(140);
	CStatusBarCtrl(m_hWndStatusBar).SetParts(_countof(parts), parts);
}

void CMainFrame::SetStatusText(int pane, PCWSTR text) {
	CStatusBarCtrl(m_hWndStatusBar).SetText(pane, text);
}

void CMainFrame::UpdateTitle() {
	// "kernel/sched/core.c - Kernel Browser - C:/src/linux @ v6.12"
	std::wstring title;
	if (auto view = ActiveView())
		title = ToWide(view->Path()) + L" - ";
	else if (auto diff = DiffAt(Tabs().GetActivePage()))
		title = diff->Title() + L" - ";
	title += L"Kernel Browser";
	if (m_Source)
		title += std::format(L" - {} @ {}", ToWide(m_Source->Location()), ToWide(m_Source->Version()));
	SetWindowText(title.c_str());
}

void CMainFrame::SetStartup(std::wstring location, std::string file, int line) {
	m_StartLocation = std::move(location);
	m_StartFile = std::move(file);
	m_StartLine = line;
}

LRESULT CMainFrame::OnOpenLast(UINT, WPARAM, LPARAM, BOOL&) {
	if (!OpenSourceLocation(m_LastLocation, m_LastVersion))
		return 0;
	RestoreSession();
	if (!m_StartFile.empty())
		NavigateTo(m_StartFile, std::max(0, m_StartLine - 1), 0, 0);
	return 0;
}

LRESULT CMainFrame::OnOpenSource(WORD, WORD, HWND, BOOL&) {
	CShellFileOpenDialog dlg(nullptr, FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
	dlg.GetPtr()->SetTitle(L"Open a kernel git repository or source folder");
	WTLHelper::SuspendHook();
	auto ok = dlg.DoModal(m_hWnd) == IDOK;
	WTLHelper::ResumeHook();
	if (ok) {
		CString path;
		dlg.GetFilePath(path);
		OpenSourceLocation(path.GetString(), {});
	}
	return 0;
}

bool CMainFrame::OpenSourceLocation(std::wstring const& path, std::string const& preferredVersion) {
	CWaitCursor wait;
	auto source = OpenSource(std::filesystem::path(path));
	if (!source) {
		AtlMessageBox(m_hWnd, std::format(L"Cannot open {}", path).c_str(), IDR_MAINFRAME, MB_ICONERROR);
		return false;
	}

	StopIndexing();
	StopSearch();
	StopCallers();
	StopSelectors();
	m_Selectors.reset();
	m_CallTree.Clear();
	m_HaveAllFiles = false;
	m_Tabs.RemoveAllPages();
	ShowSide(false);
	m_Back.clear();
	m_Forward.clear();
	m_FileTree.Clear();
	m_Source = std::move(source);
	m_LastLocation = path;
	AddRecent(path);
	LoadBookmarks();

	// a .config belongs to its tree: the one chosen for this tree again, else one at its root (a configured build)
	if (m_ConfigLocation != path) {
		m_Config.reset();
		m_ConfigPath.clear();
		m_ConfigLocation.clear();
	}
	if (!m_ConfigPath.empty() && !m_Config && !LoadConfig(m_ConfigPath))
		m_ConfigPath.clear();
	if (!m_Config) {
		std::error_code ec;
		auto candidate = std::filesystem::path(path) / L".config";
		if (std::filesystem::is_regular_file(candidate, ec))
			LoadConfig(candidate.wstring());
	}

	m_DbPath = SymbolDb::DefaultPathFor(m_Source->Location());
	m_Resolver.reset();     // the old tree's (and its connection's)
	if (!m_Db.Open(m_DbPath))
		AtlMessageBox(m_hWnd, std::format(L"Cannot open the index {}", m_DbPath.wstring()).c_str(), IDR_MAINFRAME, MB_ICONWARNING);
	else
		m_Db.SetLocation(m_Source->Location());   // so the list of indexes can name it

	auto versions = m_Source->Versions();
	m_ToolPanel.Version.ResetContent();
	int selected = 0;
	for (int i = 0; i < static_cast<int>(versions.size()); i++) {
		m_ToolPanel.Version.AddString(ToWide(versions[i]).c_str());
		if (versions[i] == preferredVersion)
			selected = i;
	}
	if (versions.empty())
		return false;
	m_ToolPanel.Version.SetCurSel(selected);
	return SwitchVersion(versions[selected]);
}

LRESULT CMainFrame::OnVersionChanged(WORD, WORD, HWND, BOOL&) {
	auto index = m_ToolPanel.Version.GetCurSel();
	if (index >= 0 && m_Source) {
		CString text;
		m_ToolPanel.Version.GetLBText(index, text);
		SwitchVersion(ToUtf8(text.GetString()));
	}
	return 0;
}

bool CMainFrame::SwitchVersion(std::string const& version) {
	CWaitCursor wait;
	if (!m_Source->SetVersion(version)) {
		AtlMessageBox(m_hWnd, std::format(L"Cannot switch to {}", ToWide(version)).c_str(), IDR_MAINFRAME, MB_ICONERROR);
		return false;
	}
	StopIndexing();
	StopSearch();
	StopCallers();
	StopSelectors();
	m_CallTree.Clear();
	m_HaveAllFiles = false;
	m_LastVersion = version;
	m_Resolver.reset();     // another version's definitions
	m_FileTree.Load(m_Source.get());
	FillArchitectures();

	// the open files, as they are in this version
	for (auto tabs : { &m_Tabs, &m_SideTabs }) {
		for (int i = tabs->GetPageCount() - 1; i >= 0; i--) {
			auto data = tabs->GetPageData(i);
			if (!IsViewData(data))
				continue;   // a diff tab compares versions of its own (a list's isn't a file)
			auto view = static_cast<CSourceView*>(data);
			if (!view->IsLoaded())
				continue;   // read (in this version) when it's shown
			if (CSourceView::IsVirtualPath(view->Path()) && !view->Expanded.empty())
				continue;   // a macro's expansion: expanded again (ReExpandMacros)
			if (auto text = m_Source->ReadFile(view->Path())) {
				auto line = view->CurrentLine(), first = view->FirstVisibleLine();
				view->SetText(*text);
				ApplyConfig(view);
				ApplyBookmarks(view);   // where their lines are in this version
				view->RestorePosition(line, first);
			}
			else {
				tabs->RemovePage(i);
			}
		}
	}
	ReExpandMacros();
	UpdateOutline();
	// history entries may point to files this version doesn't have: they're skipped when reached

	UpdateTitle();
	SetStatusText(StatusVersion, ToWide(version).c_str());
	if (m_Db.IsOpen() && m_Db.IsVersionIndexed(version))
		SetStatusText(StatusIndex, L"Indexed");
	else {
		// not right away: the tabs the session reopens, and the first paint, go first
		SetStatusText(StatusIndex, L"Indexing soon...");
		SetTimer(TimerStartIndexing, 700);
	}
	SaveSettings();
	return true;
}

void CMainFrame::FillArchitectures() {
	// not redrawn for each one (the dark combo box repaints as each is added: a tenth of a second for them all)
	m_ToolPanel.Arch.SetRedraw(FALSE);
	m_ToolPanel.Arch.ResetContent();
	for (auto const& entry : m_Source->ListDirectory("arch"))
		if (entry.IsDirectory)
			m_ToolPanel.Arch.AddString(ToWide(entry.Name).c_str());
	auto index = m_ToolPanel.Arch.FindStringExact(-1, ToWide(m_PreferredArch).c_str());
	m_ToolPanel.Arch.SetCurSel(index >= 0 ? index : 0);
	m_ToolPanel.Arch.SetRedraw(TRUE);
	m_ToolPanel.Arch.Invalidate();
}

LRESULT CMainFrame::OnArchChanged(WORD, WORD, HWND, BOOL&) {
	auto index = m_ToolPanel.Arch.GetCurSel();
	if (index >= 0) {
		CString text;
		m_ToolPanel.Arch.GetLBText(index, text);
		m_PreferredArch = ToUtf8(text.GetString());
		m_Resolver.reset();     // ranks by the architecture
		SaveSettings();
	}
	return 0;
}

//
// Indexing
//

void CMainFrame::StartIndexing() {
	if (!m_Source || !m_Db.IsOpen())
		return;
	StopIndexing();
	m_Indexing = true;
	SetStatusText(StatusIndex, L"Indexing...");

	auto location = std::filesystem::path(std::u8string_view(reinterpret_cast<char8_t const*>(m_Source->Location().data()), m_Source->Location().size()));
	m_IndexThread = std::jthread([hWnd = m_hWnd, location, version = m_Source->Version(), db = m_DbPath](std::stop_token stop) {
		::SetThreadDescription(::GetCurrentThread(), L"Indexer");
		// in the background (a lower CPU priority): the UI comes first
		auto stats = Indexer::IndexVersion(location, version, db, stop, [&](size_t done, size_t total) {
			::PostMessage(hWnd, WM_INDEX_PROGRESS, done, total);
			}, 0, true);
		::PostMessage(hWnd, WM_INDEX_DONE, 0, reinterpret_cast<LPARAM>(new IndexStats(std::move(stats))));
		});
}

void CMainFrame::StopIndexing() {
	KillTimer(TimerStartIndexing);
	if (m_IndexThread.joinable()) {
		m_IndexThread.request_stop();
		m_IndexThread.join();
		m_IndexThread = {};
	}
	// the stopped thread's last message may still be queued: drop it
	MSG msg;
	while (::PeekMessage(&msg, m_hWnd, WM_INDEX_DONE, WM_INDEX_DONE, PM_REMOVE))
		delete reinterpret_cast<IndexStats*>(msg.lParam);
	if (m_Indexing) {
		m_Indexing = false;
		SetStatusText(StatusIndex, L"Indexing cancelled");
	}
}

LRESULT CMainFrame::OnIndexProgress(UINT, WPARAM done, LPARAM total, BOOL&) {
	if (m_Indexing && total)
		SetStatusText(StatusIndex, std::format(L"Indexing: {}% ({} of {} files)", done * 100 / total, done, total).c_str());
	return 0;
}

LRESULT CMainFrame::OnIndexDone(UINT, WPARAM, LPARAM lParam, BOOL&) {
	std::unique_ptr<IndexStats> stats(reinterpret_cast<IndexStats*>(lParam));
	m_Indexing = false;
	if (m_IndexThread.joinable())
		m_IndexThread.join();
	if (!stats->Error.empty())
		SetStatusText(StatusIndex, ToWide(stats->Error).c_str());
	else if (stats->Cancelled)
		SetStatusText(StatusIndex, L"Indexing cancelled");
	else {
		SetStatusText(StatusIndex, std::format(L"Indexed: {} files, {} definitions, {:.0f} s",
			FormatCount(stats->Files), FormatCount(stats->Definitions), stats->Seconds).c_str());
		ReExpandMacros();       // those waiting for this version's index
		// system call tabs opened before the index was ready have their rows at the table's lines
		if (m_Source) {
			auto key = m_Source->Version() + "|" + m_PreferredArch;
			for (auto page : m_SyscallPages)
				if (page->Key == key)
					page->Reload();
		}
	}
	return 0;
}

LRESULT CMainFrame::OnIndexStart(WORD, WORD, HWND, BOOL&) {
	StartIndexing();
	return 0;
}

LRESULT CMainFrame::OnIndexCancel(WORD, WORD, HWND, BOOL&) {
	StopIndexing();
	return 0;
}

//
// Files and navigation
//

void CMainFrame::SizeToolBarBand() {
	// exactly as wide as its buttons (no chevron), the pickers right after it
	SIZE size{};
	m_ToolBar.GetMaxSize(&size);
	REBARBANDINFOW band{ sizeof(band) };
	band.fMask = RBBIM_CHILDSIZE | RBBIM_SIZE | RBBIM_IDEALSIZE;
	CReBarCtrl rebar(m_hWndToolBar);
	rebar.GetBandInfo(0, &band);
	band.cxMinChild = band.cx = band.cxIdeal = size.cx;
	band.cyMinChild = size.cy;
	rebar.SetBandInfo(0, &band);
}

void CMainFrame::BuildPaletteCommands() {
	m_PaletteStale = false;
	// the palette's image list (small icons at the window's DPI) and each command's image in it; the palette keeps a
	// command's image when it reads the menus again
	if (!m_Palette.IsWindow())
		return;
	int size = ::GetSystemMetricsForDpi(SM_CXSMICON, ::GetDpiForWindow(m_hWnd));
	CImageList images;
	images.Create(size, size, ILC_COLOR32 | ILC_MASK, _countof(CommandIcons), 0);
	auto& palette = m_Palette.Palette();
	std::unordered_map<UINT, int> imageOf;
	for (auto [id, iconId] : CommandIcons) {
		HICON icon = nullptr;
		if (FAILED(::LoadIconWithScaleDown(_Module.GetResourceInstance(), MAKEINTRESOURCE(iconId), size, size, &icon)))
			continue;
		imageOf[id] = images.AddIcon(icon);
		::DestroyIcon(icon);
	}
	// the menus' commands, added as the app's own: a command read from a menu (AddFromMenu) can't have an image
	// set afterwards; their states are set as the palette opens (UpdatePaletteStates)
	palette.SetSelectedRow(-1);     // ClearCommands reads the selected result, which indexes the items it just cleared
	palette.ClearCommands();
	std::function<void(HMENU, std::wstring const&)> add = [&](HMENU menu, std::wstring const& category) {
		for (int i = 0, count = ::GetMenuItemCount(menu); i < count; i++) {
			wchar_t text[128]{};
			if (::GetMenuStringW(menu, i, text, _countof(text), MF_BYPOSITION) <= 0)
				continue;
			std::wstring name(text), shortcut;
			std::erase(name, L'&');
			if (auto tab = name.find(L'\t'); tab != std::wstring::npos) {
				shortcut = name.substr(tab + 1);
				name.resize(tab);
			}
			if (auto sub = ::GetSubMenu(menu, i)) {
				add(sub, category.empty() ? name : category + L" > " + name);
				continue;
			}
			auto id = ::GetMenuItemID(menu, i);
			if (id == 0 || id == static_cast<UINT>(-1))
				continue;
			auto it = imageOf.find(id);
			palette.AddCommand(id, name.c_str(), category.empty() ? nullptr : category.c_str(), shortcut.empty() ? nullptr : shortcut.c_str(),
				it == imageOf.end() ? -1 : it->second);
		}
	};
	add(GetMenu(), {});
	palette.SetImageList(images);
	if (m_PaletteImages)
		m_PaletteImages.Destroy();
	m_PaletteImages.Attach(images.Detach());
}

void CMainFrame::UpdatePaletteStates() {
	// enabled and checked as the menus show them (the UI map OnIdle keeps)
	auto& palette = m_Palette.Palette();
	for (auto const* entry = m_pUIMap; entry && entry->m_nID != (WORD)-1; entry++) {
		auto state = UIGetState(entry->m_nID);
		if (palette.GetCommandState(entry->m_nID) == static_cast<UINT>(-1))
			continue;
		palette.SetCommandState(entry->m_nID, ((state & UPDUI_DISABLED) ? CMDPIS_DISABLED : 0) | ((state & UPDUI_CHECKED) ? CMDPIS_CHECKED : 0));
	}
}

LRESULT CMainFrame::OnDpiChanged(UINT, WPARAM, LPARAM lParam, BOOL&) {
	// the suggested size and place, then every icon and font made for the old DPI
	auto rc = reinterpret_cast<RECT const*>(lParam);
	SetWindowPos(nullptr, rc, SWP_NOZORDER | SWP_NOACTIVATE);
	ToolbarHelper::UpdateToolBarImages(m_ToolBar, ToolBarButtons, _countof(ToolBarButtons), ToolBarImageSize);
	if (m_ToolBarButtonSize && m_ToolBarDpi) {
		auto dpi = static_cast<int>(::GetDpiForWindow(m_hWnd));
		m_ToolBar.SetButtonSize(::MulDiv(LOWORD(m_ToolBarButtonSize), dpi, m_ToolBarDpi), ::MulDiv(HIWORD(m_ToolBarButtonSize), dpi, m_ToolBarDpi));
		m_ToolBar.AutoSize();
	}
	SizeToolBarBand();
	SetMenuIcons();
	CreateTabImages();
	SetPaletteIcons();
	ApplyUIFont();
	UpdateCodeFontHandle();
	UpdateLayout();
	UpdateStatusParts();
	return 0;
}

//
// Clone: git (Git for Windows) in the background, its progress in the status bar
//

namespace {
	// git with arguments (command: the whole line, git's path quoted first), input written to it (on a thread of its
	// own, so a long output can't block it), its output (stdout and stderr) read; the exit code (-1: it didn't run)
	int RunGit(std::wstring command, std::string const& input, std::string& output) {
		SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
		HANDLE outRead = nullptr, outWrite = nullptr, inRead = nullptr, inWrite = nullptr;
		if (!::CreatePipe(&outRead, &outWrite, &sa, 0))
			return -1;
		if (!::CreatePipe(&inRead, &inWrite, &sa, 0)) {
			::CloseHandle(outRead);
			::CloseHandle(outWrite);
			return -1;
		}
		::SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
		::SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
		STARTUPINFOW si{ sizeof(si) };
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdOutput = si.hStdError = outWrite;
		si.hStdInput = inRead;
		PROCESS_INFORMATION pi{};
		auto ok = ::CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
		::CloseHandle(outWrite);
		::CloseHandle(inRead);
		if (!ok) {
			::CloseHandle(outRead);
			::CloseHandle(inWrite);
			return -1;
		}
		::CloseHandle(pi.hThread);
		std::thread writer([inWrite, &input] {
			for (size_t at = 0; at < input.size();) {
				DWORD written = 0;
				if (!::WriteFile(inWrite, input.data() + at, static_cast<DWORD>(std::min<size_t>(input.size() - at, 65536)), &written, nullptr))
					break;
				at += written;
			}
			::CloseHandle(inWrite);
			});
		char buffer[8192];
		DWORD bytes = 0;
		while (::ReadFile(outRead, buffer, sizeof(buffer), &bytes, nullptr) && bytes > 0)
			output.append(buffer, bytes);
		::CloseHandle(outRead);
		writer.join();
		::WaitForSingleObject(pi.hProcess, INFINITE);
		DWORD code = 1;
		::GetExitCodeProcess(pi.hProcess, &code);
		::CloseHandle(pi.hProcess);
		return static_cast<int>(code);
	}

	// The remote's tags whose commits a clone made without tags has (name -> commit). "" when done, else what failed.
	std::string PresentTags(std::wstring const& git, std::wstring const& url, std::wstring const& folder, std::map<std::string, std::string>& found) {
		std::string listing;
		if (RunGit(std::format(L"\"{}\" ls-remote --tags -- \"{}\"", git, url), {}, listing) != 0)
			return "git ls-remote failed: " + listing.substr(0, 300);
		// <id>\trefs/tags/<name>, and for an annotated tag <commit>\trefs/tags/<name>^{} too
		std::map<std::string, std::string> tags;
		for (size_t start = 0; start < listing.size();) {
			auto end = listing.find('\n', start);
			if (end == std::string::npos)
				end = listing.size();
			std::string_view l(listing.data() + start, end - start);
			start = end + 1;
			auto tab = l.find('\t');
			if (tab == std::string_view::npos || !l.substr(tab + 1).starts_with("refs/tags/"))
				continue;
			auto id = std::string(l.substr(0, tab));
			auto name = l.substr(tab + 11);
			while (!name.empty() && (name.back() == '\r' || name.back() == ' '))
				name.remove_suffix(1);
			if (name.ends_with("^{}"))
				tags[std::string(name.substr(0, name.size() - 3))] = id;
			else
				tags.try_emplace(std::string(name), id);
		}
		// which commits are here
		std::string ids, present;
		for (auto const& [name, id] : tags)
			ids += id + "\n";
		if (RunGit(std::format(L"\"{}\" -C \"{}\" cat-file --batch-check", git, folder), ids, present) != 0)
			return "git cat-file failed: " + present.substr(0, 300);
		std::unordered_set<std::string> here;
		for (size_t start = 0; start < present.size();) {
			auto end = present.find('\n', start);
			if (end == std::string::npos)
				end = present.size();
			std::string_view l(present.data() + start, end - start);
			start = end + 1;
			if (l.find(" commit ") != std::string_view::npos)
				here.emplace(l.substr(0, l.find(' ')));
		}
		for (auto const& [name, id] : tags)
			if (here.contains(id))
				found.emplace(name, id);
		return {};
	}

	// After a shallow clone made without tags (each old tag would bring its own history: a clone "since" would be
	// nearly a whole one): the remote's tags whose commits it has, made as tags here (to the commit: the versions
	// are these). "" when done, else what failed.
	std::string AddPresentTags(std::wstring const& git, std::wstring const& url, std::wstring const& folder, size_t& added) {
		added = 0;
		std::map<std::string, std::string> present;
		if (auto error = PresentTags(git, url, folder, present); !error.empty())
			return error;
		std::string updates;
		for (auto const& [name, id] : present) {
			updates += "create refs/tags/" + name + " " + id + "\n";
			added++;
		}
		std::string result;
		if (!updates.empty() && RunGit(std::format(L"\"{}\" -C \"{}\" update-ref --stdin", git, folder), updates, result) != 0)
			return "git update-ref failed: " + result.substr(0, 300);
		return {};
	}
}

LRESULT CMainFrame::OnClone(WORD, WORD, HWND, BOOL&) {
	if (m_Clone) {
		AtlMessageBox(m_hWnd, L"A clone is already running (File > Cancel Clone stops it).", IDR_MAINFRAME, MB_ICONINFORMATION);
		return 0;
	}
	wchar_t git[MAX_PATH]{};
	if (!::SearchPathW(nullptr, L"git.exe", nullptr, _countof(git), git, nullptr)) {
		for (auto candidate : { L"C:\\Program Files\\Git\\cmd\\git.exe", L"C:\\Program Files (x86)\\Git\\cmd\\git.exe" }) {
			if (::GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
				wcscpy_s(git, candidate);
				break;
			}
		}
	}
	if (!*git) {
		AtlMessageBox(m_hWnd, L"Cloning uses Git for Windows (git.exe), which isn't installed or on the PATH.\nhttps://git-scm.com/download/win",
			IDR_MAINFRAME, MB_ICONWARNING);
		return 0;
	}

	CCloneDlg dlg;
	// next to the tree that's open, or in the user's folder
	std::filesystem::path base = std::filesystem::path(m_LastLocation).parent_path();
	if (m_LastLocation.empty()) {
		wchar_t profile[MAX_PATH]{};
		::GetEnvironmentVariableW(L"USERPROFILE", profile, _countof(profile));
		base = *profile ? profile : L"C:\\";
	}
	dlg.Folder = (base / L"linux.git").wstring();
	dlg.Git = git;
	if (dlg.DoModal(m_hWnd) != IDOK)
		return 0;

	// git clone --progress [--bare] ... -- url folder. A shallow one is made without tags, which would each bring their
	// own history (nearly the whole repository), then gets the tags of the commits it has. Since a release: the
	// default branch's history after the release before it (--shallow-exclude), then the stable branches of that release
	// and later ones (linux-X.Y.y): the older stable series, each with its history since it branched (or with a
	// date, each with a whole tree of an old kernel at its boundary), would be most of it. Since a date: the default
	// branch's since it, then the stable branches of the releases it has and of the one before them (current at the date)
	auto date = std::format(L"{:04}-{:02}-{:02}", dlg.SinceDate.wYear, dlg.SinceDate.wMonth, dlg.SinceDate.wDay);
	auto command = std::format(L"\"{}\" clone --progress", git);
	if (dlg.Bare)
		command += L" --bare";
	if (dlg.Since && !dlg.ExcludeRelease.empty())
		command += std::format(L" --single-branch --no-tags --shallow-exclude={}", dlg.ExcludeRelease);
	else if (dlg.Since)
		command += std::format(L" --single-branch --no-tags --shallow-since={}", date);
	command += std::format(L" -- \"{}\" \"{}\"", dlg.Url, dlg.Folder);
	bool shallow = dlg.Since;

	auto state = std::make_shared<CloneState>();
	state->Folder = dlg.Folder;
	m_Clone = state;
	SetStatusText(StatusMessage, std::format(L"Cloning {} into {}...", dlg.Url, dlg.Folder).c_str());
	m_CloneThread = std::jthread([hWnd = m_hWnd, command, state, shallow, git = std::wstring(git), url = dlg.Url, folder = dlg.Folder,
		bare = dlg.Bare, since = dlg.Since ? dlg.SinceRelease : std::wstring(), exclude = dlg.Since ? dlg.ExcludeRelease : std::wstring(), date] {
		::SetThreadDescription(::GetCurrentThread(), L"Clone");
		::SetEnvironmentVariableW(L"GIT_TERMINAL_PROMPT", L"0");    // no password prompt nobody can answer
		std::string output;
		// a git command, in a job (Git for Windows' git.exe starts another git, and that one more: Cancel ends them all),
		// its progress posted; its exit code (-1: it didn't run)
		auto run = [&](std::wstring commandLine) -> int {
			SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
			HANDLE read = nullptr, write = nullptr;
			if (!::CreatePipe(&read, &write, &sa, 0)) {
				output += "Cannot create a pipe\n";
				return -1;
			}
			::SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
			auto job = ::CreateJobObjectW(nullptr, nullptr);
			JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
			limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
			if (job)
				::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
			STARTUPINFOW si{ sizeof(si) };
			si.dwFlags = STARTF_USESTDHANDLES;
			si.hStdOutput = si.hStdError = write;
			PROCESS_INFORMATION pi{};
			if (!::CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
				::CloseHandle(read);
				::CloseHandle(write);
				if (job)
					::CloseHandle(job);
				output += "Cannot run git\n";
				return -1;
			}
			if (job)
				::AssignProcessToJobObject(job, pi.hProcess);
			::ResumeThread(pi.hThread);
			::CloseHandle(write);
			::CloseHandle(pi.hThread);
			state->Job = job;
			state->Process = pi.hProcess;
			if (state->Cancelled && job)
				::TerminateJobObject(job, 1);
			// git writes progress lines ending in \r, messages in \n: the latest one shows
			std::string pending, last;
			char buffer[4096];
			DWORD bytes = 0;
			auto posted = std::chrono::steady_clock::now() - std::chrono::seconds(1);
			while (::ReadFile(read, buffer, sizeof(buffer), &bytes, nullptr) && bytes > 0) {
				pending.append(buffer, bytes);
				size_t at;
				while ((at = pending.find_first_of("\r\n")) != std::string::npos) {
					auto text = pending.substr(0, at);
					pending.erase(0, at + 1);
					if (text.empty())
						continue;
					last = text;
					if (output.size() < 8000)
						output += text + "\n";
				}
				auto now = std::chrono::steady_clock::now();
				if (!last.empty() && now - posted > std::chrono::milliseconds(250)) {
					posted = now;
					::PostMessage(hWnd, WM_CLONE_PROGRESS, 0, reinterpret_cast<LPARAM>(new std::wstring(ToWide(last))));
				}
			}
			::CloseHandle(read);
			::WaitForSingleObject(pi.hProcess, INFINITE);
			DWORD code = 1;
			::GetExitCodeProcess(pi.hProcess, &code);
			state->Process = nullptr;
			state->Job = nullptr;
			::CloseHandle(pi.hProcess);
			if (job)
				::CloseHandle(job);     // what's left of it ends
			return static_cast<int>(code);
		};
		auto code = run(command);
		// the stable branches: since a release, of it and the later ones (each with the history after the release before
		// it excluded); since a date, of the releases the clone has and the one before them (each since the date)
		if (code == 0 && shallow && !state->Cancelled) {
			std::string heads;
			RunGit(std::format(L"\"{}\" ls-remote --heads -- \"{}\"", git, url), {}, heads);
			// linux-X.Y.y and its vX.Y
			std::vector<std::pair<std::string, std::string>> stable;
			for (size_t at = heads.find("refs/heads/linux-"); at != std::string::npos; at = heads.find("refs/heads/linux-", at + 1)) {
				auto end = heads.find_first_of("\r\n", at);
				auto name = heads.substr(at + 11, end == std::string::npos ? std::string::npos : end - at - 11);
				if (name.ends_with(".y") && name.size() >= 9)
					stable.emplace_back(name, "v" + name.substr(6, name.size() - 8));
			}
			std::string from = ToUtf8(since);
			if (exclude.empty() && !stable.empty()) {
				// the oldest release here (none: the date is after the last one), and the stable branch before it
				std::map<std::string, std::string> present;
				PresentTags(git, url, folder, present);
				std::string oldest;
				for (auto const& [name, id] : present) {
					bool release = name.size() > 3 && name[0] == 'v' && std::ranges::count(name, '.') == 1 &&
						std::ranges::all_of(name.substr(1), [](char c) { return c == '.' || std::isdigit(static_cast<unsigned char>(c)); });
					if (release && (oldest.empty() || KernelVersionLess(name, oldest)))
						oldest = name;
				}
				for (auto const& [name, release] : stable)
					if ((oldest.empty() || KernelVersionLess(release, oldest)) && (from.empty() || KernelVersionLess(from, release)))
						from = release;
				if (from.empty())
					from = oldest;
			}
			std::wstring refspecs;
			size_t branches = 0;
			for (auto const& [name, release] : stable) {
				if (from.empty() || KernelVersionLess(release, from))
					continue;
				refspecs += std::format(L" +refs/heads/{0}:refs/{1}{0}", ToWide(name), bare ? L"heads/" : L"remotes/origin/");
				branches++;
			}
			if (branches && !state->Cancelled) {
				::PostMessage(hWnd, WM_CLONE_PROGRESS, 0, reinterpret_cast<LPARAM>(new std::wstring(
					std::format(L"Fetching the stable branches of {} and later ({})...", ToWide(from), branches))));
				auto limit = exclude.empty() ? L"--shallow-since=" + date : L"--shallow-exclude=" + exclude;
				code = run(std::format(L"\"{}\" -C \"{}\" fetch --progress --no-tags {} origin{}", git, folder, limit, refspecs));
			}
		}
		// a shallow one's tags: those of the commits it has
		if (code == 0 && shallow && !state->Cancelled) {
			::PostMessage(hWnd, WM_CLONE_PROGRESS, 0, reinterpret_cast<LPARAM>(new std::wstring(L"Adding the tags of the releases cloned...")));
			size_t added = 0;
			if (auto error = AddPresentTags(git, url, folder, added); !error.empty()) {
				code = 1;
				output += "\n" + error + "\n";
			}
			else
				output += std::format("{} tags added\n", added);
		}
		// the end of what it said, for a failure's message
		auto tail = output.size() > 1500 ? output.substr(output.size() - 1500) : output;
		::PostMessage(hWnd, WM_CLONE_DONE, static_cast<WPARAM>(code), reinterpret_cast<LPARAM>(new std::wstring(ToWide(tail))));
		});
	return 0;
}

LRESULT CMainFrame::OnCancelClone(WORD, WORD, HWND, BOOL&) {
	if (m_Clone) {
		m_Clone->Cancelled = true;
		// the job: git.exe and the gits it started
		if (auto job = m_Clone->Job.load())
			::TerminateJobObject(job, 1);
		else if (auto process = m_Clone->Process.load())
			::TerminateProcess(process, 1);
	}
	return 0;
}

LRESULT CMainFrame::OnCloneProgress(UINT, WPARAM, LPARAM lParam, BOOL&) {
	std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lParam));
	if (m_Clone)
		SetStatusText(StatusMessage, (L"Cloning: " + *text).c_str());
	return 0;
}

LRESULT CMainFrame::OnCloneDone(UINT, WPARAM code, LPARAM lParam, BOOL&) {
	std::unique_ptr<std::wstring> output(reinterpret_cast<std::wstring*>(lParam));
	auto state = std::move(m_Clone);
	if (m_CloneThread.joinable())
		m_CloneThread.join();
	if (!state)
		return 0;
	if (state->Cancelled) {
		SetStatusText(StatusMessage, std::format(L"Clone cancelled; {} is incomplete and can be deleted", state->Folder).c_str());
		return 0;
	}
	if (code != 0) {
		SetStatusText(StatusMessage, L"Clone failed");
		AtlMessageBox(m_hWnd, (L"git clone failed:\n\n" + *output).c_str(), IDR_MAINFRAME, MB_ICONERROR);
		return 0;
	}
	SetStatusText(StatusMessage, std::format(L"Cloned into {}", state->Folder).c_str());
	OpenSourceLocation(state->Folder, {});
	return 0;
}

void CMainFrame::SetMenuIcons() {
	// a 32-bit bitmap with alpha for each item with an icon (hbmpItem): drawn by the menu itself, in light and
	// dark mode, no owner drawing
	for (auto bitmap : m_MenuBitmaps)
		::DeleteObject(bitmap);
	m_MenuBitmaps.clear();

	int size = ::GetSystemMetricsForDpi(SM_CXSMICON, ::GetDpiForWindow(m_hWnd));
	std::unordered_map<UINT, HBITMAP> bitmaps;
	for (auto [id, iconId] : CommandIcons) {
		HICON icon = nullptr;
		if (FAILED(::LoadIconWithScaleDown(_Module.GetResourceInstance(), MAKEINTRESOURCE(iconId), size, size, &icon)))
			continue;
		BITMAPINFO bmi{};
		bmi.bmiHeader = { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB };
		void* bits = nullptr;
		auto bitmap = ::CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
		if (bitmap) {
			CDC dc;
			dc.CreateCompatibleDC();
			auto old = dc.SelectBitmap(bitmap);
			::DrawIconEx(dc, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);   // keeps the icon's alpha
			dc.SelectBitmap(old);
			bitmaps[id] = bitmap;
			m_MenuBitmaps.push_back(bitmap);
		}
		::DestroyIcon(icon);
	}

	m_CommandBitmaps = bitmaps;
	// every item with the command, in every submenu (Find All References is in two)
	std::function<void(HMENU)> apply = [&](HMENU menu) {
		for (int i = 0, count = ::GetMenuItemCount(menu); i < count; i++) {
			if (auto sub = ::GetSubMenu(menu, i)) {
				apply(sub);
				continue;
			}
			if (auto it = bitmaps.find(::GetMenuItemID(menu, i)); it != bitmaps.end()) {
				MENUITEMINFOW info{ sizeof(info) };
				info.fMask = MIIM_BITMAP;
				info.hbmpItem = it->second;
				::SetMenuItemInfoW(menu, i, TRUE, &info);
			}
		}
	};
	apply(GetMenu());
}

void CMainFrame::CreateTabImages() {
	// small icons at the tabs' DPI, scaled down from the icons' large images (crisp); the tab view destroys the list
	auto dpi = ::GetDpiForWindow(m_Tabs);
	int size = ::GetSystemMetricsForDpi(SM_CXSMICON, dpi);
	CImageList images;
	images.Create(size, size, ILC_COLOR32 | ILC_MASK, _countof(TabImageIcons), 0);
	for (auto id : TabImageIcons) {
		HICON icon = nullptr;
		::LoadIconWithScaleDown(_Module.GetResourceInstance(), MAKEINTRESOURCE(id), size, size, &icon);
		images.AddIcon(icon);
		if (icon)
			::DestroyIcon(icon);
	}
	if (auto old = m_Tabs.SetImageList(images.Detach()))
		::ImageList_Destroy(old);
	if (m_SideTabs.IsWindow()) {
		CImageList side;
		side.Create(size, size, ILC_COLOR32 | ILC_MASK, _countof(TabImageIcons), 0);
		for (auto id : TabImageIcons) {
			HICON icon = nullptr;
			::LoadIconWithScaleDown(_Module.GetResourceInstance(), MAKEINTRESOURCE(id), size, size, &icon);
			side.AddIcon(icon);
			if (icon)
				::DestroyIcon(icon);
		}
		if (auto old = m_SideTabs.SetImageList(side.Detach()))
			::ImageList_Destroy(old);
	}
}

CSourceView* CMainFrame::ActiveView() const {
	auto page = Tabs().GetActivePage();
	return page < 0 ? nullptr : ViewAt(page);
}

std::string CMainFrame::ExpansionText(std::string const& source, std::string const& from, MemberResolver::MacroExpansion& expansion,
	bool indexedOnly) {
	// what was expanded, on a line
	auto oneLine = source;
	std::ranges::replace(oneLine, '\n', ' ');
	std::ranges::replace(oneLine, '\r', ' ');
	std::ranges::replace(oneLine, '\t', ' ');
	if (oneLine.size() > 200)
		oneLine = oneLine.substr(0, 200) + "...";
	auto version = m_Source ? m_Source->Version() : std::string();
	auto resolver = Resolver();
	expansion = {};
	if (!resolver || !m_Db.IsVersionIndexed(version)) {
		if (!indexedOnly && resolver)
			expansion = resolver->ExpandMacros(source, from);
		if (expansion.Macros.empty())
			return std::format("// {}\n// {} isn't indexed yet: this is expanded again when it is\n", oneLine, version);
	}
	else
		expansion = resolver->ExpandMacros(source, from);
	resolver->TrimCaches();
	if (expansion.Macros.empty())
		return std::format("// {}\n// {}'s index has no macro here\n", oneLine, version);
	// a C view of it: what was expanded, one level, all of it, and the macros' definitions
	auto text = std::format("// {}\n// expanded with {}'s index: each macro's best-ranked definition that fits\n\n", oneLine, version);
	auto oneLevel = FormatExpandedCode(expansion.OneLevel), full = FormatExpandedCode(expansion.Full);
	if (oneLevel != full)
		text += "// one level:\n" + oneLevel + "\n\n";
	text += std::format("// fully expanded{}:\n{}\n\n// the macros expanded ({}):\n", expansion.Truncated ? " (cut short: too deep or too long)" : "",
		full, expansion.Macros.size());
	for (auto const& d : expansion.Macros)
		text += std::format("//   {:<32} {}:{}\n", d.Name, d.Path, d.Line + 1);
	return text;
}

void CMainFrame::ReExpandMacros() {
	// the expansion tabs, with this version's index (a version not indexed yet: a note, and again when it is)
	for (auto tabs : { &m_Tabs, &m_SideTabs }) {
		for (int i = 0; i < tabs->GetPageCount(); i++) {
			auto data = tabs->GetPageData(i);
			if (!IsViewData(data))
				continue;
			auto view = static_cast<CSourceView*>(data);
			if (!CSourceView::IsVirtualPath(view->Path()) || view->Expanded.empty())
				continue;
			MemberResolver::MacroExpansion expansion;
			auto text = ExpansionText(view->Expanded, view->ExpandedFrom, expansion, true);
			auto line = view->CurrentLine(), first = view->FirstVisibleLine();
			view->SetText(text);
			view->RestorePosition(line, first);
		}
	}
}

CSourceView* CMainFrame::FileView() const {
	auto view = ActiveView();
	return view && !CSourceView::IsVirtualPath(view->Path()) ? view : nullptr;
}

LRESULT CMainFrame::OnExpandMacro(WORD, WORD, HWND, BOOL&) {
	auto view = ActiveView();
	auto resolver = view && m_Db.IsOpen() ? Resolver() : nullptr;
	if (!resolver)
		return 0;
	// the selection, else the macro (and its call) at the caret
	auto source = view->ExpansionSource();
	while (!source.empty() && std::isspace(static_cast<unsigned char>(source.back())))
		source.pop_back();
	if (source.empty()) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Expand Macro: put the caret on a macro (or its call), or select the code to expand");
		return 0;
	}
	CWaitCursor wait;
	// (an expansion's own text: expanded as if it were in no file)
	auto from = CSourceView::IsVirtualPath(view->Path()) ? std::string() : view->Path();
	MemberResolver::MacroExpansion expansion;
	auto text = ExpansionText(source, from, expansion, false);
	if (expansion.Macros.empty()) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Expand Macro: the index has no macro there");
		return 0;
	}
	auto name = expansion.Macros.front().Name;
	auto path = std::format("<expansion {}>/{}.h", ++m_Expansions, name);
	auto page = new CSourceView(this, path);
	page->Create(Tabs(), rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
	page->SetText(text);
	page->Expanded = source;     // expanded again in another version
	page->ExpandedFrom = from;
	PushHistory();
	Tabs().AddPage(page->m_hWnd, std::format(L"{} (expanded)", ToWide(name)).c_str(), TabImageFor(path), page);
	UpdateOutline();
	SetStatusText(StatusMessage, std::format(L"Expanded {}: {} macro{}{}", ToWide(name), expansion.Macros.size(),
		expansion.Macros.size() == 1 ? L"" : L"s", expansion.Truncated ? L" (cut short)" : L"").c_str());
	return 0;
}

int CMainFrame::FindTab(std::string_view path) const {
	for (int i = 0; i < Tabs().GetPageCount(); i++)
		if (auto view = ViewAt(i); view && view->Path() == path)
			return i;
	return -1;
}

CSourceView* CMainFrame::OpenFile(std::string const& path) {
	if (auto index = FindTab(path); index >= 0) {
		Tabs().SetActivePage(index);
		auto view = ViewAt(index);
		if (view)
			EnsureLoaded(view);
		return view;
	}
	if (!m_Source)
		return nullptr;
	auto text = m_Source->ReadFile(path);
	if (!text) {
		SetStatusText(StatusMessage, std::format(L"Cannot read {}", ToWide(path)).c_str());
		return nullptr;
	}
	auto view = new CSourceView(this, path);
	view->Create(Tabs(), rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
	view->SetText(*text);
	ApplyConfig(view);
	ApplyBookmarks(view);
	view->SetResultLines(m_TreeDiff ? std::vector<uint32_t>() : m_Results.LinesOf(path));
	Tabs().AddPage(view->m_hWnd, FileName(path).c_str(), TabImageFor(path), view);
	UpdateOutline();
	return view;
}

std::optional<CMainFrame::Location> CMainFrame::CurrentLocation() const {
	auto view = ActiveView();
	if (!view)
		return std::nullopt;
	return Location{ view->Path(), view->CurrentLine(), view->FirstVisibleLine() };
}

void CMainFrame::PushHistory() {
	if (auto location = CurrentLocation()) {
		m_Back.push_back(std::move(*location));
		if (m_Back.size() > 500)
			m_Back.erase(m_Back.begin());
		m_Forward.clear();
	}
}

void CMainFrame::NavigateTo(std::string const& path, int line, int column, int length) {
	PushHistory();
	if (auto view = OpenFile(path)) {
		view->GoTo(line, column, length);
		view->SetFocus();
		SetStatusText(StatusMessage, std::format(L"{}:{}", ToWide(path), line + 1).c_str());
	}
}

void CMainFrame::OpenLocation(std::string const& path, int line, int column, int length) {
	ToSideIfCtrl();
	NavigateTo(path, line, column, length);
}

void CMainFrame::ToSideIfCtrl() {
	bool force = std::exchange(m_ForceSide, false);
	if (!force && ::GetKeyState(VK_CONTROL) >= 0)
		return;
	// the group that isn't active: the right one when there's only the left
	int other = SideVisible() ? 1 - m_Group : 1;
	ShowSide(true);
	SetGroup(other);
}

void CMainFrame::GoToLocation(Location const& location) {
	if (auto view = OpenFile(location.Path)) {
		view->RestorePosition(location.Line, location.FirstVisible);
		view->SetFocus();
	}
}

LRESULT CMainFrame::OnGoBack(WORD, WORD, HWND, BOOL&) {
	if (m_Back.empty())
		return 0;
	if (auto current = CurrentLocation())
		m_Forward.push_back(std::move(*current));
	auto target = std::move(m_Back.back());
	m_Back.pop_back();
	GoToLocation(target);
	return 0;
}

LRESULT CMainFrame::OnGoForward(WORD, WORD, HWND, BOOL&) {
	if (m_Forward.empty())
		return 0;
	if (auto current = CurrentLocation())
		m_Back.push_back(std::move(*current));
	auto target = std::move(m_Forward.back());
	m_Forward.pop_back();
	GoToLocation(target);
	return 0;
}

bool CMainFrame::HasDefinition(std::string_view word) {
	return m_Db.IsOpen() && m_Db.NameExists(word);
}

void CMainFrame::GoToDefinition(CSourceView* view, std::string const& word, LookupHint hint) {
	if (!m_Source || word.empty())
		return;
	LookupContext context{ word, view ? view->Path() : std::string(), hint, m_PreferredArch };
	auto ranked = RankDefinitions(m_Db.FindDefinitions(m_Source->Version(), word), context);
	if (ranked.empty()) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, std::format(L"No definition of {} in {}{}", ToWide(word), ToWide(m_Source->Version()),
			m_Indexing ? L" (still indexing)" : L"").c_str());
		return;
	}

	size_t chosen = 0;
	if (!IsConfident(ranked)) {
		// several plausible ones: let the user pick, best first
		CMenu menu;
		menu.CreatePopupMenu();
		auto count = std::min<size_t>(ranked.size(), 40);
		for (size_t i = 0; i < count; i++) {
			auto const& d = ranked[i].Location;
			auto scope = d.Scope.empty() ? std::wstring() : std::format(L" in {}", ToWide(d.Scope));
			auto text = std::format(L"{}:{}\t{}{}", ToWide(d.Path), d.Line + 1, ToWide(SymbolKindName(d.Kind)), scope);
			menu.AppendMenu(MF_STRING, static_cast<UINT_PTR>(i + 1), text.c_str());
		}
		if (ranked.size() > count)
			menu.AppendMenu(MF_STRING | MF_GRAYED, static_cast<UINT_PTR>(0), std::format(L"({} more)", ranked.size() - count).c_str());
		POINT pt;
		::GetCursorPos(&pt);
		SetForegroundWindow(m_hWnd);    // or the menu closes at once
		auto id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, m_hWnd);
		if (id == 0)
			return;
		chosen = static_cast<size_t>(id - 1);
	}
	auto const& target = ranked[chosen].Location;
	// what's selected there: the name as the file spells it (a label without ref:, a Kconfig entry without CONFIG_)
	auto length = word.size();
	if (word.starts_with("ref:"))
		length -= 4;
	else if (target.Kind == SymbolKind::Config && word.starts_with("CONFIG_"))
		length -= 7;
	NavigateTo(target.Path, target.Line, target.Column, static_cast<int>(length));
}

void CMainFrame::OpenInclude(CSourceView* view, std::string const& include, bool system) {
	if (!m_Source)
		return;
	std::vector<std::string> candidates;
	if (!system && view)
		candidates.push_back(NormalizePath(std::string(Directory(view->Path())) + "/" + include));
	auto const& arch = m_PreferredArch;
	candidates.push_back("include/" + include);
	candidates.push_back(std::format("arch/{}/include/{}", arch, include));
	candidates.push_back("include/uapi/" + include);
	candidates.push_back(std::format("arch/{}/include/uapi/{}", arch, include));
	if (include.starts_with("asm/")) {
		candidates.push_back("include/asm-generic/" + include.substr(4));
		candidates.push_back("include/uapi/asm-generic/" + include.substr(4));
	}
	if (system && view)
		candidates.push_back(NormalizePath(std::string(Directory(view->Path())) + "/" + include));

	for (auto const& path : candidates) {
		if (m_Source->ReadFile(path)) {
			NavigateTo(path, 0, 0, 0);
			return;
		}
	}
	::MessageBeep(MB_ICONWARNING);
	SetStatusText(StatusMessage, std::format(L"{} not found (generated at build time?)", ToWide(include)).c_str());
}

LRESULT CMainFrame::OnGoToDefinition(WORD, WORD, HWND, BOOL&) {
	if (auto view = ActiveView()) {
		// a link at the caret: an #include, a Makefile target, a Kconfig symbol...
		if (view->FollowLinkAtCaret())
			return 0;
		auto [word, hint] = view->WordAtCaret();
		GoToDefinition(view, word, hint);
	}
	return 0;
}

LRESULT CMainFrame::OnLocateInTree(WORD, WORD, HWND, BOOL&) {
	if (auto view = ActiveView()) {
		if (m_FileTree.Reveal(view->Path()))
			m_FileTree.Tree().SetFocus();
	}
	return 0;
}

LRESULT CMainFrame::OnTreeItemExpanding(int, LPNMHDR hdr, BOOL&) {
	m_FileTree.OnItemExpanding(reinterpret_cast<NMTREEVIEW*>(hdr));
	return FALSE;
}

LRESULT CMainFrame::OnTreeOpen(int, LPNMHDR, BOOL&) {
	if (auto path = m_FileTree.FileAt(m_FileTree.Tree().GetSelectedItem())) {
		ToSideIfCtrl();
		PushHistory();
		if (auto view = OpenFile(*path))
			view->SetFocus();
		return TRUE;
	}
	return FALSE;
}

LRESULT CMainFrame::OnPageActivated(int, LPNMHDR hdr, BOOL&) {
	if (SideVisible() && (hdr->hwndFrom == m_SideTabs.m_hWnd || hdr->hwndFrom == m_Tabs.m_hWnd))
		m_Group = hdr->hwndFrom == m_SideTabs.m_hWnd ? 1 : 0;
	if (auto view = ActiveView(); view && !m_Restoring)
		EnsureLoaded(view);     // a session's tab, shown the first time
	UpdateTitle();
	if (auto view = ActiveView()) {
		SetStatusText(StatusMessage, ToWide(view->Path()).c_str());
		SetStatusText(StatusPosition, std::format(L"Ln {}", view->CurrentLine() + 1).c_str());
	}
	else {
		SetStatusText(StatusPosition, L"");
	}
	UpdateOutline();
	return 0;
}

LRESULT CMainFrame::OnCloseTab(WORD, WORD, HWND, BOOL&) {
	auto& tabs = Tabs();
	auto page = tabs.GetActivePage();
	if (page >= 0)
		tabs.RemovePage(page);
	if (SideVisible() && m_SideTabs.GetPageCount() == 0)
		ShowSide(false);
	UpdateOutline();
	return 0;
}

LRESULT CMainFrame::OnCloseAllTabs(WORD, WORD, HWND, BOOL&) {
	m_Tabs.RemoveAllPages();
	ShowSide(false);
	UpdateOutline();
	return 0;
}

//
// The outline, hover, Makefile and Kconfig links, find in the file, .config
//

void CMainFrame::UpdateOutline() {
	// when the UI is next idle (after painting): opening a session's tabs, each activated in turn, rebuilds it once
	m_OutlinePending = true;
}

void CMainFrame::RefreshOutline() {
	m_OutlinePending = false;
	auto view = ActiveView();
	if (!view) {
		m_Outline.Clear();
		m_OutlineShown = {};
		return;
	}
	// rebuilt only for another view, or the same one's new definitions (another version's text)
	std::pair<void const*, void const*> shown{ view, view->Definitions().data() };
	if (shown != m_OutlineShown) {
		m_Outline.Show(FileName(view->Path()), view->Definitions(), view->Path().ends_with(".h"), view->Exports());
		m_OutlineShown = shown;
	}
	m_Outline.SyncToLine(view->CurrentLine());
}

void CMainFrame::CaretLineChanged(CSourceView* view, int line) {
	if (view == ActiveView())
		m_Outline.SyncToLine(line);
}

LRESULT CMainFrame::OnViewOutline(WORD, WORD, HWND, BOOL&) {
	bool shown = m_LeftSplitter.GetSinglePaneMode() == SPLIT_PANE_NONE;
	m_LeftSplitter.SetSinglePaneMode(shown ? SPLIT_PANE_TOP : SPLIT_PANE_NONE);
	return 0;
}

//
// Fonts: the code's (the editors') and the interface's (everything else)
//

LOGFONTW CMainFrame::UIFontSpec() const {
	auto dpi = ::GetDpiForWindow(m_hWnd);
	NONCLIENTMETRICSW metrics{ sizeof(metrics) };
	::SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi);
	auto font = metrics.lfMessageFont;
	if (!m_UIFontFace.empty() && m_UIFontSize > 0) {
		wcsncpy_s(font.lfFaceName, m_UIFontFace.c_str(), _TRUNCATE);
		font.lfHeight = -::MulDiv(m_UIFontSize, static_cast<int>(dpi), 720);
		font.lfWidth = 0;
		font.lfWeight = FW_NORMAL;
		font.lfItalic = FALSE;
	}
	return font;
}

void CMainFrame::ApplyUIFont() {
	auto spec = UIFontSpec();
	CFont font;
	if (!font.CreateFontIndirect(&spec))
		return;
	// every window showing text gets the new font before the old one goes
	m_FileTree.Tree().SetFont(font);
	m_Outline.SetFont(font);
	m_Results.SetFont(font);
	m_CallTree.SetFont(font);
	m_History.SetFont(font);
	for (auto page : m_SyscallPages)
		page->SetFont(font);
	for (auto page : m_LayoutPages)
		page->SetFont(font);
	for (auto page : m_IoctlPages)
		page->SetFont(font);
	for (auto page : m_LayoutComparePages)
		page->SetFont(font);
	for (auto page : m_PaddingPages)
		page->SetFont(font);
	for (auto page : m_CommitPages)
		page->SetFont(font, m_CodeFont);
	m_BottomPane.SetFont(font);
	m_Tabs.SetFont(font);
	m_SideTabs.SetFont(font);
	m_ToolPanel.SetFont(font);
	::SendMessage(m_hWndStatusBar, WM_SETFONT, reinterpret_cast<WPARAM>(font.m_hFont), TRUE);
	if (m_Palette.IsWindow())
		m_Palette.Palette().SetFont(font);
	ForEachPage([&](CSourceView* view, CDiffPage*) {
		if (view)
			view->SetUIFont(font);
		});

	// the pickers' band follows the panel's new size
	CReBarCtrl rebar(m_hWndToolBar);
	REBARBANDINFOW band{ sizeof(band) };
	band.fMask = RBBIM_CHILDSIZE;
	rebar.GetBandInfo(1, &band);
	CRect panel;
	m_ToolPanel.GetWindowRect(&panel);
	band.cyMinChild = panel.Height();
	band.cxMinChild = panel.Width();
	rebar.SetBandInfo(1, &band);

	auto old = m_UIFont.Detach();
	m_UIFont.Attach(font.Detach());
	if (old)
		::DeleteObject(old);
	UpdateLayout();
	UpdateStatusParts();
}

void CMainFrame::RefreshCodeFont() {
	UpdateCodeFontHandle();
	ForEachPage([&](CSourceView* view, CDiffPage* diff) {
		if (view)
			view->RefreshStyles();
		else if (diff) {
			diff->SetFont(m_CodeFont);
			diff->SetTabSize(CSourceView::TabWidth());
		}
		});
}

LRESULT CMainFrame::OnCodeFont(WORD, WORD, HWND, BOOL&) {
	LOGFONTW font{};
	wcsncpy_s(font.lfFaceName, ToWide(CSourceView::CodeFontFace()).c_str(), _TRUNCATE);
	font.lfHeight = -::MulDiv(CSourceView::CodeFontSize(), static_cast<int>(::GetDpiForWindow(m_hWnd)), 720);
	font.lfCharSet = DEFAULT_CHARSET;
	font.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
	font.lfWeight = FW_NORMAL;
	// monospaced fonts only: the code is laid out in columns
	CFontDialog dlg(&font, CF_SCREENFONTS | CF_FIXEDPITCHONLY | CF_INITTOLOGFONTSTRUCT | CF_NOVERTFONTS | CF_NOSCRIPTSEL, nullptr, m_hWnd);
	auto ok = WTLHelper::InvokeFontDialog(dlg, m_hWnd);
	if (!ok)
		return 0;
	CSourceView::SetCodeFont(ToUtf8(dlg.GetFaceName()), dlg.GetSize());
	RefreshCodeFont();
	SaveSettings();
	return 0;
}

LRESULT CMainFrame::OnInterfaceFont(WORD, WORD, HWND, BOOL&) {
	auto font = UIFontSpec();
	CFontDialog dlg(&font, CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOVERTFONTS | CF_NOSCRIPTSEL, nullptr, m_hWnd);
	auto ok = WTLHelper::InvokeFontDialog(dlg, m_hWnd);
	if (!ok)
		return 0;
	m_UIFontFace = dlg.GetFaceName();
	m_UIFontSize = dlg.GetSize();
	ApplyUIFont();
	SaveSettings();
	return 0;
}

LRESULT CMainFrame::OnTabWidth(WORD, WORD id, HWND, BOOL&) {
	for (auto [command, columns] : TabWidths) {
		if (command == id)
			CSourceView::SetTabWidth(columns);
	}
	RefreshCodeFont();      // every view: its tab width and styles
	SaveSettings();
	return 0;
}

LRESULT CMainFrame::OnResetFonts(WORD, WORD, HWND, BOOL&) {
	CSourceView::SetCodeFont(CSourceView::DefaultCodeFont, CSourceView::DefaultCodeFontSize);
	RefreshCodeFont();
	m_UIFontFace.clear();
	m_UIFontSize = 0;
	ApplyUIFont();
	SaveSettings();
	return 0;
}

LRESULT CMainFrame::OnQuickInfo(WORD, WORD, HWND, BOOL&) {
	if (auto view = ActiveView())
		view->ShowQuickInfo();
	return 0;
}

bool CMainFrame::FilterPageActive(bool focus) {
	// a list tab with a filter box (system calls, ioctls): Ctrl+F goes there
	auto page = Tabs().GetActivePage() < 0 ? nullptr : Tabs().GetPageData(Tabs().GetActivePage());
	if (!page)
		return false;
	if (auto it = m_SyscallPages.find(static_cast<CSyscallsPage*>(page)); it != m_SyscallPages.end()) {
		if (focus)
			(*it)->FocusFilter();
		return true;
	}
	if (auto it = m_IoctlPages.find(static_cast<CIoctlsPage*>(page)); it != m_IoctlPages.end()) {
		if (focus)
			(*it)->FocusFilter();
		return true;
	}
	return false;
}

LRESULT CMainFrame::OnFind(WORD, WORD id, HWND, BOOL&) {
	if (id == ID_SEARCH_FIND && FilterPageActive(true))
		return 0;
	auto view = ActiveView();
	if (!view)
		return 0;
	if (id == ID_SEARCH_FIND)
		view->ShowFind();
	else
		view->FindNext(id == ID_SEARCH_FIND_NEXT ? 1 : -1);
	return 0;
}

void CMainFrame::OpenRelatedPath(CSourceView* view, std::string const& target) {
	if (!m_Source || !view)
		return;
	std::string dir(Directory(view->Path()));
	std::vector<std::string> candidates;
	if (view->Language() == SourceLanguage::Makefile) {
		auto join = [&](std::string const& name) { return NormalizePath(dir.empty() ? name : dir + "/" + name); };
		if (target.ends_with('/')) {
			// a subdirectory: its Makefile (or Kbuild)
			candidates.push_back(join(target + "Makefile"));
			candidates.push_back(join(target + "Kbuild"));
		}
		else {
			// foo.o: what it's built from
			auto stem = target.substr(0, target.size() - 2);
			for (auto ext : { ".c", ".S", ".rs", ".s" })
				candidates.push_back(join(stem + ext));
			// a composite object: foo-y += a.o b.o, defined in this Makefile; its parts are the links there
		}
	}
	else if (view->Language() == SourceLanguage::Rst) {
		if (target.starts_with("doc:")) {
			// :doc:`x` (and .. include:: x): relative to this file, or to Documentation/ with a leading /; .rst implied
			auto doc = target.substr(4);
			auto path = doc.starts_with('/') ? "Documentation" + doc : dir + "/" + doc;
			auto slash = path.find_last_of('/');
			if (path.find('.', slash == std::string::npos ? 0 : slash) == std::string::npos)
				path += ".rst";
			candidates.push_back(NormalizePath(path));
		}
		else {
			candidates.push_back(NormalizePath(target));   // kernel-doc:: and paths in the text: from the top
		}
	}
	else {
		// Kconfig: source "path" from the top (with the architecture filled in), rsource from this file's directory
		auto path = target;
		for (auto var : { "$(SRCARCH)", "$SRCARCH", "$(ARCH)", "$(HEADER_ARCH)" }) {
			for (size_t at; (at = path.find(var)) != std::string::npos;)
				path.replace(at, strlen(var), m_PreferredArch);
		}
		if (path.starts_with("./"))
			path = NormalizePath(dir + "/" + path.substr(2));
		candidates.push_back(NormalizePath(path));
	}
	for (auto const& path : candidates) {
		if (m_Source->ReadFile(path)) {
			NavigateTo(path, 0, 0, 0);
			return;
		}
	}
	::MessageBeep(MB_ICONWARNING);
	SetStatusText(StatusMessage, std::format(L"Nothing found for {} (tried {})", ToWide(target),
		ToWide(candidates.empty() ? std::string() : candidates.front())).c_str());
}

std::string CMainFrame::DescribeSize(CSourceView*, std::string const& word, std::string const& arguments,
	std::optional<std::string> const& localPrefix) {
	auto resolver = Resolver();
	if (!resolver)
		return {};
	auto trim = [](std::string_view s) {
		while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r'))
			s.remove_prefix(1);
		while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r'))
			s.remove_suffix(1);
		return std::string(s);
	};
	auto model = resolver->Model;
	// a type's name (struct foo, union bar, foo_t, unsigned long, foo *) as a TypeName and pointer stars
	auto typeOf = [&](std::string const& text) -> std::optional<std::pair<TypeName, int>> {
		auto t = trim(text);
		int stars = 0;
		while (!t.empty() && t.back() == '*') {
			stars++;
			t = trim(t.substr(0, t.size() - 1));
		}
		for (auto qualifier : { "const ", "volatile " })
			if (t.starts_with(qualifier))
				t = trim(t.substr(strlen(qualifier)));
		for (auto keyword : { std::string("struct "), std::string("union "), std::string("enum ") })
			if (t.starts_with(keyword))
				return std::pair{ TypeName{ trim(t.substr(keyword.size())), true }, stars };
		if (t.empty())
			return std::nullopt;
		return std::pair{ TypeName{ t, false }, stars };
	};
	auto sizeOf = [&](TypeName const& type, int stars) -> std::optional<uint64_t> {
		if (stars > 0)
			return model.Pointer;
		if (auto size = resolver->TypeSizeOf(type))
			return size->Size;
		return std::nullopt;
	};
	auto spelled = [](TypeName const& type) { return type.Tag ? "struct " + type.Name : type.Name; };
	auto bytes = [&](std::string const& what, uint64_t size) {
		return std::format("{} = {} (0x{:x})\n({})", what, size, size, LayoutAssumption());
	};

	if (word == "sizeof") {
		auto argument = trim(arguments);
		// sizeof(*p), sizeof(p): a local, typed by its declaration
		if (localPrefix) {
			int derefs = 0;
			auto name = argument;
			while (!name.empty() && (name.front() == '*' || name.front() == '(' || name.front() == ' ')) {
				derefs += name.front() == '*';
				name.erase(0, 1);
			}
			while (!name.empty() && (name.back() == ')' || name.back() == ' '))
				name.pop_back();
			if (!std::ranges::all_of(name, IsIdentChar))
				return {};
			auto type = TypeFromDeclaration(*localPrefix);
			auto declared = static_cast<int>(std::ranges::count(*localPrefix, '*'));
			if (!type || derefs > declared)
				return {};
			if (auto size = sizeOf(*type, declared - derefs))
				return bytes(std::format("sizeof({}) ({}{})", argument, spelled(*type), std::string(declared - derefs, '*')), *size);
			if (auto layout = resolver->TypeLayout(*type); layout && !layout->Complete)
				return std::format("sizeof({}) ({}) can't be worked out: the size of {} isn't known\n({})", argument, spelled(*type),
					layout->Unknown, LayoutAssumption());
			return {};
		}
		auto type = typeOf(argument);
		if (!type)
			return {};
		if (auto size = sizeOf(type->first, type->second))
			return bytes(std::format("sizeof({})", argument), *size);
		if (auto layout = resolver->TypeLayout(type->first); layout && !layout->Complete)
			return std::format("sizeof({}) can't be worked out: the size of {} isn't known\n({})", argument, layout->Unknown, LayoutAssumption());
		return {};
	}

	// offsetof(type, a.b.c), offsetofend(type, member), sizeof_field(type, member)
	int depth = 0;
	size_t comma = std::string::npos;
	for (size_t i = 0; i < arguments.size(); i++) {
		if (arguments[i] == '(')
			depth++;
		else if (arguments[i] == ')')
			depth--;
		else if (arguments[i] == ',' && depth == 0) {
			comma = i;
			break;
		}
	}
	if (comma == std::string::npos)
		return {};
	auto type = typeOf(arguments.substr(0, comma));
	auto path = trim(arguments.substr(comma + 1));
	if (!type || type->second > 0 || path.empty())
		return {};
	auto layout = resolver->TypeLayout(type->first);
	uint64_t offset = 0;
	std::optional<LayoutField> field;
	for (size_t start = 0; start <= path.size();) {
		auto dot = path.find('.', start);
		auto part = trim(path.substr(start, dot == std::string::npos ? std::string::npos : dot - start));
		start = dot == std::string::npos ? path.size() + 1 : dot + 1;
		if (!layout || part.empty() || part.find('[') != std::string::npos)
			return {};      // an array element's isn't worked out
		auto it = std::ranges::find_if(layout->Fields, [&](LayoutField const& f) { return !f.Hole && f.Name == part; });
		if (it == layout->Fields.end()) {
			if (!layout->Complete)
				return std::format("{}({}, {}) can't be worked out: the size of {} isn't known\n({})", word, spelled(type->first), path,
					layout->Unknown, LayoutAssumption());
			return {};
		}
		field = *it;
		offset += it->Offset;
		if (dot != std::string::npos) {
			auto inner = typeOf(it->Type);
			if (!inner || inner->second > 0)
				return {};
			layout = resolver->TypeLayout(inner->first);
		}
	}
	if (!field)
		return {};
	auto what = std::format("{}({}, {})", word, spelled(type->first), path);
	if (word == "offsetof")
		return bytes(what, offset);
	if (word == "offsetofend")
		return bytes(what, offset + field->Size);
	return bytes(what, field->Size);
}

std::string CMainFrame::DescribeSymbol(CSourceView* view, std::string const& word, LookupHint hint,
	std::optional<std::string> const& callArguments, bool fullExpansion) {
	if (!m_Source || !m_Db.IsOpen() || word.empty())
		return {};
	LookupContext context{ word, view ? view->Path() : std::string(), hint, m_PreferredArch };
	auto ranked = RankDefinitions(m_Db.FindDefinitions(m_Source->Version(), word), context);
	if (ranked.empty())
		return {};
	auto const& d = ranked.front().Location;
	auto text = DescribeDefinition(d, ranked.size() - 1);
	// Shift with the hover: a macro's full expansion (Expand Macro's), in the tip
	if (d.Kind == SymbolKind::Macro && fullExpansion) {
		if (auto resolver = Resolver()) {
			auto source = callArguments ? word + "(" + *callArguments + ")" : word;
			auto expansion = resolver->ExpandMacros(source, view && !CSourceView::IsVirtualPath(view->Path()) ? view->Path() : std::string());
			resolver->TrimCaches();
			if (!expansion.Macros.empty()) {
				// at most some 40 lines
				auto full = FormatExpandedCode(expansion.Full);
				std::string shown;
				size_t lines = 0, start = 0;
				for (; start < full.size() && lines < 40; lines++) {
					auto end = full.find('\n', start);
					auto line = full.substr(start, end == std::string::npos ? std::string::npos : end - start);
					if (line.size() > 160)
						line = line.substr(0, 160) + " ...";
					shown += line + "\n";
					start = end == std::string::npos ? full.size() : end + 1;
				}
				for (size_t at; (at = shown.find('\t')) != std::string::npos;)
					shown.replace(at, 1, "    ");
				if (start < full.size())
					shown += "...\n";
				text += std::format("\n\nFully expanded ({} macro{}{}; Ctrl+Shift+E opens it in a tab):\n{}", expansion.Macros.size(),
					expansion.Macros.size() == 1 ? "" : "s", expansion.Truncated ? ", cut short" : "", shown);
				while (!text.empty() && text.back() == '\n')
					text.pop_back();
				return text;
			}
		}
	}
	if (callArguments && d.Kind == SymbolKind::Macro) {
		// a macro's call: what it expands to here, one level
		auto lines = FileLines(d.Path);
		std::string definition;
		for (auto i = d.Line; i < lines.size() && i < d.Line + 80; i++) {
			definition += lines[i];
			definition += '\n';
			auto line = TrimLine(lines[i]);
			if (line.empty() || line.back() != '\\')
				break;
		}
		// __VA_OPT__: whether the variable arguments are empty once expanded
		std::function<std::string(std::string const&)> expandArguments;
		auto resolver = definition.find("__VA_OPT__") != std::string::npos ? Resolver() : nullptr;
		if (resolver)
			expandArguments = [&](std::string const& arguments) { return resolver->ExpandMacros(arguments, d.Path).Full; };
		if (auto expansion = ExpandMacro(definition, *callArguments, expandArguments); expansion && !expansion->empty()) {
			// at most some 1200 characters, in lines of about 100 (broken after a comma or a space)
			std::string wrapped;
			size_t column = 0;
			for (size_t i = 0; i < expansion->size() && wrapped.size() < 1200; i++) {
				char c = (*expansion)[i];
				wrapped += c;
				column++;
				if (column >= 100 && (c == ',' || c == ' ' || c == ';')) {
					wrapped += "\n    ";
					column = 4;
				}
			}
			if (wrapped.size() < expansion->size())
				wrapped += " ...";
			text += "\n\nExpands to:\n" + wrapped;
		}
	}
	if (d.Kind == SymbolKind::Macro)
		text += "\n\n(press Shift: fully expanded)";
	return text;
}

std::string const* CMainFrame::FileText(std::string const& path) {
	// the last few files read (hovering and following members around one place read them once)
	if (!m_Source)
		return nullptr;
	auto key = m_Source->Version() + "|" + path;
	for (auto& [k, text] : m_FileCache) {
		if (k == key)
			return &text;
	}
	auto text = m_Source->ReadFile(path);
	if (!text)
		return nullptr;
	if (m_FileCache.size() >= 8)
		m_FileCache.pop_front();
	m_FileCache.emplace_back(key, std::move(*text));
	return &m_FileCache.back().second;
}

std::vector<std::string_view> CMainFrame::FileLines(std::string const& path) {
	std::vector<std::string_view> lines;
	auto text = FileText(path);
	if (!text)
		return lines;
	std::string_view all = *text;
	for (size_t start = 0; start <= all.size();) {
		auto end = all.find('\n', start);
		lines.push_back(all.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
		if (end == std::string_view::npos)
			break;
		start = end + 1;
	}
	return lines;
}

std::string CMainFrame::KconfigSummary(DefinitionLocation const& d) {
	if (!d.Name.starts_with("CONFIG_"))
		return {};
	auto name = d.Name.substr(7);
	auto value = [&](std::string const& symbol) -> std::string {
		if (!m_Config)
			return {};
		auto it = m_Config->Values.find("CONFIG_" + symbol);
		return it == m_Config->Values.end() ? std::string(" (not set)") : " (=" + it->second + ")";
	};
	// a symbol's value in the .config as Kconfig compares it ("" when not set, a string without its quotes)
	std::function<std::string(std::string const&)> configValue = [&](std::string const& symbol) {
		if (!m_Config)
			return std::string();
		auto it = m_Config->Values.find("CONFIG_" + symbol);
		if (it == m_Config->Values.end())
			return std::string();
		auto v = it->second;
		if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
			v = v.substr(1, v.size() - 2);
		return v;
	};
	std::string out = "\n\n";
	if (m_Config) {
		auto it = m_Config->Values.find(d.Name);
		out += it == m_Config->Values.end() ? std::format("{} is not set in the .config", d.Name)
			: std::format("{}={} in the .config", d.Name, it->second);
	}
	else
		out += "no .config loaded (View > Load .config shows the values)";

	// its type and defaults, and the if, menu and choice blocks around it (in its file)
	auto lines = FileLines(d.Path);
	std::string entryText;
	for (auto i = d.Line; i <= d.EndLine && i < lines.size(); i++)
		entryText += std::string(lines[i]) + "\n";
	auto entry = ParseKconfigEntry(entryText);
	KconfigScope scope;
	if (auto text = FileText(d.Path))
		scope = KconfigEnclosing(*text, d.Line);
	if (!entry.Type.empty() || !entry.Defaults.empty()) {
		std::string defaults;
		for (auto const& def : entry.Defaults)
			defaults += (defaults.empty() ? "" : "; ") + def;
		out += "\n" + (entry.Type.empty() ? std::string("type not given") : entry.Type) +
			(defaults.empty() ? std::string(", no default") : ", default " + defaults);
	}
	if (!scope.Blocks.empty()) {
		std::string blocks;
		for (auto const& block : scope.Blocks)
			blocks += (blocks.empty() ? "" : " > ") + block;
		out += "\ninside " + blocks;
	}

	// what it depends on (its own and the blocks'), each symbol's value, and whether that allows it
	auto conditions = entry.DependsOn;
	conditions.insert(conditions.end(), scope.Conditions.begin(), scope.Conditions.end());
	bool unmet = false;
	if (m_Config && !conditions.empty()) {
		std::string depends;
		std::vector<std::string> seen;
		for (auto const& expression : conditions)
			for (auto const& symbol : KconfigSymbols(expression))
				if (std::ranges::find(seen, symbol) == seen.end()) {
					seen.push_back(symbol);
					depends += (depends.empty() ? "" : ", ") + symbol + value(symbol);
				}
		out += "\ndepends on: " + depends;
		std::string failing;
		for (auto const& expression : conditions)
			if (auto v = EvaluateKconfig(expression, configValue); v && *v == 0)
				failing += (failing.empty() ? "" : ", ") + expression;
		if (!failing.empty()) {
			unmet = true;
			out += "\ndependencies not met (" + failing + "): it can't be enabled, unless selected";
		}
		else
			out += "\ndependencies met";
	}

	// the options selecting or implying it: the Kconfig files naming it (the index knows them); before the version's
	// indexed, every Kconfig file's selects, read once per version on a thread
	if (m_Source) {
		std::vector<KconfigSelect> fromIndex;
		std::vector<KconfigSelect> const* found = nullptr;
		if (m_Db.IsOpen() && m_Db.IsVersionIndexed(m_Source->Version())) {
			for (auto const& file : m_Db.FindReferenceFiles(m_Source->Version(), name)) {
				if (LanguageFromPath(file.Path) != SourceLanguage::Kconfig)
					continue;
				if (auto text = FileText(file.Path))
					for (auto& s : KconfigSelects(*text))
						if (s.Target == name)
							fromIndex.push_back(std::move(s));
			}
			found = &fromIndex;
		}
		else {
			if (!m_Selectors || m_SelectorsVersion != m_Source->Version()) {
				StartSelectors();
				out += "\nselected by: (reading the Kconfig files; hover again)";
				return out;
			}
			static std::vector<KconfigSelect> const none;
			auto it = m_Selectors->find(name);
			found = it == m_Selectors->end() ? &none : &it->second;
		}
		auto const& selectors = *found;
		for (bool imply : { false, true }) {
			std::string list;
			size_t count = 0;
			for (auto const& s : selectors) {
				if (s.Imply != imply)
					continue;
				if (count++ < 12)
					list += (list.empty() ? "" : ", ") + s.Selector + value(s.Selector) + (s.Condition.empty() ? "" : " if " + s.Condition);
			}
			if (count > 12)
				list += std::format(" and {} more", count - 12);
			if (!list.empty())
				out += std::format("\n{} by: {}", imply ? "implied" : "selected", list);
		}
		// a select overrides the dependencies: an enabled option's, when its "if" holds
		if (unmet && std::ranges::any_of(selectors, [&](KconfigSelect const& s) {
			if (s.Imply)
				return false;
			auto selector = configValue(s.Selector);
			if (selector != "y" && selector != "m")
				return false;
			return s.Condition.empty() || EvaluateKconfig(s.Condition, configValue).value_or(0) > 0;
			}))
			out += "\n(an enabled option selects it, so it's on anyway)";
	}
	return out;
}

void CMainFrame::StartSelectors() {
	if (!m_Source || m_SelectorsPending == m_Source->Version())
		return;
	StopSelectors();
	m_SelectorsPending = m_Source->Version();
	std::vector<SourceFile> files;
	for (auto const& file : AllFiles())
		if (LanguageFromPath(file.Path) == SourceLanguage::Kconfig)
			files.push_back(file);
	m_SelectorsJob = std::jthread([hWnd = m_hWnd, version = m_Source->Version(), files = std::move(files),
		reader = m_Source->CreateReader()](std::stop_token stop) {
		::SetThreadDescription(::GetCurrentThread(), L"Kconfig selects");
		auto result = std::make_unique<SelectorsResult>();
		result->Version = version;
		for (auto const& file : files) {
			if (stop.stop_requested())
				return;
			if (auto text = reader->Read(file)) {
				for (auto& s : KconfigSelects(*text)) {
					auto& list = result->Map[s.Target];
					if (std::ranges::none_of(list, [&](KconfigSelect const& e) {
						return e.Selector == s.Selector && e.Imply == s.Imply && e.Condition == s.Condition; }))
						list.push_back(std::move(s));
				}
			}
		}
		if (!stop.stop_requested())
			::PostMessage(hWnd, WM_SELECTORS_DONE, 0, reinterpret_cast<LPARAM>(result.release()));
		});
}

void CMainFrame::StopSelectors() {
	if (m_SelectorsJob.joinable()) {
		m_SelectorsJob.request_stop();
		m_SelectorsJob.join();
	}
	MSG msg;
	while (::PeekMessage(&msg, m_hWnd, WM_SELECTORS_DONE, WM_SELECTORS_DONE, PM_REMOVE))
		delete reinterpret_cast<SelectorsResult*>(msg.lParam);
	m_SelectorsPending.clear();
}

LRESULT CMainFrame::OnSelectorsDone(UINT, WPARAM, LPARAM lParam, BOOL&) {
	std::unique_ptr<SelectorsResult> result(reinterpret_cast<SelectorsResult*>(lParam));
	if (m_SelectorsJob.joinable())
		m_SelectorsJob.join();
	m_SelectorsPending.clear();
	if (!m_Source || result->Version != m_Source->Version())
		return 0;
	m_SelectorsVersion = result->Version;
	m_Selectors = std::make_unique<SelectorMap>(std::move(result->Map));
	return 0;
}

std::optional<ExportInfo> CMainFrame::ExportOf(std::string const& name) {
	// the EXPORT_SYMBOL...(name) in a file defining it (a function's or variable's definition, not a prototype)
	if (!m_Source || !m_Db.IsOpen())
		return std::nullopt;
	auto key = m_Source->Version() + "|" + name;
	if (auto it = m_ExportCache.find(key); it != m_ExportCache.end())
		return it->second;
	std::optional<ExportInfo> found;
	std::unordered_set<std::string> seen;
	for (auto const& d : m_Db.FindDefinitions(m_Source->Version(), name)) {
		if ((d.Kind != SymbolKind::Function && d.Kind != SymbolKind::Variable) || !seen.insert(d.Path).second)
			continue;
		if (auto text = FileText(d.Path)) {
			for (auto& e : FindExports(*text))
				if (e.Name == name) {
					found = std::move(e);
					break;
				}
		}
		if (found)
			break;
	}
	if (m_ExportCache.size() > 5000)
		m_ExportCache.clear();
	return m_ExportCache[key] = found;
}

std::string CMainFrame::DescribeDefinition(DefinitionLocation const& d, size_t others) {
	auto lines = FileLines(d.Path);
	if (d.Line >= lines.size())
		return {};
	auto trim = [](std::string_view s) {
		while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
			s.remove_suffix(1);
		return std::string(s.substr(0, 160));
	};

	std::string out = std::format("{} {}:{}", SymbolKindName(d.Kind), d.Path, d.Line + 1);
	if (!d.Scope.empty())
		out += std::format(" (in {})", d.Scope);
	if (others > 0)
		out += std::format("  +{} more", others);
	// a function or variable exported to modules (by the file defining it)
	if (d.Kind == SymbolKind::Function || d.Kind == SymbolKind::Declaration || d.Kind == SymbolKind::Variable) {
		if (auto info = ExportOf(d.Name)) {
			out += info->Gpl ? "\nexported to GPL modules (EXPORT_SYMBOL_GPL" : "\nexported to modules (EXPORT_SYMBOL";
			if (!info->Namespace.empty())
				out += std::format("_NS, in namespace {}", info->Namespace);
			if (!info->Modules.empty())
				out += std::format("_FOR_MODULES, only for {}", info->Modules);
			out += ")";
		}
	}
	out += "\n\n";

	// the kernel-doc comment above it (/** ... */), up to 14 lines
	auto line = static_cast<size_t>(d.Line);
	if (line > 0 && trim(lines[line - 1]).ends_with("*/")) {
		size_t first = line - 1;
		while (first > 0 && line - first < 40 && lines[first].find("/*") == std::string_view::npos)
			first--;
		if (lines[first].find("/**") != std::string_view::npos) {
			auto last = std::min(line - 1, first + 13);
			for (auto i = first; i <= last; i++)
				out += trim(lines[i]) + "\n";
			if (last < line - 1)
				out += " * ...\n";
		}
	}

	// the definition: a signature to its '{', a macro with its continuations, a type's first lines, a Kconfig entry
	size_t last = line;
	switch (d.Kind) {
		case SymbolKind::Function:
		case SymbolKind::Declaration:
			while (last < lines.size() && last < line + 8 && lines[last].find_first_of("{;") == std::string_view::npos)
				last++;
			break;
		case SymbolKind::Macro:
			while (last + 1 < lines.size() && last < line + 12 && trim(lines[last]).ends_with('\\'))
				last++;
			break;
		case SymbolKind::Struct:
		case SymbolKind::Union:
		case SymbolKind::Enum:
		case SymbolKind::Typedef:
		case SymbolKind::Config:
			last = std::min<size_t>(std::max(d.EndLine, d.Line), line + 18);
			break;
		default:
			break;
	}
	last = std::min(last, lines.size() - 1);
	for (auto i = line; i <= last; i++) {
		auto text = trim(lines[i]);
		if (i == last && (d.Kind == SymbolKind::Function) && text.ends_with('{'))
			text.pop_back();
		out += text + "\n";
	}
	if ((d.Kind == SymbolKind::Struct || d.Kind == SymbolKind::Union || d.Kind == SymbolKind::Enum ||
		d.Kind == SymbolKind::Typedef || d.Kind == SymbolKind::Config) && last < d.EndLine)
		out += "\t...\n";
	// a Kconfig option: its value in the .config, its dependencies' and what selects or implies it
	if (d.Kind == SymbolKind::Config)
		out += KconfigSummary(d);
	// a struct's or union's layout, as pahole would show it (a typedef's of one too); a member's place in its struct
	if (auto resolver = (d.Kind == SymbolKind::Struct || d.Kind == SymbolKind::Union || d.Kind == SymbolKind::Typedef ||
		d.Kind == SymbolKind::Member) ? Resolver() : nullptr) {
		if (d.Kind == SymbolKind::Member) {
			if (auto place = resolver->PlaceMember(d)) {
				out += std::format("\noffset {} (0x{:x}), size {}", place->Field.Offset, place->Field.Offset, place->Field.Size);
				if (place->Field.Bits)
					out += std::format(", {} bits", place->Field.Bits);
				out += std::format(" in {} {}", place->Container.Kind == SymbolKind::Union ? "union" : "struct", place->Container.Name);
				if (place->ContainerSize)
					out += std::format(" ({} bytes)", place->ContainerSize);
				out += std::format(", cacheline {} ({})", place->Field.Offset / 64, LayoutAssumption());
			}
		}
		else if (auto layout = d.Kind == SymbolKind::Typedef ? resolver->TypeLayout({ d.Name, false }) : resolver->Layout(d))
			out += "\n" + FormatLayout(*layout);
	}
	while (!out.empty() && out.back() == '\n')
		out.pop_back();
	return out;
}

std::string CMainFrame::LayoutAssumption() const {
	return LayoutModel().Name + (m_Config ? ", #ifs per the .config" : ", no .config: debugging options off, other #ifs' first branch");
}

DataModel CMainFrame::LayoutModel() const {
	return LayoutModelFor(m_PreferredArch, m_Config ? &*m_Config : nullptr);
}

DataModel CMainFrame::LayoutModelFor(std::string const& arch, KernelConfig const* config) {
	// the architecture picked; 32 or 64 bits by the .config's CONFIG_64BIT, else by what the architecture usually is
	static const std::set<std::string, std::less<>> only32{ "arc", "arm", "csky", "hexagon", "m68k", "microblaze", "nios2",
		"openrisc", "xtensa", "sh", "parisc", "mips" };
	bool is64 = config ? config->Values.contains("CONFIG_64BIT") : !only32.contains(arch);
	if (arch == "arm64" || arch == "alpha")     // 64-bit only
		is64 = true;
	if (is64)
		return { 8, 8, 8, arch == "x86" ? std::string("x86-64") : arch + " 64-bit" };
	if (arch == "x86")
		return { 4, 4, 4, "i386" };
	return { 4, 4, arch == "m68k" ? 2u : 8u, arch + " 32-bit" };
}

std::string CMainFrame::FormatLayout(StructLayout const& layout) const {
	auto counted = LayoutAssumption();
	std::string out;
	if (layout.Complete) {
		out = std::format("layout ({}): {} bytes", counted, layout.Size);
		if (layout.Holes)
			out += std::format(", {} hole{} ({} bytes)", layout.Holes, layout.Holes == 1 ? "" : "s", layout.HoleBytes);
		if (layout.Padding)
			out += std::format(", {} bytes of padding at the end", layout.Padding);
	}
	else
		out = std::format("layout ({}): stops at {} (its size isn't known)", counted, layout.Unknown);
	out += "\n  offset  size\n";
	size_t shown = 0;
	uint64_t cacheline = 1;
	for (auto const& field : layout.Fields) {
		if (shown++ == 60) {
			out += std::format("  ... {} more\n", layout.Fields.size() - 60);
			break;
		}
		// as pahole marks them: where a member starts past a 64-byte boundary
		if (field.Offset >= cacheline * 64) {
			cacheline = field.Offset / 64;
			out += std::format("          /* --- cacheline {} boundary ({} bytes) --- */\n", cacheline, cacheline * 64);
			cacheline++;
		}
		std::string what = field.Hole ? "/* hole */" : field.Type + " " + field.Name;
		if (field.Bits)
			what += std::format(" :{}", field.Bits);
		out += std::format("{:>8}{:>6}  {}{}\n", field.Offset, field.Size, std::string(field.Depth * 2, ' '), what);
	}
	return out;
}

//
// Members: p->a.b through the types of p and a
//

MemberResolver* CMainFrame::Resolver() {
	// the UI's: the open version's files read by path, made again for another version, tree or architecture
	if (!m_Source || !m_Db.IsOpen())
		return nullptr;
	if (!m_Resolver)
		m_Resolver = std::make_unique<MemberResolver>(m_Db, m_Source->Version(),
			[this](std::string const& path) -> std::optional<std::string> {
				if (auto text = FileText(path))
					return *text;
				return std::nullopt;
			}, m_PreferredArch);
	if (m_Resolver->Model.Name != LayoutModel().Name)
		m_Resolver->Model = LayoutModel();
	if (!m_Resolver->ConfigValue && m_Config) {
		// the .config's values (the resolver is made again when another is loaded)
		m_Resolver->ConfigValue = [this](std::string const& name) -> std::optional<std::string> {
			if (!m_Config)
				return std::nullopt;
			auto it = m_Config->Values.find(name);
			return it == m_Config->Values.end() ? std::string() : it->second;
		};
	}
	if (!m_Resolver->InactiveLines && m_Config) {
		// the lines the .config leaves out of a header (for layouts): its #if's evaluated
		m_Resolver->InactiveLines = [this](std::string const&, std::string_view text) {
			std::vector<std::pair<uint32_t, uint32_t>> ranges;
			if (m_Config)
				for (auto const& r : FindInactiveLines(text, *m_Config))
					ranges.emplace_back(r.First, r.Last);
			return ranges;
		};
	}
	m_Resolver->TrimCaches();
	return m_Resolver.get();
}

std::optional<DefinitionLocation> CMainFrame::ResolveMember(CSourceView* view, MemberAccess const& access) {
	auto resolver = Resolver();
	if (!resolver || !view || access.Members.empty())
		return std::nullopt;
	std::vector<std::string> chain{ access.Root };
	chain.insert(chain.end(), access.Members.begin(), access.Members.end());
	// the root's type when the text tells: a cast, or a parameter's or local's declaration; a call's arguments' types
	// (a macro's expansion is typed with them); else the resolver's (a global, current, a call's result)
	std::optional<TypeName> rootType;
	MemberResolver::Locals locals;
	if (!access.CastType.empty())
		rootType = TypeName{ access.CastType, access.CastTag };
	else if (access.RootIsCall) {
		for (auto const& argument : SplitArguments(access.RootArguments)) {
			std::string_view name = argument;
			while (!name.empty() && (name.front() == '&' || name.front() == '*' || name.front() == '(' || name.front() == ' '))
				name.remove_prefix(1);
			while (!name.empty() && (name.back() == ')' || name.back() == ' '))
				name.remove_suffix(1);
			if (name.empty() || !IsIdentStart(name.front()) || !std::ranges::all_of(name, IsIdentChar))
				continue;
			if (auto prefix = view->LocalDeclarationPrefix(access.RootPosition, std::string(name)))
				if (auto type = TypeFromDeclaration(*prefix))
					locals.emplace_back(std::string(name), *type);
		}
	}
	else if (access.RootPosition >= 0) {
		if (auto prefix = view->LocalDeclarationPrefix(access.RootPosition, access.Root))
			rootType = TypeFromDeclaration(*prefix);
	}
	return resolver->ResolveChain(chain, rootType, access.RootIsCall && !rootType, access.RootArguments, locals);
}

//
// History: diffs between versions, the releases a file changed in, blame
//

CSourceView* CMainFrame::ViewAt(int page) const {
	if (page < 0 || page >= Tabs().GetPageCount())
		return nullptr;
	auto data = Tabs().GetPageData(page);
	return IsViewData(data) ? static_cast<CSourceView*>(data) : nullptr;
}

CDiffPage* CMainFrame::DiffAt(int page) const {
	if (page < 0 || page >= Tabs().GetPageCount())
		return nullptr;
	auto data = Tabs().GetPageData(page);
	return m_DiffPages.contains(data) ? static_cast<CDiffPage*>(data) : nullptr;
}

bool CMainFrame::HasHistory() const {
	return m_Source && m_Source->IsVersioned();
}

void CMainFrame::UpdateCodeFontHandle() {
	LOGFONTW font{};
	wcsncpy_s(font.lfFaceName, ToWide(CSourceView::CodeFontFace()).c_str(), _TRUNCATE);
	font.lfHeight = -::MulDiv(CSourceView::CodeFontSize(), static_cast<int>(::GetDpiForWindow(m_hWnd)), 720);
	font.lfWeight = FW_NORMAL;
	font.lfCharSet = DEFAULT_CHARSET;
	CFont created;
	if (!created.CreateFontIndirect(&font))
		return;
	ForEachPage([&](CSourceView*, CDiffPage* diff) {
		if (diff)
			diff->SetFont(created);
		});
	for (auto page : m_CommitPages)
		page->SetFont(m_UIFont, created);
	auto old = m_CodeFont.Detach();
	m_CodeFont.Attach(created.Detach());
	if (old)
		::DeleteObject(old);
}

void CMainFrame::OpenDiff(std::string const& path, std::string const& leftVersion, std::string const& rightVersion,
	std::string const& leftPath) {
	if (!m_Source)
		return;
	CWaitCursor wait;
	auto read = [&](std::string const& version, std::string const& file) -> std::string {
		if (version.empty())
			return {};
		return m_Source->ReadFileAt(version, file).value_or(std::string());
	};
	auto left = read(leftVersion, leftPath.empty() ? path : leftPath), right = read(rightVersion, path);
	auto page = new CDiffPage;
	page->OnDestroyed = [this](CDiffPage* p) { m_DiffPages.erase(p); };
	page->Create(Tabs(), path, leftVersion, rightVersion, left, right, m_CodeFont, CSourceView::TabWidth(), leftPath);
	m_DiffPages.insert(page);
	Tabs().AddPage(page->m_hWnd, page->Title().c_str(), TabImageFor(path), page);
	auto [removed, added] = page->Counts();
	SetStatusText(StatusMessage, std::format(L"{}: {} line(s) removed, {} added from {} to {}", ToWide(path), removed, added,
		ToWide(leftVersion.empty() ? "nothing" : leftVersion), ToWide(rightVersion.empty() ? "nothing" : rightVersion)).c_str());
	page->SetFocus();
}

LRESULT CMainFrame::OnCompare(WORD, WORD, HWND, BOOL&) {
	auto view = FileView();
	if (!view || !HasHistory())
		return 0;
	// the palette lists the other versions, newest first: picking one opens the diff
	m_CompareFile = view->Path();
	m_CompareTree = false;
	m_VersionItems.clear();
	for (auto const& version : m_Source->Versions()) {
		if (version != m_Source->Version())
			m_VersionItems.push_back(ToWide(version));
	}
	m_Palette.Palette().SetProviderItemCount(m_VersionsProvider, m_VersionItems.size());
	ShowPalette(L"~");
	return 0;
}

void CALLBACK CMainFrame::GetVersionItem(void* context, NMCMDPGETITEM* item) {
	auto self = static_cast<CMainFrame*>(context);
	if (item->index < self->m_VersionItems.size()) {
		item->pszName = self->m_VersionItems[item->index].c_str();
		item->pszShortcut = self->m_CompareTree ? L"compare the tree" : L"compare";
	}
}

LRESULT CMainFrame::OnFileHistory(WORD, WORD, HWND, BOOL&) {
	auto view = FileView();
	if (!view || !HasHistory())
		return 0;
	// each version's blob for the file, on a thread: a few hundred tags' trees
	auto generation = ++m_HistoryGeneration;
	if (m_HistoryJob.joinable()) {
		m_HistoryJob.request_stop();
		m_HistoryJob.join();
	}
	ShowResults(true);
	m_BottomPane.ShowPage(2);
	m_History.Begin(view->Path());
	m_HistoryJob = std::jthread([hWnd = m_hWnd, generation, repository = m_Source->Location(), versions = m_Source->Versions(),
		path = view->Path()](std::stop_token stop) {
		::SetThreadDescription(::GetCurrentThread(), L"History");
		// through renames: the file's path in each version, and its blob there
		auto file = GitFileVersions(repository, versions, path);
		if (stop.stop_requested())
			return;
		auto changes = new std::vector<FileChange>(FileChanges(versions, file.Keys, file.Paths, true));
		if (!::PostMessage(hWnd, WM_HISTORY_DONE, generation, reinterpret_cast<LPARAM>(changes)))
			delete changes;
		});
	return 0;
}

void CMainFrame::ShowCommitChange(CSourceView* view, std::string const& commit, std::string const& path) {
	if (!m_Source || commit.empty())
		return;
	// the commit's parent against the commit (the file as it was before it, at the same path: a root commit's is empty)
	auto shortId = commit.substr(0, 12);
	ToSideIfCtrl();
	OpenDiff(path, shortId + "^", shortId);
}

void CMainFrame::UpdateResultMarks() {
	// a tree comparison's results are files, not lines
	ForEachPage([&](CSourceView* view, CDiffPage*) {
		if (view && view->IsLoaded())
			view->SetResultLines(m_TreeDiff ? std::vector<uint32_t>() : m_Results.LinesOf(view->Path()));
		});
}

UINT CMainFrame::TrackMenu(std::vector<MenuItem> const& items, POINT screen) {
	CMenu menu;
	menu.CreatePopupMenu();
	for (auto const& item : items) {
		if (item.Id == 0) {
			menu.AppendMenu(MF_SEPARATOR);
			continue;
		}
		menu.AppendMenu(MF_STRING | (item.Enabled ? 0 : MF_GRAYED) | (item.Checked ? MF_CHECKED : 0), static_cast<UINT_PTR>(item.Id), item.Text.c_str());
		if (auto it = m_CommandBitmaps.find(item.Id); it != m_CommandBitmaps.end()) {
			MENUITEMINFOW info{ sizeof(info) };
			info.fMask = MIIM_BITMAP;
			info.hbmpItem = it->second;
			menu.SetMenuItemInfo(item.Id, FALSE, &info);
		}
	}
	SetForegroundWindow(m_hWnd);
	return menu.TrackPopupMenu(TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN, screen.x, screen.y, m_hWnd);
}

LRESULT CMainFrame::OnTreeRightClick(int, LPNMHDR, BOOL&) {
	// the item under the mouse, selected
	auto& tree = m_FileTree.Tree();
	POINT pt;
	::GetCursorPos(&pt);
	auto client = pt;
	tree.ScreenToClient(&client);
	UINT flags = 0;
	auto item = tree.HitTest(client, &flags);
	if (!item || !(flags & TVHT_ONITEM))
		return FALSE;   // not on an item (or from the keyboard): the tree goes on to send WM_CONTEXTMENU
	ShowTreeMenu(item, pt);
	return TRUE;    // no WM_CONTEXTMENU after it
}

LRESULT CMainFrame::OnContextMenu(UINT, WPARAM, LPARAM lParam, BOOL& handled) {
	// from the keyboard (Shift+F10, the menu key) in the file tree: its selected item's, under it
	auto& tree = m_FileTree.Tree();
	if (lParam != -1) {
		handled = FALSE;
		return 0;
	}
	if (auto item = tree.GetSelectedItem()) {
		tree.EnsureVisible(item);
		CRect rc;
		tree.GetItemRect(item, &rc, TRUE);
		POINT pt{ rc.left, rc.bottom };
		tree.ClientToScreen(&pt);
		ShowTreeMenu(item, pt);
	}
	return 0;
}

void CMainFrame::ShowTreeMenu(HTREEITEM item, POINT pt) {
	auto& tree = m_FileTree.Tree();
	tree.SelectItem(item);
	enum : UINT { Open = 1, OpenSide, Toggle, CopyPath, History, Compare };
	auto file = m_FileTree.FileAt(item);
	auto folder = m_FileTree.FolderAt(item);
	std::vector<MenuItem> items;
	if (file) {
		items = { { Open, L"&Open\tEnter" }, { OpenSide, L"Open to the &Side\tCtrl+Enter" }, {},
			{ CopyPath, L"Copy &Path" } };
		if (HasHistory())
			items.push_back({ History, L"File &History" });
	}
	else if (folder) {
		bool expanded = (tree.GetItemState(item, TVIS_EXPANDED) & TVIS_EXPANDED) != 0;
		items = { { Toggle, expanded ? L"&Collapse" : L"&Expand" }, {}, { CopyPath, L"Copy &Path" } };
		if (HasHistory())
			items.push_back({ Compare, L"Compare Folder with &Version..." });
	}
	else
		return;
	switch (TrackMenu(items, pt)) {
		case OpenSide:
			m_ForceSide = true;
			[[fallthrough]];
		case Open:
			ToSideIfCtrl();
			PushHistory();
			if (auto view = OpenFile(*file))
				view->SetFocus();
			break;
		case Toggle:
			tree.Expand(item, TVE_TOGGLE);
			break;
		case CopyPath:
			CopyToClipboard(m_hWnd, ToWide(file ? *file : *folder));
			break;
		case History:
			if (auto view = OpenFile(*file)) {
				view->SetFocus();
				SendMessage(WM_COMMAND, ID_HISTORY_FILE);
			}
			break;
		case Compare:
			CompareTree(*folder);
			break;
	}
}

LRESULT CMainFrame::OnTabContextMenu(int, LPNMHDR hdr, BOOL&) {
	// the tab clicked becomes its group's active one: the commands work on it
	auto info = reinterpret_cast<TBVCONTEXTMENUINFO*>(hdr);
	if (SideVisible() && (hdr->hwndFrom == m_SideTabs.m_hWnd || hdr->hwndFrom == m_Tabs.m_hWnd))
		SetGroup(hdr->hwndFrom == m_SideTabs.m_hWnd ? 1 : 0);
	auto page = static_cast<int>(hdr->idFrom);
	if (page < 0 || page >= Tabs().GetPageCount())
		return 0;
	Tabs().SetActivePage(page);
	auto view = ViewAt(page);
	std::vector<MenuItem> items{ { ID_WINDOW_CLOSE_TAB, L"&Close\tCtrl+W" },
		{ ID_WINDOW_CLOSE_OTHERS, L"Close &Others", Tabs().GetPageCount() > 1 }, { ID_WINDOW_CLOSE_ALL_TABS, L"Close &All" } };
	if (view) {
		items.push_back({});
		items.push_back({ ID_EDIT_COPY_PATH, L"Copy &Path" });
		items.push_back({ ID_WINDOW_MOVE_TO_GROUP, L"&Move to Other Group" });
		auto const& path = view->Path();
		if (path.ends_with(".c") || path.ends_with(".h") || path.ends_with(".S"))
			items.push_back({ ID_GO_HEADER_SOURCE, L"Header/Source &File\tAlt+O" });
		if (HasHistory())
			items.push_back({ ID_HISTORY_FILE, L"File &History\tCtrl+Shift+H" });
	}
	if (auto id = TrackMenu(items, info->pt))
		SendMessage(WM_COMMAND, id);
	return 0;
}

LRESULT CMainFrame::OnCloseOtherTabs(WORD, WORD, HWND, BOOL&) {
	// every tab of the active group but its active one
	auto& tabs = Tabs();
	auto active = tabs.GetActivePage();
	if (active < 0)
		return 0;
	auto keep = tabs.GetPageData(active);
	for (int i = tabs.GetPageCount() - 1; i >= 0; i--)
		if (tabs.GetPageData(i) != keep)
			tabs.RemovePage(i);
	UpdateOutline();
	return 0;
}

void CMainFrame::ShowResultsMenu(POINT screen) {
	enum : UINT { Open = 1, OpenSide, CopyOne, CopyAll };
	bool selected = m_Results.HasSelection();
	std::vector<MenuItem> items{ { Open, L"&Open\tEnter", selected }, { OpenSide, L"Open to the &Side\tCtrl+Enter", selected }, {},
		{ CopyOne, L"&Copy\tCtrl+C", selected }, { CopyAll, L"Copy &All", m_Results.Count() > 0 },
		{ ID_SEARCH_EXPORT, L"&Export Results...", m_Results.Count() > 0 } };
	switch (auto id = TrackMenu(items, screen)) {
		case OpenSide:
			m_ForceSide = true;
			[[fallthrough]];
		case Open:
			m_Results.ActivateSelected();
			m_ForceSide = false;
			break;
		case CopyOne:
			CopyToClipboard(m_hWnd, ToWide(m_Results.Text(true)));
			break;
		case CopyAll:
			CopyToClipboard(m_hWnd, ToWide(m_Results.Text(false)));
			break;
		default:
			if (id)
				SendMessage(WM_COMMAND, id);
	}
}

void CMainFrame::ShowCallTreeMenu(POINT screen) {
	enum : UINT { Open = 1, OpenSide, CopyOne, CallGraph, FlowGraph = ID_GO_FLOW_GRAPH };	// (the command's id: its icon)
	bool location = m_CallTree.HasLocation();
	auto node = m_CallTree.SelectedNode();
	bool function = node && !node->Pointer && node->Kind == SymbolKind::Function;
	std::vector<MenuItem> items{ { Open, L"&Open\tEnter", location }, { OpenSide, L"Open to the &Side\tCtrl+Enter", location }, {},
		{ CallGraph, L"Call &Graph", node && !node->Pointer }, { FlowGraph, L"Flo&w Graph", function }, {}, { CopyOne, L"&Copy" } };
	switch (TrackMenu(items, screen)) {
		case CallGraph: {
			auto root = *node;
			root.HasSite = false;
			root.Loaded = false;
			ShowCallGraph(std::move(root));
			break;
		}
		case FlowGraph:
			if (auto d = FunctionDefinition(node->Name, node->Path, node->Line))
				ShowFlowGraph(*d);
			break;
		case OpenSide:
			m_ForceSide = true;
			[[fallthrough]];
		case Open:
			m_CallTree.ActivateSelected();
			m_ForceSide = false;
			break;
		case CopyOne:
			CopyToClipboard(m_hWnd, m_CallTree.SelectedText());
			break;
	}
}

void CMainFrame::ShowHistoryMenu(POINT screen) {
	if (m_History.ShowingCommits()) {
		// a release's commits
		enum : UINT { Show = 1, Change, ChangeSide, Back, CopyOne };
		std::optional<CommitSummary> commit;
		if (auto selected = m_History.SelectedCommit())
			commit = *selected;
		bool selected = commit.has_value();
		std::vector<MenuItem> items{ { Show, L"Show C&ommit\tEnter", selected }, { Change, L"Show Its C&hange to the File", selected },
			{ ChangeSide, L"Show Its Change to the File to the &Side", selected }, {}, { Back, L"&Back to Releases" }, {},
			{ CopyOne, L"&Copy", selected } };
		switch (TrackMenu(items, screen)) {
			case Show:
				OpenCommit(commit->Id);
				break;
			case ChangeSide:
				m_ForceSide = true;
				[[fallthrough]];
			case Change: {
				ToSideIfCtrl();
				auto shortId = commit->Id.substr(0, 12);
				OpenDiff(commit->Path, shortId + "^", shortId);
				m_ForceSide = false;
				break;
			}
			case Back:
				m_History.ShowReleases();
				break;
			case CopyOne:
				CopyToClipboard(m_hWnd, m_History.SelectedText());
				break;
		}
		return;
	}
	enum : UINT { Open = 1, OpenSide, Commits, Layouts, CopyOne };
	bool selected = m_History.HasSelection();
	std::optional<FileChange> change;
	if (auto c = m_History.SelectedChange())
		change = *c;
	// not for the oldest (it'd be the whole history before it)
	bool commits = change && !change->Previous.empty() && HasHistory();
	std::vector<MenuItem> items{ { Open, L"Show C&hange\tEnter", selected }, { OpenSide, L"Show Change to the &Side\tCtrl+Enter", selected },
		{ Commits, L"Co&mmits in This Release", commits } };
	// a struct's history: its layouts in the release and the one before
	auto index = m_History.SelectedChangeIndex();
	if (!m_SymbolHistory.Layouts.empty() && m_History.Symbol() == m_SymbolHistory.Symbol && m_History.Path() == m_SymbolHistory.Path) {
		bool both = index >= 0 && index < static_cast<int>(m_SymbolHistory.Layouts.size()) && m_SymbolHistory.Layouts[index] &&
			m_SymbolHistory.PreviousLayouts[index];
		items.push_back({ Layouts, L"Compare &Layouts", both });
	}
	items.push_back({});
	items.push_back({ CopyOne, L"&Copy", selected });
	switch (TrackMenu(items, screen)) {
		case Layouts:
			ShowHistoryLayouts(index);
			break;
		case OpenSide:
			m_ForceSide = true;
			[[fallthrough]];
		case Open:
			m_History.ActivateSelected();
			m_ForceSide = false;
			break;
		case Commits:
			ShowReleaseCommits(*change);
			break;
		case CopyOne:
			CopyToClipboard(m_hWnd, m_History.SelectedText());
			break;
	}
}

void CMainFrame::ShowReleaseCommits(FileChange const& change) {
	if (!m_Source || !HasHistory())
		return;
	auto generation = ++m_HistoryGeneration;
	if (m_HistoryJob.joinable()) {
		m_HistoryJob.request_stop();
		m_HistoryJob.join();
	}
	auto path = change.Path.empty() ? m_History.Path() : change.Path;
	m_ReleaseCommitsTitle = std::format(L"Commits to {} in {}", ToWide(path), ToWide(change.Version));
	m_History.ShowCommits(m_ReleaseCommitsTitle, {}, std::format(L"Going through the commits since {}...", ToWide(change.Previous)));
	std::vector<std::string> paths{ path };
	if (!change.PreviousPath.empty() && change.PreviousPath != path)
		paths.push_back(change.PreviousPath);
	m_HistoryJob = std::jthread([hWnd = m_hWnd, generation, repository = m_Source->Location(), newer = change.Version,
		older = change.Previous, paths](std::stop_token stop) {
		::SetThreadDescription(::GetCurrentThread(), L"Release commits");
		auto result = new FileCommitsResult(GitFileCommits(repository, newer, older, paths, stop));
		if (stop.stop_requested() || !::PostMessage(hWnd, WM_FILE_COMMITS_DONE, generation, reinterpret_cast<LPARAM>(result)))
			delete result;
		});
}

LRESULT CMainFrame::OnFileCommitsDone(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<FileCommitsResult> result(reinterpret_cast<FileCommitsResult*>(lParam));
	if (generation != m_HistoryGeneration || !m_History.ShowingCommits())
		return 0;
	if (m_HistoryJob.joinable())
		m_HistoryJob.join();
	std::wstring status;
	if (!result->Error.empty())
		status = ToWide(result->Error);
	else
		status = std::format(L"{} commit{} of {} looked at ({:.1f} s; merges aren't counted); Enter shows one", result->Commits.size(),
			result->Commits.size() == 1 ? L"" : L"s", result->Walked, result->Seconds);
	m_History.ShowCommits(m_ReleaseCommitsTitle, std::move(result->Commits), std::move(status));
	return 0;
}

void CMainFrame::ShowBlameMenu(CSourceView* view, std::string const& commit, std::string const& path, int line, POINT screen) {
	enum : UINT { Show = 1, Change, Message, CopyId };
	std::vector<MenuItem> items{ { Show, L"Show &Commit" }, { Change, L"Show Its Change to This &File\tCtrl+Click" },
		{ Message, L"Commit &Message\tClick" }, {}, { CopyId, L"Copy Commit &Id" } };
	switch (TrackMenu(items, screen)) {
		case Show:
			OpenCommit(commit);
			break;
		case Change:
			ShowCommitChange(view, commit, path);
			break;
		case Message:
			ShowCommit(view, commit, line);
			break;
		case CopyId:
			CopyToClipboard(m_hWnd, ToWide(commit));
			break;
	}
}

void CMainFrame::OpenCommit(std::string const& commit) {
	if (!m_Source || !HasHistory() || commit.empty())
		return;
	for (auto page : m_CommitPages)
		if (page->Info().Id.starts_with(commit) && ShowListPage(page))
			return;
	// a big merge's files and their line counts take seconds: not on this thread
	auto generation = ++m_CommitGeneration;
	SetStatusText(StatusMessage, std::format(L"Reading commit {}...", ToWide(commit.substr(0, 12))).c_str());
	std::thread([hWnd = m_hWnd, generation, repository = m_Source->Location(), commit] {
		::SetThreadDescription(::GetCurrentThread(), L"Commit");
		auto done = new CommitDone{ repository, GitCommitInfo(repository, commit) };
		if (!::PostMessage(hWnd, WM_COMMIT_DONE, generation, reinterpret_cast<LPARAM>(done)))
			delete done;
		}).detach();
}

LRESULT CMainFrame::OnCommitDone(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<CommitDone> done(reinterpret_cast<CommitDone*>(lParam));
	// another asked for since, or another tree open
	if (generation != m_CommitGeneration || !m_Source || done->Repository != m_Source->Location())
		return 0;
	ShowCommitPage(std::move(done->Info));
	return 0;
}

void CMainFrame::ShowCommitPage(CommitInfo info) {
	if (!info.Error.empty()) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, std::format(L"Show Commit: {}", ToWide(info.Error)).c_str());
		return;
	}
	for (auto page : m_CommitPages)
		if (page->Info().Id == info.Id && ShowListPage(page))
			return;
	auto id = info.Id.substr(0, 12);
	auto page = new CCommitPage;
	page->Key = info.Id;
	page->OnDestroyed = [this](CCommitPage* p) { m_CommitPages.erase(p); m_ListPages.erase(p); };
	page->OnOpenFile = [this, id](CommitFile const& file) {
		ToSideIfCtrl();
		OpenCommitFile(id, file);
	};
	page->OnContextMenu = [this, page, id](CommitFile const* file, POINT pt) {
		enum : UINT { Diff = 1, DiffSide, Open, CopyPath, CopyId };
		bool selected = file != nullptr;
		std::vector<MenuItem> items{ { Diff, L"Show &Change\tEnter", selected }, { DiffSide, L"Show Change to the &Side\tCtrl+Enter", selected },
			{ Open, L"&Open File (the version shown)", selected && file->Type != TreeChange::Kind::Removed }, {},
			{ CopyPath, L"Copy &Path", selected }, { CopyId, L"Copy Commit &Id" } };
		switch (TrackMenu(items, pt)) {
			case DiffSide:
				m_ForceSide = true;
				[[fallthrough]];
			case Diff:
				ToSideIfCtrl();
				OpenCommitFile(id, *file);
				m_ForceSide = false;
				break;
			case Open:
				ToSideIfCtrl();
				NavigateTo(file->Path, 0, 0, 0);
				break;
			case CopyPath:
				CopyToClipboard(m_hWnd, ToWide(file->Path));
				break;
			case CopyId:
				CopyToClipboard(m_hWnd, ToWide(page->Info().Id));
				break;
		}
	};
	page->Create(Tabs(), std::move(info), m_UIFont, m_CodeFont);
	m_CommitPages.insert(page);
	m_ListPages.insert(page);
	Tabs().AddPage(page->m_hWnd, page->Title().c_str(), TabImageFor("commit.txt"), page);
	SetStatusText(StatusMessage, L"");
	page->SetFocus();
}

void CMainFrame::OpenCommitFile(std::string const& commit, CommitFile const& file) {
	// each side at its path (a renamed file's older one on the left); a removed file's right side is empty
	OpenDiff(file.Path, commit + "^", commit, file.OldPath);
}

namespace {
	bool HasSymbolHistory(SymbolKind kind);     // what Symbol History follows
}

void CMainFrame::ShowContextMenu(CSourceView* view, POINT screen) {
	// the view's group is the active one: the commands work on its caret
	if (SideVisible())
		SetGroup(m_SideTabs.IsChild(view->m_hWnd) ? 1 : 0);
	auto [word, hint] = view->WordAtCaret();
	bool code = view->Language() == SourceLanguage::C;
	bool identifier = !word.empty() && IsIdentStart(word[0]);

	// what the word is: a parameter or local, a member, else the index's best definition
	std::wstring what;
	std::optional<SymbolKind> kind;
	if (identifier) {
		if (auto local = code ? view->LocalUsesAtCaret() : std::nullopt) {
			what = std::format(L"{} {}", local->Parameter ? L"parameter" : L"local", ToWide(word));
		}
		else if (hint == LookupHint::Member) {
			kind = SymbolKind::Member;
			what = L"member " + ToWide(word);
			if (code) {
				if (auto access = view->MemberAccessAtCaret())
					if (auto member = ResolveMember(view, *access); member && !member->Scope.empty())
						what = std::format(L"member {}.{}", ToWide(member->Scope), ToWide(word));
			}
		}
		else if (m_Source && m_Db.IsOpen()) {
			LookupContext context{ word, view->Path(), hint, m_PreferredArch };
			auto ranked = RankDefinitions(m_Db.FindDefinitions(m_Source->Version(), word), context);
			if (!ranked.empty()) {
				kind = ranked.front().Location.Kind;
				what = std::format(L"{} {}", ToWide(SymbolKindName(*kind)), ToWide(word));
			}
		}
	}

	CMenu menu;
	menu.CreatePopupMenu();
	auto add = [&](UINT id, std::wstring const& text, bool enabled = true, bool checked = false) {
		menu.AppendMenu(MF_STRING | (enabled ? 0 : MF_GRAYED) | (checked ? MF_CHECKED : 0), static_cast<UINT_PTR>(id), text.c_str());
		if (auto it = m_CommandBitmaps.find(id); it != m_CommandBitmaps.end()) {
			MENUITEMINFOW info{ sizeof(info) };
			info.fMask = MIIM_BITMAP;
			info.hbmpItem = it->second;
			menu.SetMenuItemInfo(id, FALSE, &info);
		}
	};
	bool isFunction = kind == SymbolKind::Function || kind == SymbolKind::Declaration || kind == SymbolKind::Macro;
	bool isType = kind == SymbolKind::Struct || kind == SymbolKind::Union || (identifier && hint == LookupHint::Tag);
	if (identifier) {
		// what it is, as a title
		menu.AppendMenu(MF_STRING | MF_GRAYED, static_cast<UINT_PTR>(0), (what.empty() ? ToWide(word) : what).c_str());
		menu.AppendMenu(MF_SEPARATOR);
		bool local = what.starts_with(L"parameter") || what.starts_with(L"local");
		add(ID_GO_DEFINITION, local ? L"Go to &Declaration\tF12" : L"Go to &Definition\tF12");
		add(ID_GO_REFERENCES, L"Find All &References\tShift+F12");
		add(ID_GO_QUICK_INFO, L"&Quick Info\tCtrl+I");
		if (isFunction && code) {
			add(ID_GO_CALL_HIERARCHY, L"Call &Hierarchy\tShift+Alt+H");
			add(ID_GO_CALL_GRAPH, L"Call &Graph\tShift+Alt+G");
		}
		if (kind == SymbolKind::Function && code)
			add(ID_GO_FLOW_GRAPH, L"Flo&w Graph\tShift+Alt+W");
		if (isType && code)
			add(ID_GO_TYPE_HIERARCHY, L"T&ype Hierarchy\tCtrl+Alt+T");
		if ((isType || kind == SymbolKind::Typedef) && code) {
			add(ID_GO_LAYOUT, L"Struct &Layout");
			add(ID_GO_COMPARE_LAYOUT, L"Compare Layo&ut...");
			add(ID_EDIT_COPY_LAYOUT, L"Copy La&yout");
		}
		if (kind == SymbolKind::Macro && code)
			add(ID_GO_EXPAND_MACRO, L"E&xpand Macro\tCtrl+Shift+E");
		if (HasHistory() && !CSourceView::IsVirtualPath(view->Path()) && std::ranges::any_of(view->Definitions(), [&](SymbolDef const& d) {
			return HasSymbolHistory(d.Kind) && d.Name == word; }))
			add(ID_HISTORY_FUNCTION, L"Symbol Hi&story\tCtrl+Alt+Shift+H");
		menu.AppendMenu(MF_SEPARATOR);
	}
	else if (!word.empty()) {
		// not an identifier (an #include's path, a Makefile's target...): F12 still follows a link
		add(ID_GO_DEFINITION, L"&Open\tF12");
		menu.AppendMenu(MF_SEPARATOR);
	}
	if (code && kind != SymbolKind::Function && !CSourceView::IsVirtualPath(view->Path())) {
		// the function the caret is in
		auto line = static_cast<uint32_t>(view->CurrentLine());
		for (auto const& d : view->Definitions())
			if (d.Kind == SymbolKind::Function && d.Line <= line && line <= d.EndLine) {
				add(ID_GO_FLOW_GRAPH, std::format(L"Flo&w Graph of {}\tShift+Alt+W", ToWide(d.Name)));
				menu.AppendMenu(MF_SEPARATOR);
				break;
			}
	}
	if (view->HasSelection() && code && kind != SymbolKind::Macro)
		add(ID_GO_EXPAND_MACRO, L"E&xpand Macros in the Selection\tCtrl+Shift+E");
	add(ID_EDIT_COPY, L"&Copy\tCtrl+C", view->HasSelection());
	add(ID_EDIT_COPY_LOCATION, L"Copy &Location\tCtrl+Shift+C");
	menu.AppendMenu(MF_SEPARATOR);
	add(ID_BOOKMARK_TOGGLE, L"Toggle &Bookmark\tCtrl+F2");
	auto const& path = view->Path();
	if (path.ends_with(".c") || path.ends_with(".h") || path.ends_with(".S"))
		add(ID_GO_HEADER_SOURCE, L"Header/Source &File\tAlt+O");
	if (HasHistory()) {
		add(ID_HISTORY_BLAME, L"Bl&ame\tCtrl+Shift+B", true, view->HasBlame());
		if (view->HasBlame())
			add(ID_HISTORY_LINE_CHANGE, L"Line's C&hange\tCtrl+Shift+G");
	}
	SetForegroundWindow(m_hWnd);
	auto id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN, screen.x, screen.y, m_hWnd);
	if (id != 0)
		SendMessage(WM_COMMAND, MAKEWPARAM(id, 0), 0);
}

std::vector<std::string> CMainFrame::SyscallTables() {
	// the architecture's tables that this tree has (the generic one only when it has none of its own)
	std::unordered_set<std::string> paths;
	for (auto const& file : AllFiles())
		paths.insert(file.Path);
	std::vector<std::string> tables;
	for (auto const& candidate : SyscallTablePaths(m_PreferredArch))
		if (paths.contains(candidate) && (candidate != "scripts/syscall.tbl" || tables.empty()))
			tables.push_back(candidate);
	return tables;
}

std::optional<CMainFrame::SyscallList> CMainFrame::LoadSyscalls(std::string table) {
	// a syscall table (the architecture's first when not given), each call at its SYSCALL_DEFINE with its parameters
	// (else at its line in the table)
	if (!m_Source)
		return std::nullopt;
	if (table.empty()) {
		auto tables = SyscallTables();
		if (!tables.empty())
			table = tables.front();
	}
	SyscallList list;
	list.Table = table;
	auto text = table.empty() ? nullptr : FileText(table);
	if (!text) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, std::format(L"System Calls: no syscall table for {}", ToWide(m_PreferredArch)).c_str());
		return std::nullopt;
	}
	auto entries = ParseSyscallTable(*text);
	list.Indexed = m_Db.IsOpen() && m_Db.IsVersionIndexed(m_Source->Version());
	for (auto& entry : entries) {
		SyscallList::Call call{ std::move(entry), list.Table };
		call.Line = call.Entry.Line;
		if (list.Indexed && !call.Entry.Entry.empty()) {
			// its implementation: a function of the kernel's own, not a test's helper of the same name or another
			// architecture's; a call with only a compat one (x86's 32-bit sigreturn) has that. Never syscalls.h's declaration
			for (auto const& name : { call.Entry.Entry, call.Entry.Compat }) {
				if (name.empty())
					continue;
				LookupContext context{ name, list.Table, LookupHint::None, m_PreferredArch };
				auto ranked = RankDefinitions(m_Db.FindDefinitions(m_Source->Version(), name), context);
				// posix-timers.c's clock_gettime, not posix-stubs.c's (for a kernel without timers)
				std::ranges::stable_partition(ranked, [](auto const& r) { return !r.Location.Path.ends_with("-stubs.c"); });
				auto it = std::ranges::find_if(ranked, [arch = "arch/" + m_PreferredArch + "/"](auto const& r) {
					auto const& path = r.Location.Path;
					return r.Location.Kind == SymbolKind::Function && !path.starts_with("tools/") && !path.starts_with("samples/") &&
						!path.starts_with("scripts/") && (!path.starts_with("arch/") || path.starts_with(arch));
					});
				if (it == ranked.end())
					continue;
				call.Path = it->Location.Path;
				call.Line = it->Location.Line;
				call.Column = it->Location.Column;
				call.Found = true;
				list.Found++;
				break;
			}
		}
		list.Calls.push_back(std::move(call));
	}
	// the parameters, from the definitions' lines (each file read once)
	std::ranges::stable_sort(list.Calls, [](auto const& a, auto const& b) { return a.Path < b.Path; });
	for (auto& call : list.Calls) {
		if (!call.Found)
			continue;
		auto lines = FileLines(call.Path);
		std::string text;
		for (auto i = call.Line; i < lines.size() && i < call.Line + 8; i++)
			text += std::string(lines[i]) + "\n";
		if (auto parameters = SyscallParameters(text))
			call.Parameters = *parameters;
	}
	std::ranges::stable_sort(list.Calls, [](auto const& a, auto const& b) { return a.Entry.Line < b.Entry.Line; });
	list.Status = std::format(L"{} system calls in {}, {} found in the code{}", list.Calls.size(), ToWide(list.Table), list.Found,
		list.Indexed ? L"" : L" (the index isn't ready: each opens its line in the table)");
	return list;
}

LRESULT CMainFrame::OnSyscalls(WORD, WORD, HWND, BOOL&) {
	auto list = LoadSyscalls();
	if (!list)
		return 0;
	StopSearch();
	++m_SearchGeneration;
	ShowResults(true);
	m_BottomPane.ShowPage(0);
	m_TreeDiff.reset();
	// each row with its class (the ABI, the number): a classifier by hit would mix up two numbers with the same entry
	// point (x86-64's getsockopt and x32's)
	m_Results.Begin(std::format(L"System calls ({}, {})", ToWide(m_PreferredArch), ToWide(list->Table)), {}, L"Number");
	std::vector<std::pair<SearchHit, CResultsView::Class>> hits;
	for (auto const& call : list->Calls) {
		auto const& entry = call.Entry;
		SearchHit hit{ call.Path, call.Line, call.Column, 0 };
		hit.Text = entry.Name + (call.Parameters.empty() ? std::string() : "(" + call.Parameters + ")");
		if (!entry.Entry.empty()) {
			hit.Text += "  -> " + entry.Entry;
			if (!entry.Compat.empty())
				hit.Text += ", compat " + entry.Compat;
		}
		else
			hit.Text += "  (no entry point)";
		hits.emplace_back(std::move(hit), CResultsView::Class{ ToWide(entry.Abi), static_cast<int>(entry.Number), entry.Number });
	}
	m_Results.Add(std::move(hits));
	m_Results.Finish();
	m_Results.SetStatus(list->Status);
	SetStatusText(StatusMessage, list->Status.c_str());
	return 0;
}

std::vector<CSyscallsPage::Row> CMainFrame::SyscallRows(SyscallList const& list) {
	std::vector<CSyscallsPage::Row> rows;
	for (auto const& call : list.Calls) {
		auto const& entry = call.Entry;
		CSyscallsPage::Row row{ entry.Number, ToWide(entry.Abi), ToWide(entry.Name) };
		row.Parameters = ToWide(call.Parameters);
		row.Entry = entry.Entry.empty() ? L"(none)" : ToWide(entry.Entry);
		if (!entry.Compat.empty())
			row.Entry += L", compat " + ToWide(entry.Compat);
		row.Path = call.Path;
		row.Line = call.Line;
		row.Column = call.Column;
		row.Location = std::format(L"{}:{}{}", ToWide(call.Path), call.Line + 1, call.Found ? L"" : L"  (the table)");
		rows.push_back(std::move(row));
	}
	return rows;
}

bool CMainFrame::ShowListPage(void* page) {
	// an open tab of ours: shown (in its group)
	for (auto tabs : { &m_Tabs, &m_SideTabs }) {
		for (int i = 0; tabs->IsWindow() && i < tabs->GetPageCount(); i++)
			if (tabs->GetPageData(i) == page) {
				SetGroup(tabs == &m_Tabs ? 0 : 1);
				tabs->SetActivePage(i);
				::SetFocus(tabs->GetPageHWND(i));
				return true;
			}
	}
	return false;
}

LRESULT CMainFrame::OnSyscallsTab(WORD, WORD, HWND, BOOL&) {
	if (!m_Source)
		return 0;
	// one tab for a version and architecture: an open one is shown
	auto key = m_Source->Version() + "|" + m_PreferredArch;
	for (auto page : m_SyscallPages)
		if (page->Key == key && ShowListPage(page))
			return 0;
	auto tables = SyscallTables();
	auto list = LoadSyscalls(tables.empty() ? std::string() : tables.front());
	if (!list)
		return 0;
	std::vector<std::wstring> names;
	for (auto const& table : tables)
		names.push_back(ToWide(table));
	auto page = new CSyscallsPage;
	page->Key = key;
	page->OnDestroyed = [this](CSyscallsPage* p) { m_SyscallPages.erase(p); m_ListPages.erase(p); };
	page->OnOpen = [this](CSyscallsPage::Row const& row) {
		ToSideIfCtrl();
		NavigateTo(row.Path, static_cast<int>(row.Line), static_cast<int>(row.Column), 0);
	};
	page->Loader = [this, tables](size_t index) {
		std::vector<CSyscallsPage::Row> rows;
		if (index < tables.size())
			if (auto list = LoadSyscalls(tables[index])) {
				rows = SyscallRows(*list);
				SetStatusText(StatusMessage, list->Status.c_str());
			}
		return rows;
	};
	auto title = std::format(L"System calls ({})", ToWide(m_PreferredArch));
	page->Create(Tabs(), title, std::move(names), SyscallRows(*list), m_UIFont);
	m_SyscallPages.insert(page);
	m_ListPages.insert(page);
	Tabs().AddPage(page->m_hWnd, title.c_str(), TabImageFor(list->Table), page);
	SetStatusText(StatusMessage, list->Status.c_str());
	page->SetFocus();
	return 0;
}

bool CMainFrame::IsUapiHeader(std::string const& path) const {
	// the user-space headers: include/uapi and the architecture's own (another architecture's are its business)
	if (!path.ends_with(".h") || path.find("/uapi/") == std::string::npos || path.starts_with("tools/"))
		return false;
	return !path.starts_with("arch/") || path.starts_with("arch/" + m_PreferredArch + "/");
}

std::vector<CMainFrame::IoctlDefinition> CMainFrame::CollectIoctls() {
	// the user-space headers' #define NAME _IO...(...), its continuation lines too
	std::vector<IoctlDefinition> result;
	if (!m_Source)
		return result;
	auto trimEnd = [](std::string_view s) {
		while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
			s.remove_suffix(1);
		return s;
	};
	for (auto const& file : AllFiles()) {
		if (!IsUapiHeader(file.Path))
			continue;
		auto text = m_Source->ReadFile(file.Path);
		if (!text || text->find("_IO") == std::string::npos)
			continue;
		std::string_view all = *text;
		uint32_t line = 0;
		for (size_t start = 0; start < all.size(); line++) {
			auto end = all.find('\n', start);
			if (end == std::string_view::npos)
				end = all.size();
			auto l = all.substr(start, end - start);
			start = end + 1;
			if (l.find("define") == std::string_view::npos)
				continue;
			// continued with \ (_IOW(BTRFS_IOCTL_MAGIC, 1, \ then the argument's type): its lines too, the row at the
			// first; the text shown is them joined, each \ and the next line's indentation one space
			auto first = line;
			std::string shown(trimEnd(l));
			for (auto last = l; ; ) {
				last = trimEnd(last);
				if (last.empty() || last.back() != '\\' || start >= all.size())
					break;
				end = all.find('\n', start);
				if (end == std::string_view::npos)
					end = all.size();
				last = all.substr(start, end - start);
				l = all.substr(l.data() - all.data(), end - (l.data() - all.data()));
				start = end + 1;
				line++;
				shown.pop_back();
				shown = std::string(trimEnd(shown)) + " ";
				auto next = trimEnd(last);
				next.remove_prefix(std::min(next.size(), next.find_first_not_of(" \t")));
				shown += next;
			}
			if (l.find("_IO") == std::string_view::npos)
				continue;
			auto define = ParseIoctlDefine(l);
			if (!define)
				continue;
			result.push_back({ std::move(*define), file.Path, first, std::move(shown) });
		}
	}
	return result;
}

LRESULT CMainFrame::OnIoctls(WORD, WORD, HWND, BOOL&) {
	// every _IO/_IOR/_IOW/_IOWR command defined in the user-space headers (include/uapi, arch/*/include/uapi), from
	// the same scan as the tab's: a line search would miss a definition whose _IO...( is on its next line
	if (!m_Source)
		return 0;
	CWaitCursor wait;
	auto ioctls = CollectIoctls();
	StopSearch();
	++m_SearchGeneration;
	ShowResults(true);
	m_BottomPane.ShowPage(0);
	m_TreeDiff.reset();
	m_Results.Begin(L"Ioctl commands (uapi headers)");
	std::vector<std::pair<SearchHit, CResultsView::Class>> hits;
	for (auto& ioctl : ioctls) {
		SearchHit hit{ std::move(ioctl.Path), ioctl.Line, 0, 0 };
		hit.Text = ioctl.Text.size() > 512 ? ioctl.Text.substr(0, 512) : std::move(ioctl.Text);
		hits.emplace_back(std::move(hit), CResultsView::Class{ ToWide(ioctl.Define.Direction), INT_MAX });
	}
	auto status = std::format(L"{} ioctl commands in the user-space headers", hits.size());
	m_Results.Add(std::move(hits));
	m_Results.Finish();
	m_Results.SetStatus(status);
	SetStatusText(StatusMessage, status.c_str());
	return 0;
}

std::optional<std::pair<std::string, StructLayout>> CMainFrame::LayoutAtCaret(char const* command) {
	auto view = ActiveView();
	auto resolver = view ? Resolver() : nullptr;
	if (!resolver)
		return std::nullopt;
	// the type named at the caret (a tag, or a typedef), else the struct the caret's in
	auto [word, hint] = view->WordAtCaret();
	std::optional<StructLayout> layout;
	std::string name;
	if (!word.empty() && IsIdentStart(word[0])) {
		layout = resolver->TypeLayout({ word, hint == LookupHint::Tag });
		if (!layout && hint != LookupHint::Tag)
			layout = resolver->TypeLayout({ word, true });
		name = word;
	}
	if (!layout) {
		auto line = static_cast<uint32_t>(view->CurrentLine());
		for (auto const& d : view->Definitions())
			if ((d.Kind == SymbolKind::Struct || d.Kind == SymbolKind::Union) && d.Line <= line && line <= d.EndLine)
				name = d.Name;
		if (!name.empty())
			layout = resolver->TypeLayout({ name, true });
	}
	if (!layout) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, std::format(L"{}: put the caret on a struct's or a typedef's name, or in a struct's definition",
			ToWide(command)).c_str());
		return std::nullopt;
	}
	return std::pair{ name, std::move(*layout) };
}

LRESULT CMainFrame::OnIoctlsTab(WORD, WORD, HWND, BOOL&) {
	if (!m_Source)
		return 0;
	// one tab for a version and architecture (the commands' values depend on it): an open one is shown
	auto key = m_Source->Version() + "|" + m_PreferredArch;
	for (auto page : m_IoctlPages)
		if (page->Key == key && ShowListPage(page))
			return 0;
	CWaitCursor wait;
	std::vector<CIoctlsPage::Row> rows;
	for (auto& ioctl : CollectIoctls()) {
		auto& define = ioctl.Define;
		CIoctlsPage::Row row;
		row.NameUtf8 = define.Name;
		row.Name = ToWide(define.Name);
		row.DirectionText = define.Direction;
		row.Direction = ToWide(define.Direction);
		row.TypeText = define.Type;
		row.Type = ToWide(define.Type);
		row.NumberText = define.Number;
		row.Number = ToWide(define.Number);
		row.ArgumentText = define.Argument;
		row.Argument = ToWide(define.Argument);
		row.Location = std::format(L"{}:{}", ToWide(ioctl.Path), ioctl.Line + 1);
		row.Path = std::move(ioctl.Path);
		row.Line = ioctl.Line;
		rows.push_back(std::move(row));
	}
	if (rows.empty()) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Ioctl Commands: none in the user-space headers");
		return 0;
	}
	auto count = rows.size();
	auto page = new CIoctlsPage;
	page->Key = key;
	page->OnDestroyed = [this](CIoctlsPage* p) { m_IoctlPages.erase(p); m_ListPages.erase(p); };
	page->OnOpen = [this](CIoctlsPage::Row const& row) {
		ToSideIfCtrl();
		NavigateTo(row.Path, static_cast<int>(row.Line), 0, 0);
	};
	page->Decoder = [this](CIoctlsPage::Row& row) { DecodeIoctl(row); };
	page->Encoding = IoctlEncodingFor(m_PreferredArch);
	page->OnContextMenu = [this](CIoctlsPage::Row const& row, POINT pt) {
		enum : UINT { Open = 1, OpenSide, Handlers, Copy };
		std::vector<MenuItem> items{ { Open, L"&Go to Definition\tEnter" }, { OpenSide, L"Open to the &Side\tCtrl+Enter" }, {},
			{ Handlers, L"Find &Handlers" }, {}, { Copy, L"&Copy" } };
		switch (TrackMenu(items, pt)) {
			case OpenSide:
				m_ForceSide = true;
				[[fallthrough]];
			case Open:
				ToSideIfCtrl();
				NavigateTo(row.Path, static_cast<int>(row.Line), 0, 0);
				break;
			case Handlers:
				FindIoctlHandlers(row.NameUtf8);
				break;
			case Copy:
				CopyToClipboard(m_hWnd, std::format(L"{}\t{}\t{}\t{}\t{}", row.Name, row.Direction, row.Argument,
					CIoctlsPage::Hex(row.Command), row.Location));
				break;
		}
	};
	auto title = std::format(L"Ioctl commands ({})", ToWide(m_PreferredArch));
	page->Create(Tabs(), title, std::move(rows), m_UIFont);
	m_IoctlPages.insert(page);
	m_ListPages.insert(page);
	Tabs().AddPage(page->m_hWnd, title.c_str(), TabImageFor("ioctl.h"), page);
	SetStatusText(StatusMessage, std::format(L"{} ioctl commands in the user-space headers", count).c_str());
	page->SetFocus();
	return 0;
}

void CMainFrame::DecodeIoctl(CIoctlsPage::Row& row) {
	auto resolver = Resolver();
	if (!resolver)
		return;
	auto context = resolver->Constants();
	row.TypeValue = EvaluateConstant(row.TypeText, context);
	row.NumberValue = EvaluateConstant(row.NumberText, context);
	// a literal is shown with its value after it ('M' (0x4d), 0x46 (70)); a name or an expression after its value,
	// which a narrow column would otherwise cut off (0x93 = AUTOFS_IOCTL, 96 = AUTOFS_IOC_READY_CMD)
	auto literal = [](std::string const& text) { return !text.empty() && (text[0] == '\'' || (text[0] >= '0' && text[0] <= '9')); };
	if (row.TypeValue && row.TypeText.find("0x") != 0)
		row.Type = literal(row.TypeText) ? std::format(L"{} (0x{:02x})", ToWide(row.TypeText), *row.TypeValue)
			: std::format(L"0x{:02x} = {}", *row.TypeValue, ToWide(row.TypeText));
	if (row.NumberValue && row.NumberText != std::to_string(*row.NumberValue))
		row.Number = literal(row.NumberText) ? std::format(L"{} ({})", ToWide(row.NumberText), *row.NumberValue)
			: std::format(L"{} = {}", *row.NumberValue, ToWide(row.NumberText));
	// the argument's size: a type, or an array of one (char[16])
	if (row.ArgumentText.empty())
		row.Size = 0;
	else {
		std::string type = row.ArgumentText;
		uint64_t count = 1;
		if (auto open = type.find('['); open != std::string::npos && type.back() == ']') {
			auto n = EvaluateConstant(type.substr(open + 1, type.size() - open - 2), context);
			count = n ? static_cast<uint64_t>(*n) : 0;
			type = type.substr(0, open);
			while (!type.empty() && type.back() == ' ')
				type.pop_back();
		}
		if (auto size = context.SizeOf(type); size && count)
			row.Size = *size * count;
	}
	if (row.TypeValue && row.NumberValue && row.Size)
		row.Command = EncodeIoctl(IoctlEncodingFor(m_PreferredArch), row.DirectionText, static_cast<uint64_t>(*row.TypeValue),
			static_cast<uint64_t>(*row.NumberValue), *row.Size);
}

namespace {
	// an ioctl command's handlers, found on a thread with its own reader and connection to the index
	struct HandlersResult {
		std::vector<std::pair<SearchHit, CResultsView::Class>> Rows;
		size_t Cases{ 0 }, Tables{ 0 }, Installs{ 0 }, Calls{ 0 };
	};

	class HandlerFinder {
	public:
		HandlerFinder(IContentReader& reader, SymbolDb& db, std::string version, std::stop_token stop)
			: m_Reader(reader), m_Db(db), m_Version(std::move(version)), m_Stop(stop) {}

		HandlersResult Result;

		// switch cases and comparisons on the name (the functions they're in are the dispatchers), and tables
		// naming it with a function
		void Cases(std::string const& name, std::vector<SourceFile> const& files) {
			SearchOptions options;
			options.Pattern = "\\bcase\\s+" + name + "\\b|\\b" + name + "\\s*[!=]=|[!=]=\\s*" + name + "\\b";
			options.Regex = true;
			options.MatchCase = true;
			options.CodeOnly = true;
			TextMatcher matcher;
			std::string error;
			if (!matcher.Compile(options, error))
				return;
			for (auto const& file : files) {
				if (m_Stop.stop_requested())
					return;
				auto data = Get(file);
				if (!data)
					continue;
				for (auto const& hit : TextSearch::SearchText(matcher, options, file.Path, data->Text)) {
					auto function = FunctionAt(*data, hit.Line);
					if (Add(file.Path, *data, hit.Line, hit.Column, hit.Length,
						function.empty() ? std::wstring(L"case") : ToWide(function) + L"()", 0))
						Result.Cases++;
					if (!function.empty() && std::ranges::find(m_Dispatchers, function) == m_Dispatchers.end())
						m_Dispatchers.push_back(function);
				}
				Tables(name, file, *data);
			}
		}

		// tables only (DRM_IOCTL_DEF_DRV(NAME, ...) names the command without its DRM_IOCTL_ prefix)
		void Tables(std::string const& name, std::vector<SourceFile> const& files, std::string_view macro) {
			for (auto const& file : files) {
				if (m_Stop.stop_requested())
					return;
				if (auto data = Get(file))
					Tables(name, file, *data, macro);
			}
		}

		// where the dispatchers are installed (.unlocked_ioctl = f, ops->ioctl = f); one that isn't, where it's
		// called from, and where those callers are installed
		void Entries() {
			std::set<std::string> done;
			for (size_t i = 0; i < m_Dispatchers.size() && i < 10 && !m_Stop.stop_requested(); i++) {
				auto const& function = m_Dispatchers[i];
				if (!done.insert(function).second || Installed(function))
					continue;
				size_t callers = 0;
				for (auto const& file : CFiles(function)) {
					if (m_Stop.stop_requested())
						return;
					auto data = Get(file);
					if (!data || data->Text.find(function + "(") == std::string::npos)
						continue;
					for (auto const& caller : FindCallersInText(data->Text, file.Path, function, Definitions(*data))) {
						if (Add(file.Path, *data, caller.SiteLine, caller.SiteColumn, static_cast<uint32_t>(function.size()),
							std::format(L"{}() called from {}()", ToWide(function), ToWide(caller.Name)), 3))
							Result.Calls++;
						if (callers++ < 5 && done.insert(caller.Name).second)
							Installed(caller.Name);
					}
				}
			}
		}

	private:
		struct FileData {
			std::string Text;
			std::vector<std::string_view> Lines;
			std::optional<std::vector<SymbolDef>> Definitions;
		};

		FileData* Get(SourceFile const& file) {
			auto it = m_Files.find(file.Path);
			if (it != m_Files.end())
				return it->second.get();
			std::unique_ptr<FileData> data;
			if (auto text = m_Reader.Read(file)) {
				data = std::make_unique<FileData>();
				data->Text = std::move(*text);
				std::string_view all = data->Text;
				for (size_t start = 0; start <= all.size();) {
					auto end = all.find('\n', start);
					if (end == std::string_view::npos)
						end = all.size();
					data->Lines.push_back(all.substr(start, end - start));
					start = end + 1;
				}
			}
			return m_Files.emplace(file.Path, std::move(data)).first->second.get();
		}

		std::vector<SymbolDef> const& Definitions(FileData& data) {
			if (!data.Definitions)
				data.Definitions = m_Parser.Parse(data.Text);
			return *data.Definitions;
		}

		std::string FunctionAt(FileData& data, uint32_t line) {
			for (auto const& d : Definitions(data))
				if (d.Kind == SymbolKind::Function && d.Line <= line && line <= d.EndLine)
					return d.Name;
			return {};
		}

		bool IsFunction(std::string const& name) {
			auto [it, added] = m_Functions.try_emplace(name, false);
			if (added)
				for (auto const& d : m_Db.FindDefinitions(m_Version, name))
					if (d.Kind == SymbolKind::Function)
						it->second = true;
			return it->second;
		}

		std::vector<SourceFile> CFiles(std::string const& name) {
			std::vector<SourceFile> files;
			for (auto& file : m_Db.FindReferenceFiles(m_Version, name))
				if (LanguageFromPath(file.Path) == SourceLanguage::C && !file.Path.starts_with("tools/"))
					files.push_back(std::move(file));
			return files;
		}

		bool Add(std::string const& path, FileData const& data, uint32_t line, uint32_t column, uint32_t length, std::wstring kind, int rank) {
			if (line >= data.Lines.size() || !m_Seen.insert(path + ":" + std::to_string(line)).second)
				return false;
			SearchHit hit;
			hit.Path = path;
			hit.Line = line;
			hit.Column = column;
			hit.Length = length;
			hit.Text = std::string(data.Lines[line].substr(0, 512));
			while (!hit.Text.empty() && hit.Text.back() == '\r')
				hit.Text.pop_back();
			Result.Rows.push_back({ std::move(hit), CResultsView::Class{ std::move(kind), rank } });
			return true;
		}

		void Tables(std::string const& name, SourceFile const& file, FileData& data, std::string_view macro = {}) {
			for (auto const& entry : FindIoctlTableEntries(data.Text, name, macro))
				if (IsFunction(entry.Handler) && Add(file.Path, data, entry.Line, entry.Column, static_cast<uint32_t>(name.size()),
					std::format(L"table: {}()", ToWide(entry.Handler)), 1))
					Result.Tables++;
		}

		bool Installed(std::string const& function) {
			bool found = false;
			for (auto const& file : CFiles(function)) {
				if (m_Stop.stop_requested())
					break;
				auto data = Get(file);
				// "= function" in the text first, cheaply
				if (!data || FindFunctionStoresInText(data->Text, file.Path, function, {}).empty())
					continue;
				for (auto const& use : FindFunctionStoresInText(data->Text, file.Path, function, Definitions(*data))) {
					std::wstring where = use.Kind == MemberUseKind::Initializer ?
						L"." + ToWide(use.Member) + (use.Struct.empty() ? std::wstring() : L" in struct " + ToWide(use.Struct)) :
						ToWide(use.Object.empty() ? use.Member : use.Object);
					if (Add(file.Path, *data, use.Line, use.Column, static_cast<uint32_t>(use.Member.size()),
						std::format(L"{}() installed as {}", ToWide(function), where), 2))
						Result.Installs++;
					found = true;
				}
			}
			return found;
		}

		IContentReader& m_Reader;
		SymbolDb& m_Db;
		std::string m_Version;
		std::stop_token m_Stop;
		CParser m_Parser;
		std::unordered_map<std::string, std::unique_ptr<FileData>> m_Files;
		std::unordered_map<std::string, bool> m_Functions;
		std::set<std::string> m_Seen;
		std::vector<std::string> m_Dispatchers;
	};
}

void CMainFrame::FindIoctlHandlers(std::string const& name) {
	if (!m_Source || !m_Db.IsOpen() || !m_Db.IsVersionIndexed(m_Source->Version())) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Find Handlers: the version isn't indexed yet");
		return;
	}
	// the C files using the name (not the user-space headers), and DRM's tables' short name's
	auto const& version = m_Source->Version();
	auto cFiles = [&](std::string const& word) {
		std::vector<SourceFile> files;
		// not user space's (tools/)
		for (auto const& file : m_Db.FindReferenceFiles(version, word))
			if (LanguageFromPath(file.Path) == SourceLanguage::C && file.Path.find("/uapi/") == std::string::npos &&
				!file.Path.starts_with("tools/"))
				files.push_back(file);
		return files;
	};
	auto files = cFiles(name);
	std::string shortName;
	std::vector<SourceFile> shortFiles;
	if (name.starts_with("DRM_IOCTL_") && name.size() > 10) {
		shortName = name.substr(10);
		shortFiles = cFiles(shortName);
	}
	StopSearch();
	auto generation = ++m_SearchGeneration;
	ShowResults(true);
	m_BottomPane.ShowPage(0);
	m_TreeDiff.reset();
	// the Kind column says what each row is: the function a case is in, a table's handler, where one's installed
	m_Results.Begin(std::format(L"Handlers of {}", ToWide(name)), [](SearchHit const&) { return CResultsView::Class{}; }, {}, 330);
	m_Results.SetStatus(L"Looking for the cases and tables, then where their functions are installed...");
	m_Searching = true;
	SetStatusText(StatusMessage, L"Finding handlers...");
	m_SearchThread = std::jthread([hWnd = m_hWnd, generation, name, shortName, files = std::move(files), shortFiles = std::move(shortFiles),
		version, dbPath = m_DbPath, reader = m_Source->CreateReader()](std::stop_token stop) {
		::SetThreadDescription(::GetCurrentThread(), L"Ioctl handlers");
		SymbolDb db;
		auto result = std::make_unique<HandlersResult>();
		if (db.Open(dbPath)) {
			HandlerFinder finder(*reader, db, version, stop);
			finder.Cases(name, files);
			if (!shortName.empty())
				finder.Tables(shortName, shortFiles, "DRM_IOCTL_DEF_DRV");
			finder.Entries();
			*result = std::move(finder.Result);
		}
		if (!stop.stop_requested() && ::PostMessage(hWnd, WM_HANDLERS_DONE, generation, reinterpret_cast<LPARAM>(result.get())))
			result.release();
		});
}

LRESULT CMainFrame::OnHandlersDone(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<HandlersResult> result(reinterpret_cast<HandlersResult*>(lParam));
	if (generation != m_SearchGeneration || !m_Searching)
		return 0;
	if (m_SearchThread.joinable())
		m_SearchThread.join();
	m_Searching = false;
	auto status = std::format(L"{} case{} and comparisons, {} table entr{}, {} place{} the functions are installed, {} call{}",
		result->Cases, result->Cases == 1 ? L"" : L"s", result->Tables, result->Tables == 1 ? L"y" : L"ies",
		result->Installs, result->Installs == 1 ? L"" : L"s", result->Calls, result->Calls == 1 ? L"" : L"s");
	m_Results.Add(std::move(result->Rows));
	m_Results.Finish();
	m_Results.SetStatus(status);
	SetStatusText(StatusMessage, status.c_str());
	return 0;
}

LRESULT CMainFrame::OnCopyLayout(WORD, WORD, HWND, BOOL&) {
	auto layout = LayoutAtCaret("Copy Layout");
	if (!layout)
		return 0;
	CopyToClipboard(m_hWnd, ToWide(layout->first + "\n" + FormatLayout(layout->second)));
	SetStatusText(StatusMessage, std::format(L"Copied the layout of {}", ToWide(layout->first)).c_str());
	return 0;
}

LRESULT CMainFrame::OnShowLayout(WORD, WORD, HWND, BOOL&) {
	auto found = LayoutAtCaret("Struct Layout");
	if (!found)
		return 0;
	ShowLayoutPage(found->first, std::move(found->second));
	return 0;
}

void CMainFrame::ShowLayoutPage(std::string const& name, StructLayout layout) {
	// one tab for a type in a version and model: an open one is shown
	auto key = std::format("{}|{}|{}|{}", m_Source->Version(), LayoutModel().Name, m_Config ? m_ConfigPath.size() : 0, name);
	for (auto page : m_LayoutPages)
		if (page->Key == key && ShowListPage(page))
			return;
	auto path = layout.Path;
	std::wstring summary;
	if (layout.Complete) {
		summary = std::format(L"{} bytes", layout.Size);
		if (layout.Holes)
			summary += std::format(L", {} hole{} ({} bytes)", layout.Holes, layout.Holes == 1 ? L"" : L"s", layout.HoleBytes);
		if (layout.Padding)
			summary += std::format(L", {} bytes of padding at the end", layout.Padding);
	}
	else
		summary = std::format(L"stops at {} (its size isn't known)", ToWide(layout.Unknown));
	summary += L"    " + ToWide(LayoutAssumption());
	auto page = new CLayoutPage;
	page->Key = key;
	page->OnDestroyed = [this](CLayoutPage* p) { m_LayoutPages.erase(p); m_ListPages.erase(p); };
	page->OnOpen = [this](std::string const& path, uint32_t line) {
		ToSideIfCtrl();
		NavigateTo(path, static_cast<int>(line), 0, 0);
	};
	page->OnContextMenu = [this, page, name](LayoutField const* field, POINT pt) {
		enum : UINT { Open = 1, OpenSide, CopyAll, SaveCsv };
		auto const& path = page->Fields().Path;
		std::vector<MenuItem> items{ { Open, L"&Go to Declaration\tEnter", field && !path.empty() },
			{ OpenSide, L"Open to the &Side\tCtrl+Enter", field && !path.empty() }, {},
			{ CopyAll, L"Copy &All" }, { SaveCsv, L"Save As CS&V..." } };
		switch (TrackMenu(items, pt)) {
			case OpenSide:
				m_ForceSide = true;
				[[fallthrough]];
			case Open:
				ToSideIfCtrl();
				NavigateTo(path, static_cast<int>(field->Line), 0, 0);
				m_ForceSide = false;
				break;
			case CopyAll:
				CopyToClipboard(m_hWnd, page->Table());
				break;
			case SaveCsv:
				SaveAsCsv(page->Table(), CsvName(L"layout-" + ToWide(name) + L"-" + ToWide(m_Source ? m_Source->Version() : std::string()) +
					L"-" + ToWide(LayoutModel().Name)));
				break;
		}
	};
	auto title = std::format(L"{} (layout)", ToWide(name));
	page->Create(Tabs(), title, std::move(summary), std::move(layout), m_UIFont);
	m_LayoutPages.insert(page);
	m_ListPages.insert(page);
	Tabs().AddPage(page->m_hWnd, title.c_str(), TabImageFor(path), page);
	page->SetFocus();
}

namespace {
	void UseConfig(MemberResolver& resolver, std::shared_ptr<KernelConfig const> config);
	std::optional<StructLayout> LayOutDefinition(MemberResolver& resolver, std::string const& text, bool isUnion);

	// a padding report's row from a layout (none: its body wasn't found)
	CPaddingPage::Row PaddingRow(DefinitionLocation definition, std::optional<StructLayout> const& layout) {
		CPaddingPage::Row row{ std::move(definition) };
		if (layout) {
			row.Members = static_cast<uint32_t>(std::ranges::count_if(layout->Fields, [](LayoutField const& f) { return !f.Hole; }));
			row.Complete = layout->Complete;
			row.Unknown = layout->Unknown;
			if (layout->Complete) {
				row.Size = layout->Size;
				row.Holes = layout->Holes;
				row.HoleBytes = layout->HoleBytes;
				row.Padding = layout->Padding;
			}
		}
		else {
			row.Complete = false;
			row.Unknown = "(its body wasn't found)";
		}
		return row;
	}

	// every definition laid out (the incomplete ones too, with what each stops at), the caches trimmed as it goes;
	// progress(done, total) every 2,000; empty if stopped
	std::vector<CPaddingPage::Row> LayOutAll(MemberResolver& resolver, std::vector<DefinitionLocation> all, std::stop_token stop,
		std::function<void(size_t, size_t)> const& progress) {
		std::vector<CPaddingPage::Row> rows;
		rows.reserve(all.size());
		for (size_t i = 0; i < all.size(); i++) {
			if (stop.stop_requested())
				return {};
			auto layout = resolver.Layout(all[i]);
			rows.push_back(PaddingRow(std::move(all[i]), layout));
			if ((i + 1) % 2000 == 0) {
				resolver.TrimCaches();
				if (progress)
					progress(i + 1, all.size());
			}
		}
		return rows;
	}
}

LRESULT CMainFrame::OnPaddingReport(WORD, WORD, HWND, BOOL&) {
	if (!m_Source || !m_Db.IsOpen() || !m_Db.IsVersionIndexed(m_Source->Version())) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Padding Report: the version isn't indexed yet");
		return 0;
	}
	// one for a version, model and .config: an open one shown, one being made left to finish
	auto model = LayoutModel();
	auto key = std::format("{}|{}|{}|{}", m_Source->Version(), m_PreferredArch, model.Name, m_Config ? ToUtf8(m_ConfigPath) : std::string());
	for (auto page : m_PaddingPages)
		if (page->Key == key && ShowListPage(page))
			return 0;
	if (m_PaddingKey == key) {
		SetStatusText(StatusMessage, L"Padding Report: still laying them out...");
		return 0;
	}
	if (m_PaddingJob.joinable()) {
		m_PaddingJob.request_stop();
		m_PaddingJob.join();
	}
	auto generation = ++m_PaddingGeneration;
	m_PaddingKey = key;
	SetStatusText(StatusMessage, L"Padding Report: laying out every struct...");
	std::shared_ptr<KernelConfig const> config = m_Config ? std::make_shared<KernelConfig>(*m_Config) : nullptr;
	m_PaddingJob = std::jthread([hWnd = m_hWnd, generation, key, dbPath = m_DbPath, version = m_Source->Version(), files = AllFiles(),
		reader = m_Source->CreateReader(), arch = m_PreferredArch, model, config](std::stop_token stop) mutable {
		::SetThreadDescription(::GetCurrentThread(), L"Padding report");
		auto start = std::chrono::steady_clock::now();
		auto result = std::make_unique<PaddingResult>();
		result->Key = key;
		SymbolDb db;
		if (db.Open(dbPath)) {
			SymbolKind kinds[] = { SymbolKind::Struct, SymbolKind::Union };
			auto all = db.DefinitionsOfKinds(version, kinds);
			std::erase_if(all, [&](DefinitionLocation const& d) { return !IsPaddingCandidate(d.Path, arch, d.Name); });
			result->Candidates = all.size();
			MemberResolver resolver(db, version, files, std::move(reader), arch);
			resolver.Model = model;
			UseConfig(resolver, config);
			result->Rows = LayOutAll(resolver, std::move(all), stop, [&](size_t done, size_t total) {
				::PostMessage(hWnd, WM_PADDING_PROGRESS, generation, static_cast<LPARAM>(done * 1000 / total)); });
			if (stop.stop_requested())
				return;
			result->Incomplete = static_cast<size_t>(std::ranges::count(result->Rows, false, &CPaddingPage::Row::Complete));
		}
		result->Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		if (!stop.stop_requested() && ::PostMessage(hWnd, WM_PADDING_DONE, generation, reinterpret_cast<LPARAM>(result.get())))
			result.release();
		});
	return 0;
}

LRESULT CMainFrame::OnPaddingProgress(UINT, WPARAM generation, LPARAM permille, BOOL&) {
	if (generation == m_PaddingGeneration && !m_PaddingKey.empty())
		SetStatusText(StatusMessage, std::format(L"Padding Report: {}% laid out...", permille / 10).c_str());
	return 0;
}

LRESULT CMainFrame::OnPaddingDone(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<PaddingResult> result(reinterpret_cast<PaddingResult*>(lParam));
	if (generation != m_PaddingGeneration)
		return 0;
	if (m_PaddingJob.joinable())
		m_PaddingJob.join();
	m_PaddingKey.clear();
	// another version or tree since: its report would say another's
	if (!m_Source || !result->Key.starts_with(m_Source->Version() + "|"))
		return 0;
	auto count = result->Rows.size() - result->Incomplete;
	auto summary = std::format(L"{} structs and unions laid out ({} couldn't be: a member's size isn't known; the right-click menu "
		L"lists them), {:.1f} s;  {}", count, result->Incomplete, result->Seconds, ToWide(LayoutAssumption()));
	auto page = new CPaddingPage;
	page->Key = result->Key;
	page->Version = m_Source->Version();
	page->Arch = m_PreferredArch;
	page->ConfigPath = m_Config ? ToUtf8(m_ConfigPath) : std::string();
	page->ModelName = ToWide(LayoutModel().Name);
	page->OnDestroyed = [this](CPaddingPage* p) { m_PaddingPages.erase(p); m_ListPages.erase(p); };
	page->OnOpen = [this](CPaddingPage::Row const& row) {
		ToSideIfCtrl();
		NavigateTo(row.Definition.Path, static_cast<int>(row.Definition.Line), static_cast<int>(row.Definition.Column),
			static_cast<int>(row.Definition.Name.size()));
	};
	page->OnContextMenu = [this, page](CPaddingPage::Row const* row, POINT pt) {
		enum : UINT { Open = 1, OpenSide, ShowLayout, Copy, CopyAll, SaveCsv, Incomplete, Compare };
		auto incomplete = page->ShowingIncomplete();
		std::vector<MenuItem> items{ { Open, L"&Go to Definition	Enter", row != nullptr },
			{ OpenSide, L"Open to the &Side	Ctrl+Enter", row != nullptr }, { ShowLayout, L"Struct &Layout", row != nullptr }, {},
			{ Copy, L"&Copy", row != nullptr }, { CopyAll, L"Copy &All" }, { SaveCsv, L"Save As CS&V..." }, {},
			{ Incomplete, incomplete ? std::wstring(L"Show the Ones &Laid Out") :
				std::format(L"Show the &Incomplete Ones ({})", page->IncompleteCount()) },
			{ Compare, L"Compare &With Another Version, Architecture or .config..." } };
		auto command = TrackMenu(items, pt);
		if (command == Incomplete) {
			page->ShowIncomplete(!incomplete);
			return;
		}
		if (command == Compare) {
			ComparePadding(page);
			return;
		}
		if (command == CopyAll) {
			CopyToClipboard(m_hWnd, page->Text());
			return;
		}
		if (command == SaveCsv) {
			SaveAsCsv(page->Text(), CsvName(std::format(L"padding-{}-{}{}", ToWide(page->Version), ToWide(page->Arch),
				incomplete ? L"-incomplete" : L"")));
			return;
		}
		if (!row)
			return;
		auto d = row->Definition;
		switch (command) {
			case OpenSide:
				m_ForceSide = true;
				[[fallthrough]];
			case Open:
				ToSideIfCtrl();
				NavigateTo(d.Path, static_cast<int>(d.Line), static_cast<int>(d.Column), static_cast<int>(d.Name.size()));
				m_ForceSide = false;
				break;
			case ShowLayout:
				if (auto resolver = Resolver())
					if (auto layout = resolver->Layout(d))
						ShowLayoutPage(d.Name, std::move(*layout));
				break;
			case Copy:
				CopyToClipboard(m_hWnd, row->Complete ? std::format(L"{}	{} bytes	{} wasted	{}:{}", ToWide(d.Name), row->Size,
					row->Wasted(), ToWide(d.Path), d.Line + 1) : std::format(L"{}	stops at {}	{}:{}", ToWide(d.Name),
					ToWide(row->Unknown), ToWide(d.Path), d.Line + 1));
				break;
		}
	};
	auto title = std::format(L"Padding ({})", ToWide(LayoutModel().Name));
	page->Create(Tabs(), title, std::move(summary), std::move(result->Rows), m_UIFont);
	m_PaddingPages.insert(page);
	m_ListPages.insert(page);
	Tabs().AddPage(page->m_hWnd, title.c_str(), TabImageFor("padding.h"), page);
	SetStatusText(StatusMessage, std::format(L"Padding Report: {} structs and unions", count).c_str());
	page->SetFocus();
	return 0;
}

void CMainFrame::ComparePadding(CPaddingPage* report) {
	if (!m_Source || report->Version != m_Source->Version()) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Compare Padding: the report is another version's; make it again for this one");
		return;
	}
	auto const current = m_Source->Version();
	// with what: a version (one that isn't indexed: the report's files read from git, laid out with this version's
	// types), an architecture, a .config
	CCompareLayoutDlg dlg;
	dlg.What = std::format(L"Compare the padding report ({}; {}) with:", ToWide(current), report->ModelName);
	auto versions = m_Source->Versions();
	auto here = std::ranges::find(versions, current);
	std::wstring older;
	std::map<std::wstring, std::string> shownVersions;
	for (auto it = versions.begin(); it != versions.end(); ++it) {
		bool indexed = *it == current || m_Db.IsVersionIndexed(*it);
		if (!indexed && !HasHistory())
			continue;
		auto shown = ToWide(*it) + (indexed ? L"" : L"  (not indexed: with " + ToWide(current) + L"'s types)");
		shownVersions[shown] = *it;
		dlg.Versions.push_back(shown);
		if (older.empty() && here != versions.end() && it > here)
			older = shown;
	}
	dlg.Version = older.empty() ? ToWide(current) : older;
	for (int i = 0; i < m_ToolPanel.Arch.GetCount(); i++) {
		CString arch;
		m_ToolPanel.Arch.GetLBText(i, arch);
		dlg.Architectures.push_back(arch.GetString());
	}
	dlg.Architecture = ToWide(report->Arch);
	dlg.LoadedConfig = m_Config ? m_ConfigPath : std::wstring();
	dlg.ConfigChoice = m_Config ? CCompareLayoutDlg::Config::Loaded : CCompareLayoutDlg::Config::None;
	if (dlg.DoModal(m_hWnd) != IDOK)
		return;
	auto version = shownVersions.contains(dlg.Version) ? shownVersions[dlg.Version] : ToUtf8(dlg.Version);
	bool approximate = version != current && !m_Db.IsVersionIndexed(version);
	auto arch = ToUtf8(dlg.Architecture);
	std::shared_ptr<KernelConfig const> config;
	auto fileName = [](std::wstring const& path) { return std::filesystem::path(path).filename().wstring(); };
	std::wstring configName = L"no .config";
	if (dlg.ConfigChoice == CCompareLayoutDlg::Config::Loaded && m_Config) {
		config = std::make_shared<KernelConfig>(*m_Config);
		configName = fileName(m_ConfigPath);
	}
	else if (dlg.ConfigChoice == CCompareLayoutDlg::Config::File) {
		auto loaded = KernelConfig::Load(std::filesystem::path(dlg.ConfigFile));
		if (!loaded) {
			AtlMessageBox(m_hWnd, std::format(L"Cannot read {}", dlg.ConfigFile).c_str(), IDR_MAINFRAME, MB_ICONWARNING);
			return;
		}
		config = std::make_shared<KernelConfig>(std::move(*loaded));
		configName = fileName(dlg.ConfigFile);
	}
	auto reportConfig = report->ConfigPath.empty() ? std::wstring(L"no .config") : fileName(ToWide(report->ConfigPath));
	auto model = LayoutModelFor(arch, config.get());
	bool sameConfig = configName == reportConfig;
	if (version == current && arch == report->Arch && sameConfig) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Compare Padding: that's the report's own; pick another version, architecture or .config");
		return;
	}
	// each side named by what differs
	std::vector<std::wstring> leftParts, rightParts;
	if (version != current) {
		leftParts.push_back((approximate ? L"~" : L"") + ToWide(version));
		rightParts.push_back(ToWide(current));
	}
	if (ToWide(model.Name) != report->ModelName || arch != report->Arch) {
		leftParts.push_back(ToWide(model.Name));
		rightParts.push_back(report->ModelName);
	}
	if (!sameConfig) {
		leftParts.push_back(configName);
		rightParts.push_back(reportConfig);
	}
	auto join = [](std::vector<std::wstring> const& parts) {
		std::wstring text;
		for (auto const& part : parts)
			text += (text.empty() ? L"" : L", ") + part;
		return text;
	};
	if (m_PaddingJob.joinable()) {
		m_PaddingJob.request_stop();
		m_PaddingJob.join();
	}
	m_PaddingKey.clear();
	auto generation = ++m_PaddingGeneration;
	SetStatusText(StatusMessage, std::format(L"Compare Padding: laying out every struct of {}...", join(leftParts)).c_str());
	m_PaddingJob = std::jthread([hWnd = m_hWnd, generation, dbPath = m_DbPath, repository = m_Source->Location(), current, version,
		approximate, arch, model, config, files = AllFiles(), reader = m_Source->CreateReader(), reportRows = report->Rows(),
		leftName = join(leftParts), rightName = join(rightParts)](std::stop_token stop) mutable {
		::SetThreadDescription(::GetCurrentThread(), L"Compare padding");
		auto start = std::chrono::steady_clock::now();
		auto result = std::make_unique<PaddingCompareResult>();
		result->Version = current;
		result->LeftName = leftName;
		result->RightName = rightName;
		result->Approximate = approximate;
		SymbolDb db;
		if (!db.Open(dbPath))
			return;
		std::unique_ptr<ISourceProvider> source;
		auto progress = [&](size_t done, size_t total) {
			::PostMessage(hWnd, WM_PADDING_PROGRESS, generation, static_cast<LPARAM>(done * 1000 / std::max<size_t>(total, 1)));
		};
		std::vector<CPaddingPage::Row> other;
		if (!approximate) {
			// that version's own index: its structs, as the report's were found
			SymbolKind kinds[] = { SymbolKind::Struct, SymbolKind::Union };
			auto all = db.DefinitionsOfKinds(version, kinds);
			std::erase_if(all, [&](DefinitionLocation const& d) { return !IsPaddingCandidate(d.Path, arch, d.Name); });
			std::unique_ptr<MemberResolver> resolver;
			if (version == current)
				resolver = std::make_unique<MemberResolver>(db, version, files, std::move(reader), arch);
			else {
				source = OpenSource(repository);
				if (!source)
					return;
				resolver = std::make_unique<MemberResolver>(db, version, [&source, version](std::string const& p) { return source->ReadFileAt(version, p); }, arch);
			}
			resolver->Model = model;
			UseConfig(*resolver, config);
			other = LayOutAll(*resolver, std::move(all), stop, progress);
		}
		else {
			// the report's files as they are in that version, their structs laid out with this version's types
			source = OpenSource(repository);
			if (!source)
				return;
			MemberResolver resolver(db, current, files, std::move(reader), arch);
			resolver.Model = model;
			UseConfig(resolver, config);
			std::map<std::string, std::unordered_set<std::string>> byPath;
			for (auto const& row : reportRows)
				if (row.Complete)
					byPath[row.Definition.Path].insert(row.Definition.Name);
			CParser parser;
			size_t done = 0;
			for (auto const& [path, names] : byPath) {
				if (stop.stop_requested())
					return;
				if (++done % 500 == 0) {
					progress(done, byPath.size());
					resolver.TrimCaches();
				}
				auto text = source->ReadFileAt(version, path);
				if (!text)
					continue;
				std::vector<size_t> starts{ 0 };
				for (size_t c = 0; c < text->size(); c++)
					if ((*text)[c] == '\n')
						starts.push_back(c + 1);
				for (auto const& d : parser.Parse(*text)) {
					if ((d.Kind != SymbolKind::Struct && d.Kind != SymbolKind::Union) || !names.contains(d.Name) || d.Line >= starts.size())
						continue;
					auto to = d.EndLine + 1 < starts.size() ? starts[d.EndLine + 1] : text->size();
					auto layout = LayOutDefinition(resolver, text->substr(starts[d.Line], to - starts[d.Line]), d.Kind == SymbolKind::Union);
					other.push_back(PaddingRow({ path, d.Name, d.Kind, d.Line, d.Column, d.EndLine }, layout));
				}
			}
		}
		if (stop.stop_requested())
			return;
		// matched by file and name (the first of each: #ifdef variants), both laid out completely
		std::unordered_map<std::string, CPaddingPage::Row const*> others;
		for (auto const& row : other)
			others.try_emplace(row.Definition.Path + "|" + row.Definition.Name, &row);
		std::unordered_set<std::string> seen;
		for (auto const& row : reportRows) {
			auto key = row.Definition.Path + "|" + row.Definition.Name;
			if (!row.Complete || !seen.insert(key).second)
				continue;
			auto it = others.find(key);
			if (it == others.end()) {
				result->OnlyRight++;
				continue;
			}
			if (!it->second->Complete) {
				result->Incomplete++;
				continue;
			}
			auto const& o = *it->second;
			result->Rows.push_back({ row.Definition, { o.Size, o.Wasted(), o.Holes }, { row.Size, row.Wasted(), row.Holes } });
		}
		for (auto const& row : other)
			if (row.Complete && !seen.contains(row.Definition.Path + "|" + row.Definition.Name))
				result->OnlyLeft++;
		result->Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		if (!stop.stop_requested() && ::PostMessage(hWnd, WM_PADDING_COMPARE_DONE, generation, reinterpret_cast<LPARAM>(result.get())))
			result.release();
		});
}

LRESULT CMainFrame::OnPaddingCompareDone(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<PaddingCompareResult> result(reinterpret_cast<PaddingCompareResult*>(lParam));
	if (generation != m_PaddingGeneration)
		return 0;
	if (m_PaddingJob.joinable())
		m_PaddingJob.join();
	if (!m_Source || result->Version != m_Source->Version())
		return 0;
	int64_t grew = 0;
	for (auto const& row : result->Rows)
		grew += row.WasteChange();
	auto summary = std::format(L"{} \x2192 {}: {} in both, waste {} bytes in all; {} only in {}, {} only in {}, {} not laid out in {}; {:.1f} s{}",
		result->LeftName, result->RightName, result->Rows.size(), grew >= 0 ? std::format(L"+{}", grew) : std::format(L"\x2212{}", -grew),
		result->OnlyLeft, result->LeftName, result->OnlyRight, result->RightName, result->Incomplete, result->LeftName, result->Seconds,
		result->Approximate ? L";  ~: not indexed, its files laid out with this version's types" : L"");
	auto page = new CPaddingComparePage;
	page->OnDestroyed = [this](CPaddingComparePage* p) { m_ListPages.erase(p); };
	page->OnOpen = [this](CPaddingComparePage::Row const& row) {
		ToSideIfCtrl();
		NavigateTo(row.Definition.Path, static_cast<int>(row.Definition.Line), static_cast<int>(row.Definition.Column),
			static_cast<int>(row.Definition.Name.size()));
	};
	page->OnContextMenu = [this, page, left = result->LeftName, right = result->RightName](CPaddingComparePage::Row const* row, POINT pt) {
		enum : UINT { Open = 1, ShowLayout, CopyAll, SaveCsv, ShowAll, ShowChanged, Waste = 100 };
		auto threshold = page->Threshold();
		std::vector<MenuItem> items{ { Open, L"&Go to Definition\tEnter", row != nullptr }, { ShowLayout, L"Struct &Layout", row != nullptr }, {},
			{ ShowAll, L"Show &All", true, threshold == CPaddingComparePage::ShowAll },
			{ ShowChanged, L"Show the &Changed Ones", true, threshold == 0 } };
		// the waste's change: another architecture's pointers change most sizes, but not their padding
		for (int bytes : { 4, 8, 16, 64 })
			items.push_back({ static_cast<UINT>(Waste + bytes), std::format(L"Show Waste Changes of &{} Bytes or More", bytes), true,
				threshold == bytes });
		items.insert(items.end(), { {}, { CopyAll, L"C&opy All" }, { SaveCsv, L"Save As CS&V..." } });
		auto command = TrackMenu(items, pt);
		if (command > Waste) {
			page->SetThreshold(static_cast<int>(command - Waste));
			return;
		}
		switch (command) {
			case Open:
				ToSideIfCtrl();
				NavigateTo(row->Definition.Path, static_cast<int>(row->Definition.Line), static_cast<int>(row->Definition.Column),
					static_cast<int>(row->Definition.Name.size()));
				break;
			case ShowLayout:
				if (auto resolver = Resolver())
					if (auto layout = resolver->Layout(row->Definition))
						ShowLayoutPage(row->Definition.Name, std::move(*layout));
				break;
			case ShowAll:
				page->SetThreshold(CPaddingComparePage::ShowAll);
				break;
			case ShowChanged:
				page->SetThreshold(0);
				break;
			case CopyAll:
				CopyToClipboard(m_hWnd, page->Text());
				break;
			case SaveCsv:
				SaveAsCsv(page->Text(), CsvName(L"padding-" + left + L"-vs-" + right));
				break;
		}
	};
	auto title = std::format(L"Padding ({} \x2192 {})", result->LeftName, result->RightName);
	page->Create(Tabs(), title, std::move(summary), std::move(result->Rows), result->LeftName, result->RightName, m_UIFont);
	m_ListPages.insert(page);
	Tabs().AddPage(page->m_hWnd, title.c_str(), TabImageFor("padding.h"), page);
	SetStatusText(StatusMessage, std::format(L"Compare Padding: waste {} bytes in all", grew >= 0 ? std::format(L"+{}", grew) :
		std::format(L"\x2212{}", -grew)).c_str());
	page->SetFocus();
	return 0;
}

std::unique_ptr<MemberResolver> CMainFrame::MakeResolver(std::string const& version, std::string const& arch,
	std::shared_ptr<KernelConfig const> config) {
	// the open version's files through the cache, another's from git
	bool current = version == m_Source->Version();
	auto resolver = std::make_unique<MemberResolver>(m_Db, version,
		[this, version, current](std::string const& path) -> std::optional<std::string> {
			if (current) {
				if (auto text = FileText(path))
					return *text;
				return std::nullopt;
			}
			return m_Source->ReadFileAt(version, path);
		}, arch);
	resolver->Model = LayoutModelFor(arch, config.get());
	if (config) {
		resolver->ConfigValue = [config](std::string const& name) -> std::optional<std::string> {
			auto it = config->Values.find(name);
			return it == config->Values.end() ? std::string() : it->second;
		};
		resolver->InactiveLines = [config](std::string const&, std::string_view text) {
			std::vector<std::pair<uint32_t, uint32_t>> ranges;
			for (auto const& r : FindInactiveLines(text, *config))
				ranges.emplace_back(r.First, r.Last);
			return ranges;
		};
	}
	return resolver;
}

namespace {
	// a struct's or union's definition from another version's text (typedef struct { } name too; not an enum's)
	std::optional<StructLayout> LayOutDefinition(MemberResolver& resolver, std::string const& text, bool isUnion) {
		auto open = text.find('{');
		if (text.empty() || open == std::string::npos)
			return std::nullopt;
		auto head = std::string_view(text).substr(0, open);
		bool u = isUnion || (head.find("union") != std::string_view::npos && head.find("struct") == std::string_view::npos);
		if (head.find("enum") != std::string_view::npos && head.find("struct") == std::string_view::npos && !u)
			return std::nullopt;
		return resolver.LayoutText(text, u);
	}

	std::wstring LayoutSizeText(StructLayout const& layout) {
		if (!layout.Complete)
			return std::format(L"stops at {}", ToWide(layout.Unknown));
		auto text = std::format(L"{} bytes", layout.Size);
		if (layout.Holes)
			text += std::format(L", {} hole{} ({} bytes)", layout.Holes, layout.Holes == 1 ? L"" : L"s", layout.HoleBytes);
		return text;
	}
}

LRESULT CMainFrame::OnCompareLayout(WORD, WORD, HWND, BOOL&) {
	auto found = LayoutAtCaret("Compare Layout");
	if (!found)
		return 0;
	auto name = found->first;
	auto right = std::move(found->second);
	auto const current = m_Source->Version();

	// what with: the versions (the one before this first; one that isn't indexed is laid out from its text with this
	// version's types: approximate), the architectures, the .config
	CCompareLayoutDlg dlg;
	dlg.What = std::format(L"Compare the layout of {} as it's shown now ({}; {}) with:", ToWide(name), ToWide(current),
		ToWide(LayoutAssumption()));
	auto versions = m_Source->Versions();
	auto here = std::ranges::find(versions, current);
	std::wstring older;
	std::map<std::wstring, std::string> shownVersions;     // as the dialog lists them -> the version
	for (auto it = versions.begin(); it != versions.end(); ++it) {
		bool indexed = *it == current || m_Db.IsVersionIndexed(*it);
		if (!indexed && !HasHistory())
			continue;
		auto shown = ToWide(*it) + (indexed ? L"" : L"  (not indexed: with " + ToWide(current) + L"'s types)");
		shownVersions[shown] = *it;
		dlg.Versions.push_back(shown);
		if (older.empty() && here != versions.end() && it > here)
			older = shown;
	}
	if (dlg.Versions.empty()) {
		dlg.Versions.push_back(ToWide(current));
		shownVersions[ToWide(current)] = current;
	}
	dlg.Version = older.empty() ? ToWide(current) : older;
	for (int i = 0; i < m_ToolPanel.Arch.GetCount(); i++) {
		CString arch;
		m_ToolPanel.Arch.GetLBText(i, arch);
		dlg.Architectures.push_back(arch.GetString());
	}
	dlg.Architecture = ToWide(m_PreferredArch);
	dlg.LoadedConfig = m_Config ? m_ConfigPath : std::wstring();
	dlg.ConfigChoice = m_Config ? CCompareLayoutDlg::Config::Loaded : CCompareLayoutDlg::Config::None;
	if (dlg.DoModal(m_hWnd) != IDOK)
		return 0;

	auto version = shownVersions.contains(dlg.Version) ? shownVersions[dlg.Version] : ToUtf8(dlg.Version);
	bool approximate = version != current && !m_Db.IsVersionIndexed(version);
	auto arch = ToUtf8(dlg.Architecture);
	std::shared_ptr<KernelConfig const> config;
	auto fileName = [](std::wstring const& path) { return std::filesystem::path(path).filename().wstring(); };
	std::wstring configName = L"no .config";
	switch (dlg.ConfigChoice) {
		case CCompareLayoutDlg::Config::Loaded:
			if (m_Config) {
				config = std::make_shared<KernelConfig>(*m_Config);
				configName = fileName(m_ConfigPath);
			}
			break;
		case CCompareLayoutDlg::Config::File: {
			auto loaded = KernelConfig::Load(std::filesystem::path(dlg.ConfigFile));
			if (!loaded) {
				AtlMessageBox(m_hWnd, std::format(L"Cannot read {}", dlg.ConfigFile).c_str(), IDR_MAINFRAME, MB_ICONWARNING);
				return 0;
			}
			config = std::make_shared<KernelConfig>(std::move(*loaded));
			configName = fileName(dlg.ConfigFile);
			break;
		}
		default:
			break;
	}
	bool sameConfig = dlg.ConfigChoice == CCompareLayoutDlg::Config::Loaded ? m_Config.has_value() :
		dlg.ConfigChoice == CCompareLayoutDlg::Config::None && !m_Config;
	if (version == current && arch == m_PreferredArch && sameConfig) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Compare Layout: that's how it's shown now; pick another version, architecture or .config");
		return 0;
	}

	CWaitCursor wait;
	// a version that isn't indexed: its definition's text from git (where the one shown now is, or the file it moved
	// from), laid out with this version's types
	auto resolver = MakeResolver(approximate ? current : version, arch, config);
	std::optional<StructLayout> left;
	if (approximate) {
		auto isUnion = std::ranges::any_of(m_Db.FindDefinitions(current, name), [&](DefinitionLocation const& d) {
			return d.Kind == SymbolKind::Union && d.Path == right.Path; });
		if (auto text = GitDefinitionAt(m_Source->Location(), version, current, right.Path, name,
			{ SymbolKind::Struct, SymbolKind::Union, SymbolKind::Typedef })) {
			left = LayOutDefinition(*resolver, text->Text, isUnion);
			if (left)
				left->Path = text->Path;
		}
	}
	else {
		left = resolver->TypeLayout({ name, true });
		if (!left)
			left = resolver->TypeLayout({ name, false });
	}
	if (!left) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, std::format(L"Compare Layout: {} isn't known in {} ({})", ToWide(name), ToWide(version),
			ToWide(resolver->Model.Name)).c_str());
		return 0;
	}

	// each side named by what differs
	std::vector<std::wstring> leftParts, rightParts;
	if (version != current) {
		leftParts.push_back((approximate ? L"~" : L"") + ToWide(version));
		rightParts.push_back(ToWide(current));
	}
	auto leftModel = resolver->Model.Name, rightModel = LayoutModel().Name;
	if (leftModel != rightModel || arch != m_PreferredArch) {
		leftParts.push_back(ToWide(leftModel));
		rightParts.push_back(ToWide(rightModel));
	}
	if (!sameConfig) {
		leftParts.push_back(configName);
		rightParts.push_back(m_Config ? fileName(m_ConfigPath) : std::wstring(L"no .config"));
	}
	auto join = [](std::vector<std::wstring> const& parts) {
		std::wstring text;
		for (auto const& part : parts)
			text += (text.empty() ? L"" : L", ") + part;
		return text;
	};
	auto leftName = join(leftParts), rightName = join(rightParts);
	auto diff = CompareLayouts(*left, right);
	auto summary = std::format(L"{}: {}  \x2192  {}: {};  {} added, {} removed, {} moved, {} resized, {} retyped", leftName,
		LayoutSizeText(*left), rightName, LayoutSizeText(right), diff.Added, diff.Removed, diff.Moved, diff.Resized, diff.Retyped);
	if (approximate)
		summary += std::format(L";  ~: {} isn't indexed, laid out with {}'s types", ToWide(version), ToWide(current));

	auto key = std::format("{}|{}|{}|{}|{}|{}|{}|{}", name, version, leftModel, ToUtf8(configName), current, rightModel,
		m_Config ? ToUtf8(m_ConfigPath) : std::string(), approximate);
	for (auto page : m_LayoutComparePages)
		if (page->Key == key && ShowListPage(page))
			return 0;
	auto leftPath = left->Path, rightPath = right.Path;
	auto page = new CLayoutComparePage;
	page->Key = key;
	page->OnDestroyed = [this](CLayoutComparePage* p) { m_LayoutComparePages.erase(p); m_ListPages.erase(p); };
	page->OnOpen = [this, rightPath](LayoutField const*, LayoutField const* r) {
		if (!r || rightPath.empty()) {
			::MessageBeep(MB_ICONWARNING);
			return;
		}
		ToSideIfCtrl();
		NavigateTo(rightPath, static_cast<int>(r->Line), 0, 0);
	};
	page->OnContextMenu = [this, page, version, current, leftPath, rightPath](LayoutField const*, LayoutField const* r, POINT pt) {
		enum : UINT { Open = 1, OpenSide, CompareFile, ChangesOnly, Copy, SaveCsv };
		std::vector<MenuItem> items{ { Open, L"&Go to Declaration\tEnter", r != nullptr }, { OpenSide, L"Open to the &Side\tCtrl+Enter", r != nullptr } };
		if (version != current && HasHistory() && !leftPath.empty() && !rightPath.empty())
			items.push_back({ CompareFile, L"Compare the &File" });
		items.push_back({});
		items.push_back({ ChangesOnly, L"Show &Changes Only", true, page->ChangesOnly() });
		items.push_back({ Copy, L"Copy &All" });
		items.push_back({ SaveCsv, L"Save As CS&V..." });
		switch (TrackMenu(items, pt)) {
			case SaveCsv:
				SaveAsCsv(page->Table(), CsvName(page->Title()));
				break;
			case OpenSide:
				m_ForceSide = true;
				[[fallthrough]];
			case Open:
				ToSideIfCtrl();
				NavigateTo(rightPath, static_cast<int>(r->Line), 0, 0);
				m_ForceSide = false;
				break;
			case CompareFile:
				ToSideIfCtrl();
				OpenDiff(rightPath, version, current, leftPath != rightPath ? leftPath : std::string());
				break;
			case ChangesOnly:
				page->SetChangesOnly(!page->ChangesOnly());
				break;
			case Copy:
				CopyToClipboard(m_hWnd, page->Text());
				break;
		}
	};
	auto title = std::format(L"{} (layouts)", ToWide(name));
	page->Create(Tabs(), title, std::move(summary), std::move(*left), std::move(right), leftName, rightName, m_UIFont);
	m_LayoutComparePages.insert(page);
	m_ListPages.insert(page);
	Tabs().AddPage(page->m_hWnd, title.c_str(), TabImageFor(rightPath.empty() ? std::string("layout.h") : rightPath), page);
	SetStatusText(StatusMessage, std::format(L"{}: {} added, {} removed, {} moved, {} resized", ToWide(name), diff.Added, diff.Removed,
		diff.Moved, diff.Resized).c_str());
	page->SetFocus();
	return 0;
}

LRESULT CMainFrame::OnTypeHierarchy(WORD, WORD, HWND, BOOL&) {
	auto view = ActiveView();
	if (!view || !m_Source || !m_Db.IsOpen())
		return 0;
	// the struct: named at the caret (struct foo, or a name the index has a struct or union of), else the one the caret's in
	auto const& version = m_Source->Version();
	auto [word, hint] = view->WordAtCaret();
	auto isType = [&](std::string const& name) {
		return std::ranges::any_of(m_Db.FindDefinitions(version, name), [](DefinitionLocation const& d) {
			return d.Kind == SymbolKind::Struct || d.Kind == SymbolKind::Union;
			});
	};
	std::string type;
	if (!word.empty() && IsIdentStart(word[0]) && (hint == LookupHint::Tag || isType(word)))
		type = word;
	else {
		auto line = static_cast<uint32_t>(view->CurrentLine());
		for (auto const& d : view->Definitions())
			if ((d.Kind == SymbolKind::Struct || d.Kind == SymbolKind::Union) && d.Line <= line && line <= d.EndLine)
				type = d.Name;
	}
	if (type.empty()) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Type Hierarchy: put the caret on a struct's name, or in its definition");
		return 0;
	}

	StopSearch();
	auto generation = ++m_SearchGeneration;
	ShowResults(true);
	m_BottomPane.ShowPage(0);
	m_TreeDiff.reset();
	auto classes = std::make_shared<std::unordered_map<std::string, CResultsView::Class>>();
	m_Results.Begin(std::format(L"Type hierarchy of struct {}", ToWide(type)), [classes](SearchHit const& hit) {
		auto it = classes->find(std::format("{}:{}:{}", hit.Path, hit.Line, hit.Column));
		return it == classes->end() ? CResultsView::Class{} : it->second;
		});
	std::vector<SourceFile> files;
	if (m_Db.IsVersionIndexed(version))
		files = m_Db.FindReferenceFiles(version, type);
	else
		files = AllFiles();
	std::erase_if(files, [](SourceFile const& f) { return LanguageFromPath(f.Path) != SourceLanguage::C; });
	auto threads = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
	std::vector<std::unique_ptr<IContentReader>> readers;
	for (unsigned i = 0; i < threads; i++)
		readers.push_back(m_Source->CreateReader());
	m_Searching = true;
	SetStatusText(StatusMessage, L"Searching...");
	m_SearchThread = std::jthread([hWnd = m_hWnd, generation, readers = std::move(readers), files = std::move(files), type, classes](std::stop_token stop) mutable {
		::SetThreadDescription(::GetCurrentThread(), L"Type hierarchy");
		auto start = std::chrono::steady_clock::now();
		auto uses = FindTypeUses(std::move(readers), files, type, stop);
		if (stop.stop_requested())
			return;
		// what it contains first, then where it's embedded, then what points to it; tools/ and the like after the rest
		std::vector<SearchHit> hits;
		for (auto const& use : uses) {
			bool contains = use.Container == type;
			auto container = ToWide(use.Container.empty() ? std::string("(anonymous)") : use.Container);
			int rank = contains ? 0 : use.Pointer ? 2 : 1;
			if (use.Path.starts_with("tools/") || use.Path.starts_with("samples/") || use.Path.starts_with("scripts/"))
				rank += 3;
			CResultsView::Class info{ contains ? L"contains" : (use.Pointer ? L"pointer in " : L"embedded in ") + container, rank };
			SearchHit hit{ use.Path, use.Line, use.Column, static_cast<uint32_t>(use.Member.size()), use.Text };
			(*classes)[std::format("{}:{}:{}", hit.Path, hit.Line, hit.Column)] = std::move(info);
			hits.push_back(std::move(hit));
		}
		SearchStats stats;
		stats.Files = stats.Searched = files.size();
		stats.Hits = hits.size();
		stats.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		::PostMessage(hWnd, WM_SEARCH_HITS, generation, reinterpret_cast<LPARAM>(new std::vector<SearchHit>(std::move(hits))));
		::PostMessage(hWnd, WM_SEARCH_DONE, generation, reinterpret_cast<LPARAM>(new SearchStats(std::move(stats))));
		});
	return 0;
}

LRESULT CMainFrame::OnLineChange(WORD, WORD, HWND, BOOL&) {
	auto view = FileView();
	if (!view || !HasHistory())
		return 0;
	auto mark = view->BlameAt(view->CurrentLine());
	if (!mark) {
		// blame finds the commit: shown first, then this again
		SetStatusText(StatusMessage, L"Line's Change: shows the change of the commit Blame names for the line; turn on Blame (Ctrl+Shift+B) first");
		::MessageBeep(MB_ICONINFORMATION);
		return 0;
	}
	ShowCommitChange(view, mark->Commit, mark->Path.empty() ? view->Path() : mark->Path);
	return 0;
}

namespace {
	bool HasSymbolHistory(SymbolKind kind) {
		return kind == SymbolKind::Function || kind == SymbolKind::Struct || kind == SymbolKind::Union || kind == SymbolKind::Enum ||
			kind == SymbolKind::Typedef || kind == SymbolKind::Macro;
	}

	// a resolver's .config: its values, and the lines it leaves out
	void UseConfig(MemberResolver& resolver, std::shared_ptr<KernelConfig const> config) {
		if (!config)
			return;
		resolver.ConfigValue = [config](std::string const& name) -> std::optional<std::string> {
			auto it = config->Values.find(name);
			return it == config->Values.end() ? std::string() : it->second;
		};
		resolver.InactiveLines = [config](std::string const&, std::string_view text) {
			std::vector<std::pair<uint32_t, uint32_t>> ranges;
			for (auto const& r : FindInactiveLines(text, *config))
				ranges.emplace_back(r.First, r.Last);
			return ranges;
		};
	}
}

LRESULT CMainFrame::OnSymbolHistory(WORD, WORD, HWND, BOOL&) {
	auto view = FileView();
	if (!view || !HasHistory())
		return 0;
	// the word at the caret when this file defines it (a function, struct, union, enum, typedef or macro), else the
	// innermost function, struct, union or enum the caret is in
	std::optional<SymbolDef> symbol;
	auto word = view->WordAtCaret().first;
	for (auto const& d : view->Definitions())
		if (HasSymbolHistory(d.Kind) && d.Name == word) {
			symbol = d;
			break;
		}
	if (!symbol) {
		auto line = static_cast<uint32_t>(view->CurrentLine());
		for (auto const& d : view->Definitions())
			if ((d.Kind == SymbolKind::Function || d.Kind == SymbolKind::Struct || d.Kind == SymbolKind::Union || d.Kind == SymbolKind::Enum) &&
				!d.Name.empty() && d.Line <= line && line <= d.EndLine)
				symbol = d;
	}
	if (!symbol) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Symbol History: the caret isn't on (or in) a function, struct, enum, typedef or macro this file defines");
		return 0;
	}
	// what it's looked for as, and shown as
	std::vector<SymbolKind> kinds{ symbol->Kind };
	std::string shown = symbol->Name;
	switch (symbol->Kind) {
		case SymbolKind::Function: shown += "()"; break;
		case SymbolKind::Struct:
		case SymbolKind::Union:
			kinds = { SymbolKind::Struct, SymbolKind::Union };
			shown = (symbol->Kind == SymbolKind::Union ? "union " : "struct ") + shown;
			break;
		case SymbolKind::Enum: shown = "enum " + shown; break;
		case SymbolKind::Typedef: shown += " (typedef)"; break;
		case SymbolKind::Macro: shown += " (macro)"; break;
		default: break;
	}
	// a struct's sizes: laid out with this version's types, when it's indexed (typedef struct { } name too)
	bool layouts = (symbol->Kind == SymbolKind::Struct || symbol->Kind == SymbolKind::Union || symbol->Kind == SymbolKind::Typedef) &&
		m_Db.IsOpen() && m_Db.IsVersionIndexed(m_Source->Version());
	bool isUnion = symbol->Kind == SymbolKind::Union;

	// each version's file read and parsed (each distinct one once), on a thread
	auto generation = ++m_HistoryGeneration;
	if (m_HistoryJob.joinable()) {
		m_HistoryJob.request_stop();
		m_HistoryJob.join();
	}
	ShowResults(true);
	m_BottomPane.ShowPage(2);
	m_History.Begin(view->Path(), shown);
	m_SymbolHistory = {};
	auto model = LayoutModel();
	std::shared_ptr<KernelConfig const> config = m_Config ? std::make_shared<KernelConfig>(*m_Config) : nullptr;
	m_HistoryJob = std::jthread([hWnd = m_hWnd, generation, repository = m_Source->Location(), versions = m_Source->Versions(),
		path = view->Path(), name = symbol->Name, shown, kinds, layouts, isUnion, dbPath = m_DbPath, version = m_Source->Version(),
		files = layouts ? AllFiles() : std::vector<SourceFile>(), reader = layouts ? m_Source->CreateReader() : nullptr,
		arch = m_PreferredArch, model, config](std::stop_token stop) mutable {
		::SetThreadDescription(::GetCurrentThread(), L"Symbol history");
		auto result = std::make_unique<SymbolHistory>();
		result->Path = path;
		result->Symbol = shown;
		result->Name = name;
		result->Changes = DefinitionChanges(repository, versions, path, name, kinds);
		SymbolDb db;
		if (layouts && !stop.stop_requested() && db.Open(dbPath)) {
			MemberResolver resolver(db, version, files, std::move(reader), arch);
			resolver.Model = model;
			UseConfig(resolver, config);
			result->Model = model.Name;
			// each version's own types when it's indexed (its files read through a provider of the job's own), else this
			// version's (approximate)
			std::unique_ptr<ISourceProvider> source;
			std::unordered_map<std::string, std::unique_ptr<MemberResolver>> resolvers;
			auto resolverFor = [&](std::string const& v) -> MemberResolver* {
				if (v == version || !db.IsVersionIndexed(v))
					return nullptr;
				auto& r = resolvers[v];
				if (!r) {
					if (!source)
						source = OpenSource(repository);
					if (!source)
						return nullptr;
					r = std::make_unique<MemberResolver>(db, v, [&source, v](std::string const& p) { return source->ReadFileAt(v, p); }, arch);
					r->Model = model;
					UseConfig(*r, config);
				}
				return r.get();
			};
			auto layOut = [&](std::string const& text, std::string const& v, std::vector<bool>& exact) -> std::optional<StructLayout> {
				auto own = text.empty() ? nullptr : resolverFor(v);
				exact.push_back(own != nullptr || v == version);
				if (text.empty() || stop.stop_requested())
					return std::nullopt;
				return LayOutDefinition(own ? *own : resolver, text, isUnion);
			};
			for (auto const& change : result->Changes) {
				result->Layouts.push_back(layOut(change.Text, change.Version, result->Exact));
				result->PreviousLayouts.push_back(layOut(change.PreviousText, change.Previous, result->PreviousExact));
			}
		}
		if (!stop.stop_requested() && ::PostMessage(hWnd, WM_SYMBOL_HISTORY_DONE, generation, reinterpret_cast<LPARAM>(result.get())))
			result.release();
		});
	return 0;
}

LRESULT CMainFrame::OnSymbolHistoryDone(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<SymbolHistory> result(reinterpret_cast<SymbolHistory*>(lParam));
	if (generation != m_HistoryGeneration)
		return 0;
	if (m_HistoryJob.joinable())
		m_HistoryJob.join();
	// a struct's size in each release, and how it changed from the one before
	std::vector<std::wstring> sizes;
	size_t laidOut = 0, approximate = 0;
	for (size_t i = 0; i < result->Layouts.size(); i++) {
		auto const& layout = result->Layouts[i];
		auto const& previous = result->PreviousLayouts[i];
		if (!layout) {
			sizes.emplace_back();
			continue;
		}
		laidOut++;
		// ~: with the current version's types (its own version isn't indexed)
		bool exact = i < result->Exact.size() && result->Exact[i];
		if (!exact)
			approximate++;
		if (!layout->Complete) {
			sizes.push_back(std::format(L"stops at {}", ToWide(layout->Unknown)));
			continue;
		}
		auto text = std::format(L"{}{} bytes", exact ? L"" : L"~", layout->Size);
		if (previous && previous->Complete && previous->Size != layout->Size)
			text += std::format(L" ({}{})", layout->Size > previous->Size ? L"+" : L"\x2212",
				layout->Size > previous->Size ? layout->Size - previous->Size : previous->Size - layout->Size);
		if (layout->Holes)
			text += std::format(L", {} hole{} ({} bytes)", layout->Holes, layout->Holes == 1 ? L"" : L"s", layout->HoleBytes);
		sizes.push_back(std::move(text));
	}
	if (!laidOut)
		sizes.clear();
	auto versions = m_Source ? m_Source->Versions().size() : 0;
	std::wstring status;
	if (result->Changes.empty())
		status = std::format(L"not found in {} in any of the {} versions", ToWide(result->Path), versions);
	else {
		// the oldest row is where it first appears (in this file, as far as its renames are followed)
		auto const& oldest = result->Changes.back();
		status = std::format(L"changed in {} of {} versions{}", result->Changes.size(), versions,
			oldest.Type == FileChange::Kind::Added ? std::format(L", first in {}", ToWide(oldest.Version)) : std::wstring());
		if (laidOut && approximate)
			status += std::format(L"; sizes ({}) with each indexed release's own types, ~ the others' with {}'s; the right-click menu compares "
				L"a release's layouts", ToWide(result->Model), ToWide(m_Source->Version()));
		else if (laidOut)
			status += std::format(L"; sizes ({}) with each release's own types: the right-click menu compares a release's layouts",
				ToWide(result->Model));
		else
			status += L"; Enter shows a release's change";
	}
	m_History.Show(result->Changes, status, std::move(sizes));
	m_SymbolHistory = std::move(*result);
	return 0;
}

void CMainFrame::ShowHistoryLayouts(int index) {
	auto const& h = m_SymbolHistory;
	if (index < 0 || index >= static_cast<int>(h.Layouts.size()) || !h.Layouts[index] || !h.PreviousLayouts[index] ||
		m_History.Symbol() != h.Symbol || m_History.Path() != h.Path) {
		::MessageBeep(MB_ICONWARNING);
		return;
	}
	auto const& change = h.Changes[index];
	auto left = *h.PreviousLayouts[index];
	auto right = *h.Layouts[index];
	auto diff = CompareLayouts(left, right);
	// each side with its own version's types when that's indexed (else the current one's: approximate)
	auto typesOf = [&](bool exact) { return exact ? std::wstring(L"its own types") : L"~ " + ToWide(m_Source->Version()) + L"'s types"; };
	bool leftExact = index < static_cast<int>(h.PreviousExact.size()) && h.PreviousExact[index];
	bool rightExact = index < static_cast<int>(h.Exact.size()) && h.Exact[index];
	auto summary = std::format(L"{} ({}): {}  \x2192  {} ({}): {};  {} added, {} removed, {} moved, {} resized, {} retyped;  {}",
		ToWide(change.Previous), typesOf(leftExact), LayoutSizeText(left), ToWide(change.Version), typesOf(rightExact), LayoutSizeText(right),
		diff.Added, diff.Removed, diff.Moved, diff.Resized, diff.Retyped, ToWide(h.Model));
	auto key = std::format("history|{}|{}|{}|{}|{}", h.Path, h.Symbol, change.Previous, change.Version, h.Model);
	for (auto page : m_LayoutComparePages)
		if (page->Key == key && ShowListPage(page))
			return;
	auto page = new CLayoutComparePage;
	page->Key = key;
	page->OnDestroyed = [this](CLayoutComparePage* p) { m_LayoutComparePages.erase(p); m_ListPages.erase(p); };
	// a row: the release's change to the file (the members' lines are their bodies', not the file's)
	auto showChange = [this, path = h.Path, change] {
		ToSideIfCtrl();
		OpenDiff(change.Path.empty() ? path : change.Path, change.Previous, change.Version, change.PreviousPath);
	};
	page->OnOpen = [showChange](LayoutField const*, LayoutField const*) { showChange(); };
	page->OnContextMenu = [this, page, showChange](LayoutField const*, LayoutField const*, POINT pt) {
		enum : UINT { Change = 1, ChangesOnly, Copy, SaveCsv };
		std::vector<MenuItem> items{ { Change, L"&Show the Change to the File\tEnter" }, {},
			{ ChangesOnly, L"Show &Changes Only", true, page->ChangesOnly() }, { Copy, L"Copy &All" }, { SaveCsv, L"Save As CS&V..." } };
		switch (TrackMenu(items, pt)) {
			case Change: showChange(); break;
			case ChangesOnly: page->SetChangesOnly(!page->ChangesOnly()); break;
			case Copy: CopyToClipboard(m_hWnd, page->Text()); break;
			case SaveCsv: SaveAsCsv(page->Table(), CsvName(page->Title())); break;
		}
	};
	auto title = std::format(L"{} ({} \x2192 {})", ToWide(h.Name), ToWide(change.Previous), ToWide(change.Version));
	page->Create(Tabs(), title, std::move(summary), std::move(left), std::move(right), ToWide(change.Previous), ToWide(change.Version), m_UIFont);
	m_LayoutComparePages.insert(page);
	m_ListPages.insert(page);
	Tabs().AddPage(page->m_hWnd, title.c_str(), TabImageFor(h.Path), page);
	SetStatusText(StatusMessage, std::format(L"{}: {} added, {} removed, {} moved, {} resized", ToWide(h.Name), diff.Added, diff.Removed,
		diff.Moved, diff.Resized).c_str());
	page->SetFocus();
}

LRESULT CMainFrame::OnManageIndexes(WORD, WORD, HWND, BOOL&) {
	CIndexesDlg dlg;
	dlg.Current = m_Db.IsOpen() ? m_DbPath : std::filesystem::path();
	dlg.KnownLocations = m_Recent;
	dlg.DeleteCurrent = [this] {
		// closed, deleted, made again (from scratch: nothing is shared with what's gone)
		StopIndexing();
		StopSearch();
		StopCallers();
		m_Resolver.reset();
		m_Db.Close();
		bool ok = true;
		for (auto suffix : { L"-wal", L"-shm", L"" }) {
			std::error_code ec;
			std::filesystem::remove(m_DbPath.wstring() + suffix, ec);
			ok = ok && !ec;
		}
		if (m_Db.Open(m_DbPath) && m_Source) {
			m_Db.SetLocation(m_Source->Location());
			SetStatusText(StatusIndex, L"Indexing soon...");
			SetTimer(TimerStartIndexing, 700);
		}
		return ok;
	};
	dlg.DoModal(m_hWnd);
	return 0;
}

LRESULT CMainFrame::OnHistoryDone(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<std::vector<FileChange>> changes(reinterpret_cast<std::vector<FileChange>*>(lParam));
	if (generation != m_HistoryGeneration)
		return 0;
	if (m_HistoryJob.joinable())
		m_HistoryJob.join();
	auto status = std::format(L"changed in {} of {} versions; Enter shows a release's change", changes->size(), m_Source ? m_Source->Versions().size() : 0);
	m_History.Show(std::move(*changes), status);
	return 0;
}

std::string CMainFrame::BlameOldestVersion() const {
	// 20 releases (not -rc tags) before the current version: older lines are attributed to that one
	auto versions = m_Source->Versions();
	auto it = std::ranges::find(versions, m_Source->Version());
	if (it == versions.end())
		return {};
	int releases = 0;
	for (++it; it != versions.end(); ++it) {
		if (it->starts_with('v') && it->find("-rc") == std::string::npos && ++releases == 20)
			return *it;
	}
	return {};
}

LRESULT CMainFrame::OnBlame(WORD, WORD, HWND, BOOL&) {
	auto view = FileView();
	if (!view || !HasHistory())
		return 0;
	if (view->HasBlame()) {
		view->SetBlame({});     // a toggle
		return 0;
	}
	auto key = m_Source->Version() + "|" + view->Path();
	if (!m_BlamePending.insert(key).second)
		return 0;
	auto oldest = BlameOldestVersion();
	SetStatusText(StatusMessage, std::format(L"Blaming {} (back to {})...", ToWide(view->Path()),
		oldest.empty() ? std::wstring(L"the first commit") : ToWide(oldest)).c_str());
	// libgit2's blame can't be stopped: the thread is detached and posts what it found (or nothing, if the
	// window is gone by then)
	std::thread([hWnd = m_hWnd, repository = m_Source->Location(), version = m_Source->Version(), path = view->Path(), oldest] {
		::SetThreadDescription(::GetCurrentThread(), L"Blame");
		auto job = new BlameJob{ path, version, GitBlame(repository, version, path, oldest) };
		if (!::PostMessage(hWnd, WM_BLAME_DONE, 0, reinterpret_cast<LPARAM>(job)))
			delete job;
		}).detach();
	return 0;
}

LRESULT CMainFrame::OnBlameDone(UINT, WPARAM, LPARAM lParam, BOOL&) {
	std::unique_ptr<BlameJob> job(reinterpret_cast<BlameJob*>(lParam));
	m_BlamePending.erase(job->Version + "|" + job->Path);
	if (!job->Result.Error.empty()) {
		SetStatusText(StatusMessage, ToWide("Blame failed: " + job->Result.Error).c_str());
		return 0;
	}
	if (!m_Source || m_Source->Version() != job->Version)
		return 0;   // another version by now
	auto index = FindTab(job->Path);
	auto view = ViewAt(index);
	if (!view)
		return 0;
	// "1a2b3c4d Linus Torvalds 2024-05-12" on each commit's first line
	std::vector<CSourceView::BlameMark> marks;
	std::unordered_set<std::string> commits;
	auto oldest = BlameOldestVersion();
	for (auto const& hunk : job->Result.Hunks) {
		std::string label;
		if (hunk.Boundary && !oldest.empty()) {
			label = "before " + oldest;
		}
		else {
			std::time_t when = hunk.Time;
			std::tm tm{};
			gmtime_s(&tm, &when);
			char date[16];
			std::strftime(date, sizeof(date), "%Y-%m-%d", &tm);
			auto author = hunk.Author.size() > 18 ? hunk.Author.substr(0, 17) + "." : hunk.Author;
			label = std::format("{} {:<18} {}", hunk.Commit.substr(0, 8), author, date);
		}
		commits.insert(hunk.Commit);
		marks.push_back({ hunk.FirstLine, hunk.Lines, std::move(label), hunk.Commit, hunk.Path });
	}
	view->SetBlame(std::move(marks));
	SetStatusText(StatusMessage, std::format(L"Blame: {} commits, {:.1f} s; click the margin for a commit's message, right-click for its files",
		commits.size(), job->Result.Seconds).c_str());
	return 0;
}

void CMainFrame::ShowCommit(CSourceView* view, std::string const& commit, int line) {
	if (!m_Source || !view)
		return;
	if (auto text = GitCommitText(m_Source->Location(), commit)) {
		// the first 25 lines: a call tip isn't a reading pane
		std::string shown;
		int lines = 0;
		for (size_t start = 0; start < text->size() && lines < 25; lines++) {
			auto end = text->find('\n', start);
			shown += text->substr(start, end == std::string::npos ? std::string::npos : end - start + 1);
			if (end == std::string::npos)
				break;
			start = end + 1;
		}
		if (lines >= 25)
			shown += "...";
		shown += "\n\n(right-click: the commit's files in a tab)";
		view->ShowTipAtLine(line, shown);
	}
}

bool CMainFrame::CopyToClipboard(HWND owner, std::wstring const& text) {
	if (!::OpenClipboard(owner))
		return false;
	::EmptyClipboard();
	auto bytes = (text.size() + 1) * sizeof(wchar_t);
	auto memory = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
	if (memory) {
		std::memcpy(::GlobalLock(memory), text.c_str(), bytes);
		::GlobalUnlock(memory);
		if (!::SetClipboardData(CF_UNICODETEXT, memory))
			::GlobalFree(memory);
	}
	::CloseClipboard();
	return memory != nullptr;
}

LRESULT CMainFrame::OnCopy(WORD, WORD, HWND, BOOL&) {
	auto focus = ::GetFocus();
	if (focus == m_Results.List()) {
		CopyToClipboard(m_hWnd, ToWide(m_Results.Text(true)));
		return 0;
	}
	if (auto diff = DiffAt(Tabs().GetActivePage()); diff && (focus == diff->m_hWnd || diff->IsChild(focus))) {
		diff->Copy();
		return 0;
	}
	::SendMessage(focus, WM_COPY, 0, 0);
	return 0;
}

LRESULT CMainFrame::OnCopyPath(WORD, WORD id, HWND, BOOL&) {
	if (auto view = ActiveView()) {
		auto text = id == ID_EDIT_COPY_LOCATION ? std::format("{}:{}", view->Path(), view->CurrentLine() + 1) : view->Path();
		if (CopyToClipboard(m_hWnd, ToWide(text)))
			SetStatusText(StatusMessage, std::format(L"Copied {}", ToWide(text)).c_str());
	}
	return 0;
}

LRESULT CMainFrame::OnExportResults(WORD, WORD, HWND, BOOL&) {
	if (m_Results.Count() == 0)
		return 0;
	CShellFileSaveDialog dlg(L"results.txt", FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM, L"txt");
	COMDLG_FILTERSPEC filters[] = { { L"Text", L"*.txt" }, { L"All files", L"*.*" } };
	dlg.GetPtr()->SetFileTypes(_countof(filters), filters);
	// Documents the first time (then the dialog remembers where the last one went)
	CComPtr<IShellItem> documents;
	if (SUCCEEDED(::SHGetKnownFolderItem(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&documents))))
		dlg.GetPtr()->SetDefaultFolder(documents);
	WTLHelper::SuspendHook();
	auto ok = dlg.DoModal(m_hWnd) == IDOK;
	WTLHelper::ResumeHook();
	if (!ok)
		return 0;
	CString path;
	dlg.GetFilePath(path);
	// the title, then path:line: text for each hit (UTF-8, as the sources)
	std::ofstream file(std::filesystem::path(path.GetString()), std::ios::binary);
	file << ToUtf8(m_Results.Title()) << "\r\n\r\n" << m_Results.Text(false);
	SetStatusText(StatusMessage, file ? std::format(L"Saved {} results to {}", m_Results.Count(), path.GetString()).c_str() : L"Saving failed");
	return 0;
}

std::wstring CMainFrame::CsvName(std::wstring name) {
	// what a file name can't have (and spaces, arrows) as '_', runs of them as one
	std::wstring out;
	for (auto c : name) {
		bool bad = std::wstring_view(L"\\/:*?\"<>| (),~").find(c) != std::wstring_view::npos || c < 32 || c == 0x2192;
		if (!bad)
			out += c;
		else if (!out.empty() && out.back() != L'_')
			out += L'_';
	}
	while (!out.empty() && out.back() == L'_')
		out.pop_back();
	return (out.empty() ? std::wstring(L"table") : out) + L".csv";
}

void CMainFrame::SaveAsCsv(std::wstring const& table, std::wstring const& name) {
	CShellFileSaveDialog dlg(name.c_str(), FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM, L"csv");
	COMDLG_FILTERSPEC filters[] = { { L"CSV (comma-separated values)", L"*.csv" }, { L"All files", L"*.*" } };
	dlg.GetPtr()->SetFileTypes(_countof(filters), filters);
	CComPtr<IShellItem> documents;
	if (SUCCEEDED(::SHGetKnownFolderItem(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&documents))))
		dlg.GetPtr()->SetDefaultFolder(documents);
	WTLHelper::SuspendHook();
	auto ok = dlg.DoModal(m_hWnd) == IDOK;
	WTLHelper::ResumeHook();
	if (!ok)
		return;
	CString path;
	dlg.GetFilePath(path);
	// the table's tab-separated lines as CSV: a field quoted when it has a comma or a quote; the minus sign as
	// '-' (a number to a spreadsheet); UTF-8 with a BOM (Excel's way of knowing it)
	std::string csv = "\xEF\xBB\xBF", field;
	size_t rows = 0;
	auto utf8 = ToUtf8(table);
	auto flush = [&] {
		if (field.find_first_of(",\"") != std::string::npos) {
			std::string quoted = "\"";
			for (char c : field)
				quoted += c == '"' ? std::string("\"\"") : std::string(1, c);
			field = quoted + "\"";
		}
		csv += field;
		field.clear();
	};
	for (size_t i = 0; i < utf8.size(); i++) {
		char c = utf8[i];
		if (c == '\t') {
			flush();
			csv += ',';
		}
		else if (c == '\n') {
			flush();
			csv += "\r\n";
			rows++;
		}
		else if (utf8.compare(i, 3, "\xE2\x88\x92") == 0) {     // U+2212
			field += '-';
			i += 2;
		}
		else if (c != '\r')
			field += c;
	}
	if (!field.empty()) {
		flush();
		csv += "\r\n";
		rows++;
	}
	std::ofstream file(std::filesystem::path(path.GetString()), std::ios::binary);
	file << csv;
	SetStatusText(StatusMessage, file ? std::format(L"Saved {} rows to {}", rows > 0 ? rows - 1 : 0, path.GetString()).c_str() : L"Saving failed");
}

//
// Call hierarchy
//

LRESULT CMainFrame::OnCallHierarchy(WORD, WORD, HWND, BOOL&) {
	ShowCallHierarchyAtCaret(true);
	return 0;
}

bool CMainFrame::ShowCallHierarchyAtCaret(bool beep) {
	auto view = ActiveView();
	if (!view || !m_Source || !m_Db.IsOpen())
		return false;
	auto [word, hint] = view->WordAtCaret();
	auto find = [&](std::string const& name) {
		LookupContext context{ name, view->Path(), LookupHint::None, m_PreferredArch };
		auto ranked = RankDefinitions(m_Db.FindDefinitions(m_Source->Version(), name), context);
		// the function (or a function-like macro, or at least its prototype)
		auto it = std::ranges::find_if(ranked, [](auto const& r) { return r.Location.Kind == SymbolKind::Function; });
		if (it == ranked.end())
			it = std::ranges::find_if(ranked, [](auto const& r) { return r.Location.Kind == SymbolKind::Macro || r.Location.Kind == SymbolKind::Declaration; });
		return it == ranked.end() ? std::optional<DefinitionLocation>() : std::optional<DefinitionLocation>(it->Location);
	};
	auto found = word.empty() || !IsIdentStart(word[0]) ? std::nullopt : find(word);
	if (!found) {
		// not on a function's name: the function the caret is in
		auto line = static_cast<uint32_t>(view->CurrentLine());
		for (auto const& d : view->Definitions())
			if (d.Kind == SymbolKind::Function && d.Line <= line && line <= d.EndLine)
				found = DefinitionLocation{ view->Path(), d.Name, d.Kind, d.Line, d.Column, d.EndLine };
	}
	if (!found) {
		if (beep) {
			::MessageBeep(MB_ICONWARNING);
			SetStatusText(StatusMessage, word.empty() ? L"Call Hierarchy: put the caret on a function, or in one"
				: std::format(L"No function {} in the index", ToWide(word)).c_str());
		}
		return false;
	}
	auto it = &*found;
	StopCallers();
	auto const& d = *it;
	CCallTreeView::Node root{ d.Name, d.Kind, d.Path, d.Line, d.Column };
	ShowResults(true);
	m_BottomPane.ShowPage(1);
	m_CallTree.ShowRoot(std::move(root));
	return true;
}

//
// Flow and call graphs
//

std::optional<DefinitionLocation> CMainFrame::GraphFunctionAtCaret(bool flow) {
	auto view = ActiveView();
	if (!view || !m_Source || CSourceView::IsVirtualPath(view->Path()))
		return std::nullopt;
	auto [word, hint] = view->WordAtCaret();
	if (!word.empty() && IsIdentStart(word[0])) {
		// the function named: this file's definition, else the index's best (a call graph takes a macro or a prototype)
		for (auto const& d : view->Definitions())
			if (d.Name == word && d.Kind == SymbolKind::Function)
				return DefinitionLocation{ view->Path(), d.Name, d.Kind, d.Line, d.Column, d.EndLine };
		if (m_Db.IsOpen()) {
			LookupContext context{ word, view->Path(), LookupHint::None, m_PreferredArch };
			auto ranked = RankDefinitions(m_Db.FindDefinitions(m_Source->Version(), word), context);
			auto it = std::ranges::find_if(ranked, [](auto const& r) { return r.Location.Kind == SymbolKind::Function; });
			if (it == ranked.end() && !flow)
				it = std::ranges::find_if(ranked, [](auto const& r) {
					return r.Location.Kind == SymbolKind::Macro || r.Location.Kind == SymbolKind::Declaration; });
			if (it != ranked.end())
				return it->Location;
		}
	}
	// not on a function's name: the function the caret is in
	auto line = static_cast<uint32_t>(view->CurrentLine());
	for (auto const& d : view->Definitions())
		if (d.Kind == SymbolKind::Function && d.Line <= line && line <= d.EndLine)
			return DefinitionLocation{ view->Path(), d.Name, d.Kind, d.Line, d.Column, d.EndLine };
	return std::nullopt;
}

std::optional<DefinitionLocation> CMainFrame::FunctionDefinition(std::string const& name, std::string const& path, uint32_t line) {
	// the index's (its lines), else the file's own parse
	if (m_Source && m_Db.IsOpen())
		for (auto const& d : m_Db.FindDefinitions(m_Source->Version(), name))
			if (d.Path == path && d.Line == line && d.Kind == SymbolKind::Function)
				return d;
	if (auto text = FileText(path)) {
		CParser parser;
		for (auto const& d : parser.Parse(*text))
			if (d.Name == name && d.Line == line && d.Kind == SymbolKind::Function)
				return DefinitionLocation{ path, d.Name, d.Kind, d.Line, d.Column, d.EndLine };
	}
	return std::nullopt;
}

LRESULT CMainFrame::OnFlowGraph(WORD, WORD, HWND, BOOL&) {
	auto function = GraphFunctionAtCaret(true);
	if (!function) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Flow Graph: put the caret on a function's name, or in a function");
		return 0;
	}
	ShowFlowGraph(*function);
	return 0;
}

LRESULT CMainFrame::OnCallGraph(WORD, WORD, HWND, BOOL&) {
	auto function = GraphFunctionAtCaret(false);
	if (!function || !m_Db.IsOpen()) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Call Graph: put the caret on a function's name, or in a function");
		return 0;
	}
	auto const& d = *function;
	ShowCallGraph({ d.Name, d.Kind, d.Path, d.Line, d.Column });
	return 0;
}

void CMainFrame::ShowFlowGraph(DefinitionLocation const& function) {
	if (!m_Source)
		return;
	// one tab for a function in a version (and .config): an open one is shown
	auto key = std::format("flow|{}|{}|{}|{}", m_Source->Version(), function.Path, function.Line, m_Config ? ToUtf8(m_ConfigPath) : std::string());
	for (auto page : m_GraphPages)
		if (page->Key == key && ShowListPage(page))
			return;
	auto text = FileText(function.Path);
	if (!text) {
		SetStatusText(StatusMessage, std::format(L"Flow Graph: {} can't be read", ToWide(function.Path)).c_str());
		return;
	}
	// the function's lines
	std::string_view all(*text);
	size_t start = 0;
	for (uint32_t line = 0; line < function.Line && start != std::string_view::npos; line++) {
		start = all.find('\n', start);
		if (start != std::string_view::npos)
			start++;
	}
	if (start == std::string_view::npos)
		return;
	auto end = start;
	for (auto line = function.Line; line <= function.EndLine && end != std::string_view::npos; line++) {
		end = all.find('\n', end);
		if (end != std::string_view::npos)
			end++;
	}
	if (end == std::string_view::npos)
		end = all.size();
	// with a .config: the #if branches it doesn't compile left out
	FlowOptions options;
	std::vector<InactiveRange> inactive;
	if (m_Config)
		inactive = FindInactiveLines(all, *m_Config);
	if (!inactive.empty())
		options.Inactive = [&inactive](uint32_t line) {
			return std::ranges::any_of(inactive, [line](InactiveRange const& r) { return r.First <= line && line <= r.Last; });
		};
	auto graph = BuildFlowGraph(all.substr(start, end - start), function.Line, options);
	if (!graph.Parsed) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, std::format(L"Flow Graph: {} has no body here", ToWide(function.Name)).c_str());
		return;
	}
	auto page = new CGraphPage;
	page->Key = key;
	page->OnDestroyed = [this](CGraphPage* p) { m_GraphPages.erase(p); m_ListPages.erase(p); };
	page->OnOpen = [this](std::string const& path, uint32_t line) {
		ToSideIfCtrl();
		NavigateTo(path, static_cast<int>(line), 0, 0);
	};
	page->OnContextMenu = [this, page](int node, POINT pt) { ShowGraphMenu(page, node, pt); };
	auto title = std::format(L"{} (flow)", ToWide(function.Name));
	page->Create(Tabs(), title, m_UIFont);
	m_GraphPages.insert(page);
	m_ListPages.insert(page);
	page->ShowFlow(graph, function.Path);
	Tabs().AddPage(page->m_hWnd, title.c_str(), TabImageFor(function.Path), page);
	page->SetFocus();
	SetStatusText(StatusMessage, std::format(L"Flow graph of {}: {} blocks", ToWide(function.Name), graph.Blocks.size()).c_str());
}

void CMainFrame::ShowCallGraph(CCallTreeView::Node root) {
	if (!m_Source || !m_Db.IsOpen())
		return;
	auto key = std::format("calls|{}|{}|{}|{}", m_Source->Version(), root.Path, root.Line, root.Name);
	for (auto page : m_GraphPages)
		if (page->Key == key && ShowListPage(page))
			return;
	auto page = new CGraphPage;
	page->Key = key;
	page->OnDestroyed = [this](CGraphPage* p) {
		m_GraphPages.erase(p);
		m_ListPages.erase(p);
		std::erase_if(m_GraphRequests, [p](auto const& r) { return r.second == p; });
	};
	page->OnOpen = [this](std::string const& path, uint32_t line) {
		ToSideIfCtrl();
		NavigateTo(path, static_cast<int>(line), 0, 0);
	};
	page->OnContextMenu = [this, page](int node, POINT pt) { ShowGraphMenu(page, node, pt); };
	page->FindCallees = [this](CCallTreeView::Node const& node) { return FindCallees(node); };
	page->RequestChildren = [this, page](CCallTreeView::Node const& node) -> UINT_PTR {
		if (!m_Source)
			return 0;
		auto request = ++m_NextGraphRequest;
		m_GraphRequests[request] = page;
		RequestChildren(request, node);
		return request;
	};
	auto title = std::format(L"{} (calls)", ToWide(root.Name));
	page->Create(Tabs(), title, m_UIFont);
	m_GraphPages.insert(page);
	m_ListPages.insert(page);
	auto path = root.Path;
	page->ShowCalls(std::move(root));
	Tabs().AddPage(page->m_hWnd, title.c_str(), TabImageFor(path), page);
	page->SetFocus();
}

void CMainFrame::ShowGraphMenu(CGraphPage* page, int node, POINT screen) {
	enum : UINT { Open = 1, OpenSide, Callers, Callees, Calls, Macros, Fit, CopyNode, CopyAll, Svg, Flow = ID_GO_FLOW_GRAPH };
	auto info = page->NodeInfo(node);
	bool calls = page->GraphKind() == CGraphPage::Kind::Calls;
	bool location = info && !info->Path.empty();
	std::vector<MenuItem> items{ { Open, L"&Go to Code\tDouble-click", location }, { OpenSide, L"Open to the &Side", location }, {} };
	if (calls) {
		items.push_back({ Callers, L"Show C&allers", info && info->CanCallers });
		items.push_back({ Callees, info && info->Pointer ? L"Show the &Functions Stored in It" : L"Show Call&ees", info && info->CanCallees });
		items.push_back({});
		items.push_back({ Flow, L"Flo&w Graph", info && info->Function });
		items.push_back({ Calls, L"Call &Graph from Here", info && !info->Pointer && node > 0 });
		items.push_back({ Macros, L"Show &Macros", true, page->ShowMacros() });
		items.push_back({});
	}
	items.push_back({ Fit, L"&Fit to Window" });
	items.push_back({});
	items.push_back({ CopyNode, L"&Copy", info.has_value() });
	items.push_back({ CopyAll, L"Copy &All" });
	items.push_back({ Svg, L"Save as S&VG..." });
	switch (TrackMenu(items, screen)) {
		case OpenSide:
			m_ForceSide = true;
			[[fallthrough]];
		case Open:
			ToSideIfCtrl();
			NavigateTo(info->Path, static_cast<int>(info->Line), 0, 0);
			m_ForceSide = false;
			break;
		case Callers:
			page->Expand(node, true);
			break;
		case Callees:
			page->Expand(node, false);
			break;
		case Flow:
			if (auto d = FunctionDefinition(info->Name, info->Path, info->Line))
				ShowFlowGraph(*d);
			else
				SetStatusText(StatusMessage, std::format(L"Flow Graph: no body of {} found", ToWide(info->Name)).c_str());
			break;
		case Calls:
			if (m_Source)
				for (auto const& d : m_Db.FindDefinitions(m_Source->Version(), info->Name))
					if (d.Path == info->Path && d.Line == info->Line) {
						ShowCallGraph({ d.Name, d.Kind, d.Path, d.Line, d.Column });
						break;
					}
			break;
		case Macros:
			page->SetShowMacros(!page->ShowMacros());
			break;
		case Fit:
			page->FitToWindow();
			break;
		case CopyNode:
			CopyToClipboard(m_hWnd, info->Text);
			break;
		case CopyAll:
			CopyToClipboard(m_hWnd, page->AllText());
			break;
		case Svg: {
			auto name = page->Title();
			for (auto& c : name)
				if (wcschr(L"\\/:*?\"<>|()", c))
					c = L'_';
			CShellFileSaveDialog dlg(name.c_str(), FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM, L"svg");
			COMDLG_FILTERSPEC filters[] = { { L"SVG image", L"*.svg" }, { L"All files", L"*.*" } };
			dlg.GetPtr()->SetFileTypes(_countof(filters), filters);
			WTLHelper::SuspendHook();
			auto ok = dlg.DoModal(m_hWnd) == IDOK;
			WTLHelper::ResumeHook();
			if (!ok)
				break;
			CString path;
			dlg.GetFilePath(path);
			SetStatusText(StatusMessage, page->SaveSvg(path.GetString()) ? std::format(L"Saved {}", path.GetString()).c_str() : L"Saving failed");
			break;
		}
	}
}

void CMainFrame::OnBottomPageShown(int page) {
	// a page shown empty: filled from the caret if it can be, else it says what fills it
	if (page == 1 && m_CallTree.IsEmpty()) {
		if (!ShowCallHierarchyAtCaret(false))
			m_CallTree.ShowMessage(L"Put the caret on a function (or in one) and press Shift+Alt+H (Go > Call Hierarchy): its callers and callees show here");
	}
	else if (page == 2 && m_History.IsEmpty()) {
		if (!HasHistory())
			m_History.ShowMessage(L"History", L"needs a git repository: this tree is a folder (File > Clone Kernel Repository, or open a clone)");
		else if (ActiveView())
			SendMessage(WM_COMMAND, ID_HISTORY_FILE);
		else
			m_History.ShowMessage(L"History", L"open a file: File History (Ctrl+Shift+H) lists the releases that changed it");
	}
}

CMainFrame::MemberUseResolve CMainFrame::MemberUseResolver() {
	// which struct's member each use is: resolved on a job's thread, with its own connection to the index
	return [dbPath = m_DbPath, version = m_Source->Version(), all = AllFiles(), reader = m_Source->CreateReader(),
		arch = m_PreferredArch](std::vector<MemberUse>& uses, std::stop_token stop) mutable {
		SymbolDb db;
		if (uses.empty() || dbPath.empty() || !db.Open(dbPath))
			return;
		MemberResolver resolver(db, version, all, std::move(reader), arch);
		for (auto& use : uses) {
			if (stop.stop_requested())
				return;
			use.Target = resolver.Resolve(use);
		}
	};
}

void CMainFrame::RequestChildren(UINT_PTR request, CCallTreeView::Node const& node) {
	if (!m_Source)
		return;
	// the files to look in: those the index says use the function's name, or the member's
	auto const& version = m_Source->Version();
	std::vector<SourceFile> files;
	auto const& name = node.Pointer ? node.Member : node.Name;
	if (m_Db.IsOpen() && m_Db.IsVersionIndexed(version))
		files = m_Db.FindReferenceFiles(version, name);
	else
		for (auto const& file : AllFiles())
			if (LanguageFromPath(file.Path) == SourceLanguage::C)
				files.push_back(file);
	auto job = std::make_shared<CallerJob>();
	job->Node = node;
	auto threads = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
	std::vector<std::unique_ptr<IContentReader>> readers;
	for (unsigned i = 0; i < threads; i++)
		readers.push_back(m_Source->CreateReader());
	auto resolve = MemberUseResolver();
	m_CallerJobs[request] = std::jthread([hWnd = m_hWnd, request, job, readers = std::move(readers), files = std::move(files),
		resolve = std::move(resolve)](std::stop_token stop) mutable {
		::SetThreadDescription(::GetCurrentThread(), L"Call hierarchy");
		auto const& node = job->Node;
		if (!node.Pointer) {
			auto result = FindCallersAndStores(std::move(readers), files, node.Name, stop);
			job->Callers = std::move(result.Callers);
			job->Uses = std::move(result.Stores);
		}
		else {
			// calls through the member, or what's stored in it
			job->Uses = FindMemberUses(std::move(readers), files, node.Member, stop);
			std::erase_if(job->Uses, [&](MemberUse const& use) {
				return node.Callers ? use.Kind != MemberUseKind::Call : use.Value.empty();
				});
		}
		resolve(job->Uses, stop);
		if (!stop.stop_requested())
			::PostMessage(hWnd, WM_CALLERS_DONE, request, reinterpret_cast<LPARAM>(new std::shared_ptr<CallerJob>(job)));
		});
}

LRESULT CMainFrame::OnCallersDone(UINT, WPARAM request, LPARAM lParam, BOOL&) {
	std::unique_ptr<std::shared_ptr<CallerJob>> holder(reinterpret_cast<std::shared_ptr<CallerJob>*>(lParam));
	auto& job = **holder;
	if (auto it = m_CallerJobs.find(request); it != m_CallerJobs.end()) {
		it->second.join();
		m_CallerJobs.erase(it);
	}
	// the kernel proper first, then the chosen architecture, the other ones, and tools/ and the like last
	auto archPrefix = "arch/" + m_PreferredArch + "/";
	auto group = [&](std::string const& path) {
		if (path.starts_with("tools/") || path.starts_with("samples/") || path.starts_with("scripts/"))
			return 3;
		if (path.starts_with("arch/"))
			return path.starts_with(archPrefix) ? 1 : 2;
		return 0;
	};
	auto const& node = job.Node;
	auto& uses = job.Uses;
	// through a member: the uses of this struct's member, then those whose struct isn't known (uncertain); not other structs'
	if (node.Pointer) {
		std::erase_if(uses, [&](MemberUse const& use) {
			return use.Target && !node.MemberPath.empty() && (use.Target->Path != node.MemberPath || use.Target->Line != node.MemberLine);
			});
	}
	auto uncertain = [&](MemberUse const& use) {
		return node.Pointer && (node.MemberPath.empty() || !use.Target);
	};
	std::ranges::stable_sort(job.Callers, {}, [&](CallerInfo const& c) { return group(c.Path); });
	std::ranges::stable_sort(uses, {}, [&](MemberUse const& u) { return std::pair(uncertain(u), group(u.Path)); });

	std::vector<CCallTreeView::Node> children;
	for (auto const& c : job.Callers)
		children.push_back({ c.Name, c.Kind, c.Path, c.Line, c.Column, true, c.SiteLine, c.SiteColumn, c.Calls, true, false });
	if (!node.Pointer) {
		// a function: where it's stored in a struct's member, through which it's called too
		for (auto const& use : uses) {
			CCallTreeView::Node pointer{ use.Member, SymbolKind::Variable, use.Path, use.Line, use.Column };
			pointer.Pointer = true;
			pointer.Callers = true;
			pointer.Struct = use.Target && !use.Target->Scope.empty() ? use.Target->Scope : use.Struct;
			pointer.Member = use.Member;
			pointer.Object = use.Object;
			if (use.Target) {
				pointer.MemberPath = use.Target->Path;
				pointer.MemberLine = use.Target->Line;
			}
			children.push_back(std::move(pointer));
		}
	}
	else if (node.Callers) {
		// the calls through the member, by the function they're in
		std::map<std::pair<std::string, uint32_t>, size_t> callers;
		for (auto const& use : uses) {
			if (use.Function.empty())
				continue;
			auto [it, added] = callers.try_emplace({ use.Path, use.FunctionLine }, children.size());
			if (!added) {
				children[it->second].Calls++;
				continue;
			}
			CCallTreeView::Node caller{ use.Function, use.FunctionKind, use.Path, use.FunctionLine, use.FunctionColumn, true,
				use.CallLine, use.CallColumn, 1, true, false };
			caller.Uncertain = uncertain(use);
			children.push_back(std::move(caller));
		}
	}
	else {
		// the functions stored in the member: each at its definition, once
		std::unordered_set<std::string> seen;
		for (auto const& use : uses) {
			if (!seen.insert(use.Value).second)
				continue;
			LookupContext context{ use.Value, use.Path, LookupHint::None, m_PreferredArch };
			for (auto const& ranked : RankDefinitions(m_Db.FindDefinitions(m_Source->Version(), use.Value), context)) {
				auto const& d = ranked.Location;
				if (d.Kind == SymbolKind::Function) {
					CCallTreeView::Node function{ d.Name, d.Kind, d.Path, d.Line, d.Column, false, 0, 0, 0, false, false };
					function.Uncertain = uncertain(use);
					children.push_back(std::move(function));
					break;
				}
			}
		}
	}
	if (auto it = m_GraphRequests.find(request); it != m_GraphRequests.end()) {
		auto page = it->second;
		m_GraphRequests.erase(it);
		if (m_GraphPages.contains(page))
			page->AddChildren(request, std::move(children));
		return 0;
	}
	m_CallTree.AddChildren(request, std::move(children));
	return 0;
}

void CMainFrame::StopCallers() {
	for (auto& [request, job] : m_CallerJobs)
		job.request_stop();
	m_CallerJobs.clear();   // joins
	MSG msg;
	while (::PeekMessage(&msg, m_hWnd, WM_CALLERS_DONE, WM_CALLERS_DONE, PM_REMOVE))
		delete reinterpret_cast<std::shared_ptr<CallerJob>*>(msg.lParam);
	// the call graphs' requests were among them
	m_GraphRequests.clear();
	for (auto page : m_GraphPages)
		page->DropRequests();
}

std::vector<CCallTreeView::Node> CMainFrame::FindCallees(CCallTreeView::Node const& node) {
	std::vector<CCallTreeView::Node> callees;
	if (!m_Source || !m_Db.IsOpen())
		return callees;
	// the function's body: its definition's lines, from the '{'
	auto const& version = m_Source->Version();
	uint32_t endLine = node.Line;
	for (auto const& d : m_Db.FindDefinitions(version, node.Name)) {
		if (d.Path == node.Path && d.Line == node.Line)
			endLine = d.EndLine;
	}
	auto lines = FileLines(node.Path);
	if (node.Line >= lines.size())
		return callees;
	std::string body;
	for (auto i = node.Line; i <= std::min<uint32_t>(endLine, static_cast<uint32_t>(lines.size() - 1)); i++) {
		body += lines[i];
		body += '\n';
	}
	auto const definition = body;   // the whole function, its parameters' declarations included
	auto brace = body.find('{');
	size_t bodyStart = 0;
	if (node.Kind != SymbolKind::Macro) {
		if (brace == std::string::npos)
			return callees;
		bodyStart = brace;
	}
	else {
		bodyStart = body.find(')') == std::string::npos ? 0 : body.find(')') + 1;   // a macro's parameters aren't calls
	}
	body.erase(0, bodyStart);

	LookupContext context{ {}, node.Path, LookupHint::None, m_PreferredArch };
	for (auto const& name : ::FindCallees(body)) {
		if (callees.size() >= 300)
			break;
		// a parameter or a local (a function pointer): not the function of that name
		if (node.Kind != SymbolKind::Macro && (FindDeclaration(definition, name, definition.size()) ||
			definition.find("(*" + name + ")") != std::string::npos))
			continue;
		context.Word = name;
		auto ranked = RankDefinitions(m_Db.FindDefinitions(version, name), context);
		auto it = std::ranges::find_if(ranked, [](auto const& r) { return r.Location.Kind == SymbolKind::Function || r.Location.Kind == SymbolKind::Macro; });
		if (it == ranked.end())
			it = std::ranges::find_if(ranked, [](auto const& r) { return r.Location.Kind == SymbolKind::Declaration; });
		if (it == ranked.end())
			continue;   // a function pointer, a local: not something to go to
		auto const& d = it->Location;
		callees.push_back({ d.Name, d.Kind, d.Path, d.Line, d.Column });
	}

	// calls through function pointers: f->f_op->open(...) is a call through struct file_operations' open, whose
	// functions the node lists when it's expanded
	std::unordered_set<std::string> seen;
	for (auto const& call : FindMemberCalls(body)) {
		if (callees.size() >= 300)
			break;
		auto const& root = call.Chain.front();
		// the root's type when this function's text tells (a cast, a parameter or local; a call's arguments'), then the
		// resolver's: the member's definition, its struct the one it's in
		auto offset = bodyStart + call.Offset;
		std::optional<TypeName> type = call.CastType;
		MemberResolver::Locals locals;
		auto localType = [&](std::string const& name) -> std::optional<TypeName> {
			if (auto declaration = FindDeclaration(definition, name, offset))
				return TypeFromDeclaration(DeclarationPrefix(definition, *declaration));
			return std::nullopt;
		};
		if (!type && call.RootIsCall) {
			for (auto const& argument : SplitArguments(call.RootArguments))
				if (!argument.empty() && IsIdentStart(argument[0]) && std::ranges::all_of(argument, IsIdentChar))
					if (auto t = localType(argument))
						locals.emplace_back(argument, *t);
		}
		else if (!type)
			type = localType(root);
		auto resolver = Resolver();
		auto member = resolver ? resolver->ResolveChain(call.Chain, type, call.RootIsCall && !type, call.RootArguments, locals) : std::nullopt;
		if (!member || member->Scope.empty())
			continue;
		auto const& structName = member->Scope;
		if (!seen.insert(structName + "." + call.Chain.back()).second)
			continue;
		auto line = node.Line + static_cast<uint32_t>(std::count(definition.begin(), definition.begin() + offset, '\n'));
		CCallTreeView::Node pointer{ call.Chain.back(), SymbolKind::Variable, node.Path, line, 0, true, line, 0, 1, false, false };
		pointer.Pointer = true;
		pointer.Struct = structName;
		pointer.Member = call.Chain.back();
		pointer.MemberPath = member->Path;
		pointer.MemberLine = member->Line;
		callees.push_back(std::move(pointer));
	}
	return callees;
}

bool CMainFrame::LoadConfig(std::wstring const& path) {
	m_Resolver.reset();     // its layouts count the #if's per the .config
	auto config = KernelConfig::Load(std::filesystem::path(path));
	if (!config)
		return false;
	auto count = config->Values.size();
	m_Config = std::move(*config);
	m_ConfigPath = path;
	m_ConfigLocation = m_LastLocation;
	ForEachPage([&](CSourceView* view, CDiffPage*) {
		if (view)
			ApplyConfig(view);
		});
	SetStatusText(StatusMessage, std::format(L"{}: {} options; code it leaves out is dimmed", path, count).c_str());
	return true;
}

void CMainFrame::ApplyConfig(CSourceView* view) const {
	view->SetConfig(m_Config ? &*m_Config : nullptr);
}

//
// The session: the tabs open when the app closed, reopened for the same tree
//

void CMainFrame::SaveSession() {
	m_Session.clear();
	m_SessionLocation = m_LastLocation;
	m_SessionActive = m_Tabs.GetActivePage();
	int group = 0;
	for (auto tabs : { &m_Tabs, &m_SideTabs }) {
		for (int i = 0; i < tabs->GetPageCount(); i++) {
			auto data = tabs->GetPageData(i);
			if (!IsViewData(data))
				continue;
			auto view = static_cast<CSourceView*>(data);
			if (CSourceView::IsVirtualPath(view->Path()))
				continue;   // a macro's expansion isn't a file to reopen
			auto [line, first] = view->IsLoaded() ? std::pair{ view->CurrentLine(), view->FirstVisibleLine() } : view->DeferredPosition();
			m_Session += std::format(L"{}\t{}\t{}\t{}\n", ToWide(view->Path()), line, first, group);
		}
		group++;
	}
}

CSourceView* CMainFrame::AddDeferredTab(std::string const& path, int line, int firstVisible) {
	if (!m_Source || FindTab(path) >= 0)
		return nullptr;
	auto view = new CSourceView(this, path);
	view->SetDeferred(line, firstVisible);   // before Create: no editor window until it's shown
	view->Create(Tabs(), rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
	Tabs().AddPage(view->m_hWnd, FileName(path).c_str(), TabImageFor(path), view);
	return view;
}

void CMainFrame::EnsureLoaded(CSourceView* view) {
	if (!view || view->IsLoaded() || !m_Source)
		return;
	auto [line, first] = view->DeferredPosition();
	auto text = m_Source->ReadFile(view->Path());
	if (!text)
		SetStatusText(StatusMessage, std::format(L"Cannot read {}", ToWide(view->Path())).c_str());
	view->SetText(text.value_or(std::string()));
	ApplyConfig(view);
	ApplyBookmarks(view);
	view->SetResultLines(m_TreeDiff ? std::vector<uint32_t>() : m_Results.LinesOf(view->Path()));
	view->RestorePosition(line, first);
	UpdateOutline();
}

void CMainFrame::RestoreSession() {
	if (m_Session.empty() || m_SessionLocation != m_LastLocation)
		return;
	std::wistringstream lines(m_Session);
	std::wstring entry;
	int opened = 0;
	while (std::getline(lines, entry)) {
		// path, line, first visible line, and (since the split editor) the group
		std::vector<std::wstring> fields;
		for (size_t start = 0;;) {
			auto tab = entry.find(L'\t', start);
			fields.push_back(entry.substr(start, tab == std::wstring::npos ? std::wstring::npos : tab - start));
			if (tab == std::wstring::npos)
				break;
			start = tab + 1;
		}
		if (fields.size() < 3)
			continue;
		bool side = fields.size() > 3 && fields[3] == L"1";
		if (side && !SideVisible())
			ShowSide(true);
		SetGroup(side ? 1 : 0);
		// the tabs made without their text: each is read when it's first shown
		m_Restoring = true;
		if (AddDeferredTab(ToUtf8(fields[0]), _wtoi(fields[1].c_str()), _wtoi(fields[2].c_str())))
			opened++;
		m_Restoring = false;
	}
	SetGroup(0);
	if (m_SessionActive >= 0 && m_SessionActive < m_Tabs.GetPageCount())
		m_Tabs.SetActivePage(m_SessionActive);
	// the groups' shown tabs, read now
	for (auto tabs : { &m_Tabs, &m_SideTabs }) {
		auto page = tabs->IsWindow() ? tabs->GetActivePage() : -1;
		if (page >= 0 && IsViewData(tabs->GetPageData(page)))
			EnsureLoaded(static_cast<CSourceView*>(tabs->GetPageData(page)));
	}
	if (auto view = ActiveView())
		view->SetFocus();
}

LRESULT CMainFrame::OnLoadConfig(WORD, WORD, HWND, BOOL&) {
	CShellFileOpenDialog dlg(nullptr, FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
	dlg.GetPtr()->SetTitle(L"Load a kernel .config (a configured build's, or a full defconfig)");
	COMDLG_FILTERSPEC filters[] = { { L"Kernel configuration", L".config;*config*" }, { L"All files", L"*.*" } };
	dlg.GetPtr()->SetFileTypes(_countof(filters), filters);
	if (m_Source && !m_Source->IsVersioned()) {
		CComPtr<IShellItem> folder;
		if (SUCCEEDED(::SHCreateItemFromParsingName(ToWide(m_Source->Location()).c_str(), nullptr, IID_PPV_ARGS(&folder))))
			dlg.GetPtr()->SetFolder(folder);
	}
	WTLHelper::SuspendHook();
	auto ok = dlg.DoModal(m_hWnd) == IDOK;
	WTLHelper::ResumeHook();
	if (!ok)
		return 0;
	CString path;
	dlg.GetFilePath(path);
	if (!LoadConfig(path.GetString()))
		AtlMessageBox(m_hWnd, L"No CONFIG_ options in that file.", IDR_MAINFRAME, MB_ICONWARNING);
	else
		SaveSettings();
	return 0;
}

LRESULT CMainFrame::OnClearConfig(WORD, WORD, HWND, BOOL&) {
	m_Resolver.reset();
	m_ConfigPath.clear();
	m_Config.reset();
	ForEachPage([&](CSourceView* view, CDiffPage*) {
		if (view)
			ApplyConfig(view);
		});
	SaveSettings();
	return 0;
}

LRESULT CMainFrame::OnToggleDarkMode(WORD, WORD, HWND, BOOL&) {
	WTLHelper::SwitchToMode(WTLHelper::IsDarkMode() ? DarkModeKind::Light : DarkModeKind::Dark, m_hWnd);
	SaveSettings();
	return 0;
}

LRESULT CMainFrame::OnViewStatusBar(WORD, WORD, HWND, BOOL&) {
	::ShowWindow(m_hWndStatusBar, ::IsWindowVisible(m_hWndStatusBar) ? SW_HIDE : SW_SHOWNOACTIVATE);
	UpdateLayout();
	return 0;
}

LRESULT CMainFrame::OnAbout(WORD, WORD, HWND, BOOL&) {
	CAboutDlg dlg;
	dlg.DoModal();
	return 0;
}

LRESULT CMainFrame::OnExit(WORD, WORD, HWND, BOOL&) {
	PostMessage(WM_CLOSE);
	return 0;
}

//
// Searches: references and find in files, in the results pane
//

std::vector<SourceFile> const& CMainFrame::AllFiles() {
	if (!m_Source) {
		m_AllFiles.clear();
		m_AllFileNames.clear();
		return m_AllFiles;
	}
	if (!m_HaveAllFiles || m_AllFilesVersion != m_Source->Version()) {
		CWaitCursor wait;
		m_AllFiles = m_Source->EnumerateFiles();
		std::ranges::sort(m_AllFiles, {}, &SourceFile::Path);
		m_AllFileNames.clear();
		m_AllFileNames.reserve(m_AllFiles.size());
		for (auto const& file : m_AllFiles)
			m_AllFileNames.push_back(ToWide(file.Path));
		m_AllFilesVersion = m_Source->Version();
		m_HaveAllFiles = true;
		if (m_FilesProvider)
			m_Palette.Palette().SetProviderItemCount(m_FilesProvider, m_AllFileNames.size());
	}
	return m_AllFiles;
}

void CMainFrame::ShowResults(bool show) {
	if (show && !m_ResultsPlaced) {
		// the first time: a third of the height
		CRect rc;
		m_EditorSplitter.GetClientRect(&rc);
		m_EditorSplitter.SetSplitterPos(rc.Height() * 2 / 3);
		m_ResultsPlaced = true;
	}
	m_EditorSplitter.SetSinglePaneMode(show ? SPLIT_PANE_NONE : SPLIT_PANE_TOP);
}

void CMainFrame::StartSearch(std::wstring title, std::vector<SourceFile> files, SearchOptions const& options,
	CResultsView::Classifier classify, std::vector<std::pair<std::vector<SourceFile>, SearchOptions>> passes) {
	StopSearch();
	auto generation = ++m_SearchGeneration;
	ShowResults(true);
	m_BottomPane.ShowPage(0);
	m_TreeDiff.reset();
	m_Results.Begin(std::move(title), std::move(classify));

	// a reader per thread, made here: the provider isn't thread safe
	auto threads = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
	std::vector<std::unique_ptr<IContentReader>> readers;
	std::vector<std::vector<std::unique_ptr<IContentReader>>> passReaders(passes.size());
	for (unsigned i = 0; i < threads; i++) {
		readers.push_back(m_Source->CreateReader());
		for (auto& set : passReaders)
			set.push_back(m_Source->CreateReader());
	}

	m_Searching = true;
	SetStatusText(StatusMessage, L"Searching...");
	m_SearchThread = std::jthread([hWnd = m_hWnd, generation, readers = std::move(readers), files = std::move(files), options,
		passReaders = std::move(passReaders), passes = std::move(passes)](std::stop_token stop) mutable {
		::SetThreadDescription(::GetCurrentThread(), L"Search");
		auto onHits = [&](std::vector<SearchHit>&& hits) {
			::PostMessage(hWnd, WM_SEARCH_HITS, generation, reinterpret_cast<LPARAM>(new std::vector<SearchHit>(std::move(hits))));
		};
		auto onProgress = [&](size_t done, size_t total) {
			::PostMessage(hWnd, WM_SEARCH_PROGRESS, generation, static_cast<LPARAM>(total ? done * 1000 / total : 1000));
		};
		auto stats = TextSearch::Run(std::move(readers), files, options, stop, onHits, onProgress);
		for (size_t pass = 0; pass < passes.size() && !stop.stop_requested() && stats.Error.empty(); pass++) {
			// other files with other options (documents as prose, a CONFIG_ option's Kconfig uses), counted together
			auto more = TextSearch::Run(std::move(passReaders[pass]), passes[pass].first, passes[pass].second, stop, onHits, onProgress);
			stats.Files += more.Files;
			stats.Searched += more.Searched;
			stats.Hits += more.Hits;
			stats.Truncated = stats.Truncated || more.Truncated;
			stats.Seconds += more.Seconds;
		}
		::PostMessage(hWnd, WM_SEARCH_DONE, generation, reinterpret_cast<LPARAM>(new SearchStats(std::move(stats))));
		});
}

void CMainFrame::StopSearch() {
	if (m_SearchThread.joinable()) {
		m_SearchThread.request_stop();
		m_SearchThread.join();
		m_SearchThread = {};
	}
	// what the stopped search posted
	MSG msg;
	while (::PeekMessage(&msg, m_hWnd, WM_SEARCH_HITS, WM_SEARCH_HITS, PM_REMOVE))
		delete reinterpret_cast<std::vector<SearchHit>*>(msg.lParam);
	while (::PeekMessage(&msg, m_hWnd, WM_SEARCH_DONE, WM_SEARCH_DONE, PM_REMOVE))
		delete reinterpret_cast<SearchStats*>(msg.lParam);
	if (m_Searching) {
		m_Searching = false;
		m_Results.SetStatus(std::format(L"Stopped: {} found", m_Results.Count()));
		m_Results.Finish();
	}
}

LRESULT CMainFrame::OnSearchHits(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<std::vector<SearchHit>> hits(reinterpret_cast<std::vector<SearchHit>*>(lParam));
	if (generation == m_SearchGeneration && m_Searching)
		m_Results.Add(std::move(*hits));
	return 0;
}

LRESULT CMainFrame::OnSearchProgress(UINT, WPARAM generation, LPARAM permille, BOOL&) {
	if (generation == m_SearchGeneration && m_Searching)
		m_Results.SetStatus(std::format(L"Searching: {}%, {} found", permille / 10, m_Results.Count()));
	return 0;
}

LRESULT CMainFrame::OnSearchDone(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<SearchStats> stats(reinterpret_cast<SearchStats*>(lParam));
	if (generation != m_SearchGeneration || !m_Searching)
		return 0;
	if (m_SearchThread.joinable())
		m_SearchThread.join();
	m_SearchThread = {};
	m_Searching = false;
	m_Results.Finish();

	std::wstring status;
	if (!stats->Error.empty())
		status = ToWide(stats->Error);
	else {
		status = std::format(L"{} in {} of {} files, {:.2f} s{}", stats->Hits, stats->Searched, stats->Files, stats->Seconds,
			stats->Truncated ? L" (stopped at the limit)" : L"");
	}
	m_Results.SetStatus(status);
	SetStatusText(StatusMessage, status.c_str());
	return 0;
}

LRESULT CMainFrame::OnSearchCancel(WORD, WORD, HWND, BOOL&) {
	StopSearch();
	return 0;
}

std::optional<DefinitionLocation> CMainFrame::MemberAtCaret(CSourceView* view, std::string const& word, LookupHint hint) {
	if (!m_Db.IsOpen() || !m_Db.IsVersionIndexed(m_Source->Version()) || view->Language() != SourceLanguage::C)
		return std::nullopt;
	if (hint == LookupHint::Member) {
		if (auto access = view->MemberAccessAtCaret())
			return ResolveMember(view, *access);
		return std::nullopt;
	}
	// the member's declaration in its struct
	auto line = static_cast<uint32_t>(view->CurrentLine());
	for (auto const& d : view->Definitions()) {
		if (d.Kind == SymbolKind::Member && d.Name == word && d.Line == line)
			return DefinitionLocation{ view->Path(), d.Name, d.Kind, d.Line, d.Column, d.EndLine, d.Scope };
	}
	return std::nullopt;
}

void CMainFrame::FindMemberReferences(DefinitionLocation const& target) {
	StopSearch();
	auto generation = ++m_SearchGeneration;
	ShowResults(true);
	m_BottomPane.ShowPage(0);
	auto const& member = target.Name;
	auto owner = target.Scope.empty() ? std::wstring() : ToWide(target.Scope) + L".";
	// the hits' kinds, filled by the search before it sends them
	auto classes = std::make_shared<std::unordered_map<std::string, CResultsView::Class>>();
	m_TreeDiff.reset();
	m_Results.Begin(std::format(L"References to {}{}", owner, ToWide(member)), [classes](SearchHit const& hit) {
		auto it = classes->find(std::format("{}:{}:{}", hit.Path, hit.Line, hit.Column));
		return it == classes->end() ? CResultsView::Class{} : it->second;
		});

	std::vector<SourceFile> files;
	for (auto const& file : m_Db.FindReferenceFiles(m_Source->Version(), member))
		if (LanguageFromPath(file.Path) == SourceLanguage::C)
			files.push_back(file);
	SearchHit definition{ target.Path, target.Line, target.Column, static_cast<uint32_t>(member.size()) };
	if (auto lines = FileLines(target.Path); target.Line < lines.size())
		definition.Text = std::string(lines[target.Line].substr(0, 512));

	auto threads = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
	std::vector<std::unique_ptr<IContentReader>> readers;
	for (unsigned i = 0; i < threads; i++)
		readers.push_back(m_Source->CreateReader());
	m_Searching = true;
	SetStatusText(StatusMessage, L"Searching...");
	m_SearchThread = std::jthread([hWnd = m_hWnd, generation, readers = std::move(readers), files = std::move(files), target,
		definition = std::move(definition), classes, resolve = MemberUseResolver()](std::stop_token stop) mutable {
		::SetThreadDescription(::GetCurrentThread(), L"Member references");
		auto start = std::chrono::steady_clock::now();
		auto uses = FindMemberUses(std::move(readers), files, target.Name, stop);
		std::erase_if(uses, [&](MemberUse const& use) { return use.Path == target.Path && use.Line == target.Line; });
		resolve(uses, stop);
		if (stop.stop_requested())
			return;
		std::vector<SearchHit> hits;
		auto add = [&](SearchHit hit, CResultsView::Class info) {
			(*classes)[std::format("{}:{}:{}", hit.Path, hit.Line, hit.Column)] = std::move(info);
			hits.push_back(std::move(hit));
		};
		add(definition, { L"member", 0 });
		for (auto const& use : uses) {
			if (use.Target && (use.Target->Path != target.Path || use.Target->Line != target.Line))
				continue;   // another struct's member of that name
			static constexpr PCWSTR kinds[] = { L"", L"call", L"store", L"initializer" };
			auto info = use.Target ? CResultsView::Class{ kinds[static_cast<int>(use.Kind)], 1 } : CResultsView::Class{ L"type not known", 2 };
			add({ use.Path, use.Line, use.Column, static_cast<uint32_t>(target.Name.size()), use.Text }, std::move(info));
		}
		SearchStats stats;
		stats.Files = stats.Searched = files.size();
		stats.Hits = hits.size();
		stats.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		::PostMessage(hWnd, WM_SEARCH_HITS, generation, reinterpret_cast<LPARAM>(new std::vector<SearchHit>(std::move(hits))));
		::PostMessage(hWnd, WM_SEARCH_DONE, generation, reinterpret_cast<LPARAM>(new SearchStats(std::move(stats))));
		});
}

LRESULT CMainFrame::OnFindReferences(WORD, WORD, HWND, BOOL&) {
	auto view = ActiveView();
	if (!view || !m_Source)
		return 0;
	auto [word, hint] = view->WordAtCaret();
	if (word.empty() || !IsIdentStart(word[0])) {
		::MessageBeep(MB_ICONWARNING);
		return 0;
	}

	// a parameter or local: its uses in its function (not every file's data, i or ret)
	if (auto local = view->LocalUsesAtCaret()) {
		StopSearch();
		ShowResults(true);
		m_BottomPane.ShowPage(0);
		m_TreeDiff.reset();
		auto declaration = local->DeclarationLine;
		m_Results.Begin(std::format(L"References to {} {} in {}()", local->Parameter ? L"parameter" : L"local", ToWide(local->Word),
			ToWide(local->Function)), [declaration](SearchHit const& hit) {
				return hit.Line == declaration ? CResultsView::Class{ L"declaration", 0 } : CResultsView::Class{ L"", 1 };
			});
		auto count = local->Hits.size();
		m_Results.Add(std::move(local->Hits));
		m_Results.Finish();
		auto status = std::format(L"{} in {}()", count, ToWide(local->Function));
		m_Results.SetStatus(status);
		SetStatusText(StatusMessage, status.c_str());
		return 0;
	}

	// a struct's member (p->member, or its declaration): the uses of that struct's member only
	if (auto member = MemberAtCaret(view, word, hint)) {
		FindMemberReferences(*member);
		return 0;
	}

	auto const& version = m_Source->Version();
	std::vector<SourceFile> files;
	std::wstring title = std::format(L"References to {}", ToWide(word));
	if (m_Db.IsOpen() && m_Db.IsVersionIndexed(version)) {
		files = m_Db.FindReferenceFiles(version, word);
	}
	else {
		// not indexed yet: every C and assembly file is searched
		for (auto const& file : AllFiles()) {
			auto language = LanguageFromPath(file.Path);
			if (language == SourceLanguage::C || language == SourceLanguage::Asm)
				files.push_back(file);
		}
		title += L" (searching every source file: the index isn't ready)";
	}

	// the definitions found by the index are marked, and listed first: those Go to Definition would offer here
	// (no struct members named the same, unless the word follows -> or .)
	std::unordered_map<std::string, CResultsView::Class> kinds;
	if (m_Db.IsOpen()) {
		LookupContext context{ word, view->Path(), hint, m_PreferredArch };
		int rank = 0;
		for (auto const& ranked : RankDefinitions(m_Db.FindDefinitions(version, word), context)) {
			auto const& d = ranked.Location;
			kinds.emplace(std::format("{}:{}", d.Path, d.Line), CResultsView::Class{ ToWide(SymbolKindName(d.Kind)), rank++ });
		}
	}

	SearchOptions options;
	options.Pattern = word;
	options.MatchCase = true;
	options.WholeWord = true;
	options.CodeOnly = true;

	std::vector<std::pair<std::vector<SourceFile>, SearchOptions>> passes;

	// the documents that mention it: prose, where apostrophes aren't C's quotes (no code-only blanking)
	auto documents = std::ranges::partition(files, [](SourceFile const& f) { return LanguageFromPath(f.Path) != SourceLanguage::Rst; });
	if (!documents.empty()) {
		auto prose = options;
		prose.CodeOnly = false;
		passes.emplace_back(std::vector<SourceFile>(documents.begin(), documents.end()), prose);
		files.erase(documents.begin(), documents.end());
	}

	// CONFIG_FOO: Kconfig files say FOO (depends on FOO, select FOO, if FOO, config FOO): those the index says name
	// it, else every one
	if (word.starts_with("CONFIG_") && word.size() > 7) {
		std::vector<SourceFile> kconfigFiles;
		bool indexed = m_Db.IsOpen() && m_Db.IsVersionIndexed(m_Source->Version());
		for (auto const& file : indexed ? m_Db.FindReferenceFiles(m_Source->Version(), word.substr(7)) : AllFiles())
			if (LanguageFromPath(file.Path) == SourceLanguage::Kconfig)
				kconfigFiles.push_back(file);
		auto kconfigOptions = options;
		kconfigOptions.Pattern = word.substr(7);
		kconfigOptions.CodeOnly = false;    // help texts mention options too
		passes.emplace_back(std::move(kconfigFiles), std::move(kconfigOptions));
	}
	StartSearch(std::move(title), std::move(files), options, [kinds = std::move(kinds)](SearchHit const& hit) {
		auto it = kinds.find(std::format("{}:{}", hit.Path, hit.Line));
		return it == kinds.end() ? CResultsView::Class{} : it->second;
		}, std::move(passes));
	return 0;
}

LRESULT CMainFrame::OnFindInFiles(WORD, WORD, HWND, BOOL&) {
	if (!m_Source)
		return 0;
	CFindInFilesDlg dlg;
	dlg.Options = m_FindOptions;
	dlg.Files = m_FindFiles;
	dlg.TextHistory = m_FindTextHistory;
	dlg.FilesHistory = m_FindFilesHistory;
	if (auto view = ActiveView()) {
		auto selected = view->SelectedText();
		dlg.Options.Pattern = !selected.empty() ? selected : view->WordAtCaret().first;
	}
	if (dlg.Options.Pattern.empty() && !m_FindTextHistory.empty())
		dlg.Options.Pattern = ToUtf8(m_FindTextHistory.front());
	if (dlg.DoModal(m_hWnd) != IDOK)
		return 0;

	m_FindOptions = dlg.Options;
	m_FindFiles = dlg.Files;
	m_FindTextHistory = std::move(dlg.TextHistory);
	m_FindFilesHistory = std::move(dlg.FilesHistory);
	SaveSettings();

	auto filter = ToUtf8(m_FindFiles);
	std::vector<SourceFile> files;
	for (auto const& file : AllFiles())
		if (MatchesFileFilter(file.Path, filter))
			files.push_back(file);
	auto title = std::format(L"\"{}\"", ToWide(m_FindOptions.Pattern));
	if (!m_FindFiles.empty())
		title += std::format(L" in {}", m_FindFiles);
	StartSearch(std::move(title), std::move(files), m_FindOptions);
	return 0;
}

LRESULT CMainFrame::OnNextResult(WORD, WORD id, HWND, BOOL&) {
	ShowResults(true);
	if (!m_Results.Step(id == ID_SEARCH_NEXT_RESULT ? 1 : -1))
		::MessageBeep(MB_OK);
	return 0;
}

LRESULT CMainFrame::OnViewResults(WORD, WORD, HWND, BOOL&) {
	ShowResults(m_EditorSplitter.GetSinglePaneMode() != SPLIT_PANE_NONE);
	return 0;
}

//
// Quick open: WTLHelper's command palette over the commands (no prefix), the files ('/'), the symbols ('#'), the
// current file's symbols ('@') and a line (':')
//

void CMainFrame::CreatePalette() {
	m_Palette.Create(m_hWnd, IDC_PALETTE);
	m_Palette.SetWidth(760);
	m_Palette.SetMaxRows(16);
	auto& palette = m_Palette.Palette();
	palette.SetPlaceholder(L"Type a command, or / for files, # for symbols, @ for this file's symbols, : for a line");
	if (!m_PaletteRecent.empty())
		palette.SetRecent(m_PaletteRecent.c_str());

	CMDPPROVIDER p;
	p.pvContext = this;
	p.pszPrefix = L"/";
	p.pszName = L"Go to File";
	p.pszPlaceholder = L"Type part of a file's path";
	p.pfnGetItem = GetFileItem;
	m_FilesProvider = palette.AddProvider(&p);

	p.pszPrefix = L"#";
	p.pszName = L"Go to Symbol";
	p.pszPlaceholder = L"Type the start of a function, struct, macro... name";
	p.pfnGetItem = GetSymbolItem;
	p.flags = CMDPPF_NOFILTER;
	m_SymbolsProvider = palette.AddProvider(&p);

	p.pszPrefix = L"@";
	p.pszName = L"Go to Symbol in File";
	p.pszPlaceholder = L"No symbols in this file";
	p.pfnGetItem = GetFileSymbolItem;
	p.flags = 0;
	m_FileSymbolsProvider = palette.AddProvider(&p);

	p.pszPrefix = L"~";
	p.pszName = L"Compare with Version";
	p.pszPlaceholder = L"Compare with Version needs a git repository (History menu)";
	p.pfnGetItem = GetVersionItem;
	p.flags = 0;
	m_VersionsProvider = palette.AddProvider(&p);

	p.pszPrefix = L":";
	p.pszName = L"Go to Line";
	p.pszPlaceholder = L"Type a line number";
	p.pfnGetItem = GetLineItem;
	p.flags = CMDPPF_NOFILTER;
	m_LineProvider = palette.AddProvider(&p);
	SetPaletteIcons();
}

void CMainFrame::ShowPalette(PCWSTR prefix) {
	if (!m_Palette.IsWindow())
		return;
	if (m_PaletteStale)
		BuildPaletteCommands();     // the menus' commands, read as the palette opens
	auto& palette = m_Palette.Palette();
	if (m_Source && *prefix == L'/')
		AllFiles();   // sets the count
	// this file's symbols, as it is now
	m_FileSymbolItems.clear();
	if (auto view = ActiveView(); view && m_Db.IsOpen() && m_Source) {
		for (auto const& d : m_Db.FileDefinitions(m_Source->Version(), view->Path())) {
			if (d.Kind == SymbolKind::Declaration)
				continue;
			auto category = ToWide(SymbolKindName(d.Kind));
			if (!d.Scope.empty())
				category += L" in " + ToWide(d.Scope);
			m_FileSymbolItems.push_back({ ToWide(d.Name), std::move(category), std::format(L"line {}", d.Line + 1),
				view->Path(), static_cast<int>(d.Line), static_cast<int>(d.Column), static_cast<int>(d.Name.size()) });
		}
	}
	palette.SetProviderItemCount(m_FileSymbolsProvider, m_FileSymbolItems.size());
	m_SymbolItems.clear();
	m_LineItems.clear();
	palette.SetProviderItemCount(m_SymbolsProvider, 0);
	palette.SetProviderItemCount(m_LineProvider, 0);

	UpdatePaletteStates();
	m_Palette.Show(prefix);
	// the caret after the prefix, which typing then follows
	auto length = static_cast<int>(wcslen(prefix));
	::SendMessage(palette.GetSearchBox(), EM_SETSEL, length, length);
}

LRESULT CMainFrame::OnShowPalette(WORD, WORD id, HWND, BOOL&) {
	switch (id) {
		case ID_GO_FILE: ShowPalette(L"/"); break;
		case ID_GO_SYMBOL: ShowPalette(L"#"); break;
		case ID_GO_FILE_SYMBOL: ShowPalette(L"@"); break;
		case ID_GO_LINE: ShowPalette(L":"); break;
		default: ShowPalette(L""); break;
	}
	return 0;
}

void CMainFrame::QuerySymbols(std::wstring const& text, bool substrings) {
	m_SymbolItems.clear();
	if (m_Db.IsOpen() && m_Source && !text.empty()) {
		for (auto const& d : m_Db.SearchSymbols(m_Source->Version(), ToUtf8(text), 300, substrings)) {
			m_SymbolItems.push_back({ ToWide(d.Name), ToWide(SymbolKindName(d.Kind)), std::format(L"{}:{}", ToWide(d.Path), d.Line + 1),
				d.Path, static_cast<int>(d.Line), static_cast<int>(d.Column), static_cast<int>(d.Name.size()) });
		}
	}
	m_Palette.Palette().SetProviderItemCount(m_SymbolsProvider, m_SymbolItems.size());
}

LRESULT CMainFrame::OnPaletteQuery(int, LPNMHDR hdr, BOOL&) {
	auto query = reinterpret_cast<NMCMDPQUERY*>(hdr);
	std::wstring text = query->pszText ? query->pszText : L"";
	while (!text.empty() && text.front() == L' ')
		text.erase(text.begin());
	if (query->provider == m_SymbolsProvider) {
		// names starting with it now (milliseconds); names containing it after a pause in the typing
		KillTimer(TimerSymbolSearch);
		m_SymbolQuery = text;
		QuerySymbols(text, false);
		if (text.size() >= 3 && m_SymbolItems.size() < 300)
			SetTimer(TimerSymbolSearch, 250);
	}
	else if (query->provider == m_LineProvider) {
		m_LineItems.clear();
		auto view = ActiveView();
		int line = 0;
		if (view && !text.empty() && text.size() < 9 && std::ranges::all_of(text, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
			line = _wtoi(text.c_str());
		if (view && line > 0) {
			line = std::min(line, view->LineCount());
			m_LineItems.push_back({ std::format(L"Go to line {}", line), {}, std::format(L"of {}", view->LineCount()),
				view->Path(), line - 1, 0, 0 });
		}
		m_Palette.Palette().SetProviderItemCount(m_LineProvider, m_LineItems.size());
	}
	return 0;
}

LRESULT CMainFrame::OnTimer(UINT, WPARAM id, LPARAM, BOOL& bHandled) {
	if (id == TimerStartIndexing) {
		KillTimer(TimerStartIndexing);
		StartIndexing();
		return 0;
	}
	if (id != TimerSymbolSearch) {
		bHandled = FALSE;
		return 0;
	}
	KillTimer(TimerSymbolSearch);
	if (m_Palette.IsOpen() && m_Palette.Palette().GetActiveProvider() == m_SymbolsProvider) {
		CWaitCursor wait;
		QuerySymbols(m_SymbolQuery, true);
	}
	return 0;
}

LRESULT CMainFrame::OnPaletteExecute(int, LPNMHDR hdr, BOOL&) {
	auto item = reinterpret_cast<NMCMDPITEM*>(hdr);
	if (item->provider == 0)
		return 0;   // a command: WM_COMMAND follows
	if (item->provider == m_VersionsProvider) {
		if (item->index < m_VersionItems.size() && m_Source) {
			if (m_CompareTree)
				StartTreeDiff(ToUtf8(m_VersionItems[item->index]));
			else
				OpenDiff(m_CompareFile, ToUtf8(m_VersionItems[item->index]), m_Source->Version());
		}
		return 1;
	}
	if (item->provider == m_FilesProvider) {
		if (item->index < m_AllFiles.size()) {
			ToSideIfCtrl();
			PushHistory();
			if (auto view = OpenFile(m_AllFiles[item->index].Path))
				view->SetFocus();
		}
		return 1;
	}
	std::vector<PaletteItem> const* items = item->provider == m_SymbolsProvider ? &m_SymbolItems :
		item->provider == m_FileSymbolsProvider ? &m_FileSymbolItems : item->provider == m_LineProvider ? &m_LineItems : nullptr;
	if (items && item->index < items->size()) {
		auto target = (*items)[item->index];   // a copy: navigating may change the lists
		OpenLocation(target.Path, target.Line, target.Column, target.Length);
	}
	return 1;
}

LRESULT CMainFrame::OnPaletteClosed(int, LPNMHDR, BOOL&) {
	KillTimer(TimerSymbolSearch);
	if (auto view = ActiveView())
		view->SetFocus();
	return 0;
}

void CALLBACK CMainFrame::GetFileItem(void* context, NMCMDPGETITEM* item) {
	auto self = static_cast<CMainFrame*>(context);
	if (item->index < self->m_AllFileNames.size())
		item->pszName = self->m_AllFileNames[item->index].c_str();
}

namespace {
	void FillPaletteItem(std::vector<CMainFrame::PaletteItem> const& items, NMCMDPGETITEM* item) {
		if (item->index >= items.size())
			return;
		auto const& source = items[item->index];
		item->pszName = source.Name.c_str();
		item->pszCategory = source.Category.empty() ? nullptr : source.Category.c_str();
		item->pszShortcut = source.Detail.empty() ? nullptr : source.Detail.c_str();
	}
}

void CALLBACK CMainFrame::GetSymbolItem(void* context, NMCMDPGETITEM* item) {
	FillPaletteItem(static_cast<CMainFrame*>(context)->m_SymbolItems, item);
}

void CALLBACK CMainFrame::GetFileSymbolItem(void* context, NMCMDPGETITEM* item) {
	FillPaletteItem(static_cast<CMainFrame*>(context)->m_FileSymbolItems, item);
}

void CALLBACK CMainFrame::GetLineItem(void* context, NMCMDPGETITEM* item) {
	FillPaletteItem(static_cast<CMainFrame*>(context)->m_LineItems, item);
}

//
// Settings (HKCU\Software\KernelBrowser)
//

void CMainFrame::LoadSettings() {
	CRegKey key;
	if (key.Open(HKEY_CURRENT_USER, SettingsKey, KEY_READ) != ERROR_SUCCESS)
		return;
	auto read = [&](PCWSTR name) {
		WCHAR value[1024];
		ULONG chars = _countof(value);
		return key.QueryStringValue(name, value, &chars) == ERROR_SUCCESS ? std::wstring(value) : std::wstring();
	};
	m_LastLocation = read(L"Location");
	m_LastVersion = ToUtf8(read(L"Version"));
	if (auto arch = read(L"Architecture"); !arch.empty())
		m_PreferredArch = ToUtf8(arch);
	m_PaletteRecent = read(L"PaletteRecent");
	m_ConfigPath = read(L"ConfigFile");
	m_UIFontFace = read(L"UIFontFace");
	if (DWORD tabs = 0; key.QueryDWORDValue(L"TabWidth", tabs) == ERROR_SUCCESS)
		CSourceView::SetTabWidth(static_cast<int>(tabs));
	{
		DWORD size = 0;
		if (key.QueryDWORDValue(L"UIFontSize", size) == ERROR_SUCCESS)
			m_UIFontSize = static_cast<int>(size);
		auto codeFace = read(L"CodeFontFace");
		DWORD codeSize = 0;
		if (!codeFace.empty() && key.QueryDWORDValue(L"CodeFontSize", codeSize) == ERROR_SUCCESS)
			CSourceView::SetCodeFont(ToUtf8(codeFace), static_cast<int>(codeSize));
	}
	m_ConfigLocation = read(L"ConfigLocation");
	m_SessionLocation = read(L"SessionLocation");
	{
		ULONG chars = 0;
		if (key.QueryStringValue(L"Session", nullptr, &chars) == ERROR_SUCCESS && chars > 1) {
			m_Session.resize(chars);
			if (key.QueryStringValue(L"Session", m_Session.data(), &chars) == ERROR_SUCCESS)
				m_Session.resize(wcslen(m_Session.c_str()));
			else
				m_Session.clear();
		}
		DWORD active = 0;
		if (key.QueryDWORDValue(L"SessionActive", active) == ERROR_SUCCESS)
			m_SessionActive = static_cast<int>(active);
	}
	m_FindFiles = read(L"FindFiles");
	DWORD options = 0;
	if (key.QueryDWORDValue(L"FindOptions", options) == ERROR_SUCCESS) {
		m_FindOptions.MatchCase = (options & 1) != 0;
		m_FindOptions.WholeWord = (options & 2) != 0;
		m_FindOptions.Regex = (options & 4) != 0;
		m_FindOptions.CodeOnly = (options & 8) != 0;
	}
	auto readList = [&](PCWSTR name) {
		std::vector<std::wstring> list;
		ULONG chars = 0;
		if (key.QueryMultiStringValue(name, nullptr, &chars) != ERROR_SUCCESS || chars == 0)
			return list;
		std::wstring buffer(chars, L'\0');
		if (key.QueryMultiStringValue(name, buffer.data(), &chars) != ERROR_SUCCESS)
			return list;
		for (auto p = buffer.c_str(); *p; p += wcslen(p) + 1)
			list.emplace_back(p);
		return list;
	};
	m_FindTextHistory = readList(L"FindTextHistory");
	m_FindFilesHistory = readList(L"FindFilesHistory");
	m_Recent = readList(L"RecentLocations");
}

void CMainFrame::SaveSettings() const {
	CRegKey key;
	if (key.Create(HKEY_CURRENT_USER, SettingsKey) != ERROR_SUCCESS)
		return;
	key.SetStringValue(L"Location", m_LastLocation.c_str());
	key.SetStringValue(L"Version", ToWide(m_LastVersion).c_str());
	key.SetStringValue(L"Architecture", ToWide(m_PreferredArch).c_str());
	key.SetDWORDValue(L"DarkMode", WTLHelper::IsDarkMode() ? 1 : 0);
	key.SetStringValue(L"PaletteRecent", m_PaletteRecent.c_str());
	key.SetStringValue(L"ConfigFile", m_ConfigPath.c_str());
	key.SetStringValue(L"UIFontFace", m_UIFontFace.c_str());
	key.SetDWORDValue(L"TabWidth", static_cast<DWORD>(CSourceView::TabWidth()));
	key.SetDWORDValue(L"UIFontSize", static_cast<DWORD>(m_UIFontSize));
	key.SetStringValue(L"CodeFontFace", ToWide(CSourceView::CodeFontFace()).c_str());
	key.SetDWORDValue(L"CodeFontSize", static_cast<DWORD>(CSourceView::CodeFontSize()));
	key.SetStringValue(L"ConfigLocation", m_ConfigLocation.c_str());
	key.SetStringValue(L"SessionLocation", m_SessionLocation.c_str());
	key.SetStringValue(L"Session", m_Session.c_str());
	key.SetDWORDValue(L"SessionActive", static_cast<DWORD>(m_SessionActive));
	key.SetStringValue(L"FindFiles", m_FindFiles.c_str());
	key.SetDWORDValue(L"FindOptions", (m_FindOptions.MatchCase ? 1 : 0) | (m_FindOptions.WholeWord ? 2 : 0) |
		(m_FindOptions.Regex ? 4 : 0) | (m_FindOptions.CodeOnly ? 8 : 0));
	auto writeList = [&](PCWSTR name, std::vector<std::wstring> const& list) {
		std::wstring buffer;
		for (auto const& item : list)
			if (!item.empty())
				buffer += item + L'\0';
		buffer += L'\0';
		key.SetMultiStringValue(name, buffer.c_str());
	};
	writeList(L"FindTextHistory", m_FindTextHistory);
	writeList(L"FindFilesHistory", m_FindFilesHistory);
	writeList(L"RecentLocations", m_Recent);
}

//
// Recent repositories
//

void CMainFrame::AddRecent(std::wstring const& location) {
	std::erase_if(m_Recent, [&](std::wstring const& r) { return _wcsicmp(r.c_str(), location.c_str()) == 0; });
	m_Recent.insert(m_Recent.begin(), location);
	if (m_Recent.size() > ID_FILE_RECENT_LAST - ID_FILE_RECENT_FIRST + 1)
		m_Recent.resize(ID_FILE_RECENT_LAST - ID_FILE_RECENT_FIRST + 1);
	UpdateRecentMenu();
	SetPaletteIcons();      // the palette lists them too
	SaveSettings();
}

void CMainFrame::UpdateRecentMenu() {
	// the File menu's submenu that holds the recent items
	CMenuHandle file = CMenuHandle(GetMenu()).GetSubMenu(0);
	CMenuHandle recent;
	for (int i = 0; i < file.GetMenuItemCount() && !recent; i++) {
		CMenuHandle sub = file.GetSubMenu(i);
		for (int j = 0; sub && j < sub.GetMenuItemCount(); j++) {
			auto id = sub.GetMenuItemID(j);
			if (id >= ID_FILE_RECENT_FIRST && id <= ID_FILE_RECENT_CLEAR) {
				recent = sub;
				break;
			}
		}
	}
	if (!recent)
		return;
	while (recent.GetMenuItemCount() > 0)
		recent.DeleteMenu(0, MF_BYPOSITION);
	if (m_Recent.empty()) {
		recent.AppendMenu(MF_STRING | MF_GRAYED, ID_FILE_RECENT_FIRST, L"(none)");
		return;
	}
	for (size_t i = 0; i < m_Recent.size(); i++) {
		std::wstring text;
		for (auto c : m_Recent[i])
			text += c == L'&' ? std::wstring(L"&&") : std::wstring(1, c);
		recent.AppendMenu(MF_STRING, ID_FILE_RECENT_FIRST + static_cast<UINT>(i),
			std::format(L"{}{}  {}", i < 9 ? L"&" : L"", (i + 1) % 10, text).c_str());
	}
	recent.AppendMenu(MF_SEPARATOR);
	recent.AppendMenu(MF_STRING, ID_FILE_RECENT_CLEAR, L"&Clear List");
}

LRESULT CMainFrame::OnOpenRecent(WORD, WORD id, HWND, BOOL&) {
	auto index = static_cast<size_t>(id - ID_FILE_RECENT_FIRST);
	if (index >= m_Recent.size())
		return 0;
	auto location = m_Recent[index];
	std::error_code ec;
	if (!std::filesystem::exists(location, ec)) {
		if (AtlMessageBox(m_hWnd, std::format(L"{} doesn't exist any more. Remove it from the list?", location).c_str(),
			IDR_MAINFRAME, MB_ICONQUESTION | MB_YESNO) == IDYES) {
			m_Recent.erase(m_Recent.begin() + index);
			UpdateRecentMenu();
			SetPaletteIcons();
			SaveSettings();
		}
		return 0;
	}
	if (_wcsicmp(location.c_str(), m_LastLocation.c_str()) == 0 && m_Source)
		return 0;   // already open
	SaveSession();
	if (OpenSourceLocation(location, {}))
		RestoreSession();
	return 0;
}

LRESULT CMainFrame::OnClearRecent(WORD, WORD, HWND, BOOL&) {
	m_Recent.clear();
	if (!m_LastLocation.empty() && m_Source)
		m_Recent.push_back(m_LastLocation);    // the one open stays
	UpdateRecentMenu();
	SetPaletteIcons();
	SaveSettings();
	return 0;
}

//
// Bookmarks
//

namespace {
	constexpr wchar_t BookmarksKey[] = L"Software\\KernelBrowser\\Bookmarks";
}

void CMainFrame::LoadBookmarks() {
	// a value per tree: "path\tline\ttext" strings (the text since bookmarks follow it; "path\tline" before)
	m_Bookmarks.clear();
	CRegKey key;
	if (m_LastLocation.empty() || key.Open(HKEY_CURRENT_USER, BookmarksKey, KEY_READ) != ERROR_SUCCESS)
		return;
	ULONG chars = 0;
	if (key.QueryMultiStringValue(m_LastLocation.c_str(), nullptr, &chars) != ERROR_SUCCESS || chars == 0)
		return;
	std::wstring buffer(chars, L'\0');
	if (key.QueryMultiStringValue(m_LastLocation.c_str(), buffer.data(), &chars) != ERROR_SUCCESS)
		return;
	for (auto p = buffer.c_str(); *p; p += wcslen(p) + 1) {
		std::wstring_view entry(p);
		auto tab = entry.find(L'\t');
		if (tab == std::wstring_view::npos)
			continue;
		auto textTab = entry.find(L'\t', tab + 1);
		auto text = textTab == std::wstring_view::npos ? std::string() : ToUtf8(entry.substr(textTab + 1));
		m_Bookmarks[ToUtf8(entry.substr(0, tab))][static_cast<uint32_t>(_wtoi(p + tab + 1))] = std::move(text);
	}
}

void CMainFrame::SaveBookmarks() const {
	CRegKey key;
	if (m_LastLocation.empty() || key.Create(HKEY_CURRENT_USER, BookmarksKey) != ERROR_SUCCESS)
		return;
	if (m_Bookmarks.empty()) {
		key.DeleteValue(m_LastLocation.c_str());
		return;
	}
	std::wstring buffer;
	for (auto const& [path, lines] : m_Bookmarks)
		for (auto const& [line, text] : lines)
			buffer += std::format(L"{}\t{}\t{}", ToWide(path), line, ToWide(text)) + L'\0';
	buffer += L'\0';
	key.SetMultiStringValue(m_LastLocation.c_str(), buffer.c_str());
}

bool CMainFrame::FollowBookmarks(std::string const& path) {
	auto it = m_Bookmarks.find(path);
	if (it == m_Bookmarks.end())
		return false;
	auto lines = FileLines(path);
	if (lines.empty())
		return false;
	std::map<uint32_t, std::string> followed;
	for (auto& [line, text] : it->second) {
		auto now = FollowLine(lines, line, text);
		if (text.empty())
			text = std::string(TrimLine(lines[now]));     // set before the text was kept: it's this version's
		followed.try_emplace(now, std::move(text));   // two on one line: one
	}
	bool moved = followed != it->second;
	it->second = std::move(followed);
	if (moved)
		SaveBookmarks();
	return moved;
}

void CMainFrame::ApplyBookmarks(CSourceView* view) {
	FollowBookmarks(view->Path());
	std::vector<uint32_t> lines;
	if (auto it = m_Bookmarks.find(view->Path()); it != m_Bookmarks.end())
		for (auto const& [line, text] : it->second)
			lines.push_back(line);
	view->SetBookmarks(lines);
}

LRESULT CMainFrame::OnToggleBookmark(WORD, WORD, HWND, BOOL&) {
	auto view = FileView();
	if (!view)
		return 0;
	auto line = static_cast<uint32_t>(view->CurrentLine());
	auto& lines = m_Bookmarks[view->Path()];
	auto text = FileLines(view->Path());
	bool added = lines.try_emplace(line, line < text.size() ? std::string(TrimLine(text[line])) : std::string()).second;
	if (!added)
		lines.erase(line);
	if (lines.empty())
		m_Bookmarks.erase(view->Path());
	ApplyBookmarks(view);
	SaveBookmarks();
	SetStatusText(StatusMessage, std::format(L"Bookmark {} {}:{}", added ? L"set at" : L"removed from", ToWide(view->Path()), line + 1).c_str());
	return 0;
}

LRESULT CMainFrame::OnNextBookmark(WORD, WORD id, HWND, BOOL&) {
	// every bookmark by path and line (where its text is in this version); the next (or previous) after the caret's,
	// round to the first (or last)
	for (auto const& path : std::views::keys(m_Bookmarks) | std::ranges::to<std::vector>())
		FollowBookmarks(path);
	std::vector<std::pair<std::string, uint32_t>> all;
	for (auto const& [path, lines] : m_Bookmarks)
		for (auto const& [line, text] : lines)
			all.emplace_back(path, line);
	if (all.empty())
		return 0;
	auto view = ActiveView();
	std::pair<std::string, uint32_t> here{ view ? view->Path() : std::string(), view ? static_cast<uint32_t>(view->CurrentLine()) : 0 };
	auto it = all.end();
	if (id == ID_BOOKMARK_NEXT) {
		it = std::ranges::upper_bound(all, here);
		if (it == all.end())
			it = all.begin();
	}
	else {
		it = std::ranges::lower_bound(all, here);
		if (it == all.begin())
			it = all.end();
		--it;
	}
	NavigateTo(it->first, static_cast<int>(it->second), 0, 0);
	SetStatusText(StatusMessage, std::format(L"Bookmark {} of {}: {}:{}", it - all.begin() + 1, all.size(), ToWide(it->first), it->second + 1).c_str());
	return 0;
}

LRESULT CMainFrame::OnListBookmarks(WORD, WORD, HWND, BOOL&) {
	StopSearch();
	ShowResults(true);
	m_BottomPane.ShowPage(0);
	m_TreeDiff.reset();
	m_Results.Begin(L"Bookmarks");
	std::vector<SearchHit> hits;
	for (auto const& path : std::views::keys(m_Bookmarks) | std::ranges::to<std::vector>())
		FollowBookmarks(path);
	for (auto const& [path, lines] : m_Bookmarks) {
		auto text = FileLines(path);
		for (auto const& [line, kept] : lines) {
			SearchHit hit{ path, line, 0, 0 };
			if (line < text.size())
				hit.Text = std::string(text[line].substr(0, 512));
			hits.push_back(std::move(hit));
		}
	}
	auto count = hits.size();
	m_Results.Add(std::move(hits));
	m_Results.Finish();
	m_Results.SetStatus(std::format(L"{} bookmark{}", count, count == 1 ? L"" : L"s"));
	return 0;
}

LRESULT CMainFrame::OnClearBookmarks(WORD, WORD, HWND, BOOL&) {
	if (m_Bookmarks.empty() || AtlMessageBox(m_hWnd, L"Remove every bookmark in this tree?", IDR_MAINFRAME, MB_ICONQUESTION | MB_YESNO) != IDYES)
		return 0;
	m_Bookmarks.clear();
	ForEachPage([&](CSourceView* view, CDiffPage*) {
		if (view)
			ApplyBookmarks(view);
		});
	SaveBookmarks();
	return 0;
}

//
// Tab groups: Window > Split Editor shows a second group right of the first
//

CNativeCustomTabView& CMainFrame::Tabs() const {
	return const_cast<CNativeCustomTabView&>(m_Group == 1 && SideVisible() ? m_SideTabs : m_Tabs);
}

bool CMainFrame::SideVisible() const {
	return m_GroupSplitter.IsWindow() && m_GroupSplitter.GetSinglePaneMode() == SPLIT_PANE_NONE;
}

void CMainFrame::ShowSide(bool show) {
	if (!m_GroupSplitter.IsWindow() || show == SideVisible())
		return;
	if (show) {
		m_GroupSplitter.SetSinglePaneMode(SPLIT_PANE_NONE);
		CRect rc;
		m_GroupSplitter.GetClientRect(&rc);
		m_GroupSplitter.SetSplitterPos(rc.Width() / 2);
	}
	else {
		m_SideTabs.RemoveAllPages();
		m_GroupSplitter.SetSinglePaneMode(SPLIT_PANE_LEFT);
		SetGroup(0);
	}
}

void CMainFrame::SetGroup(int group) {
	if (group == m_Group)
		return;
	m_Group = group;
	UpdateTitle();
	UpdateOutline();
}

void CMainFrame::ForEachPage(std::function<void(CSourceView*, CDiffPage*)> const& fn) const {
	for (auto tabs : { &m_Tabs, &m_SideTabs }) {
		if (!tabs->IsWindow())
			continue;
		for (int i = 0; i < tabs->GetPageCount(); i++) {
			auto data = tabs->GetPageData(i);
			if (m_DiffPages.contains(data))
				fn(nullptr, static_cast<CDiffPage*>(data));
			else if (IsViewData(data))
				fn(static_cast<CSourceView*>(data), nullptr);
		}
	}
}

LRESULT CMainFrame::OnSplitEditor(WORD, WORD, HWND, BOOL&) {
	if (SideVisible()) {
		ShowSide(false);
		if (auto view = ActiveView())
			view->SetFocus();
		return 0;
	}
	// the current file again, on the right, where it is
	auto view = ActiveView();
	ShowSide(true);
	if (!view)
		return 0;
	auto path = view->Path();
	auto line = view->CurrentLine(), first = view->FirstVisibleLine();
	SetGroup(1);
	if (auto side = OpenFile(path)) {
		side->RestorePosition(line, first);
		side->SetFocus();
	}
	return 0;
}

LRESULT CMainFrame::OnOtherGroup(WORD, WORD, HWND, BOOL&) {
	if (!SideVisible())
		return 0;
	SetGroup(1 - m_Group);
	if (auto view = ActiveView())
		view->SetFocus();
	else if (auto diff = DiffAt(Tabs().GetActivePage()))
		diff->SetFocus();
	return 0;
}

LRESULT CMainFrame::OnMoveToGroup(WORD, WORD, HWND, BOOL&) {
	auto view = ActiveView();
	if (!view)
		return 0;
	auto path = view->Path();
	auto line = view->CurrentLine(), first = view->FirstVisibleLine();
	auto from = m_Group;
	ShowSide(true);
	// closed here (the group it's in), opened there
	SetGroup(from);
	auto& tabs = Tabs();
	tabs.RemovePage(tabs.GetActivePage());
	SetGroup(1 - from);
	if (auto moved = OpenFile(path)) {
		moved->RestorePosition(line, first);
		moved->SetFocus();
	}
	if (m_SideTabs.GetPageCount() == 0)
		ShowSide(false);
	return 0;
}

//
// Go > Header/Source File: foo.c <-> foo.h
//

LRESULT CMainFrame::OnHeaderSource(WORD, WORD, HWND, BOOL&) {
	auto view = FileView();
	if (!view || !m_Source)
		return 0;
	auto const& path = view->Path();
	auto slash = path.rfind('/');
	auto dir = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
	auto name = path.substr(dir.size());
	auto dot = name.rfind('.');
	auto ext = dot == std::string::npos ? std::string() : name.substr(dot);
	auto stem = name.substr(0, dot);
	bool header = ext == ".h";
	if (!header && ext != ".c" && ext != ".S") {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, L"Header/Source: not a .c, .S or .h file");
		return 0;
	}
	std::vector<std::string> wanted = header ? std::vector<std::string>{ stem + ".c", stem + ".S" } : std::vector<std::string>{ stem + ".h" };
	// the candidates: the same directory first, then include/linux/ for a .c, then the longest shared path
	auto shared = [&](std::string const& other) {
		size_t common = 0;
		for (size_t i = 0; i < std::min(dir.size(), other.size()) && dir[i] == other[i]; i++)
			if (dir[i] == '/')
				common = i + 1;
		return static_cast<int>(std::count(dir.begin(), dir.begin() + common, '/'));
	};
	std::vector<std::pair<int, std::string>> found;
	for (auto const& file : AllFiles()) {
		auto fileSlash = file.Path.rfind('/');
		auto fileName = fileSlash == std::string::npos ? file.Path : file.Path.substr(fileSlash + 1);
		if (std::ranges::find(wanted, fileName) == wanted.end())
			continue;
		auto fileDir = fileSlash == std::string::npos ? std::string() : file.Path.substr(0, fileSlash + 1);
		// which go together: the same folder; a source's header in include/ or a folder above it; a header in include/
		// with a source anywhere, the shallower first (include/linux/bitmap.h is lib/bitmap.c's, not fs/ext4/bitmap.c's);
		// another header with a source in a folder above or below it. Not a sibling folder's (kernel/livepatch/core.h
		// isn't kernel/sched/core.c's). tools/ last.
		auto depth = static_cast<int>(std::count(fileDir.begin(), fileDir.end(), '/'));
		bool nested = dir.starts_with(fileDir) || fileDir.starts_with(dir);
		int score;
		if (fileDir == dir)
			score = 10000;
		else if (!header && fileDir == "include/linux/")
			score = 9000;
		else if (!header && fileDir.starts_with("include/") && dir.starts_with(fileDir.substr(8, fileDir.find('/', 8) - 7)))
			score = 8000 - depth;   // include/sound/ for sound/, include/net/ for net/
		else if (header && dir.starts_with("include/"))
			score = shared(fileDir) * 100 - depth;
		else if (nested)
			score = 7000 + shared(fileDir) * 100 - depth;
		else
			continue;
		if (fileDir.starts_with("tools/") || fileDir.starts_with("scripts/") || fileDir.starts_with("samples/"))
			score -= 50;
		found.emplace_back(score, file.Path);
	}
	if (found.empty()) {
		::MessageBeep(MB_ICONWARNING);
		SetStatusText(StatusMessage, std::format(L"No {} for {}", header ? L"source file" : L"header", ToWide(path)).c_str());
		return 0;
	}
	std::ranges::sort(found, [](auto const& a, auto const& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
	size_t chosen = 0;
	if (found.size() > 1 && found[0].first == found[1].first) {
		// as good as each other: the user picks
		CMenu menu;
		menu.CreatePopupMenu();
		auto count = std::min<size_t>(found.size(), 40);
		for (size_t i = 0; i < count; i++)
			menu.AppendMenu(MF_STRING, static_cast<UINT_PTR>(i + 1), ToWide(found[i].second).c_str());
		if (found.size() > count)
			menu.AppendMenu(MF_STRING | MF_GRAYED, static_cast<UINT_PTR>(0), std::format(L"({} more)", found.size() - count).c_str());
		POINT pt;
		::GetCursorPos(&pt);
		SetForegroundWindow(m_hWnd);
		auto id = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, m_hWnd);
		if (id == 0)
			return 0;
		chosen = static_cast<size_t>(id - 1);
	}
	NavigateTo(found[chosen].second, 0, 0, 0);
	return 0;
}

//
// History > Compare Tree with Version: the files that changed between two versions
//

LRESULT CMainFrame::OnCompareTree(WORD, WORD, HWND, BOOL&) {
	if (!HasHistory())
		return 0;
	// the folder selected in the file tree when it has the focus, else the whole tree
	std::string folder;
	if (::GetFocus() == m_FileTree.Tree().m_hWnd) {
		if (auto selected = m_FileTree.FolderAt(m_FileTree.Tree().GetSelectedItem()))
			folder = *selected;
	}
	CompareTree(folder);
	return 0;
}

void CMainFrame::CompareTree(std::string folder) {
	if (!HasHistory())
		return;
	m_CompareFolder = std::move(folder);
	m_CompareTree = true;
	m_VersionItems.clear();
	for (auto const& version : m_Source->Versions()) {
		if (version != m_Source->Version())
			m_VersionItems.push_back(ToWide(version));
	}
	m_Palette.Palette().SetProviderItemCount(m_VersionsProvider, m_VersionItems.size());
	ShowPalette(L"~");
}

void CMainFrame::StartTreeDiff(std::string const& other) {
	if (!m_Source)
		return;
	// the older version on the left: the one later in the list (newest first)
	auto versions = m_Source->Versions();
	auto current = m_Source->Version();
	auto position = [&](std::string const& v) { return std::ranges::find(versions, v) - versions.begin(); };
	bool otherOlder = position(other) > position(current);
	TreeDiffState state{ otherOlder ? other : current, otherOlder ? current : other, {}, {} };
	StopSearch();
	if (m_TreeDiffJob.joinable()) {
		m_TreeDiffJob.request_stop();
		m_TreeDiffJob.join();
	}
	auto generation = ++m_TreeDiffGeneration;
	ShowResults(true);
	m_BottomPane.ShowPage(0);
	auto where = m_CompareFolder.empty() ? std::wstring() : std::format(L" in {}/", ToWide(m_CompareFolder));
	m_Results.Begin(std::format(L"Changes from {} to {}{}", ToWide(state.Older), ToWide(state.Newer), where), [this](SearchHit const& hit) {
		if (!m_TreeDiff)
			return CResultsView::Class{};
		auto it = m_TreeDiff->Kinds.find(hit.Path);
		return it == m_TreeDiff->Kinds.end() ? CResultsView::Class{} : CResultsView::Class{ it->second, 1 };
		});
	m_Results.SetStatus(L"Comparing...");
	m_TreeDiff = state;
	SetStatusText(StatusMessage, L"Comparing the trees...");
	m_TreeDiffJob = std::jthread([hWnd = m_hWnd, generation, repository = m_Source->Location(), state, folder = m_CompareFolder](std::stop_token stop) {
		::SetThreadDescription(::GetCurrentThread(), L"Tree diff");
		auto result = std::make_unique<TreeDiffResult>(GitTreeDiff(repository, state.Older, state.Newer, folder));
		if (!stop.stop_requested())
			::PostMessage(hWnd, WM_TREEDIFF_DONE, generation, reinterpret_cast<LPARAM>(result.release()));
		});
}

LRESULT CMainFrame::OnTreeDiffDone(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
	std::unique_ptr<TreeDiffResult> result(reinterpret_cast<TreeDiffResult*>(lParam));
	if (generation != m_TreeDiffGeneration || !m_TreeDiff)
		return 0;
	if (m_TreeDiffJob.joinable())
		m_TreeDiffJob.join();
	if (!result->Error.empty()) {
		m_Results.SetStatus(ToWide(result->Error));
		return 0;
	}
	std::vector<SearchHit> hits;
	size_t counts[4]{};
	for (auto const& change : result->Changes) {
		static constexpr PCWSTR kinds[] = { L"added", L"changed", L"removed", L"renamed" };
		auto kind = static_cast<size_t>(change.Type);
		counts[kind]++;
		m_TreeDiff->Kinds[change.Path] = kinds[kind];
		std::string text;
		if (change.Type == TreeChange::Kind::Renamed) {
			text = "from " + change.OldPath;
			m_TreeDiff->OldPaths[change.Path] = change.OldPath;
		}
		hits.push_back({ change.Path, 0, 0, 0, std::move(text) });
	}
	m_Results.Add(std::move(hits));
	m_Results.Finish();
	auto status = std::format(L"{} files: {} changed, {} added, {} removed, {} renamed ({:.1f} s)", result->Changes.size(), counts[1], counts[0],
		counts[2], counts[3], result->Seconds);
	m_Results.SetStatus(status);
	SetStatusText(StatusMessage, status.c_str());
	return 0;
}
