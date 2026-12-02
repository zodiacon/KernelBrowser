#pragma once

#include <TextSearch.h>
#include "resource.h"
#include "Utf8.h"

//
// Find in Files: the text, a file filter and the options. The text and filter boxes keep a history (most recent
// first), which the frame saves.
//
class CFindInFilesDlg : public CDialogImpl<CFindInFilesDlg> {
public:
	enum { IDD = IDD_FIND_IN_FILES };

	SearchOptions Options;
	std::wstring Files;
	std::vector<std::wstring> TextHistory, FilesHistory;

	BEGIN_MSG_MAP(CFindInFilesDlg)
		MESSAGE_HANDLER(WM_INITDIALOG, OnInitDialog)
		COMMAND_ID_HANDLER(IDOK, OnOK)
		COMMAND_ID_HANDLER(IDCANCEL, OnCancel)
	END_MSG_MAP()

	static void Remember(std::vector<std::wstring>& history, std::wstring const& value) {
		if (value.empty())
			return;
		std::erase(history, value);
		history.insert(history.begin(), value);
		if (history.size() > 20)
			history.resize(20);
	}

private:
	LRESULT OnInitDialog(UINT, WPARAM, LPARAM, BOOL&) {
		CenterWindow(GetParent());
		m_Text = GetDlgItem(IDC_FIND_TEXT);
		m_Files = GetDlgItem(IDC_FIND_FILES);
		for (auto const& item : TextHistory)
			m_Text.AddString(item.c_str());
		for (auto const& item : FilesHistory)
			m_Files.AddString(item.c_str());
		m_Text.SetWindowText(ToWide(Options.Pattern).c_str());
		m_Files.SetWindowText(Files.c_str());
		CheckDlgButton(IDC_MATCH_CASE, Options.MatchCase);
		CheckDlgButton(IDC_WHOLE_WORD, Options.WholeWord);
		CheckDlgButton(IDC_REGEX, Options.Regex);
		CheckDlgButton(IDC_CODE_ONLY, Options.CodeOnly);
		m_Text.SetFocus();
		m_Text.SetEditSel(0, -1);
		return FALSE;   // the focus is set
	}

	LRESULT OnOK(WORD, WORD wID, HWND, BOOL&) {
		CString text, files;
		m_Text.GetWindowText(text);
		m_Files.GetWindowText(files);
		if (text.IsEmpty()) {
			::MessageBeep(MB_ICONWARNING);
			m_Text.SetFocus();
			return 0;
		}
		Options.Pattern = ToUtf8(text.GetString());
		Options.MatchCase = IsDlgButtonChecked(IDC_MATCH_CASE) == BST_CHECKED;
		Options.WholeWord = IsDlgButtonChecked(IDC_WHOLE_WORD) == BST_CHECKED;
		Options.Regex = IsDlgButtonChecked(IDC_REGEX) == BST_CHECKED;
		Options.CodeOnly = IsDlgButtonChecked(IDC_CODE_ONLY) == BST_CHECKED;
		if (Options.Regex) {
			TextMatcher matcher;
			std::string error;
			if (!matcher.Compile(Options, error)) {
				AtlMessageBox(m_hWnd, ToWide("The regular expression isn't valid: " + error).c_str(), L"Find in Files", MB_ICONWARNING);
				m_Text.SetFocus();
				return 0;
			}
		}
		Files = files.GetString();
		Remember(TextHistory, text.GetString());
		Remember(FilesHistory, Files);
		EndDialog(wID);
		return 0;
	}

	LRESULT OnCancel(WORD, WORD wID, HWND, BOOL&) {
		EndDialog(wID);
		return 0;
	}

	CComboBox m_Text, m_Files;
};
