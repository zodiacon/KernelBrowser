#pragma once

#include <TextSearch.h>
#include <WTLHelper.h>
#include "Utf8.h"

//
// The bar over a source view for finding in the file (Ctrl+F): the text, Match case / Whole word / Regular expression
// toggles, previous / next, close, and "3 of 120". It's the view's tool bar (CFrameWindowImpl::UpdateLayout puts it
// on top): on WM_SIZE with no size it stretches itself over the parent's width.
//
class CFindBar : public CWindowImpl<CFindBar> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_FindBar", CS_HREDRAW | CS_VREDRAW, -1)

	struct IHost {
		virtual void OnFind(int direction) = 0;     // 0: the text or an option changed; 1 next; -1 previous
		virtual void OnFindClose() = 0;
	};

	enum { IdText = 1, IdCase, IdWord, IdRegex, IdPrev, IdNext, IdClose };

	CFindBar() : m_Edit(this, 1) {}

	// font: the interface font, the frame's (it outlives the bar)
	HWND Create(HWND parent, IHost* host, HFONT font) {
		m_Host = host;
		m_Font = font;
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);

		m_Edit.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, IdText);
		auto toggle = [&](UINT id, PCWSTR text, PCWSTR tip) {
			CButton button;
			button.Create(m_hWnd, rcDefault, text, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_PUSHLIKE, 0, id);
			button.SetFont(m_Font);
			AddTip(button, tip);
		};
		auto push = [&](UINT id, PCWSTR text, PCWSTR tip) {
			CButton button;
			button.Create(m_hWnd, rcDefault, text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, id);
			button.SetFont(m_Font);
			AddTip(button, tip);
		};
		m_Tips.Create(m_hWnd, nullptr, nullptr, TTS_ALWAYSTIP | TTS_NOPREFIX);
		m_Edit.SetFont(m_Font);
		m_Edit.SendMessage(EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Find in this file"));
		toggle(IdCase, L"Aa", L"Match case");
		toggle(IdWord, L"W", L"Whole word");
		toggle(IdRegex, L".*", L"Regular expression");
		push(IdPrev, L"↑", L"Previous (Shift+F3, Shift+Enter)");
		push(IdNext, L"↓", L"Next (F3, Enter)");
		push(IdClose, L"✕", L"Close (Escape)");
		return m_hWnd;
	}

	SearchOptions Options() const {
		SearchOptions options;
		CString text;
		m_Edit.GetWindowText(text);
		options.Pattern = ToUtf8(text.GetString());
		options.MatchCase = IsDlgButtonChecked(IdCase) == BST_CHECKED;
		options.WholeWord = IsDlgButtonChecked(IdWord) == BST_CHECKED;
		options.Regex = IsDlgButtonChecked(IdRegex) == BST_CHECKED;
		return options;
	}

	void SetText(std::wstring const& text) {
		m_Setting = true;
		m_Edit.SetWindowText(text.c_str());
		m_Setting = false;
	}

	void FocusText() {
		m_Edit.SetFocus();
		m_Edit.SetSel(0, -1);
	}

	// a new interface font: the parent lays the bar out again (its height follows the font)
	void SetFont(HFONT font) {
		m_Font = font;
		m_Edit.SetFont(font);
		for (UINT id = IdCase; id <= IdClose; id++)
			::SendMessage(GetDlgItem(id), WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
		Invalidate();
	}

	void SetStatus(std::wstring status) {
		m_Status = std::move(status);
		Invalidate();
	}

	BEGIN_MSG_MAP(CFindBar)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		COMMAND_HANDLER(IdText, EN_CHANGE, OnTextChanged)
		COMMAND_ID_HANDLER(IdCase, OnOption)
		COMMAND_ID_HANDLER(IdWord, OnOption)
		COMMAND_ID_HANDLER(IdRegex, OnOption)
		COMMAND_ID_HANDLER(IdPrev, OnStep)
		COMMAND_ID_HANDLER(IdNext, OnStep)
		COMMAND_ID_HANDLER(IdClose, OnClose)
	ALT_MSG_MAP(1)  // the text box
		MESSAGE_HANDLER(WM_KEYDOWN, OnEditKeyDown)
		MESSAGE_HANDLER(WM_CHAR, OnEditChar)
	END_MSG_MAP()

private:
	int Scale(int value) const {
		return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96);
	}

	void AddTip(HWND control, PCWSTR text) {
		CToolInfo info(TTF_IDISHWND | TTF_SUBCLASS, control, 0, nullptr, const_cast<PWSTR>(text));
		info.hwnd = m_hWnd;
		info.uId = reinterpret_cast<UINT_PTR>(control);
		m_Tips.AddTool(&info);
	}

	int BarHeight() const {
		CClientDC dc(m_hWnd);
		auto old = dc.SelectFont(m_Font);
		TEXTMETRIC tm{};
		dc.GetTextMetrics(&tm);
		dc.SelectFont(old);
		return tm.tmHeight + Scale(14);
	}

	void Layout(int width, int height) {
		int pad = Scale(4), h = height - 2 * pad, x = pad;
		m_Edit.SetWindowPos(nullptr, x, pad, Scale(300), h, SWP_NOZORDER | SWP_NOACTIVATE);
		x += Scale(300) + pad;
		for (UINT id = IdCase; id <= IdClose; id++) {
			if (id == IdPrev)
				x += pad * 2;
			::SetWindowPos(GetDlgItem(id), nullptr, id == IdClose ? width - pad - h : x, pad, h, h, SWP_NOZORDER | SWP_NOACTIVATE);
			x += h + Scale(2);
		}
		m_StatusX = x + pad * 2;
	}

	LRESULT OnSize(UINT, WPARAM, LPARAM lParam, BOOL&) {
		if (lParam == 0) {
			// from the frame's UpdateLayout: over the parent's width, at the top
			CRect rc;
			GetParent().GetClientRect(&rc);
			SetWindowPos(nullptr, 0, 0, rc.Width(), BarHeight(), SWP_NOZORDER | SWP_NOACTIVATE);
			return 0;
		}
		Layout(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
		return 0;
	}

	LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL&) {
		CPaintDC dc(m_hWnd);
		CRect rc;
		GetClientRect(&rc);
		auto dark = WTLHelper::IsDarkMode();
		dc.FillSolidRect(&rc, dark ? DarkMode::getBackgroundColor() : ::GetSysColor(COLOR_BTNFACE));
		dc.SetBkMode(TRANSPARENT);
		dc.SetTextColor(dark ? DarkMode::getTextColor() : ::GetSysColor(COLOR_BTNTEXT));
		auto old = dc.SelectFont(m_Font);
		rc.left = m_StatusX;
		dc.DrawText(m_Status.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		dc.SelectFont(old);
		return 0;
	}

	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&) {
		return 1;
	}

	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& bHandled) {
		Invalidate();
		bHandled = FALSE;
		return 0;
	}

	LRESULT OnTextChanged(WORD, WORD, HWND, BOOL&) {
		if (!m_Setting)
			m_Host->OnFind(0);
		return 0;
	}

	LRESULT OnOption(WORD, WORD, HWND, BOOL&) {
		m_Host->OnFind(0);
		m_Edit.SetFocus();
		return 0;
	}

	LRESULT OnStep(WORD, WORD id, HWND, BOOL&) {
		m_Host->OnFind(id == IdNext ? 1 : -1);
		return 0;
	}

	LRESULT OnClose(WORD, WORD, HWND, BOOL&) {
		m_Host->OnFindClose();
		return 0;
	}

	LRESULT OnEditKeyDown(UINT, WPARAM key, LPARAM, BOOL& bHandled) {
		if (key == VK_RETURN) {
			m_Host->OnFind(::GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
			return 0;
		}
		if (key == VK_ESCAPE) {
			m_Host->OnFindClose();
			return 0;
		}
		bHandled = FALSE;
		return 0;
	}

	LRESULT OnEditChar(UINT, WPARAM ch, LPARAM, BOOL& bHandled) {
		bHandled = ch == L'\r' || ch == 27;   // no beep
		return 0;
	}

	IHost* m_Host{ nullptr };
	CContainedWindowT<CEdit> m_Edit;
	CToolTipCtrl m_Tips;
	HFONT m_Font{ nullptr };
	std::wstring m_Status;
	int m_StatusX{ 0 };
	bool m_Setting{ false };
};
