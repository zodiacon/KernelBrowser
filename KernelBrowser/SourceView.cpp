#include "pch.h"
#include "SourceView.h"
#include "Utf8.h"

namespace {
	constexpr int IndicatorLink = 8;        // the underline
	constexpr int IndicatorLinkText = 9;    // the link's text color

	constexpr int MarginLineNumbers = 0;
	constexpr int MarginSpacer = 1;
	constexpr int MarginFold = 2;

	constexpr char const* Keywords =
		"auto break case char const continue default do double else enum extern float for goto if inline int long "
		"register restrict return short signed sizeof static struct switch typedef union unsigned void volatile while "
		"_Alignas _Alignof _Atomic _Bool _Complex _Generic _Noreturn _Static_assert _Thread_local asm __asm__ "
		"typeof __typeof__ typeof_unqual __auto_type bool true false NULL";

	constexpr char const* Types =
		"u8 u16 u32 u64 s8 s16 s32 s64 __u8 __u16 __u32 __u64 __s8 __s16 __s32 __s64 "
		"__le16 __le32 __le64 __be16 __be32 __be64 uint8_t uint16_t uint32_t uint64_t int8_t int16_t int32_t int64_t "
		"size_t ssize_t loff_t off_t pid_t uid_t gid_t kuid_t kgid_t dev_t umode_t mode_t fmode_t gfp_t slab_flags_t "
		"phys_addr_t dma_addr_t resource_size_t uintptr_t intptr_t ptrdiff_t atomic_t atomic64_t atomic_long_t "
		"refcount_t spinlock_t raw_spinlock_t rwlock_t seqlock_t seqcount_t wait_queue_head_t ktime_t time64_t "
		"sector_t blk_status_t vm_fault_t vm_flags_t pgoff_t pte_t pmd_t pud_t p4d_t pgd_t pgprot_t cpumask_t "
		"cpumask_var_t nodemask_t irqreturn_t netdev_tx_t netdev_features_t __poll_t __wsum __sum16 "
		"va_list wchar_t";

	// shown in their own color: the parser blanks these out, the reader shouldn't have to
	constexpr char const* Annotations =
		"__init __exit __initdata __initconst __user __kernel __iomem __percpu __rcu __force __bitwise __must_check "
		"__always_inline noinline __noinline notrace noinstr asmlinkage __visible __read_mostly __ro_after_init "
		"__maybe_unused __always_unused __packed __aligned __weak __cold __hot __pure __section __printf __scanf "
		"__counted_by __randomize_layout __cacheline_aligned __cacheline_aligned_in_smp ____cacheline_aligned "
		"__sched __lockfunc __acquires __releases __must_hold __attribute__ __noreturn __used "
		"likely unlikely READ_ONCE WRITE_ONCE container_of EXPORT_SYMBOL EXPORT_SYMBOL_GPL";

	struct Palette {
		COLORREF Back, Fore, Comment, Keyword, Type, Annotation, String, Number, Preprocessor, Operator;
		COLORREF MarginBack, LineNumber, CaretLine, Selection, Link, Caret, FoldFore, FoldBack;
	};

	constexpr Palette Light = {
		RGB(255, 255, 255), RGB(0, 0, 0), RGB(0, 128, 0), RGB(0, 0, 255), RGB(43, 145, 175), RGB(128, 64, 160),
		RGB(163, 21, 21), RGB(9, 134, 88), RGB(111, 0, 138), RGB(0, 0, 0),
		RGB(245, 245, 245), RGB(43, 145, 175), RGB(240, 244, 252), RGB(173, 214, 255), RGB(0, 102, 204), RGB(0, 0, 0),
		RGB(255, 255, 255), RGB(128, 128, 128),
	};

	constexpr Palette Dark = {
		RGB(30, 30, 30), RGB(212, 212, 212), RGB(106, 153, 85), RGB(86, 156, 214), RGB(78, 201, 176), RGB(197, 134, 192),
		RGB(206, 145, 120), RGB(181, 206, 168), RGB(155, 155, 155), RGB(212, 212, 212),
		RGB(30, 30, 30), RGB(110, 118, 129), RGB(40, 40, 46), RGB(38, 79, 120), RGB(55, 148, 255), RGB(220, 220, 220),
		RGB(30, 30, 30), RGB(160, 160, 160),
	};

