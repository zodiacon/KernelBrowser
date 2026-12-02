#pragma once

#define WINVER          0x0A00
#define _WIN32_WINNT    0x0A00
#define _WIN32_IE       0x0A00
#define NOMINMAX

#include <atlbase.h>
#include <atlapp.h>
#include <atlstr.h>

extern CAppModule _Module;

#include <atlwin.h>
#include <atlframe.h>
#include <atlctrls.h>
#include <atldlgs.h>
#include <atlctrlx.h>
#include <atlsplit.h>
#include <atlctrlw.h>
#include <atltypes.h>
#include <atltheme.h>
#include <atlcrack.h>
#include <shellapi.h>
#include <shlobj.h>

#include <scintilla/ILexer.h>
#include <scintilla/Scintilla.h>
#include <lexilla/Lexilla.h>
#include <lexilla/SciLexer.h>

#include <algorithm>
#include <deque>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
