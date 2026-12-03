#pragma once

#include "resource.h"
#include <WTLHelper.h>
#include <SourceProvider.h>
#include "Utf8.h"
#include <thread>

//
// Clone a Kernel Repository: the repository (stable, mainline or any URL), the folder, without a checkout, and
// how much history: since one of the repository's last releases (git ls-remote lists them, on a thread, when the
// dialog opens and when the repository changes) or since a date.
//
class CCloneDlg : public CDialogImpl<CCloneDlg> {
public:
	enum { IDD = IDD_CLONE };

	static constexpr wchar_t StableUrl[] = L"https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git";
	static constexpr wchar_t MainlineUrl[] = L"https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git";
	static constexpr size_t ReleasesListed = 10;

	std::wstring Git;                   // git.exe, for ls-remote
	std::wstring Url{ StableUrl };
	std::wstring Folder;
	bool Bare{ true };
	bool Since{ true };
	SYSTEMTIME SinceDate{ 2022, 1, 0, 1 };
	// out, when a release was picked: it, and the release before it (the history from after that one: git clone
	// --shallow-exclude); both "" for a date
	std::wstring SinceRelease, ExcludeRelease;

	BEGIN_MSG_MAP(CCloneDlg)
		MESSAGE_HANDLER(WM_INITDIALOG, OnInitDialog)
		MESSAGE_HANDLER(WM_RELEASES, OnReleases)
		COMMAND_ID_HANDLER(IDC_CLONE_BROWSE, OnBrowse)
		COMMAND_ID_HANDLER(IDC_CLONE_SINCE, OnSince)
		COMMAND_HANDLER(IDC_CLONE_SINCE_PICK, CBN_SELCHANGE, OnPickChanged)
		COMMAND_HANDLER(IDC_CLONE_URL, CBN_SELCHANGE, OnUrlPicked)
		COMMAND_HANDLER(IDC_CLONE_URL, CBN_KILLFOCUS, OnUrlChanged)
		COMMAND_ID_HANDLER(IDOK, OnOK)
		COMMAND_ID_HANDLER(IDCANCEL, OnCancel)
	END_MSG_MAP()

private:
	static constexpr UINT WM_RELEASES = WM_APP + 1;   // wParam: the lookup's generation, lParam: std::vector<std::string>* (null: failed)
	static constexpr DWORD_PTR DateItem = static_cast<DWORD_PTR>(-1);
	static constexpr DWORD_PTR NoItem = static_cast<DWORD_PTR>(-2);

	LRESULT OnInitDialog(UINT, WPARAM, LPARAM, BOOL&) {
		CenterWindow(GetParent());
		CComboBox url(GetDlgItem(IDC_CLONE_URL));
		url.AddString(StableUrl);
		url.AddString(MainlineUrl);
		url.SetWindowText(Url.c_str());
		SetDlgItemText(IDC_CLONE_FOLDER, Folder.c_str());
		CheckDlgButton(IDC_CLONE_BARE, Bare);
		CheckDlgButton(IDC_CLONE_SINCE, Since);
		CDateTimePickerCtrl(GetDlgItem(IDC_CLONE_DATE)).SetSystemTime(GDT_VALID, &SinceDate);
		FillPicker(L"Looking up the releases...");
		LookUpReleases();
		return TRUE;
	}

	// the repository typed, or (selected: the edit doesn't have it yet while CBN_SELCHANGE is handled) picked
	std::wstring CurrentUrl(bool selected = false) {
		CString text;
		CComboBox url(GetDlgItem(IDC_CLONE_URL));
		if (auto index = url.GetCurSel(); selected && index >= 0)
			url.GetLBText(index, text);
		else
			url.GetWindowText(text);
		return std::wstring(text.Trim().GetString());
	}

	// git ls-remote --tags --refs url on a thread: the releases (vX.Y, newest first), posted back
	void LookUpReleases(bool selected = false) {
		auto url = CurrentUrl(selected);
		if (url.empty() || url == m_LookedUp || Git.empty())
			return;
		m_LookedUp = url;
		m_Looking = true;
		auto generation = ++m_Generation;
		m_Releases.clear();
		FillPicker(L"Looking up the releases...");
		std::thread([hWnd = m_hWnd, generation, git = Git, url] {
			::SetThreadDescription(::GetCurrentThread(), L"Releases");
			auto releases = std::make_unique<std::vector<std::string>>();
			bool ok = ListReleases(git, url, *releases);
			auto result = ok ? releases.release() : nullptr;
			if (!::PostMessage(hWnd, WM_RELEASES, generation, reinterpret_cast<LPARAM>(result)))
				delete result;
			}).detach();
	}