	bool IsIdentChar(char c) noexcept {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
	}

	bool IsLinkableStyle(int style) noexcept {
		style &= 0x3f;  // without the inactive (preprocessor-disabled) bit
		return style == SCE_C_IDENTIFIER || style == SCE_C_WORD2 || style == SCE_C_GLOBALCLASS || style == SCE_C_DEFAULT;
	}
}

CSourceView::CSourceView(IMainFrame* frame, std::string path)
	: CFrameView(frame), m_Path(std::move(path)), m_Sci(this, 1) {
}

sptr_t CSourceView::Sci(unsigned message, uptr_t wParam, sptr_t lParam) const {
	return m_SciFn(m_SciPtr, message, wParam, lParam);
}

LRESULT CSourceView::OnCreate(UINT, WPARAM, LPARAM, BOOL& bHandled) {
	auto hSci = ::CreateWindowExW(0, L"Scintilla", nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
		0, 0, 0, 0, m_hWnd, nullptr, _Module.GetModuleInstance(), nullptr);
	if (!hSci)
		return -1;
	m_Sci.SubclassWindow(hSci);
	m_hWndClient = hSci;
	m_SciFn = reinterpret_cast<SciFnDirect>(::SendMessage(hSci, SCI_GETDIRECTFUNCTION, 0, 0));
	m_SciPtr = static_cast<sptr_t>(::SendMessage(hSci, SCI_GETDIRECTPOINTER, 0, 0));

	Sci(SCI_SETTECHNOLOGY, SC_TECHNOLOGY_DIRECTWRITE);
	Sci(SCI_SETCODEPAGE, SC_CP_UTF8);
	Sci(SCI_SETLAYOUTCACHE, SC_CACHE_PAGE);
	Sci(SCI_SETTABWIDTH, 8);        // the kernel's
	Sci(SCI_SETCARETLINEVISIBLEALWAYS, 1);
	Sci(SCI_USEPOPUP, SC_POPUP_TEXT);
	Sci(SCI_SETSCROLLWIDTHTRACKING, 1);
	Sci(SCI_SETSCROLLWIDTH, 1);

	Sci(SCI_SETILEXER, 0, reinterpret_cast<sptr_t>(CreateLexer("cpp")));
	Sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("styling.within.preprocessor"), reinterpret_cast<sptr_t>("1"));
	Sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.cpp.track.preprocessor"), reinterpret_cast<sptr_t>("0"));
	Sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.cpp.escape.sequence"), reinterpret_cast<sptr_t>("1"));
	Sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold"), reinterpret_cast<sptr_t>("1"));
	Sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold.comment"), reinterpret_cast<sptr_t>("1"));
	Sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold.preprocessor"), reinterpret_cast<sptr_t>("1"));
	Sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold.compact"), reinterpret_cast<sptr_t>("0"));
	Sci(SCI_SETKEYWORDS, 0, reinterpret_cast<sptr_t>(Keywords));
	Sci(SCI_SETKEYWORDS, 1, reinterpret_cast<sptr_t>(Types));
	Sci(SCI_SETKEYWORDS, 3, reinterpret_cast<sptr_t>(Annotations));

	Sci(SCI_SETMARGINTYPEN, MarginLineNumbers, SC_MARGIN_NUMBER);
	Sci(SCI_SETMARGINWIDTHN, MarginSpacer, 4);
	Sci(SCI_SETMARGINTYPEN, MarginFold, SC_MARGIN_SYMBOL);
	Sci(SCI_SETMARGINMASKN, MarginFold, SC_MASK_FOLDERS);
	Sci(SCI_SETMARGINWIDTHN, MarginFold, 14);
	Sci(SCI_SETMARGINSENSITIVEN, MarginFold, 1);
	Sci(SCI_SETAUTOMATICFOLD, SC_AUTOMATICFOLD_SHOW | SC_AUTOMATICFOLD_CLICK | SC_AUTOMATICFOLD_CHANGE);
	Sci(SCI_SETFOLDFLAGS, SC_FOLDFLAG_LINEAFTER_CONTRACTED);
	Sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDEROPEN, SC_MARK_BOXMINUS);
	Sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDER, SC_MARK_BOXPLUS);
	Sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDERSUB, SC_MARK_VLINE);
	Sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDERTAIL, SC_MARK_LCORNER);
	Sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDEREND, SC_MARK_BOXPLUSCONNECTED);
	Sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDEROPENMID, SC_MARK_BOXMINUSCONNECTED);
	Sci(SCI_MARKERDEFINE, SC_MARKNUM_FOLDERMIDTAIL, SC_MARK_TCORNER);

	Sci(SCI_INDICSETSTYLE, IndicatorLink, INDIC_PLAIN);
	Sci(SCI_INDICSETUNDER, IndicatorLink, 1);
	Sci(SCI_INDICSETSTYLE, IndicatorLinkText, INDIC_TEXTFORE);

	ApplyColors();

	bHandled = FALSE;
	return 0;
}

