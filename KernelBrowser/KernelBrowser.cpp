// KernelBrowser.cpp: the entry point

#include "pch.h"
#include "resource.h"
#include "MainFrm.h"
#include <WTLHelper.h>

CAppModule _Module;

namespace {
	DarkModeKind SavedMode() {
		CRegKey key;
		DWORD dark = 0;
		if (key.Open(HKEY_CURRENT_USER, L"Software\\KernelBrowser", KEY_READ) == ERROR_SUCCESS
			&& key.QueryDWORDValue(L"DarkMode", dark) == ERROR_SUCCESS)
			return dark ? DarkModeKind::Dark : DarkModeKind::Light;
		return WTLHelper::IsSystemInDarkMode() ? DarkModeKind::Dark : DarkModeKind::Light;
	}

	// KernelBrowser.exe [location] [file[:line]]
	void ParseCommandLine(CMainFrame& frame) {
		int argc = 0;
		auto argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
		if (!argv)
			return;
		std::wstring location, file;
		if (argc > 1)
			location = argv[1];
		if (argc > 2)
			file = argv[2];
		::LocalFree(argv);
		if (location.empty())
			return;

		int line = 0;
		if (auto colon = file.find_last_of(L':'); colon != std::wstring::npos && colon > 1) {
			line = _wtoi(file.c_str() + colon + 1);
			file.resize(colon);
		}
		std::replace(file.begin(), file.end(), L'\\', L'/');
		int len = ::WideCharToMultiByte(CP_UTF8, 0, file.c_str(), static_cast<int>(file.size()), nullptr, 0, nullptr, nullptr);
		std::string utf8(len, '\0');
		::WideCharToMultiByte(CP_UTF8, 0, file.c_str(), static_cast<int>(file.size()), utf8.data(), len, nullptr, nullptr);
		frame.SetStartup(location, utf8, line);
	}

	int Run(int nCmdShow) {
		CMessageLoop theLoop;
		_Module.AddMessageLoop(&theLoop);

		CMainFrame wndMain;
		ParseCommandLine(wndMain);
		if (wndMain.CreateEx() == nullptr) {
			ATLTRACE(L"Main window creation failed!\n");
			return 0;
		}
		wndMain.ShowWindow(nCmdShow);

		int result = theLoop.Run();
		_Module.RemoveMessageLoop();
		return result;
	}
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int nCmdShow) {
	HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
	ATLASSERT(SUCCEEDED(hr));

	AtlInitCommonControls(ICC_BAR_CLASSES | ICC_COOL_CLASSES | ICC_TREEVIEW_CLASSES | ICC_TAB_CLASSES | ICC_USEREX_CLASSES | ICC_LINK_CLASS);
	Scintilla_RegisterClasses(hInstance);

	hr = _Module.Init(nullptr, hInstance);
	ATLASSERT(SUCCEEDED(hr));

	WTLHelper::InitDarkMode(SavedMode());

	int result = Run(nCmdShow);

	_Module.Term();
	Scintilla_ReleaseResources();
	::CoUninitialize();
	return result;
}
