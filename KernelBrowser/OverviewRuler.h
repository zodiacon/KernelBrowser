#pragma once

#include <WTLHelper.h>
#include <functional>
#include <vector>

//
// The strip right of an editor: the whole file at once, with marks where the bookmarks, the find bar's matches and
// the search results in the file are, the caret's line, and the visible lines as a band. A click (or a drag) scrolls
// the editor there.
//
class COverviewRuler : public CWindowImpl<COverviewRuler> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_OverviewRuler", CS_HREDRAW | CS_VREDRAW, -1)

	enum class Lane { Bookmarks, Find, Results };

	// the line clicked (or dragged to), 0-based
	std::function<void(uint32_t line)> OnScrollTo;

	static int Width(HWND window) {
		return ::MulDiv(12, static_cast<int>(::GetDpiForWindow(window)), 96);
	}

	void SetLineCount(uint32_t lines) {
		if (lines != m_LineCount) {
			m_LineCount = std::max(lines, 1u);
			Redraw();
		}
	}
	// the caret's line, and the visible lines (the first, and how many)
	void SetView(uint32_t caret, uint32_t firstVisible, uint32_t visible) {
		if (caret != m_Caret || firstVisible != m_FirstVisible || visible != m_Visible) {
			m_Caret = caret;
			m_FirstVisible = firstVisible;
			m_Visible = visible;
			Redraw();
		}
	}
	void SetMarks(Lane lane, std::vector<uint32_t> lines) {
		auto& marks = m_Marks[static_cast<int>(lane)];
		if (marks != lines) {
			marks = std::move(lines);
			Redraw();
		}
	}
	void SetBackground(COLORREF color) {
		m_Back = color;
		Redraw();
	}

	BEGIN_MSG_MAP(COverviewRuler)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_LBUTTONDOWN, OnLButtonDown)
		MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
		MESSAGE_HANDLER(WM_LBUTTONUP, OnLButtonUp)
	END_MSG_MAP()

private:
	void Redraw() {
		if (IsWindow())
			Invalidate(FALSE);
	}

	// a line's y, and a y's line
	int LineToY(uint32_t line, int height) const {
		return static_cast<int>(static_cast<int64_t>(line) * height / m_LineCount);
	}
	uint32_t YToLine(int y, int height) const {
		y = std::clamp(y, 0, std::max(height - 1, 0));
		return static_cast<uint32_t>(static_cast<int64_t>(y) * m_LineCount / std::max(height, 1));
	}

	static COLORREF Mix(COLORREF a, COLORREF b, int percentB) {
		auto mix = [&](int x, int y) { return (x * (100 - percentB) + y * percentB) / 100; };
		return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
	}

	LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL&) {
		CPaintDC paint(m_hWnd);
		CRect rc;
		GetClientRect(&rc);
		CMemoryDC dc(paint, rc);
		bool dark = GetRValue(m_Back) + GetGValue(m_Back) + GetBValue(m_Back) < 384;
		auto contrast = dark ? RGB(255, 255, 255) : RGB(0, 0, 0);
		dc.FillSolidRect(&rc, Mix(m_Back, contrast, 4));
		auto height = rc.Height();
		// the visible lines
		auto top = LineToY(m_FirstVisible, height);
		auto bottom = std::max(LineToY(m_FirstVisible + m_Visible, height), top + 3);
		dc.FillSolidRect(CRect(rc.left, top, rc.right, bottom), Mix(m_Back, contrast, dark ? 14 : 10));
		// the marks: each lane a third of the width (results on the right, as a scroll bar's)
		auto markHeight = std::max(2, ::MulDiv(2, static_cast<int>(::GetDpiForWindow(m_hWnd)), 96));
		static constexpr COLORREF colors[] = { RGB(0x3B, 0x8E, 0xEA), RGB(0xE0, 0xA0, 0x30), RGB(0xC0, 0x60, 0xD0) };
		auto third = rc.Width() / 3;
		for (int lane = 0; lane < 3; lane++) {
			CRect laneRect(rc.left + third * lane, 0, lane == 2 ? rc.right : rc.left + third * (lane + 1), 0);
			for (auto line : m_Marks[lane]) {
				auto y = LineToY(line, height);
				dc.FillSolidRect(CRect(laneRect.left, y, laneRect.right, y + markHeight), colors[lane]);
			}
		}
		// the caret's line, across
		auto caret = LineToY(m_Caret, height);
		dc.FillSolidRect(CRect(rc.left, caret, rc.right, caret + markHeight), Mix(m_Back, contrast, 70));
		return 0;
	}

	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&) {
		return 1;
	}

	void ScrollTo(int y) {
		CRect rc;
		GetClientRect(&rc);
		if (OnScrollTo)
			OnScrollTo(YToLine(y, rc.Height()));
	}

	LRESULT OnLButtonDown(UINT, WPARAM, LPARAM lParam, BOOL&) {
		SetCapture();
		ScrollTo(GET_Y_LPARAM(lParam));
		return 0;
	}

	LRESULT OnMouseMove(UINT, WPARAM wParam, LPARAM lParam, BOOL&) {
		if ((wParam & MK_LBUTTON) && ::GetCapture() == m_hWnd)
			ScrollTo(GET_Y_LPARAM(lParam));
		return 0;
	}

	LRESULT OnLButtonUp(UINT, WPARAM, LPARAM, BOOL&) {
		if (::GetCapture() == m_hWnd)
			::ReleaseCapture();
		return 0;
	}

	uint32_t m_LineCount{ 1 }, m_Caret{ 0 }, m_FirstVisible{ 0 }, m_Visible{ 0 };
	std::vector<uint32_t> m_Marks[3];
	COLORREF m_Back{ RGB(30, 30, 30) };
};