	static bool ListReleases(std::wstring const& git, std::wstring const& url, std::vector<std::string>& releases) {
		SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
		HANDLE read = nullptr, write = nullptr;
		if (!::CreatePipe(&read, &write, &sa, 0))
			return false;
		::SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
		STARTUPINFOW si{ sizeof(si) };
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdOutput = write;
		si.hStdError = write;
		PROCESS_INFORMATION pi{};
		auto line = std::format(L"\"{}\" ls-remote --tags --refs -- \"{}\"", git, url);
		// no password prompt nobody can answer (inherited by git)
		::SetEnvironmentVariableW(L"GIT_TERMINAL_PROMPT", L"0");
		if (!::CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
			::CloseHandle(read);
			::CloseHandle(write);
			return false;
		}
		::CloseHandle(write);
		::CloseHandle(pi.hThread);
		// a minute at most (a server that doesn't answer)
		std::thread watchdog([process = pi.hProcess] {
			if (::WaitForSingleObject(process, 60'000) == WAIT_TIMEOUT)
				::TerminateProcess(process, 1);
			});
		std::string output;
		char buffer[8192];
		DWORD bytes = 0;
		while (::ReadFile(read, buffer, sizeof(buffer), &bytes, nullptr) && bytes > 0)
			output.append(buffer, bytes);
		::CloseHandle(read);
		watchdog.join();
		DWORD code = 1;
		::GetExitCodeProcess(pi.hProcess, &code);
		::CloseHandle(pi.hProcess);
		if (code != 0)
			return false;
		// <id>\trefs/tags/vX.Y: releases only (not -rc's, not stable's point releases)
		for (size_t start = 0; start < output.size();) {
			auto end = output.find('\n', start);
			if (end == std::string::npos)
				end = output.size();
			std::string_view l(output.data() + start, end - start);
			start = end + 1;
			auto at = l.find("refs/tags/");
			if (at == std::string_view::npos)
				continue;
			auto tag = l.substr(at + 10);
			while (!tag.empty() && (tag.back() == '\r' || tag.back() == ' '))
				tag.remove_suffix(1);
			int dots = 0;
			bool release = tag.size() > 3 && tag[0] == 'v' && std::isdigit(static_cast<unsigned char>(tag[1]));
			for (size_t i = 1; release && i < tag.size(); i++) {
				if (tag[i] == '.')
					dots++;
				else if (!std::isdigit(static_cast<unsigned char>(tag[i])))
					release = false;
			}
			if (release && dots == 1)
				releases.emplace_back(tag);
		}
		std::ranges::sort(releases, [](std::string const& a, std::string const& b) { return KernelVersionLess(b, a); });
		releases.erase(std::unique(releases.begin(), releases.end()), releases.end());
		return true;
	}

	// the picker's items: the releases (each but the oldest listed: the history needs the one before it), then a date
	void FillPicker(std::wstring const& message = {}) {
		CComboBox pick(GetDlgItem(IDC_CLONE_SINCE_PICK));
		pick.ResetContent();
		if (!message.empty()) {
			auto index = pick.AddString(message.c_str());
			pick.SetItemData(index, NoItem);
		}
		for (size_t i = 0; i < m_Releases.size() && i < ReleasesListed && i + 1 < m_Releases.size(); i++) {
			auto index = pick.AddString(std::format(L"{} (and the releases after it)", ToWide(m_Releases[i])).c_str());
			pick.SetItemData(index, i);
		}
		auto date = pick.AddString(L"A date:");
		pick.SetItemData(date, DateItem);
		// the oldest release listed, unless a date was picked
		int select = 0;
		if (m_DatePicked)
			select = date;
		else if (auto count = std::min(ReleasesListed, m_Releases.empty() ? 0 : m_Releases.size() - 1); count)
			select = static_cast<int>(count - 1);
		else if (message.empty())
			select = date;
		pick.SetCurSel(select);
		UpdateControls();
	}

	DWORD_PTR Picked() {
		CComboBox pick(GetDlgItem(IDC_CLONE_SINCE_PICK));
		auto index = pick.GetCurSel();
		return index >= 0 ? pick.GetItemData(index) : NoItem;
	}

	void UpdateControls() {
		bool since = IsDlgButtonChecked(IDC_CLONE_SINCE) == BST_CHECKED;
		GetDlgItem(IDC_CLONE_SINCE_PICK).EnableWindow(since);
		GetDlgItem(IDC_CLONE_DATE).EnableWindow(since && Picked() == DateItem);
	}

	LRESULT OnReleases(UINT, WPARAM generation, LPARAM lParam, BOOL&) {
		std::unique_ptr<std::vector<std::string>> releases(reinterpret_cast<std::vector<std::string>*>(lParam));
		if (generation != m_Generation)
			return 0;
		m_Looking = false;
		if (!releases || releases->size() < 2) {
			m_Releases.clear();
			FillPicker(releases ? L"(no releases found)" : L"(couldn't list the releases)");
			// a date, then
			CComboBox pick(GetDlgItem(IDC_CLONE_SINCE_PICK));
			pick.SetCurSel(pick.GetCount() - 1);
			UpdateControls();
			return 0;
		}
		m_Releases = std::move(*releases);
		FillPicker();
		return 0;
	}

	LRESULT OnPickChanged(WORD, WORD, HWND, BOOL&) {
		m_DatePicked = Picked() == DateItem;
		UpdateControls();
		return 0;
	}

	LRESULT OnUrlChanged(WORD, WORD, HWND, BOOL&) {
		LookUpReleases();
		return 0;
	}

	LRESULT OnUrlPicked(WORD, WORD, HWND, BOOL&) {
		LookUpReleases(true);
		return 0;
	}

	LRESULT OnBrowse(WORD, WORD, HWND, BOOL&) {
		CShellFileOpenDialog dlg(nullptr, FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
		dlg.GetPtr()->SetTitle(L"The folder to clone into (it's created; it must not exist or be empty)");
		WTLHelper::SuspendHook();
		auto ok = dlg.DoModal(m_hWnd) == IDOK;
		WTLHelper::ResumeHook();
		if (ok) {
			CString path;
			dlg.GetFilePath(path);
			SetDlgItemText(IDC_CLONE_FOLDER, path);
		}
		return 0;
	}

	LRESULT OnSince(WORD, WORD, HWND, BOOL&) {
		UpdateControls();
		return 0;
	}

	LRESULT OnOK(WORD, WORD id, HWND, BOOL&) {
		CString url, folder;
		GetDlgItemText(IDC_CLONE_URL, url);
		GetDlgItemText(IDC_CLONE_FOLDER, folder);
		url.Trim();
		folder.Trim();
		if (url.IsEmpty() || folder.IsEmpty()) {
			::MessageBeep(MB_ICONWARNING);
			GetDlgItem(url.IsEmpty() ? IDC_CLONE_URL : IDC_CLONE_FOLDER).SetFocus();
			return 0;
		}
		// a release picked from another repository's list (the repository typed, and Clone clicked before its releases
		// were looked up), or still looking: not yet
		auto picked = Picked();
		bool since = IsDlgButtonChecked(IDC_CLONE_SINCE) == BST_CHECKED;
		if (since && picked != DateItem && (m_Looking || CurrentUrl() != m_LookedUp)) {
			LookUpReleases();
			::MessageBeep(MB_ICONWARNING);
			GetDlgItem(IDC_CLONE_SINCE_PICK).SetFocus();
			return 0;
		}
		if (since && picked == NoItem) {
			::MessageBeep(MB_ICONWARNING);
			GetDlgItem(IDC_CLONE_SINCE_PICK).SetFocus();
			return 0;
		}
		// git wants a new folder or an empty one
		std::error_code ec;
		std::filesystem::path path(folder.GetString());
		if (std::filesystem::exists(path, ec) && !std::filesystem::is_empty(path, ec)) {
			AtlMessageBox(m_hWnd, L"The folder isn't empty: choose a new one (it's created) or an empty one.", L"Clone", MB_ICONWARNING);
			GetDlgItem(IDC_CLONE_FOLDER).SetFocus();
			return 0;
		}
		Url = url.GetString();
		Folder = folder.GetString();
		Bare = IsDlgButtonChecked(IDC_CLONE_BARE) == BST_CHECKED;
		Since = since;
		CDateTimePickerCtrl(GetDlgItem(IDC_CLONE_DATE)).GetSystemTime(&SinceDate);
		SinceRelease.clear();
		ExcludeRelease.clear();
		if (since && picked != DateItem && picked + 1 < m_Releases.size()) {
			SinceRelease = ToWide(m_Releases[picked]);
			ExcludeRelease = ToWide(m_Releases[picked + 1]);
		}
		EndDialog(id);
		return 0;
	}

	LRESULT OnCancel(WORD, WORD id, HWND, BOOL&) {
		EndDialog(id);
		return 0;
	}

	std::vector<std::string> m_Releases;    // newest first
	std::wstring m_LookedUp;
	WPARAM m_Generation{ 0 };
	bool m_DatePicked{ false };
	bool m_Looking{ false };
};
