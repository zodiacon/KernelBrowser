#pragma once

#include "resource.h"
#include <WTLHelper.h>

//
// Clone a Kernel Repository: the repository (stable, mainline or any URL), the folder, without a checkout, and
// how much history.
//
class CCloneDlg : public CDialogImpl<CCloneDlg> {
public:
	enum { IDD = IDD_CLONE };

	static constexpr wchar_t StableUrl[] = L"https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git";
	static constexpr wchar_t MainlineUrl[] = L"https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git";

	std::wstring Url{ StableUrl };
	std::wstring Folder;
	bool Bare{ true };
	bool Since{ true };
	SYSTEMTIME SinceDate{ 2022, 1, 0, 1 };

	BEGIN_MSG_MAP(CCloneDlg)
		MESSAGE_HANDLER(WM_INITDIALOG, OnInitDialog)
		COMMAND_ID_HANDLER(IDC_CLONE_BROWSE, OnBrowse)
		COMMAND_ID_HANDLER(IDC_CLONE_SINCE, OnSince)
		COMMAND_ID_HANDLER(IDOK, OnOK)
		COMMAND_ID_HANDLER(IDCANCEL, OnCancel)
	END_MSG_MAP()

private:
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
		GetDlgItem(IDC_CLONE_DATE).EnableWindow(Since);
		return TRUE;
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
		GetDlgItem(IDC_CLONE_DATE).EnableWindow(IsDlgButtonChecked(IDC_CLONE_SINCE) == BST_CHECKED);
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
		Since = IsDlgButtonChecked(IDC_CLONE_SINCE) == BST_CHECKED;
		CDateTimePickerCtrl(GetDlgItem(IDC_CLONE_DATE)).GetSystemTime(&SinceDate);
		EndDialog(id);
		return 0;
	}

	LRESULT OnCancel(WORD, WORD id, HWND, BOOL&) {
		EndDialog(id);
		return 0;
	}
};