void CSourceView::ApplyColors() {
	auto const& p = WTLHelper::IsDarkMode() ? Dark : Light;

	Sci(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<sptr_t>("Cascadia Mono"));
	Sci(SCI_STYLESETSIZEFRACTIONAL, STYLE_DEFAULT, 1050);
	Sci(SCI_STYLESETFORE, STYLE_DEFAULT, p.Fore);
	Sci(SCI_STYLESETBACK, STYLE_DEFAULT, p.Back);
	Sci(SCI_STYLECLEARALL);

	auto style = [&](int id, COLORREF fore, bool bold = false, bool italic = false) {
		Sci(SCI_STYLESETFORE, id, fore);
		Sci(SCI_STYLESETBOLD, id, bold);
		Sci(SCI_STYLESETITALIC, id, italic);
	};
	style(SCE_C_COMMENT, p.Comment);
	style(SCE_C_COMMENTLINE, p.Comment);
	style(SCE_C_COMMENTDOC, p.Comment);
	style(SCE_C_COMMENTLINEDOC, p.Comment);
	style(SCE_C_COMMENTDOCKEYWORD, p.Comment, true);
	style(SCE_C_COMMENTDOCKEYWORDERROR, p.Comment);
	style(SCE_C_PREPROCESSORCOMMENT, p.Comment);
	style(SCE_C_PREPROCESSORCOMMENTDOC, p.Comment);
	style(SCE_C_TASKMARKER, p.Comment, true);
	style(SCE_C_NUMBER, p.Number);
	style(SCE_C_WORD, p.Keyword);
	style(SCE_C_WORD2, p.Type);
	style(SCE_C_GLOBALCLASS, p.Annotation);
	style(SCE_C_STRING, p.String);
	style(SCE_C_CHARACTER, p.String);
	style(SCE_C_STRINGEOL, p.String);
	style(SCE_C_ESCAPESEQUENCE, p.Number);
	style(SCE_C_PREPROCESSOR, p.Preprocessor);
	style(SCE_C_OPERATOR, p.Operator);

	Sci(SCI_STYLESETFORE, STYLE_LINENUMBER, p.LineNumber);
	Sci(SCI_STYLESETBACK, STYLE_LINENUMBER, p.MarginBack);
	Sci(SCI_SETMARGINBACKN, MarginSpacer, p.Back);
	Sci(SCI_SETFOLDMARGINCOLOUR, 1, p.MarginBack);
	Sci(SCI_SETFOLDMARGINHICOLOUR, 1, p.MarginBack);
	for (int marker = SC_MARKNUM_FOLDEREND; marker <= SC_MARKNUM_FOLDEROPEN; marker++) {
		Sci(SCI_MARKERSETFORE, marker, p.FoldFore);
		Sci(SCI_MARKERSETBACK, marker, p.FoldBack);
	}

	Sci(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET, p.Caret | 0xff000000);
	Sci(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, p.CaretLine | 0xff000000);
	Sci(SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK, p.Selection | 0xff000000);
	Sci(SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_INACTIVE_BACK, p.Selection | 0x80000000);
	Sci(SCI_INDICSETFORE, IndicatorLink, p.Link);
	Sci(SCI_INDICSETFORE, IndicatorLinkText, p.Link);

	UpdateLineNumberMargin();
}

