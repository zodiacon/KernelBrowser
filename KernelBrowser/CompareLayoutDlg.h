#pragma once

#include "resource.h"
#include <WTLHelper.h>
#include <string>
#include <vector>

//
// Compare Layout: what to compare the struct's layout (as shown now) with: a version (one that isn't indexed is laid
// out from its text with this version's types), an architecture, and a .config (none, the loaded one, or a file).
//
class CCompareLayoutDlg : public CDialogImpl<CCompareLayoutDlg> {
public:
	enum { IDD = IDD_COMPARE_LAYOUT };
	enum class Config { None, Loaded, File };

	// in
	std::wstring What;                          // the line on top: the type and how it's shown now
	std::vector<std::wstring> Versions, Architectures;
	std::wstring LoadedConfig;                  // "" when none is loaded
	// in (the selection) and out
	std::wstring Version, Architecture;
	Config ConfigChoice{ Config::None };
	std::wstring ConfigFile;

	BEGIN_MSG_MAP(CCompareLayoutDlg)
		MESSAGE_HANDLER(WM_INITDIALOG, OnInitDialog)
		COMMAND_HANDLER(IDC_COMPARE_CONFIG, CBN_SELCHANGE, OnConfigChanged)
		COMMAND_ID_HANDLER(IDC_COMPARE_BROWSE, OnBrowse)
		COMMAND_ID_HANDLER(IDOK, OnOK)
		COMMAND_ID_HANDLER(IDCANCEL, OnCancel)
	END_MSG_MAP()

private:
	CComboBox m_Version, m_Arch, m_Config;

	LRESULT OnInitDialog(UINT, WPARAM, LPARAM, BOOL&) {
		CenterWindow(GetParent());
		SetDlgItemText(IDC_COMPARE_WHAT, What.c_str());
		m_Version = GetDlgItem(IDC_COMPARE_VERSION);
		m_Arch = GetDlgItem(IDC_COMPARE_ARCH);
		m_Config = GetDlgItem(IDC_COMPARE_CONFIG);
		for (auto const& v : Versions)
			m_Version.AddString(v.c_str());
		for (auto const& a : Architectures)
			m_Arch.AddString(a.c_str());
		auto select = [](CComboBox& combo, std::wstring const& text) {
			auto index = combo.FindStringExact(-1, text.c_str());
			combo.SetCurSel(index >= 0 ? index : 0);
		};
		select(m_Version, Version);
		select(m_Arch, Architecture);
		m_Config.AddString(L"None (debugging options off, other #ifs' first branch)");
		m_Config.SetItemData(0, static_cast<DWORD_PTR>(Config::None));
		if (!LoadedConfig.empty()) {
			auto index = m_Config.AddString((L"The loaded one: " + LoadedConfig).c_str());
			m_Config.SetItemData(index, static_cast<DWORD_PTR>(Config::Loaded));
		}
		auto file = m_Config.AddString(L"Another file:");
		m_Config.SetItemData(file, static_cast<DWORD_PTR>(Config::File));
		for (int i = 0; i < m_Config.GetCount(); i++)
			if (static_cast<Config>(m_Config.GetItemData(i)) == ConfigChoice)
				m_Config.SetCurSel(i);
		SetDlgItemText(IDC_COMPARE_FILE, ConfigFile.c_str());
		UpdateFile();
		return TRUE;
	}

	Config Chosen() const {
		auto index = m_Config.GetCurSel();
		return index >= 0 ? static_cast<Config>(m_Config.GetItemData(index)) : Config::None;
	}

	void UpdateFile() {
		bool file = Chosen() == Config::File;
		GetDlgItem(IDC_COMPARE_FILE).EnableWindow(file);
		GetDlgItem(IDC_COMPARE_BROWSE).EnableWindow(file);
	}

	LRESULT OnConfigChanged(WORD, WORD, HWND, BOOL&) {
		UpdateFile();
		if (Chosen() == Config::File && GetDlgItem(IDC_COMPARE_FILE).GetWindowTextLength() == 0) {
			BOOL handled;
			OnBrowse(0, 0, nullptr, handled);
		}
		return 0;
	}

	LRESULT OnBrowse(WORD, WORD, HWND, BOOL&) {
		CShellFileOpenDialog dlg(nullptr, FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
		dlg.GetPtr()->SetTitle(L"A kernel .config to compare with");
		WTLHelper::SuspendHook();
		auto ok = dlg.DoModal(m_hWnd) == IDOK;
		WTLHelper::ResumeHook();
		if (ok) {
			CString path;
			dlg.GetFilePath(path);
			SetDlgItemText(IDC_COMPARE_FILE, path);
		}
		return 0;
	}

	LRESULT OnOK(WORD, WORD id, HWND, BOOL&) {
		CString text;
		if (m_Version.GetCurSel() >= 0) {
			m_Version.GetLBText(m_Version.GetCurSel(), text);
			Version = text.GetString();
		}
		if (m_Arch.GetCurSel() >= 0) {
			m_Arch.GetLBText(m_Arch.GetCurSel(), text);
			Architecture = text.GetString();
		}
		ConfigChoice = Chosen();
		GetDlgItemText(IDC_COMPARE_FILE, text);
		text.Trim();
		ConfigFile = text.GetString();
		if (ConfigChoice == Config::File && ConfigFile.empty()) {
			::MessageBeep(MB_ICONWARNING);
			GetDlgItem(IDC_COMPARE_FILE).SetFocus();
			return 0;
		}
		EndDialog(id);
		return 0;
	}

	LRESULT OnCancel(WORD, WORD id, HWND, BOOL&) {
		EndDialog(id);
		return 0;
	}
};
