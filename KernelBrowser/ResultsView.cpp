#include "pch.h"
#include "ResultsView.h"
#include <SortHelper.h>
#include "Utf8.h"

HWND CResultsView::Create(HWND parent, HFONT font, ActivateHandler onActivate) {
	m_Font = font;
	m_OnActivate = std::move(onActivate);
	CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	m_List.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | LVS_REPORT | LVS_OWNERDATA |
		LVS_SINGLESEL | LVS_SHOWSELALWAYS);
	m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
	m_List.SetFont(font);
	m_List.InsertColumn(ColumnNumber, L"Number", LVCFMT_LEFT, 0);
	m_List.InsertColumn(ColumnKind, L"Kind", LVCFMT_LEFT, 0);
	m_List.InsertColumn(ColumnFile, L"File", LVCFMT_LEFT, Scale(340));
	m_List.InsertColumn(ColumnLine, L"Line", LVCFMT_RIGHT, Scale(60));
	m_List.InsertColumn(ColumnText, L"Text", LVCFMT_LEFT, Scale(900));
	return m_hWnd;
}

int CResultsView::Scale(int value) const {
	return ::MulDiv(value, m_hWnd ? ::GetDpiForWindow(m_hWnd) : ::GetDpiForSystem(), 96);
}

int CResultsView::CaptionHeight() const {
	CClientDC dc(m_hWnd);
	auto old = dc.SelectFont(m_Font);
	TEXTMETRIC tm{};
	dc.GetTextMetrics(&tm);
	dc.SelectFont(old);
	return tm.tmHeight + Scale(8);
}

void CResultsView::Layout() {
	if (!m_List)
		return;
	CRect rc;
	GetClientRect(&rc);
	rc.top = std::min<LONG>(rc.bottom, CaptionHeight());
	m_List.SetWindowPos(nullptr, &rc, SWP_NOZORDER | SWP_NOACTIVATE);
}

void CResultsView::Begin(std::wstring title, Classifier classify, std::wstring numberHeader, int kindWidth) {
	m_Title = std::move(title);
	m_Status = L"Searching...";
	m_Classify = std::move(classify);
	m_Rows.clear();
	m_Generation++;
	m_List.SetItemCount(0);
	m_KindWidth = kindWidth;
	m_List.SetColumnWidth(ColumnKind, m_Classify || !numberHeader.empty() ? Scale(kindWidth) : 0);
	if (!numberHeader.empty()) {
		LVCOLUMNW column{ LVCF_TEXT };
		column.pszText = numberHeader.data();
		m_List.SetColumn(ColumnNumber, &column);
	}
	m_List.SetColumnWidth(ColumnNumber, numberHeader.empty() ? 0 : Scale(70));
	m_SortColumn = -1;
	ShowSortArrow();
	Invalidate();
}