void CSourceView::UpdateLineNumberMargin() {
	auto lines = Sci(SCI_GETLINECOUNT);
	std::string sample = "_9";
	for (; lines >= 10; lines /= 10)
		sample += '9';
	auto width = Sci(SCI_TEXTWIDTH, STYLE_LINENUMBER, reinterpret_cast<sptr_t>(sample.c_str()));
	Sci(SCI_SETMARGINWIDTHN, MarginLineNumbers, width + 4);
}

void CSourceView::SetText(std::string const& text) {
	Sci(SCI_SETREADONLY, 0);
	Sci(SCI_CLEARALL);
	Sci(SCI_APPENDTEXT, text.size(), reinterpret_cast<sptr_t>(text.data()));
	Sci(SCI_EMPTYUNDOBUFFER);
	Sci(SCI_SETSAVEPOINT);
	Sci(SCI_SETREADONLY, 1);
	Sci(SCI_GOTOPOS, 0);
	UpdateLineNumberMargin();
}

void CSourceView::GoTo(int line, int column, int length) {
	auto lineStart = Sci(SCI_POSITIONFROMLINE, line);
	auto lineEnd = Sci(SCI_GETLINEENDPOSITION, line);
	auto pos = std::min<sptr_t>(lineStart + column, lineEnd);
	auto end = std::min<sptr_t>(pos + length, lineEnd);

	Sci(SCI_ENSUREVISIBLEENFORCEPOLICY, line);
	Sci(SCI_SETSEL, pos, end);
	// the target a third of the way down, not on the last line
	auto display = Sci(SCI_VISIBLEFROMDOCLINE, line);
	Sci(SCI_SETFIRSTVISIBLELINE, std::max<sptr_t>(0, display - Sci(SCI_LINESONSCREEN) / 3));
}

int CSourceView::CurrentLine() const {
	return static_cast<int>(Sci(SCI_LINEFROMPOSITION, Sci(SCI_GETCURRENTPOS)));
}

int CSourceView::FirstVisibleLine() const {
	return static_cast<int>(Sci(SCI_DOCLINEFROMVISIBLE, Sci(SCI_GETFIRSTVISIBLELINE)));
}

void CSourceView::RestorePosition(int line, int firstVisible) {
	Sci(SCI_ENSUREVISIBLE, line);
	Sci(SCI_GOTOLINE, line);
	Sci(SCI_SETFIRSTVISIBLELINE, Sci(SCI_VISIBLEFROMDOCLINE, firstVisible));
}

std::string CSourceView::TextRange(Sci_Position start, Sci_Position end) const {
	if (end <= start)
		return {};
	std::string text(static_cast<size_t>(end - start) + 1, '\0');
	Sci_TextRangeFull range{ { start, end }, text.data() };
	Sci(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<sptr_t>(&range));
	text.resize(static_cast<size_t>(end - start));
	return text;
}

LookupHint CSourceView::HintBefore(Sci_Position start) const {
	auto pos = start - 1;
	auto limit = std::max<Sci_Position>(0, start - 200);
	auto charAt = [&](Sci_Position p) { return static_cast<char>(Sci(SCI_GETCHARAT, p)); };
	while (pos >= limit && isspace(static_cast<unsigned char>(charAt(pos))))
		pos--;
	if (pos < limit)
		return LookupHint::None;
	auto c = charAt(pos);
	if (c == '.' || (c == '>' && pos > 0 && charAt(pos - 1) == '-'))
		return LookupHint::Member;
	if (IsIdentChar(c)) {
		auto end = pos + 1;
		while (pos >= limit && IsIdentChar(charAt(pos)))
			pos--;
		auto word = TextRange(pos + 1, end);
		if (word == "struct" || word == "union" || word == "enum")
			return LookupHint::Tag;
	}
	return LookupHint::None;
}

