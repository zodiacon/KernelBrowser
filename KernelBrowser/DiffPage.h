#pragma once

#include <DiffView.h>
#include "Utf8.h"

//
// A tab comparing a file in two versions: WTLHelper's DiffView, side by side, the older on the left. It deletes itself
// when the tab goes, telling the frame first.
//
class CDiffPage : public CWindowImpl<CDiffPage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_DiffPage", CS_HREDRAW | CS_VREDRAW, -1)

	std::function<void(CDiffPage*)> OnDestroyed;

	HWND Create(HWND parent, std::string path, std::string leftVersion, std::string rightVersion,
		std::string const& left, std::string const& right, HFONT font, int tabSize, std::string const& leftPath = {}) {
		m_Path = std::move(path);
		m_Left = std::move(leftVersion);
		m_Right = std::move(rightVersion);
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_Diff.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP);
		if (font)
			m_Diff.SetFont(font);
		m_Diff.SetTabSize(tabSize);
		// a renamed file: the left side is its old path's
		auto leftTitle = ToWide(std::format("{} ({})", leftPath.empty() ? m_Path : leftPath, m_Left.empty() ? "none" : m_Left));
		auto rightTitle = ToWide(std::format("{} ({})", m_Path, m_Right.empty() ? "none" : m_Right));
		m_Diff.SetTitles(leftTitle.c_str(), rightTitle.c_str());
		auto l = ToWide(left), r = ToWide(right);
		m_Diff.SetTexts(l.c_str(), r.c_str(), static_cast<int>(l.size()), static_cast<int>(r.size()));
		return m_hWnd;
	}

	std::string const& Path() const noexcept { return m_Path; }
	std::wstring Title() const {
		auto slash = m_Path.find_last_of('/');
		auto name = slash == std::string::npos ? m_Path : m_Path.substr(slash + 1);
		return ToWide(std::format("{} ({} → {})", name, m_Left.empty() ? "none" : m_Left, m_Right.empty() ? "none" : m_Right));
	}

	void SetFont(HFONT font) {
		m_Diff.SetFont(font);
	}

	void Copy() {
		m_Diff.Copy();
	}

	void SetTabSize(int columns) {
		m_Diff.SetTabSize(columns);
	}

	// the changes: (left lines removed, right lines added)
	std::pair<size_t, size_t> Counts() const {
		DFVINFO info{};
		m_Diff.GetInfo(&info);
		return { info.deleted, info.inserted };
	}

	BEGIN_MSG_MAP(CDiffPage)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
	END_MSG_MAP()

	void OnFinalMessage(HWND) override {
		if (OnDestroyed)
			OnDestroyed(this);
		delete this;
	}

private:
	LRESULT OnSize(UINT, WPARAM, LPARAM lParam, BOOL&) {
		if (m_Diff)
			m_Diff.SetWindowPos(nullptr, 0, 0, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), SWP_NOZORDER | SWP_NOACTIVATE);
		return 0;
	}

	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
		m_Diff.SetFocus();
		return 0;
	}

	CDiffViewCtrl m_Diff;
	std::string m_Path, m_Left, m_Right;
};