void CResultsView::SortRows() {
	if (m_SortColumn < 0)
		return;
	// the selected hit stays selected
	auto selected = m_List.GetSelectedIndex();
	std::optional<SearchHit> keep;
	if (selected >= 0 && selected < static_cast<int>(m_Rows.size()))
		keep = m_Rows[selected].Hit;
	// SortHelper's comparisons (strings without case, numbers as numbers); a stable sort, so rows that compare equal
	// keep their order (by file and line, from Finish)
	auto column = m_SortColumn;
	auto ascending = m_SortAscending;
	std::ranges::stable_sort(m_Rows, [column, ascending](Row const& a, Row const& b) {
		switch (column) {
			case ColumnNumber:
				return SortHelper::Sort(a.Info.Number.value_or(INT64_MAX), b.Info.Number.value_or(INT64_MAX), ascending);
			case ColumnKind:
				return SortHelper::Sort(a.Info.Kind, b.Info.Kind, ascending);
			case ColumnFile:
				return SortHelper::Sort(a.Hit.Path, b.Hit.Path, ascending);
			case ColumnLine:
				return SortHelper::Sort(a.Hit.Line, b.Hit.Line, ascending);
			case ColumnText:
				return SortHelper::Sort(a.Hit.Text, b.Hit.Text, ascending);
			default:
				return false;
		}
		});
	m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
	if (keep) {
		auto it = std::ranges::find_if(m_Rows, [&](Row const& r) {
			return r.Hit.Path == keep->Path && r.Hit.Line == keep->Line && r.Hit.Column == keep->Column && r.Hit.Text == keep->Text; });
		if (it != m_Rows.end()) {
			auto index = static_cast<int>(it - m_Rows.begin());
			m_List.SetItemState(index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
			m_List.EnsureVisible(index, FALSE);
		}
	}
	m_List.Invalidate();
}

void CResultsView::ShowSortArrow() {
	auto header = m_List.GetHeader();
	for (int i = 0; i < header.GetItemCount(); i++) {
		HDITEMW item{ HDI_FORMAT };
		header.GetItem(i, &item);
		item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
		if (i == m_SortColumn)
			item.fmt |= m_SortAscending ? HDF_SORTUP : HDF_SORTDOWN;
		header.SetItem(i, &item);
	}
}

LRESULT CResultsView::OnColumnClick(int, LPNMHDR hdr, BOOL&) {
	auto column = reinterpret_cast<NMLISTVIEW*>(hdr)->iSubItem;
	m_SortAscending = column == m_SortColumn ? !m_SortAscending : true;
	m_SortColumn = column;
	SortRows();
	ShowSortArrow();
	return 0;
}

void CResultsView::Add(std::vector<SearchHit>&& hits) {
	m_Rows.reserve(m_Rows.size() + hits.size());
	for (auto& hit : hits) {
		auto rowClass = m_Classify ? m_Classify(hit) : Class{};
		m_Rows.push_back({ std::move(hit), std::move(rowClass) });
	}
	m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
	m_Generation++;
}

void CResultsView::Add(std::vector<std::pair<SearchHit, Class>>&& rows) {
	m_Rows.reserve(m_Rows.size() + rows.size());
	// rows with their kinds given show the Kind column, as a classifier's do
	if (m_List.GetColumnWidth(ColumnKind) == 0 && std::ranges::any_of(rows, [](auto const& row) { return !row.second.Kind.empty(); }))
		m_List.SetColumnWidth(ColumnKind, Scale(m_KindWidth));
	for (auto& [hit, rowClass] : rows)
		m_Rows.push_back({ std::move(hit), std::move(rowClass) });
	m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
	m_Generation++;
}

void CResultsView::SetStatus(std::wstring status) {
	m_Status = std::move(status);
	CRect rc;
	GetClientRect(&rc);
	rc.bottom = CaptionHeight();
	InvalidateRect(&rc);
}

void CResultsView::Finish() {
	std::ranges::stable_sort(m_Rows, [](Row const& a, Row const& b) {
		if (a.Info.Rank != b.Info.Rank)
			return a.Info.Rank < b.Info.Rank;
		if (auto c = a.Hit.Path <=> b.Hit.Path; c != 0)
			return c < 0;
		return std::tie(a.Hit.Line, a.Hit.Column) < std::tie(b.Hit.Line, b.Hit.Column);
		});
	m_List.SetItemCountEx(static_cast<int>(m_Rows.size()), LVSICF_NOSCROLL);
	// nothing selected: F8 then goes to the first
	m_List.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
	SortRows();     // a header clicked while it ran
	m_List.Invalidate();
	if (!m_Rows.empty())
		m_List.EnsureVisible(0, FALSE);
}

std::string CResultsView::Text(bool selectedOnly) const {
	std::string text;
	auto selected = m_List.GetSelectedIndex();
	for (int i = 0; i < static_cast<int>(m_Rows.size()); i++) {
		if (selectedOnly && i != selected)
			continue;
		auto const& hit = m_Rows[i].Hit;
		text += std::format("{}:{}: {}\r\n", hit.Path, hit.Line + 1, hit.Text);
	}
	return text;
}

bool CResultsView::Step(int direction) {
	if (m_Rows.empty())
		return false;
	auto count = static_cast<int>(m_Rows.size());
	auto current = m_List.GetSelectedIndex();
	int next = current < 0 ? (direction > 0 ? 0 : count - 1) : current + direction;
	if (next < 0 || next >= count)
		return false;
	m_List.SelectItem(next);
	m_List.EnsureVisible(next, FALSE);
	Activate(next);
	return true;
}

void CResultsView::Activate(int index) {
	if (index >= 0 && index < static_cast<int>(m_Rows.size()) && m_OnActivate)
		m_OnActivate(m_Rows[index].Hit);
}

LRESULT CResultsView::OnGetDispInfo(int, LPNMHDR hdr, BOOL&) {
	auto info = reinterpret_cast<NMLVDISPINFOW*>(hdr);
	auto& item = info->item;
	if (!(item.mask & LVIF_TEXT) || item.iItem < 0 || item.iItem >= static_cast<int>(m_Rows.size()))
		return 0;
	auto const& row = m_Rows[item.iItem];
	switch (item.iSubItem) {
		case ColumnNumber:
			m_Buffer = row.Info.Number ? std::to_wstring(*row.Info.Number) : std::wstring();
			break;
		case ColumnKind:
			m_Buffer = row.Info.Kind;
			break;
		case ColumnFile:
			m_Buffer = ToWide(row.Hit.Path);
			break;
		case ColumnLine:
			m_Buffer = std::to_wstring(row.Hit.Line + 1);
			break;
		case ColumnText:
			m_Buffer = ShownText(row.Hit).Text;
			break;
		default:
			m_Buffer.clear();
	}
	item.pszText = m_Buffer.data();
	return 0;
}

CResultsView::Shown CResultsView::ShownText(SearchHit const& hit) {
	// the line without its indentation, tabs as spaces; the match's bytes mapped to characters
	std::string_view text = hit.Text;
	size_t indent = 0;
	while (indent < text.size() && (text[indent] == ' ' || text[indent] == '\t'))
		indent++;
	Shown shown;
	shown.Text = ToWide(text.substr(indent));
	std::ranges::replace(shown.Text, L'\t', L' ');
	if (hit.Column >= indent && hit.Column <= text.size()) {
		shown.MatchStart = ToWide(text.substr(indent, hit.Column - indent)).size();
		auto end = std::min<size_t>(hit.Column + hit.Length, text.size());
		shown.MatchLength = ToWide(text.substr(hit.Column, end - hit.Column)).size();
	}
	return shown;
}

LRESULT CResultsView::OnCustomDraw(int, LPNMHDR hdr, BOOL& bHandled) {
	if (hdr->hwndFrom != m_List) {
		bHandled = FALSE;
		return CDRF_DODEFAULT;
	}
	auto cd = reinterpret_cast<NMLVCUSTOMDRAW*>(hdr);
	switch (cd->nmcd.dwDrawStage) {
		case CDDS_PREPAINT:
			return CDRF_NOTIFYITEMDRAW;
		case CDDS_ITEMPREPAINT:
			return CDRF_NOTIFYSUBITEMDRAW;
		case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
			// the Text column draws its match highlighted; a selected row is left to the list (its theme's colors)
			auto index = static_cast<int>(cd->nmcd.dwItemSpec);
			if (cd->iSubItem != ColumnText || index < 0 || index >= static_cast<int>(m_Rows.size()) ||
				(m_List.GetItemState(index, LVIS_SELECTED) & LVIS_SELECTED))
				return CDRF_DODEFAULT;
			auto shown = ShownText(m_Rows[index].Hit);
			if (shown.MatchLength == 0)
				return CDRF_DODEFAULT;

			CDCHandle dc(cd->nmcd.hdc);
			CRect rc;
			m_List.GetSubItemRect(index, ColumnText, LVIR_BOUNDS, &rc);
			auto dark = WTLHelper::IsDarkMode();
			auto back = m_List.GetBkColor();
			dc.FillSolidRect(&rc, back == CLR_NONE ? ::GetSysColor(COLOR_WINDOW) : back);
			rc.left += Scale(6);
			rc.right -= Scale(2);
			auto old = dc.SelectFont(m_Font);
			dc.SetBkMode(TRANSPARENT);
			auto draw = [&](std::wstring_view piece, COLORREF color, COLORREF back) {
				if (piece.empty() || rc.left >= rc.right)
					return;
				CRect measure(rc);
				dc.DrawText(piece.data(), static_cast<int>(piece.size()), &measure, DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT);
				CRect box(rc.left, rc.top + 1, std::min(rc.left + measure.Width(), rc.right), rc.bottom - 1);
				if (back != CLR_NONE)
					dc.FillSolidRect(&box, back);
				dc.SetTextColor(color);
				dc.DrawText(piece.data(), static_cast<int>(piece.size()), &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
				rc.left += measure.Width();
			};
			std::wstring_view text = shown.Text;
			auto start = std::min(shown.MatchStart, text.size());
			auto length = std::min(shown.MatchLength, text.size() - start);
			auto fore = m_List.GetTextColor();
			if (fore == CLR_NONE || fore == CLR_DEFAULT)
				fore = ::GetSysColor(COLOR_WINDOWTEXT);
			draw(text.substr(0, start), fore, CLR_NONE);
			draw(text.substr(start, length), dark ? RGB(255, 255, 255) : RGB(0, 0, 0), dark ? RGB(119, 88, 18) : RGB(255, 214, 120));
			draw(text.substr(start + length), fore, CLR_NONE);
			dc.SelectFont(old);
			return CDRF_SKIPDEFAULT;
		}
	}
	return CDRF_DODEFAULT;
}

LRESULT CResultsView::OnItemActivate(int, LPNMHDR hdr, BOOL&) {
	Activate(reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem);
	return 0;
}

LRESULT CResultsView::OnPaint(UINT, WPARAM, LPARAM, BOOL&) {
	CPaintDC dc(m_hWnd);
	CRect rc;
	GetClientRect(&rc);
	rc.bottom = CaptionHeight();
	auto dark = WTLHelper::IsDarkMode();
	dc.FillSolidRect(&rc, dark ? DarkMode::getBackgroundColor() : ::GetSysColor(COLOR_BTNFACE));
	dc.SetBkMode(TRANSPARENT);
	auto old = dc.SelectFont(m_Font);
	rc.left += Scale(6);
	rc.right -= Scale(6);
	dc.SetTextColor(dark ? DarkMode::getTextColor() : ::GetSysColor(COLOR_BTNTEXT));
	dc.DrawText(m_Title.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
	CRect measure(rc);
	dc.DrawText(m_Title.c_str(), -1, &measure, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
	rc.left = measure.right + Scale(16);
	dc.SetTextColor(dark ? DarkMode::getDisabledTextColor() : ::GetSysColor(COLOR_GRAYTEXT));
	dc.DrawText(m_Status.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
	dc.SelectFont(old);
	return 0;
}

LRESULT CResultsView::OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&) {
	return 1;
}

LRESULT CResultsView::OnSize(UINT, WPARAM, LPARAM, BOOL&) {
	Layout();
	return 0;
}

LRESULT CResultsView::OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
	m_List.SetFocus();
	return 0;
}

LRESULT CResultsView::OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& bHandled) {
	Invalidate();
	bHandled = FALSE;
	return 0;
}
