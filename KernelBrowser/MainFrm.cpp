#include "pch.h"
#include "MainFrm.h"
#include "SourceView.h"
#include "AboutDlg.h"
#include "Utf8.h"
#include <WTLHelper.h>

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

	std::wstring FormatCount(size_t n) {
		if (n >= 1'000'000)
			return std::format(L"{:.1f}M", n / 1e6);
		if (n >= 10'000)
			return std::format(L"{}K", n / 1000);
		return std::to_wstring(n);
	}
}

BOOL CMainFrame::PreTranslateMessage(MSG* pMsg) {
	if (CFrameWindowImpl<CMainFrame>::PreTranslateMessage(pMsg))
		return TRUE;
	return m_Tabs.PreTranslateMessage(pMsg);
}

BOOL CMainFrame::OnIdle() {
	auto view = ActiveView();
	UIEnable(ID_GO_BACK, !m_Back.empty());
	UIEnable(ID_GO_FORWARD, !m_Forward.empty());
	UIEnable(ID_GO_DEFINITION, view != nullptr);
	UIEnable(ID_GO_LOCATE_IN_TREE, view != nullptr);
	UIEnable(ID_INDEX_START, m_Source != nullptr && !m_Indexing);
	UIEnable(ID_INDEX_CANCEL, m_Indexing);
	UIEnable(ID_WINDOW_CLOSE_TAB, view != nullptr);
	UIEnable(ID_WINDOW_CLOSE_ALL_TABS, view != nullptr);
	UISetCheck(ID_VIEW_DARKMODE, WTLHelper::IsDarkMode());
	UISetCheck(ID_VIEW_STATUS_BAR, ::IsWindowVisible(m_hWndStatusBar));
	return FALSE;
}

LRESULT CMainFrame::OnCreate(UINT, WPARAM, LPARAM, BOOL&) {
	LoadSettings();

	NONCLIENTMETRICSW metrics{ sizeof(metrics) };
	::SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, ::GetDpiForWindow(m_hWnd));
	m_UIFont.CreateFontIndirect(&metrics.lfMessageFont);
	auto scale = [&](int value) { return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96); };

	// the version and architecture pickers in a rebar
	CreateSimpleReBar(ATL_SIMPLE_REBAR_NOBORDER_STYLE);
	m_ToolPanel.Create(m_hWndToolBar, m_hWnd, m_UIFont, IDC_VERSION_COMBO, IDC_ARCH_COMBO);
	AddSimpleReBarBand(m_ToolPanel, nullptr, FALSE, 0, TRUE);
	CReBarCtrl(m_hWndToolBar).LockBands(true);

	CreateSimpleStatusBar();
	UpdateStatusParts();

	m_hWndClient = m_Splitter.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_Splitter.SetSplitterExtendedStyle(SPLIT_FIXEDBARSIZE);   // the tree keeps its width
	m_FileTree.Create(m_Splitter, IDC_FILE_TREE);
	m_Tabs.Create(m_Splitter, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_Splitter.SetSplitterPanes(m_FileTree.Tree(), m_Tabs);
	UpdateLayout();
	m_Splitter.SetSplitterPos(scale(300));

	auto loop = _Module.GetMessageLoop();
	loop->AddMessageFilter(this);
	loop->AddIdleHandler(this);
	UIAddMenu(GetMenu());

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
	SaveSettings();
	auto loop = _Module.GetMessageLoop();
	loop->RemoveMessageFilter(this);
	loop->RemoveIdleHandler(this);
	bHandled = FALSE;
	return 1;
}

LRESULT CMainFrame::OnSize(UINT, WPARAM, LPARAM, BOOL& bHandled) {
	UpdateStatusParts();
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
	if (OpenSourceLocation(m_LastLocation, m_LastVersion) && !m_StartFile.empty())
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
	m_Tabs.RemoveAllPages();
	m_Back.clear();
	m_Forward.clear();
	m_FileTree.Clear();
	m_Source = std::move(source);
	m_LastLocation = path;

	m_DbPath = SymbolDb::DefaultPathFor(m_Source->Location());
	if (!m_Db.Open(m_DbPath))
		AtlMessageBox(m_hWnd, std::format(L"Cannot open the index {}", m_DbPath.wstring()).c_str(), IDR_MAINFRAME, MB_ICONWARNING);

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
	m_LastVersion = version;
	m_FileTree.Load(m_Source.get());
	FillArchitectures();

	// the open files, as they are in this version
	for (int i = m_Tabs.GetPageCount() - 1; i >= 0; i--) {
		auto view = static_cast<CSourceView*>(m_Tabs.GetPageData(i));
		if (auto text = m_Source->ReadFile(view->Path())) {
			auto line = view->CurrentLine(), first = view->FirstVisibleLine();
			view->SetText(*text);
			view->RestorePosition(line, first);
		}
		else {
			m_Tabs.RemovePage(i);
		}
	}
	// history entries may point to files this version doesn't have: they're skipped when reached

	UpdateTitle();
	SetStatusText(StatusVersion, ToWide(version).c_str());
	if (m_Db.IsOpen() && m_Db.IsVersionIndexed(version))
		SetStatusText(StatusIndex, L"Indexed");
	else
		StartIndexing();
	SaveSettings();
	return true;
}

