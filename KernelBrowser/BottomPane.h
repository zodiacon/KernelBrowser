#pragma once

#include <WTLHelper.h>

//
// The pane under the editors: tabs over its pages (the search results, the call hierarchy). The pages are its
// children and handle their own controls' notifications.
//
class CBottomPane : public CWindowImpl<CBottomPane> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_BottomPane", CS_HREDRAW | CS_VREDRAW, -1)

	HWND Create(HWND parent, HFONT font) {
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_Tab.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TCS_FOCUSNEVER, 0, IdTab);
		m_Tab.SetFont(font);
		return m_hWnd;
	}

	// a child of this window
	void AddPage(HWND page, PCWSTR title) {
		m_Tab.InsertItem(m_Tab.GetItemCount(), title);
		m_Pages.push_back(page);
		::ShowWindow(page, m_Pages.size() == 1 ? SW_SHOW : SW_HIDE);
		Layout();
	}

	void ShowPage(int index) {
		if (index < 0 || index >= static_cast<int>(m_Pages.size()))
			return;
		m_Tab.SetCurSel(index);
		Select(index);
	}

	void SetFont(HFONT font) {
		m_Tab.SetFont(font);
		Layout();
	}

	int ActivePage() const {
		return m_Tab.GetCurSel();
	}

	// a page the user switched to (a tab clicked)
	std::function<void(int page)> OnPageShown;

	BEGIN_MSG_MAP(CBottomPane)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		NOTIFY_HANDLER(IdTab, TCN_SELCHANGE, OnSelChange)
	END_MSG_MAP()

private:
	enum { IdTab = 1 };

	void Select(int index) {
		for (int i = 0; i < static_cast<int>(m_Pages.size()); i++)
			::ShowWindow(m_Pages[i], i == index ? SW_SHOW : SW_HIDE);
		Layout();
	}

	void Layout() {
		if (!m_Tab)
			return;
		CRect rc;
		GetClientRect(&rc);
		m_Tab.SetWindowPos(nullptr, &rc, SWP_NOZORDER | SWP_NOACTIVATE);
		CRect page(rc);
		m_Tab.AdjustRect(FALSE, &page);
		page.left = rc.left;
		page.right = rc.right;
		page.bottom = rc.bottom;
		for (auto hwnd : m_Pages) {
			::SetWindowPos(hwnd, HWND_TOP, page.left, page.top, page.Width(), page.Height(), SWP_NOACTIVATE);
		}
	}

	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&) {
		Layout();
		return 0;
	}

	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&) {
		return 1;
	}

	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
		auto index = m_Tab.GetCurSel();
		if (index >= 0 && index < static_cast<int>(m_Pages.size()))
			::SetFocus(m_Pages[index]);
		return 0;
	}

	LRESULT OnSelChange(int, LPNMHDR, BOOL&) {
		Select(m_Tab.GetCurSel());
		if (OnPageShown)
			OnPageShown(m_Tab.GetCurSel());
		return 0;
	}

	CTabCtrl m_Tab;
	std::vector<HWND> m_Pages;
};