std::pair<std::string, LookupHint> CSourceView::WordAtCaret() const {
	auto pos = Sci(SCI_GETCURRENTPOS);
	auto start = Sci(SCI_WORDSTARTPOSITION, pos, 1);
	auto end = Sci(SCI_WORDENDPOSITION, pos, 1);
	if (start == end)
		return {};
	return { TextRange(start, end), HintBefore(start) };
}

std::string CSourceView::SelectedText() const {
	auto start = Sci(SCI_GETSELECTIONSTART), end = Sci(SCI_GETSELECTIONEND);
	if (Sci(SCI_LINEFROMPOSITION, start) != Sci(SCI_LINEFROMPOSITION, end))
		return {};   // only a selection within a line
	return TextRange(start, end);
}

int CSourceView::LineCount() const {
	return static_cast<int>(Sci(SCI_GETLINECOUNT));
}

bool CSourceView::OpenIncludeAtCaret() {
	auto link = FindLinkAt(Sci(SCI_GETCURRENTPOS));
	if (link.Kind != LinkKind::Include)
		return false;
	Frame()->OpenInclude(this, TextRange(link.Start, link.End), link.SystemInclude);
	return true;
}

CSourceView::Link CSourceView::FindLinkAt(Sci_Position pos) const {
	Link link;
	auto line = Sci(SCI_LINEFROMPOSITION, pos);
	auto lineStart = Sci(SCI_POSITIONFROMLINE, line);

	// #include <path> or "path"
	if ((Sci(SCI_GETSTYLEAT, lineStart) & 0x3f) == SCE_C_PREPROCESSOR || static_cast<char>(Sci(SCI_GETCHARAT, lineStart)) == '#') {
		auto text = TextRange(lineStart, Sci(SCI_GETLINEENDPOSITION, line));
		auto i = text.find_first_not_of(" \t");
		if (i != std::string::npos && text[i] == '#') {
			i = text.find_first_not_of(" \t", i + 1);
			if (i != std::string::npos && text.compare(i, 7, "include") == 0) {
				i = text.find_first_not_of(" \t", i + 7);
				if (i != std::string::npos && (text[i] == '<' || text[i] == '"')) {
					auto close = text.find(text[i] == '<' ? '>' : '"', i + 1);
					if (close != std::string::npos) {
						Sci_Position start = lineStart + i + 1, end = lineStart + close;
						if (pos >= start && pos <= end && end > start)
							return { LinkKind::Include, start, end, text[i] == '<' };
					}
				}
				return link;
			}
		}
	}

	if (!IsLinkableStyle(static_cast<int>(Sci(SCI_GETSTYLEAT, pos))))
		return link;
	auto start = Sci(SCI_WORDSTARTPOSITION, pos, 1);
	auto end = Sci(SCI_WORDENDPOSITION, pos, 1);
	if (start == end)
		return link;
	auto word = TextRange(start, end);
	if (word.empty() || (word[0] >= '0' && word[0] <= '9') || !Frame()->HasDefinition(word))
		return link;
	return { LinkKind::Identifier, start, end };
}

void CSourceView::UpdateLink(POINT pt) {
	auto pos = Sci(SCI_POSITIONFROMPOINTCLOSE, pt.x, pt.y);
	if (pos >= 0 && m_Link.Kind != LinkKind::None && pos >= m_Link.Start && pos < m_Link.End) {
		::SetCursor(::LoadCursor(nullptr, IDC_HAND));
		return;
	}
	ClearLink();
	if (pos < 0)
		return;
	auto link = FindLinkAt(pos);
	if (link.Kind == LinkKind::None)
		return;
	m_Link = link;
	for (auto indicator : { IndicatorLink, IndicatorLinkText }) {
		Sci(SCI_SETINDICATORCURRENT, indicator);
		Sci(SCI_INDICATORFILLRANGE, link.Start, link.End - link.Start);
	}
	::SetCursor(::LoadCursor(nullptr, IDC_HAND));
}