void CMainFrame::FillArchitectures() {
	m_ToolPanel.Arch.ResetContent();
	for (auto const& entry : m_Source->ListDirectory("arch"))
		if (entry.IsDirectory)
			m_ToolPanel.Arch.AddString(ToWide(entry.Name).c_str());
	auto index = m_ToolPanel.Arch.FindStringExact(-1, ToWide(m_PreferredArch).c_str());
	m_ToolPanel.Arch.SetCurSel(index >= 0 ? index : 0);
}

LRESULT CMainFrame::OnArchChanged(WORD, WORD, HWND, BOOL&) {
	auto index = m_ToolPanel.Arch.GetCurSel();
	if (index >= 0) {
		CString text;
		m_ToolPanel.Arch.GetLBText(index, text);
		m_PreferredArch = ToUtf8(text.GetString());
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
		auto stats = Indexer::IndexVersion(location, version, db, stop, [&](size_t done, size_t total) {
			::PostMessage(hWnd, WM_INDEX_PROGRESS, done, total);
			});
		::PostMessage(hWnd, WM_INDEX_DONE, 0, reinterpret_cast<LPARAM>(new IndexStats(std::move(stats))));
		});
}

void CMainFrame::StopIndexing() {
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
	else
		SetStatusText(StatusIndex, std::format(L"Indexed: {} files, {} definitions, {:.0f} s",
			FormatCount(stats->Files), FormatCount(stats->Definitions), stats->Seconds).c_str());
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

CSourceView* CMainFrame::ActiveView() const {
	auto page = m_Tabs.GetActivePage();
	return page < 0 ? nullptr : static_cast<CSourceView*>(m_Tabs.GetPageData(page));
}

int CMainFrame::FindTab(std::string_view path) const {
	for (int i = 0; i < m_Tabs.GetPageCount(); i++)
		if (static_cast<CSourceView*>(m_Tabs.GetPageData(i))->Path() == path)
			return i;
	return -1;
}

CSourceView* CMainFrame::OpenFile(std::string const& path) {
	if (auto index = FindTab(path); index >= 0) {
		m_Tabs.SetActivePage(index);
		return static_cast<CSourceView*>(m_Tabs.GetPageData(index));
	}
	if (!m_Source)
		return nullptr;
	auto text = m_Source->ReadFile(path);
	if (!text) {
		SetStatusText(StatusMessage, std::format(L"Cannot read {}", ToWide(path)).c_str());
		return nullptr;
	}
	auto view = new CSourceView(this, path);
	view->Create(m_Tabs, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
	view->SetText(*text);
	m_Tabs.AddPage(view->m_hWnd, FileName(path).c_str(), -1, view);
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
	NavigateTo(target.Path, target.Line, target.Column, static_cast<int>(word.size()));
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
		if (view->OpenIncludeAtCaret())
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
		PushHistory();
		if (auto view = OpenFile(*path))
			view->SetFocus();
		return TRUE;
	}
	return FALSE;
}

LRESULT CMainFrame::OnPageActivated(int, LPNMHDR, BOOL&) {
	UpdateTitle();
	if (auto view = ActiveView()) {
		SetStatusText(StatusMessage, ToWide(view->Path()).c_str());
		SetStatusText(StatusPosition, std::format(L"Ln {}", view->CurrentLine() + 1).c_str());
	}
	else {
		SetStatusText(StatusPosition, L"");
	}
	return 0;
}

LRESULT CMainFrame::OnCloseTab(WORD, WORD, HWND, BOOL&) {
	auto page = m_Tabs.GetActivePage();
	if (page >= 0)
		m_Tabs.RemovePage(page);
	return 0;
}

LRESULT CMainFrame::OnCloseAllTabs(WORD, WORD, HWND, BOOL&) {
	m_Tabs.RemoveAllPages();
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
}

void CMainFrame::SaveSettings() const {
	CRegKey key;
	if (key.Create(HKEY_CURRENT_USER, SettingsKey) != ERROR_SUCCESS)
		return;
	key.SetStringValue(L"Location", m_LastLocation.c_str());
	key.SetStringValue(L"Version", ToWide(m_LastVersion).c_str());
	key.SetStringValue(L"Architecture", ToWide(m_PreferredArch).c_str());
	key.SetDWORDValue(L"DarkMode", WTLHelper::IsDarkMode() ? 1 : 0);
}
