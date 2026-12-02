#pragma once

#include <WTLHelper.h>

//
// The rebar's one band: "Version [combo]  Architecture [combo]". It draws its own labels in the current mode's
// colors (a rebar band's text isn't themed in dark mode) and forwards the combos' commands to the frame.
//
class CToolPanel : public CWindowImpl<CToolPanel> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_ToolPanel", CS_HREDRAW | CS_VREDRAW, -1)

	CComboBox Version, Arch;

	HWND Create(HWND parent, HWND owner, HFONT font, UINT versionId, UINT archId) {
		m_Owner = owner;
		m_Font = font;
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN);
		Version.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST, 0, versionId);
		Arch.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_SORT, 0, archId);
		Version.SetFont(font);
		Arch.SetFont(font);

		CRect rc;
		Version.GetWindowRect(&rc);
		auto height = rc.Height() + Scale(6);
		SetWindowPos(nullptr, 0, 0, Scale(520), height, SWP_NOMOVE | SWP_NOZORDER);
		Layout();
		return m_hWnd;
	}

	// a new font: the combos and labels take it, the panel its height (the frame updates the rebar band)
	void SetFont(HFONT font) {
		m_Font = font;
		Version.SetFont(font);
		Arch.SetFont(font);
		CRect rc;
		Version.GetWindowRect(&rc);
		SetWindowPos(nullptr, 0, 0, Scale(520), rc.Height() + Scale(6), SWP_NOMOVE | SWP_NOZORDER);
		Layout();
		// as wide as the labels and combos now need
		CRect arch;
		Arch.GetWindowRect(&arch);
		ScreenToClient(&arch);
		SetWindowPos(nullptr, 0, 0, std::max<int>(Scale(520), arch.right + Scale(6)), rc.Height() + Scale(6), SWP_NOMOVE | SWP_NOZORDER);
		Invalidate();
	}

	int Height() const {
		CRect rc;
		GetWindowRect(&rc);
		return rc.Height();
	}

	BEGIN_MSG_MAP(CToolPanel)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_COMMAND, OnCommand)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
	END_MSG_MAP()

private:
	static constexpr PCWSTR VersionLabel = L"Version";
	static constexpr PCWSTR ArchLabel = L"Architecture";

	int Scale(int value) const {
		return ::MulDiv(value, m_hWnd ? ::GetDpiForWindow(m_hWnd) : ::GetDpiForSystem(), 96);
	}

	int TextWidth(PCWSTR text) {
		CClientDC dc(m_hWnd);
		auto old = dc.SelectFont(m_Font);
		SIZE size{};
		dc.GetTextExtent(text, -1, &size);
		dc.SelectFont(old);
		return size.cx;
	}

	void Layout() {
		if (!Version)
			return;
		CRect client;
		GetClientRect(&client);
		CRect rc;
		Version.GetWindowRect(&rc);
		auto top = (client.Height() - rc.Height()) / 2;

		auto x = Scale(6);
		m_VersionLabelX = x;
		x += TextWidth(VersionLabel) + Scale(6);
		Version.SetWindowPos(nullptr, x, top, Scale(170), Scale(400), SWP_NOZORDER);
		x += Scale(170) + Scale(18);
		m_ArchLabelX = x;
		x += TextWidth(ArchLabel) + Scale(6);
		Arch.SetWindowPos(nullptr, x, top, Scale(120), Scale(400), SWP_NOZORDER);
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
		CRect label(m_VersionLabelX, 0, m_ArchLabelX, rc.bottom);
		dc.DrawText(VersionLabel, -1, &label, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
		label.left = m_ArchLabelX;
		label.right = rc.right;
		dc.DrawText(ArchLabel, -1, &label, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
		dc.SelectFont(old);
		return 0;
	}

	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&) {
		return 1;
	}

	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&) {
		Layout();
		Invalidate();
		return 0;
	}

	LRESULT OnCommand(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL&) {
		return ::SendMessage(m_Owner, uMsg, wParam, lParam);
	}

	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& bHandled) {
		Invalidate();
		bHandled = FALSE;
		return 0;
	}

	HWND m_Owner{ nullptr };
	HFONT m_Font{ nullptr };
	int m_VersionLabelX{ 0 }, m_ArchLabelX{ 0 };
};