void CSourceView::ClearLink() {
	if (m_Link.Kind == LinkKind::None)
		return;
	for (auto indicator : { IndicatorLink, IndicatorLinkText }) {
		Sci(SCI_SETINDICATORCURRENT, indicator);
		Sci(SCI_INDICATORCLEARRANGE, m_Link.Start, m_Link.End - m_Link.Start);
	}
	m_Link = {};
}

void CSourceView::FollowLink() {
	auto link = m_Link;
	ClearLink();
	auto text = TextRange(link.Start, link.End);
	// the caret where the click was: that's where Back returns to
	Sci(SCI_SETEMPTYSELECTION, link.Start);
	if (link.Kind == LinkKind::Include)
		Frame()->OpenInclude(this, text, link.SystemInclude);
	else
		Frame()->GoToDefinition(this, text, HintBefore(link.Start));
}

LRESULT CSourceView::OnSciMouseMove(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL&) {
	// Scintilla sets its own cursor on a move: it goes first, then the link's hand
	auto result = m_Sci.DefWindowProc(uMsg, wParam, lParam);
	if (!m_TrackingMouse) {
		TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, m_Sci };
		m_TrackingMouse = ::TrackMouseEvent(&tme);
	}
	if (wParam & MK_CONTROL)
		UpdateLink({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
	else
		ClearLink();
	return result;
}

LRESULT CSourceView::OnSciLButtonDown(UINT, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
	if ((wParam & MK_CONTROL) && m_Link.Kind != LinkKind::None) {
		auto pos = Sci(SCI_POSITIONFROMPOINTCLOSE, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
		if (pos >= m_Link.Start && pos <= m_Link.End) {
			m_Sci.SetFocus();
			FollowLink();
			return 0;
		}
	}
	bHandled = FALSE;
	return 0;
}

LRESULT CSourceView::OnSciSetCursor(UINT, WPARAM, LPARAM lParam, BOOL& bHandled) {
	if (LOWORD(lParam) == HTCLIENT && m_Link.Kind != LinkKind::None && ::GetKeyState(VK_CONTROL) < 0) {
		::SetCursor(::LoadCursor(nullptr, IDC_HAND));
		return TRUE;
	}
	bHandled = FALSE;
	return 0;
}

LRESULT CSourceView::OnSciKey(UINT uMsg, WPARAM wParam, LPARAM, BOOL& bHandled) {
	bHandled = FALSE;
	if (wParam != VK_CONTROL)
		return 0;
	if (uMsg == WM_KEYUP) {
		ClearLink();
		return 0;
	}
	POINT pt;
	::GetCursorPos(&pt);
	m_Sci.ScreenToClient(&pt);
	CRect rc;
	m_Sci.GetClientRect(&rc);
	if (rc.PtInRect(pt))
		UpdateLink(pt);
	return 0;
}

LRESULT CSourceView::OnSciMouseLeave(UINT uMsg, WPARAM, LPARAM, BOOL& bHandled) {
	if (uMsg == WM_MOUSELEAVE)
		m_TrackingMouse = false;
	ClearLink();
	bHandled = FALSE;
	return 0;
}

LRESULT CSourceView::OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
	if (m_Sci)
		m_Sci.SetFocus();
	return 0;
}

LRESULT CSourceView::OnThemeChanged(UINT, WPARAM, LPARAM, BOOL&) {
	ApplyColors();
	return 0;
}

LRESULT CSourceView::OnUpdateUI(int, LPNMHDR hdr, BOOL&) {
	auto scn = reinterpret_cast<SCNotification*>(hdr);
	if (scn->updated & SC_UPDATE_SELECTION) {
		auto pos = Sci(SCI_GETCURRENTPOS);
		auto line = Sci(SCI_LINEFROMPOSITION, pos);
		auto column = Sci(SCI_GETCOLUMN, pos);
		Frame()->SetStatusText(StatusPosition, std::format(L"Ln {}, Col {}", line + 1, column + 1).c_str());
	}
	return 0;
}
