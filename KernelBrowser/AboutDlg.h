#pragma once

#include "resource.h"

class CAboutDlg : public CDialogImpl<CAboutDlg> {
public:
	enum { IDD = IDD_ABOUTBOX };

	BEGIN_MSG_MAP(CAboutDlg)
		MESSAGE_HANDLER(WM_INITDIALOG, OnInitDialog)
		COMMAND_ID_HANDLER(IDOK, OnClose)
		COMMAND_ID_HANDLER(IDCANCEL, OnClose)
		NOTIFY_HANDLER(IDC_ABOUT_LINK, NM_CLICK, OnLink)
		NOTIFY_HANDLER(IDC_ABOUT_LINK, NM_RETURN, OnLink)
	END_MSG_MAP()

	LRESULT OnInitDialog(UINT, WPARAM, LPARAM, BOOL&) {
		CenterWindow(GetParent());
		// OK has the focus, not the link (the first control that takes it)
		GotoDlgCtrl(GetDlgItem(IDOK));
		return FALSE;
	}

	// the project's page, in the default browser
	LRESULT OnLink(int, LPNMHDR hdr, BOOL&) {
		auto link = reinterpret_cast<PNMLINK>(hdr);
		::ShellExecute(m_hWnd, L"open", link->item.szUrl, nullptr, nullptr, SW_SHOWNORMAL);
		return 0;
	}

	LRESULT OnClose(WORD, WORD wID, HWND, BOOL&) {
		EndDialog(wID);
		return 0;
	}
};
