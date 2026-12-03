#include "pch.h"
#include "SourceView.h"
#include "Utf8.h"
#include <CParser.h>
#include <CodeText.h>
#include <Kconfig.h>
#include <KernelConfig.h>
#include <Rst.h>
#include <CTypes.h>

namespace {
	constexpr int IndicatorLink = 8;        // the underline
	constexpr int IndicatorLinkText = 9;    // the link's text color

	constexpr int MarginBlame = 0;          // a text margin: who changed each line last (blame), hidden until asked for
	constexpr int MarginLineNumbers = 1;
	constexpr int MarginSpacer = 2;
	constexpr int MarginFold = 3;
	constexpr int MarkerBookmark = 1;       // in the spacer margin
	constexpr int StyleBlame = 120;         // the blame margin's text, two shades for neighboring commits
	constexpr int StyleBlameAlternate = 121;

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

	constexpr int IndicatorFind = 10;       // the find bar's matches
	constexpr int IndicatorInactive = 11;   // lines the loaded .config's #if's leave out: dimmed text

	constexpr char const* KconfigKeywords =
		"config menuconfig menu endmenu choice endchoice if endif source rsource osource orsource comment mainmenu "
		"depends on select imply default def_bool def_tristate bool tristate string hex int prompt help range visible "
		"option modules transitional y n m";

	constexpr char const* RustKeywords =
		"as async await break const continue crate dyn else enum extern false fn for if impl in let loop match mod move "
		"mut pub ref return self Self static struct super trait true type unsafe use where while";

	struct Palette {
		COLORREF Back, Fore, Comment, Keyword, Type, Annotation, String, Number, Preprocessor, Operator;
		COLORREF MarginBack, LineNumber, CaretLine, Selection, Link, Caret, FoldFore, FoldBack;
		COLORREF Inactive, FindMatch, CallTipBack, CallTipFore;
	};

	constexpr Palette Light = {
		RGB(255, 255, 255), RGB(0, 0, 0), RGB(0, 128, 0), RGB(0, 0, 255), RGB(43, 145, 175), RGB(128, 64, 160),
		RGB(163, 21, 21), RGB(9, 134, 88), RGB(111, 0, 138), RGB(0, 0, 0),
		RGB(245, 245, 245), RGB(43, 145, 175), RGB(240, 244, 252), RGB(173, 214, 255), RGB(0, 102, 204), RGB(0, 0, 0),
		RGB(255, 255, 255), RGB(128, 128, 128),
		RGB(170, 170, 170), RGB(255, 170, 0), RGB(246, 246, 246), RGB(30, 30, 30),
	};

	constexpr Palette Dark = {
		RGB(30, 30, 30), RGB(212, 212, 212), RGB(106, 153, 85), RGB(86, 156, 214), RGB(78, 201, 176), RGB(197, 134, 192),
		RGB(206, 145, 120), RGB(181, 206, 168), RGB(155, 155, 155), RGB(212, 212, 212),
		RGB(30, 30, 30), RGB(110, 118, 129), RGB(40, 40, 46), RGB(38, 79, 120), RGB(55, 148, 255), RGB(220, 220, 220),
		RGB(30, 30, 30), RGB(160, 160, 160),
		RGB(96, 96, 96), RGB(255, 170, 0), RGB(45, 45, 48), RGB(220, 220, 220),
	};

	bool SameOptions(SearchOptions const& a, SearchOptions const& b) noexcept {
		return a.Pattern == b.Pattern && a.MatchCase == b.MatchCase && a.WholeWord == b.WholeWord && a.Regex == b.Regex;
	}


	bool IsLinkableStyle(int style) noexcept {
		style &= 0x3f;  // without the inactive (preprocessor-disabled) bit
		return style == SCE_C_IDENTIFIER || style == SCE_C_WORD2 || style == SCE_C_GLOBALCLASS || style == SCE_C_DEFAULT;
	}
}

CSourceView::CSourceView(IMainFrame* frame, std::string path)
	: CFrameView(frame), m_Path(std::move(path)), m_Language(LanguageFromPath(m_Path)), m_Sci(this, 1) {
	// device trees go through the C preprocessor and read like C
	if (m_Language == SourceLanguage::DeviceTree)
		m_Language = SourceLanguage::C;
}

bool CSourceView::IsCLike() const noexcept {
	return m_Language == SourceLanguage::C || m_Language == SourceLanguage::Asm;
}

void CSourceView::SetupLexer() {
	// properties go to the lexer: each is set after SCI_SETILEXER
	auto property = [&](char const* name, char const* value) {
		Sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>(name), reinterpret_cast<sptr_t>(value));
	};
	auto folding = [&] {
		property("fold", "1");
		property("fold.comment", "1");
		property("fold.compact", "0");
	};
	switch (m_Language) {
		case SourceLanguage::C:
		case SourceLanguage::Asm:
			Sci(SCI_SETILEXER, 0, reinterpret_cast<sptr_t>(CreateLexer("cpp")));
			folding();
			property("styling.within.preprocessor", "1");
			property("lexer.cpp.track.preprocessor", "0");
			property("lexer.cpp.escape.sequence", "1");
			property("fold.preprocessor", "1");
			Sci(SCI_SETKEYWORDS, 0, reinterpret_cast<sptr_t>(Keywords));
			Sci(SCI_SETKEYWORDS, 1, reinterpret_cast<sptr_t>(Types));
			Sci(SCI_SETKEYWORDS, 3, reinterpret_cast<sptr_t>(Annotations));
			break;
		case SourceLanguage::Makefile:
			Sci(SCI_SETILEXER, 0, reinterpret_cast<sptr_t>(CreateLexer("makefile")));
			folding();
			break;
		case SourceLanguage::Kconfig:
			// close enough: # comments, quoted strings, keywords
			Sci(SCI_SETILEXER, 0, reinterpret_cast<sptr_t>(CreateLexer("bash")));
			folding();
			Sci(SCI_SETKEYWORDS, 0, reinterpret_cast<sptr_t>(KconfigKeywords));
			break;
		case SourceLanguage::Rust:
			Sci(SCI_SETILEXER, 0, reinterpret_cast<sptr_t>(CreateLexer("rust")));
			folding();
			Sci(SCI_SETKEYWORDS, 0, reinterpret_cast<sptr_t>(RustKeywords));
			break;
		default:
			break;      // plain text
	}
}

sptr_t CSourceView::Sci(unsigned message, uptr_t wParam, sptr_t lParam) const {
	// a deferred tab has no editor until its text is loaded: nothing to ask or tell
	return m_SciFn ? m_SciFn(m_SciPtr, message, wParam, lParam) : 0;
}

LRESULT CSourceView::OnCreate(UINT, WPARAM, LPARAM, BOOL& bHandled) {
	// a session's tab not shown yet gets its editor with its text (SetText)
	if (m_Loaded && !CreateEditor())
		return -1;
	bHandled = FALSE;
	return 0;
}

bool CSourceView::CreateEditor() {
	auto hSci = ::CreateWindowExW(0, L"Scintilla", nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
		0, 0, 0, 0, m_hWnd, nullptr, _Module.GetModuleInstance(), nullptr);
	if (!hSci)
		return false;
	m_Sci.SubclassWindow(hSci);
	m_hWndClient = hSci;
	m_SciFn = reinterpret_cast<SciFnDirect>(::SendMessage(hSci, SCI_GETDIRECTFUNCTION, 0, 0));
	m_SciPtr = static_cast<sptr_t>(::SendMessage(hSci, SCI_GETDIRECTPOINTER, 0, 0));

	Sci(SCI_SETTECHNOLOGY, SC_TECHNOLOGY_DIRECTWRITE);
	Sci(SCI_SETCODEPAGE, SC_CP_UTF8);
	Sci(SCI_SETLAYOUTCACHE, SC_CACHE_PAGE);
	Sci(SCI_SETTABWIDTH, s_TabWidth);
	Sci(SCI_SETCARETLINEVISIBLEALWAYS, 1);
	Sci(SCI_USEPOPUP, SC_POPUP_NEVER);      // the app's menu instead (OnSciContextMenu)
	Sci(SCI_SETSCROLLWIDTHTRACKING, 1);
	Sci(SCI_SETSCROLLWIDTH, 1);

	SetupLexer();
	Sci(SCI_SETMOUSEDWELLTIME, 600);        // hover: the definition in a call tip
	Sci(SCI_CALLTIPUSESTYLE, 32);

	// no change notifications: the text is read-only, and setting or clearing margin text would send one per line
	Sci(SCI_SETMODEVENTMASK, SC_MOD_NONE);
	Sci(SCI_SETMARGINS, 4);
	Sci(SCI_SETMARGINTYPEN, MarginBlame, SC_MARGIN_TEXT);
	Sci(SCI_SETMARGINMASKN, MarginBlame, 0);
	Sci(SCI_SETMARGINWIDTHN, MarginBlame, 0);
	Sci(SCI_SETMARGINTYPEN, MarginLineNumbers, SC_MARGIN_NUMBER);
	Sci(SCI_SETMARGINMASKN, MarginLineNumbers, 0);
	Sci(SCI_SETMARGINTYPEN, MarginSpacer, SC_MARGIN_SYMBOL);
	Sci(SCI_SETMARGINMASKN, MarginSpacer, 1 << MarkerBookmark);
	Sci(SCI_MARKERDEFINE, MarkerBookmark, SC_MARK_BOOKMARK);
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
	Sci(SCI_INDICSETSTYLE, IndicatorFind, INDIC_ROUNDBOX);
	Sci(SCI_INDICSETUNDER, IndicatorFind, 1);
	Sci(SCI_INDICSETALPHA, IndicatorFind, 90);
	Sci(SCI_INDICSETOUTLINEALPHA, IndicatorFind, 200);
	Sci(SCI_INDICSETSTYLE, IndicatorInactive, INDIC_TEXTFORE);

	ApplyColors();

	// the overview ruler, right of the editor: a click scrolls the editor there (the caret stays)
	m_Ruler.Create(m_hWnd, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS);
	m_Ruler.SetBackground(static_cast<COLORREF>(Sci(SCI_STYLEGETBACK, STYLE_DEFAULT)));
	m_Ruler.OnScrollTo = [this](uint32_t line) {
		auto visible = Sci(SCI_VISIBLEFROMDOCLINE, line);
		Sci(SCI_SETFIRSTVISIBLELINE, std::max<sptr_t>(0, visible - Sci(SCI_LINESONSCREEN) / 2));
	};
	return true;
}

void CSourceView::UpdateLayout(BOOL resizeBars) {
	BaseFrame::UpdateLayout(resizeBars);
	if (!m_Ruler.IsWindow() || !m_hWndClient)
		return;
	CRect rc;
	::GetWindowRect(m_hWndClient, &rc);
	ScreenToClient(&rc);
	auto width = COverviewRuler::Width(m_hWnd);
	::SetWindowPos(m_hWndClient, nullptr, rc.left, rc.top, std::max(0, rc.Width() - width), rc.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
	m_Ruler.SetWindowPos(nullptr, rc.right - width, rc.top, width, rc.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
}

void CSourceView::UpdateRulerView() {
	if (!m_Ruler.IsWindow())
		return;
	auto caret = Sci(SCI_LINEFROMPOSITION, Sci(SCI_GETCURRENTPOS));
	auto first = Sci(SCI_DOCLINEFROMVISIBLE, Sci(SCI_GETFIRSTVISIBLELINE));
	auto last = Sci(SCI_DOCLINEFROMVISIBLE, Sci(SCI_GETFIRSTVISIBLELINE) + Sci(SCI_LINESONSCREEN));
	m_Ruler.SetView(static_cast<uint32_t>(caret), static_cast<uint32_t>(first), static_cast<uint32_t>(std::max<sptr_t>(last - first, 1)));
}

void CSourceView::SetResultLines(std::vector<uint32_t> lines) {
	if (m_Ruler.IsWindow())
		m_Ruler.SetMarks(COverviewRuler::Lane::Results, std::move(lines));
}

void CSourceView::ApplyColors() {
	auto const& p = WTLHelper::IsDarkMode() ? Dark : Light;

	Sci(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<sptr_t>(s_CodeFontFace.c_str()));
	Sci(SCI_STYLESETSIZEFRACTIONAL, STYLE_DEFAULT, s_CodeFontSize * 10);   // hundredths of a point
	Sci(SCI_STYLESETFORE, STYLE_DEFAULT, p.Fore);
	Sci(SCI_STYLESETBACK, STYLE_DEFAULT, p.Back);
	if (m_Ruler.IsWindow())
		m_Ruler.SetBackground(p.Back);
	Sci(SCI_STYLECLEARALL);

	auto style = [&](int id, COLORREF fore, bool bold = false, bool italic = false) {
		Sci(SCI_STYLESETFORE, id, fore);
		Sci(SCI_STYLESETBOLD, id, bold);
		Sci(SCI_STYLESETITALIC, id, italic);
	};
	switch (m_Language) {
		case SourceLanguage::C:
		case SourceLanguage::Asm:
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
			break;
		case SourceLanguage::Makefile:
			style(SCE_MAKE_COMMENT, p.Comment);
			style(SCE_MAKE_PREPROCESSOR, p.Preprocessor);
			style(SCE_MAKE_IDENTIFIER, p.Type);
			style(SCE_MAKE_OPERATOR, p.Operator);
			style(SCE_MAKE_TARGET, p.Keyword);
			break;
		case SourceLanguage::Kconfig:
			style(SCE_SH_COMMENTLINE, p.Comment);
			style(SCE_SH_WORD, p.Keyword);
			style(SCE_SH_STRING, p.String);
			style(SCE_SH_CHARACTER, p.String);
			style(SCE_SH_NUMBER, p.Number);
			style(SCE_SH_OPERATOR, p.Operator);
			style(SCE_SH_SCALAR, p.Type);
			break;
		case SourceLanguage::Rust:
			for (auto id : { SCE_RUST_COMMENTBLOCK, SCE_RUST_COMMENTLINE, SCE_RUST_COMMENTBLOCKDOC, SCE_RUST_COMMENTLINEDOC })
				style(id, p.Comment);
			style(SCE_RUST_WORD, p.Keyword);
			style(SCE_RUST_NUMBER, p.Number);
			for (auto id : { SCE_RUST_STRING, SCE_RUST_STRINGR, SCE_RUST_CHARACTER, SCE_RUST_BYTESTRING, SCE_RUST_BYTECHARACTER })
				style(id, p.String);
			style(SCE_RUST_MACRO, p.Preprocessor);
			style(SCE_RUST_LIFETIME, p.Annotation);
			break;
		case SourceLanguage::Rst:
			// the styles are RstStyle's values (StyleRst, applied in SetText)
			style(static_cast<int>(RstStyle::Heading), p.Keyword, true);
			style(static_cast<int>(RstStyle::Adornment), p.Comment);
			style(static_cast<int>(RstStyle::Directive), p.Preprocessor);
			style(static_cast<int>(RstStyle::Comment), p.Comment, false, true);
			style(static_cast<int>(RstStyle::Role), p.Annotation);
			style(static_cast<int>(RstStyle::RoleTarget), p.Type);
			style(static_cast<int>(RstStyle::Literal), p.String);
			style(static_cast<int>(RstStyle::Emphasis), p.Fore, false, true);
			style(static_cast<int>(RstStyle::Strong), p.Fore, true);
			style(static_cast<int>(RstStyle::Link), p.Link);
			style(static_cast<int>(RstStyle::Field), p.Number);
			break;
		default:
			break;
	}
	Sci(SCI_STYLESETFORE, STYLE_CALLTIP, p.CallTipFore);
	Sci(SCI_STYLESETBACK, STYLE_CALLTIP, p.CallTipBack);
	Sci(SCI_STYLESETSIZEFRACTIONAL, STYLE_CALLTIP, std::max(600, s_CodeFontSize * 10 - 100));
	Sci(SCI_INDICSETFORE, IndicatorFind, p.FindMatch);
	for (auto [id, back] : { std::pair{ StyleBlame, p.MarginBack }, std::pair{ StyleBlameAlternate, p.CaretLine } }) {
		Sci(SCI_STYLESETFORE, id, p.LineNumber);
		Sci(SCI_STYLESETBACK, id, back);
		Sci(SCI_STYLESETSIZEFRACTIONAL, id, std::max(600, s_CodeFontSize * 10 - 100));
	}
	Sci(SCI_INDICSETFORE, IndicatorInactive, p.Inactive);

	Sci(SCI_STYLESETFORE, STYLE_LINENUMBER, p.LineNumber);
	Sci(SCI_STYLESETBACK, STYLE_LINENUMBER, p.MarginBack);
	Sci(SCI_SETMARGINBACKN, MarginSpacer, p.Back);
	Sci(SCI_MARKERSETFORE, MarkerBookmark, RGB(0x3B, 0x8E, 0xEA));
	Sci(SCI_MARKERSETBACK, MarkerBookmark, RGB(0x3B, 0x8E, 0xEA));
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
	UpdateBlameMargin();
}

void CSourceView::SetCodeFont(std::string face, int tenths) {
	s_CodeFontFace = face.empty() ? DefaultCodeFont : std::move(face);
	s_CodeFontSize = std::clamp(tenths, 60, 400);
}

void CSourceView::RefreshStyles() {
	Sci(SCI_SETTABWIDTH, s_TabWidth);
	ApplyColors();
}

void CSourceView::SetUIFont(HFONT font) {
	if (m_FindBar.IsWindow()) {
		m_FindBar.SetFont(font);
		UpdateLayout();
	}
}

void CSourceView::SetBlame(std::vector<BlameMark> marks) {
	m_Blame = std::move(marks);
	UpdateBlameMargin();
}

void CSourceView::UpdateBlameMargin() {
	// clearing goes through every line: only when there's text to clear
	if (m_HasMarginText) {
		Sci(SCI_MARGINTEXTCLEARALL);
		m_HasMarginText = false;
	}
	if (m_Blame.empty()) {
		Sci(SCI_SETMARGINWIDTHN, MarginBlame, 0);
		Sci(SCI_SETMARGINSENSITIVEN, MarginBlame, 0);
		return;
	}
	// the label on a commit's first line, the shade on all its lines (alternating, so neighbors stand apart)
	std::string const* widest = &m_Blame.front().Label;
	auto lineCount = static_cast<uint32_t>(Sci(SCI_GETLINECOUNT));
	for (size_t i = 0; i < m_Blame.size(); i++) {
		auto const& mark = m_Blame[i];
		auto style = i % 2 ? StyleBlameAlternate : StyleBlame;
		for (auto line = mark.FirstLine; line < mark.FirstLine + mark.Lines && line < lineCount; line++) {
			Sci(SCI_MARGINSETTEXT, line, reinterpret_cast<sptr_t>(line == mark.FirstLine ? mark.Label.c_str() : " "));
			m_HasMarginText = true;
			Sci(SCI_MARGINSETSTYLE, line, style);
		}
		if (mark.Label.size() > widest->size())
			widest = &mark.Label;
	}
	auto width = Sci(SCI_TEXTWIDTH, StyleBlame, reinterpret_cast<sptr_t>((*widest + "  ").c_str()));
	Sci(SCI_SETMARGINWIDTHN, MarginBlame, width);
	Sci(SCI_SETMARGINSENSITIVEN, MarginBlame, 1);
}

LRESULT CSourceView::OnMarginClick(int, LPNMHDR hdr, BOOL& bHandled) {
	auto scn = reinterpret_cast<SCNotification*>(hdr);
	if (scn->margin != MarginBlame) {
		bHandled = FALSE;
		return 0;
	}
	auto line = static_cast<int>(Sci(SCI_LINEFROMPOSITION, scn->position));
	if (auto mark = BlameAt(line)) {
		// Ctrl+click: what that commit changed in the file (the line before it); a click: its message
		if (scn->modifiers & SCMOD_CTRL)
			Frame()->ShowCommitChange(this, mark->Commit, mark->Path.empty() ? m_Path : mark->Path);
		else
			Frame()->ShowCommit(this, mark->Commit, line);
	}
	return 0;
}

CSourceView::BlameMark const* CSourceView::BlameAt(int line) const {
	for (auto const& mark : m_Blame)
		if (line >= static_cast<int>(mark.FirstLine) && line < static_cast<int>(mark.FirstLine + mark.Lines))
			return &mark;
	return nullptr;
}

void CSourceView::ShowTipAtLine(int line, std::string const& text) {
	Sci(SCI_CALLTIPSHOW, Sci(SCI_POSITIONFROMLINE, line), reinterpret_cast<sptr_t>(text.c_str()));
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
	m_Loaded = true;
	if (!m_SciFn) {
		// a deferred tab's editor, now: made, styled for the code font and tab width, and laid out
		if (!CreateEditor())
			return;
		RefreshStyles();
		UpdateLayout();
	}
	Sci(SCI_SETREADONLY, 0);
	Sci(SCI_CLEARALL);
	Sci(SCI_APPENDTEXT, text.size(), reinterpret_cast<sptr_t>(text.data()));
	Sci(SCI_EMPTYUNDOBUFFER);
	Sci(SCI_SETSAVEPOINT);
	Sci(SCI_SETREADONLY, 1);
	Sci(SCI_GOTOPOS, 0);
	UpdateLineNumberMargin();
	if (m_Ruler.IsWindow()) {
		m_Ruler.SetLineCount(static_cast<uint32_t>(Sci(SCI_GETLINECOUNT)));
		m_Ruler.SetMarks(COverviewRuler::Lane::Find, {});
		UpdateRulerView();
	}
	m_FindValid = false;
	m_LastLine = -1;
	m_Blame.clear();
	UpdateBlameMargin();

	// what the file defines, for the outline: parsed here, so it's there before (or without) the index
	m_Definitions.clear();
	m_Exports.clear();
	if (m_Language == SourceLanguage::C && LanguageFromPath(m_Path) == SourceLanguage::C) {
		CParser parser;
		m_Definitions = parser.Parse(text);
		m_Exports = FindExports(text);
	}
	else if (m_Language == SourceLanguage::Kconfig) {
		m_Definitions = ParseKconfig(text);
	}
	else if (m_Language == SourceLanguage::Rst) {
		// no lexer: the styles are set once (the text doesn't change), and the sections are the outline
		auto styles = StyleRst(text);
		Sci(SCI_STARTSTYLING, 0);
		Sci(SCI_SETSTYLINGEX, styles.size(), reinterpret_cast<sptr_t>(styles.data()));
		m_Definitions = RstHeadings(text);
	}
	std::ranges::stable_sort(m_Definitions, [](auto const& a, auto const& b) {
		return std::tie(a.Line, a.Column) < std::tie(b.Line, b.Column);
		});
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

std::string CSourceView::ExpansionSource() const {
	auto start = Sci(SCI_GETSELECTIONSTART), end = Sci(SCI_GETSELECTIONEND);
	if (start != end)
		return TextRange(start, end);
	auto pos = Sci(SCI_GETCURRENTPOS);
	start = Sci(SCI_WORDSTARTPOSITION, pos, 1);
	end = Sci(SCI_WORDENDPOSITION, pos, 1);
	if (start == end)
		return {};
	auto word = TextRange(start, end);
	if (auto call = CallArgumentsAfter(end))
		return word + "(" + call->first + ")";
	return word;
}

bool CSourceView::HasSelection() const {
	return Sci(SCI_GETSELECTIONSTART) != Sci(SCI_GETSELECTIONEND);
}

LRESULT CSourceView::OnSciContextMenu(UINT, WPARAM, LPARAM lParam, BOOL&) {
	POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
	if (pt.x == -1 && pt.y == -1) {
		// the keyboard's (Shift+F10, the menu key): under the caret
		auto pos = Sci(SCI_GETCURRENTPOS);
		pt = { static_cast<LONG>(Sci(SCI_POINTXFROMPOSITION, 0, pos)),
			static_cast<LONG>(Sci(SCI_POINTYFROMPOSITION, 0, pos) + Sci(SCI_TEXTHEIGHT, 0)) };
		m_Sci.ClientToScreen(&pt);
	}
	else {
		// the mouse's: the caret goes to the word clicked, unless that's within the selection (for Copy)
		POINT client = pt;
		m_Sci.ScreenToClient(&client);
		// on the blame margin: the commit's menu
		if (!m_Blame.empty() && client.x >= 0 && client.x < Sci(SCI_GETMARGINWIDTHN, MarginBlame)) {
			auto height = std::max<sptr_t>(1, Sci(SCI_TEXTHEIGHT, 0));
			auto line = static_cast<int>(Sci(SCI_DOCLINEFROMVISIBLE, Sci(SCI_GETFIRSTVISIBLELINE) + client.y / height));
			if (auto mark = BlameAt(line)) {
				Sci(SCI_CALLTIPCANCEL);
				Frame()->ShowBlameMenu(this, mark->Commit, mark->Path.empty() ? m_Path : mark->Path, line, pt);
			}
			return 0;
		}
		auto pos = Sci(SCI_POSITIONFROMPOINTCLOSE, client.x, client.y);
		if (pos >= 0 && (pos < Sci(SCI_GETSELECTIONSTART) || pos > Sci(SCI_GETSELECTIONEND)))
			Sci(SCI_GOTOPOS, pos);
	}
	ClearLink();
	Sci(SCI_CALLTIPCANCEL);
	Frame()->ShowContextMenu(this, pt);
	return 0;
}

int CSourceView::LineCount() const {
	return static_cast<int>(Sci(SCI_GETLINECOUNT));
}

bool CSourceView::FollowLinkAtCaret() {
	auto pos = Sci(SCI_GETCURRENTPOS);
	auto link = FindLinkAt(pos);
	// the caret just after a word (where a double click leaves it) counts too
	if (link.Kind == LinkKind::None && pos > 0)
		link = FindLinkAt(pos - 1);
	if (link.Kind == LinkKind::None)
		return false;
	FollowLink(std::move(link));
	return true;
}

CSourceView::Link CSourceView::FindLinkAt(Sci_Position pos) const {
	if (m_Language == SourceLanguage::Makefile)
		return FindMakefileLink(pos);
	if (m_Language == SourceLanguage::Kconfig)
		return FindKconfigLink(pos);
	if (m_Language == SourceLanguage::Rst)
		return FindRstLink(pos);
	if (!IsCLike())
		return {};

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
	if (word.empty() || (word[0] >= '0' && word[0] <= '9'))
		return link;
	// a definition in the index, or a parameter or local of this function
	if (!Frame()->HasDefinition(word) && !FindLocalDeclaration(start, word))
		return link;
	return { LinkKind::Identifier, start, end, false, {} };
}

std::optional<CSourceView::LocalUses> CSourceView::LocalUsesAtCaret() const {
	auto pos = Sci(SCI_GETCURRENTPOS);
	auto start = Sci(SCI_WORDSTARTPOSITION, pos, 1), end = Sci(SCI_WORDENDPOSITION, pos, 1);
	if (start == end)
		return std::nullopt;
	auto word = TextRange(start, end);
	auto declaration = FindLocalDeclaration(start, word);
	if (!declaration)
		return std::nullopt;
	auto line = static_cast<uint32_t>(Sci(SCI_LINEFROMPOSITION, start));
	SymbolDef const* function = nullptr;
	for (auto const& d : m_Definitions)
		if (d.Kind == SymbolKind::Function && d.Line <= line && line <= d.EndLine)
			function = &d;
	if (!function)
		return std::nullopt;
	LocalUses uses{ word, function->Name };
	auto from = Sci(SCI_POSITIONFROMLINE, function->Line);
	auto to = Sci(SCI_GETLINEENDPOSITION, function->EndLine);
	auto text = TextRange(from, to);
	uses.Parameter = text.substr(0, static_cast<size_t>(*declaration - from)).find('{') == std::string::npos;
	uses.DeclarationLine = static_cast<uint32_t>(Sci(SCI_LINEFROMPOSITION, *declaration));
	// the whole word in code, not a member of something (x->data, x.data)
	auto blanked = BlankCommentsAndStrings(text);
	for (auto i = blanked.find(word); i != std::string::npos; i = blanked.find(word, i + word.size())) {
		auto after = i + word.size();
		if ((i > 0 && IsIdentChar(blanked[i - 1])) || (after < blanked.size() && IsIdentChar(blanked[after])) || IsMemberAccess(blanked, i))
			continue;
		auto at = from + static_cast<Sci_Position>(i);
		auto hitLine = Sci(SCI_LINEFROMPOSITION, at);
		auto lineStart = Sci(SCI_POSITIONFROMLINE, hitLine);
		auto lineText = TextRange(lineStart, Sci(SCI_GETLINEENDPOSITION, hitLine));
		uses.Hits.push_back({ m_Path, static_cast<uint32_t>(hitLine), static_cast<uint32_t>(at - lineStart),
			static_cast<uint32_t>(word.size()), lineText.substr(0, 512) });
	}
	return uses;
}

std::optional<Sci_Position> CSourceView::FindLocalDeclaration(Sci_Position wordStart, std::string const& word) const {
	if (!IsCLike() || word.empty())
		return std::nullopt;
	auto hint = HintBefore(wordStart);
	if (hint != LookupHint::None)
		return std::nullopt;    // a member or a tag: not a variable
	auto line = static_cast<uint32_t>(Sci(SCI_LINEFROMPOSITION, wordStart));
	SymbolDef const* function = nullptr;
	for (auto const& d : m_Definitions) {
		if (d.Line > line)
			break;
		if (d.Kind == SymbolKind::Function && line <= d.EndLine)
			function = &d;
	}
	if (!function)
		return std::nullopt;
	// its parameters and the declarations before the word (the word itself may be one)
	auto from = Sci(SCI_POSITIONFROMLINE, function->Line);
	// to the line's end: what follows the word tells whether it's declared there
	auto text = TextRange(from, Sci(SCI_GETLINEENDPOSITION, line));
	auto found = FindDeclaration(text, word, static_cast<size_t>(wordStart - from) + 1);
	return found ? std::optional<Sci_Position>(from + static_cast<Sci_Position>(*found)) : std::nullopt;
}

CSourceView::Link CSourceView::FindRstLink(Sci_Position pos) const {
	auto line = Sci(SCI_LINEFROMPOSITION, pos);
	auto lineStart = Sci(SCI_POSITIONFROMLINE, line);
	auto text = TextRange(lineStart, Sci(SCI_GETLINEENDPOSITION, line));
	auto reference = RstReferenceAt(text, static_cast<size_t>(pos - lineStart));
	if (!reference)
		return {};
	Link link{ LinkKind::None, lineStart + static_cast<Sci_Position>(reference->Start), lineStart + static_cast<Sci_Position>(reference->End),
		false, reference->Target };
	switch (reference->Type) {
		case RstReference::Kind::Symbol:
		case RstReference::Kind::Tag:
			// only what the index has a definition of
			if (!Frame()->HasDefinition(reference->Target))
				return {};
			link.Kind = LinkKind::Identifier;
			link.Hint = reference->Type == RstReference::Kind::Tag ? LookupHint::Tag : LookupHint::None;
			break;
		case RstReference::Kind::Path:
			link.Kind = LinkKind::Path;
			break;
		case RstReference::Kind::Document:
			link.Kind = LinkKind::Path;
			link.Target = "doc:" + reference->Target;   // relative to this file (or to Documentation/ with a leading /)
			break;
		case RstReference::Kind::Label:
			// :ref:`label`: its .. _label: target, wherever it is (indexed as ref:label)
			link.Target = "ref:" + reference->Target;
			if (!Frame()->HasDefinition(link.Target))
				return {};
			link.Kind = LinkKind::Identifier;
			break;
	}
	return link;
}

std::optional<std::string> CSourceView::LocalDeclarationPrefix(Sci_Position wordStart, std::string const& word) const {
	auto declaration = FindLocalDeclaration(wordStart, word);
	if (!declaration)
		return std::nullopt;
	// back to the start of the declaration: the previous ; { } ( or ,
	auto from = std::max<Sci_Position>(0, *declaration - 400);
	auto text = TextRange(from, *declaration);
	return DeclarationPrefix(text, text.size());
}

void CSourceView::SetBookmarks(std::vector<uint32_t> const& lines) {
	Sci(SCI_MARKERDELETEALL, MarkerBookmark);
	for (auto line : lines)
		Sci(SCI_MARKERADD, line, MarkerBookmark);
	// the spacer widens to show them
	auto dpi = static_cast<int>(::GetDpiForWindow(m_hWnd));
	Sci(SCI_SETMARGINWIDTHN, MarginSpacer, lines.empty() ? 4 : ::MulDiv(14, dpi, 96));
	if (m_Ruler.IsWindow())
		m_Ruler.SetMarks(COverviewRuler::Lane::Bookmarks, lines);
}

std::optional<MemberAccess> CSourceView::MemberAccessAtCaret() const {
	auto pos = Sci(SCI_GETCURRENTPOS);
	auto start = Sci(SCI_WORDSTARTPOSITION, pos, 1);
	if (start == Sci(SCI_WORDENDPOSITION, pos, 1) || HintBefore(start) != LookupHint::Member)
		return std::nullopt;
	return MemberAccessAt(start);
}

std::optional<MemberAccess> CSourceView::MemberAccessAt(Sci_Position memberStart) const {
	auto charAt = [&](Sci_Position p) { return p < 0 ? '\0' : static_cast<char>(Sci(SCI_GETCHARAT, p)); };
	auto skipSpace = [&](Sci_Position p) {
		while (p >= 0 && (charAt(p) == ' ' || charAt(p) == '\t' || charAt(p) == '\r' || charAt(p) == '\n'))
			p--;
		return p;
	};
	// back to the matching opening bracket
	auto matching = [&](Sci_Position p, char close, char open) {
		int depth = 0;
		for (auto limit = std::max<Sci_Position>(0, p - 2000); p >= limit; p--) {
			if (charAt(p) == close)
				depth++;
			else if (charAt(p) == open && --depth == 0)
				return p;
		}
		return Sci_Position(-1);
	};
	auto end = Sci(SCI_WORDENDPOSITION, memberStart, 1);
	std::vector<std::string> names{ TextRange(memberStart, end) };
	auto position = memberStart;
	MemberAccess access;
	for (int guard = 0; guard < 16; guard++) {
		auto p = skipSpace(position - 1);
		// the operator before the name: . or ->; none: the name is the root
		if (charAt(p) == '.')
			p--;
		else if (charAt(p) == '>' && charAt(p - 1) == '-')
			p -= 2;
		else
			break;
		p = skipSpace(p);
		// a[i]->x: the index doesn't change the type's name
		while (charAt(p) == ']') {
			p = matching(p, ']', '[');
			if (p < 0)
				return std::nullopt;
			p = skipSpace(p - 1);
		}
		if (charAt(p) == ')') {
			auto open = matching(p, ')', '(');
			if (open < 0)
				return std::nullopt;
			auto nameEnd = skipSpace(open - 1) + 1;
			auto nameStart = Sci(SCI_WORDSTARTPOSITION, nameEnd, 1);
			std::ranges::reverse(names);
			access.Members = std::move(names);
			// return (...)->y, if (...): a keyword before the parentheses doesn't make them a call
			if (nameStart != nameEnd && !IsCKeyword(TextRange(nameStart, nameEnd))) {
				// f(x)->y: what the function (or macro: container_of(...)) returns
				access.Root = TextRange(nameStart, nameEnd);
				access.RootIsCall = true;
				access.RootPosition = nameStart;
				access.RootArguments = TextRange(open + 1, p);
				return access;
			}
			// ((struct foo *)p)->y: the cast's type
			auto inner = TextRange(open + 1, p);
			auto first = inner.find_first_not_of(" \t\r\n");
			if (first == std::string::npos || inner[first] != '(')
				return std::nullopt;
			int depth = 0;
			for (auto i = first; i < inner.size(); i++) {
				if (inner[i] == '(')
					depth++;
				else if (inner[i] == ')' && --depth == 0) {
					auto type = TypeFromDeclaration(inner.substr(first + 1, i - first - 1));
					if (!type)
						return std::nullopt;
					access.CastType = type->Name;
					access.CastTag = type->Tag;
					access.RootPosition = open;
					return access;
				}
			}
			return std::nullopt;
		}
		if (!IsIdentChar(charAt(p)))
			return std::nullopt;
		auto nameStart = Sci(SCI_WORDSTARTPOSITION, p, 1);
		names.push_back(TextRange(nameStart, p + 1));
		position = nameStart;
	}
	if (names.size() < 2)
		return std::nullopt;
	access.Root = names.back();
	access.RootPosition = position;
	names.pop_back();
	std::ranges::reverse(names);
	access.Members = std::move(names);
	return access;
}

void CSourceView::SetConfig(KernelConfig const* config) {
	Sci(SCI_SETINDICATORCURRENT, IndicatorInactive);
	Sci(SCI_INDICATORCLEARRANGE, 0, Sci(SCI_GETLENGTH));
	if (!config || !IsCLike())
		return;
	auto length = static_cast<size_t>(Sci(SCI_GETLENGTH));
	auto text = reinterpret_cast<char const*>(Sci(SCI_GETCHARACTERPOINTER));
	for (auto [first, last] : FindInactiveLines({ text, length }, *config)) {
		auto start = Sci(SCI_POSITIONFROMLINE, first);
		auto end = Sci(SCI_GETLINEENDPOSITION, last);
		if (end > start)
			Sci(SCI_INDICATORFILLRANGE, start, end - start);
	}
}

CSourceView::Link CSourceView::FindMakefileLink(Sci_Position pos) const {
	// the token under the mouse: letters, digits and _ . - / +
	auto line = Sci(SCI_LINEFROMPOSITION, pos);
	auto lineStart = Sci(SCI_POSITIONFROMLINE, line);
	auto text = TextRange(lineStart, Sci(SCI_GETLINEENDPOSITION, line));
	auto at = static_cast<size_t>(pos - lineStart);
	auto isToken = [](char c) { return IsIdentChar(c) || c == '.' || c == '-' || c == '/' || c == '+'; };
	if (at >= text.size() || !isToken(text[at]))
		return {};
	auto comment = text.find('#');
	if (comment != std::string::npos && at > comment)
		return {};
	auto begin = at, end = at;
	while (begin > 0 && isToken(text[begin - 1]))
		begin--;
	while (end < text.size() && isToken(text[end]))
		end++;
	auto token = text.substr(begin, end - begin);

	// CONFIG_FOO: its Kconfig entry (only the identifier part of the token)
	auto word = at;
	auto wordBegin = word, wordEnd = word;
	while (wordBegin > 0 && IsIdentChar(text[wordBegin - 1]))
		wordBegin--;
	while (wordEnd < text.size() && IsIdentChar(text[wordEnd]))
		wordEnd++;
	auto identifier = text.substr(wordBegin, wordEnd - wordBegin);
	if (identifier.starts_with("CONFIG_") && Frame()->HasDefinition(identifier))
		return { LinkKind::Identifier, lineStart + static_cast<Sci_Position>(wordBegin), lineStart + static_cast<Sci_Position>(wordEnd), false, {} };

	// foo.o (foo.c, foo.S...) or dir/ (its Makefile)
	if ((token.size() > 2 && token.ends_with(".o")) || (token.size() > 1 && token.ends_with('/')))
		return { LinkKind::Path, lineStart + static_cast<Sci_Position>(begin), lineStart + static_cast<Sci_Position>(end), false, token };
	return {};
}

CSourceView::Link CSourceView::FindKconfigLink(Sci_Position pos) const {
	auto line = Sci(SCI_LINEFROMPOSITION, pos);
	auto lineStart = Sci(SCI_POSITIONFROMLINE, line);
	auto text = TextRange(lineStart, Sci(SCI_GETLINEENDPOSITION, line));
	auto at = static_cast<size_t>(pos - lineStart);

	// source "path" (and rsource, osource...): the file
	auto first = text.find_first_not_of(" \t");
	if (first != std::string::npos) {
		auto keywordEnd = text.find_first_of(" \t\"", first);
		auto keyword = text.substr(first, keywordEnd == std::string::npos ? std::string::npos : keywordEnd - first);
		if (keyword == "source" || keyword == "rsource" || keyword == "osource" || keyword == "orsource") {
			auto open = text.find('"', first);
			auto close = open == std::string::npos ? std::string::npos : text.find('"', open + 1);
			if (close != std::string::npos && at > open && at < close) {
				auto target = text.substr(open + 1, close - open - 1);
				if (keyword[0] == 'r' || keyword.starts_with("or"))
					target = "./" + target;    // relative to this file
				return { LinkKind::Path, lineStart + static_cast<Sci_Position>(open + 1), lineStart + static_cast<Sci_Position>(close), false, target };
			}
			return {};
		}
	}

	// a symbol: FOO is CONFIG_FOO
	auto style = static_cast<int>(Sci(SCI_GETSTYLEAT, pos));
	if (style == SCE_SH_COMMENTLINE || style == SCE_SH_STRING || style == SCE_SH_CHARACTER)
		return {};
	auto start = Sci(SCI_WORDSTARTPOSITION, pos, 1);
	auto end = Sci(SCI_WORDENDPOSITION, pos, 1);
	if (start == end)
		return {};
	auto symbol = "CONFIG_" + TextRange(start, end);
	if (!Frame()->HasDefinition(symbol))
		return {};
	return { LinkKind::Identifier, start, end, false, symbol };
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

void CSourceView::FollowLink(Link link) {
	ClearLink();
	auto text = TextRange(link.Start, link.End);
	// the caret where the click was: that's where Back returns to
	Sci(SCI_SETEMPTYSELECTION, link.Start);
	switch (link.Kind) {
		case LinkKind::Include:
			Frame()->OpenInclude(this, text, link.SystemInclude);
			break;
		case LinkKind::Path:
			Frame()->OpenRelatedPath(this, link.Target);
			break;
		case LinkKind::Identifier:
			// a parameter or local of this function first: the index only knows file-scope names
			if (link.Target.empty() && IsCLike() && HintBefore(link.Start) == LookupHint::Member) {
				// p->member: the member of p's struct, when its type can be followed
				if (auto access = MemberAccessAt(link.Start)) {
					if (auto member = Frame()->ResolveMember(this, *access)) {
						Frame()->NavigateTo(member->Path, static_cast<int>(member->Line), static_cast<int>(member->Column),
							static_cast<int>(member->Name.size()));
						break;
					}
				}
			}
			if (link.Target.empty()) {
				if (auto local = FindLocalDeclaration(link.Start, text)) {
					auto line = Sci(SCI_LINEFROMPOSITION, *local);
					Frame()->NavigateTo(m_Path, static_cast<int>(line), static_cast<int>(*local - Sci(SCI_POSITIONFROMLINE, line)),
						static_cast<int>(text.size()));
					break;
				}
			}
			Frame()->GoToDefinition(this, link.Target.empty() ? text : link.Target,
				IsCLike() ? HintBefore(link.Start) : link.Hint);
			break;
		default:
			break;
	}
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
			FollowLink(m_Link);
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

LRESULT CSourceView::OnSciKey(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
	bHandled = FALSE;
	// Shift pressed while the hover's tip shows: again, with a macro's full expansion (not the key's repeats)
	if (uMsg == WM_KEYDOWN && wParam == VK_SHIFT && !(lParam & (1 << 30)) && m_TipPosition >= 0 && Sci(SCI_CALLTIPACTIVE)) {
		ShowSymbolTip(m_TipPosition, true);
		return 0;
	}
	if (uMsg == WM_KEYDOWN && wParam == VK_ESCAPE) {
		Sci(SCI_CALLTIPCANCEL);
		if (IsFindVisible())
			OnFindClose();
		return 0;
	}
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
	UpdateRulerView();   // the caret and the visible lines
	if (scn->updated & SC_UPDATE_SELECTION) {
		auto pos = Sci(SCI_GETCURRENTPOS);
		auto line = Sci(SCI_LINEFROMPOSITION, pos);
		auto column = Sci(SCI_GETCOLUMN, pos);
		Frame()->SetStatusText(StatusPosition, std::format(L"Ln {}, Col {}", line + 1, column + 1).c_str());
		if (line != m_LastLine) {
			m_LastLine = static_cast<int>(line);
			Frame()->CaretLineChanged(this, m_LastLine);
		}
	}
	return 0;
}

//
// Hover: the definition of the identifier under the mouse, in a call tip
//

LRESULT CSourceView::OnDwellStart(int, LPNMHDR hdr, BOOL&) {
	auto scn = reinterpret_cast<SCNotification*>(hdr);
	// not while Ctrl shows links, nor for a window in the background
	if (scn->position >= 0 && ::GetKeyState(VK_CONTROL) >= 0 && ::GetForegroundWindow() == GetTopLevelWindow())
		if (ShowSymbolTip(scn->position, ::GetKeyState(VK_SHIFT) < 0))
			m_TipPosition = scn->position;
	return 0;
}

void CSourceView::ShowQuickInfo() {
	auto pos = Sci(SCI_GETCURRENTPOS);
	if (ShowSymbolTip(pos))
		m_TipPosition = pos;
	else if (pos > 0 && ShowSymbolTip(pos - 1))
		m_TipPosition = pos - 1;
	else
		::MessageBeep(MB_OK);
}

std::optional<std::pair<std::string, Sci_Position>> CSourceView::CallArgumentsAfter(Sci_Position end) const {
	auto open = end;
	while (open < Sci(SCI_GETLENGTH) && (Sci(SCI_GETCHARAT, open) == ' ' || Sci(SCI_GETCHARAT, open) == '\t'))
		open++;
	if (Sci(SCI_GETCHARAT, open) != '(')
		return std::nullopt;
	auto raw = TextRange(open, std::min<Sci_Position>(open + 4000, Sci(SCI_GETLENGTH)));
	auto blanked = BlankCommentsAndStrings(raw);    // the parentheses that count: not in strings
	int depth = 0;
	for (size_t i = 0; i < blanked.size(); i++) {
		if (blanked[i] == '(')
			depth++;
		else if (blanked[i] == ')' && --depth == 0)
			return std::pair{ raw.substr(1, i - 1), open + 1 };
	}
	return std::nullopt;
}

bool CSourceView::ShowSymbolTip(Sci_Position pos, bool fullExpansion) {
	auto start = Sci(SCI_WORDSTARTPOSITION, pos, 1);
	auto end = Sci(SCI_WORDENDPOSITION, pos, 1);
	if (start == end)
		return false;
	auto word = TextRange(start, end);
	if (word.empty() || !IsIdentStart(word[0]))
		return false;

	std::string query;
	auto hint = LookupHint::None;
	if (IsCLike()) {
		// sizeof(...), offsetof(type, member) and the like: worked out
		if (word == "sizeof" || word == "offsetof" || word == "offsetofend" || word == "sizeof_field") {
			auto call = CallArgumentsAfter(end);
			if (!call)
				return false;
			// sizeof(*p), sizeof(p): a local's declaration, unless it's an array (its size isn't in the text before it)
			std::optional<std::string> localPrefix;
			if (word == "sizeof") {
				auto const& args = call->first;
				auto first = args.find_first_not_of(" \t*(");
				if (first != std::string::npos && IsIdentStart(args[first])) {
					auto last = first;
					while (last < args.size() && IsIdentChar(args[last]))
						last++;
					auto name = args.substr(first, last - first);
					auto at = call->second + static_cast<Sci_Position>(first);
					if (name != "struct" && name != "union" && name != "enum")
						if (auto declaration = FindLocalDeclaration(at, name)) {
							auto after = *declaration + static_cast<Sci_Position>(name.size());
							while (Sci(SCI_GETCHARAT, after) == ' ')
								after++;
							if (Sci(SCI_GETCHARAT, after) != '[')
								localPrefix = LocalDeclarationPrefix(at, name);
						}
				}
			}
			auto tip = Frame()->DescribeSize(this, word, call->first, localPrefix);
			if (tip.empty())
				return false;
			Sci(SCI_CALLTIPSHOW, start, reinterpret_cast<sptr_t>(tip.c_str()));
			return true;
		}
		if (!IsLinkableStyle(static_cast<int>(Sci(SCI_GETSTYLEAT, pos))))
			return false;
		// p->member: the member of p's struct
		if (HintBefore(start) == LookupHint::Member) {
			if (auto access = MemberAccessAt(start)) {
				if (auto member = Frame()->ResolveMember(this, *access)) {
					auto tip = Frame()->DescribeDefinition(*member, 0);
					if (!tip.empty()) {
						Sci(SCI_CALLTIPSHOW, start, reinterpret_cast<sptr_t>(tip.c_str()));
						return true;
					}
				}
			}
		}
		// a parameter or local: its declaration
		if (auto local = FindLocalDeclaration(start, word)) {
			auto line = Sci(SCI_LINEFROMPOSITION, *local);
			auto declaration = TextRange(Sci(SCI_POSITIONFROMLINE, line), Sci(SCI_GETLINEENDPOSITION, line));
			declaration.erase(0, declaration.find_first_not_of(" \t"));
			// before the function's body: a parameter
			bool parameter = false;
			for (auto const& d : m_Definitions) {
				if (d.Kind == SymbolKind::Function && d.Line <= line && static_cast<uint32_t>(line) <= d.EndLine) {
					auto body = TextRange(Sci(SCI_POSITIONFROMLINE, d.Line), *local).find('{');
					parameter = body == std::string::npos;
				}
			}
			auto tip = std::format("{} {}:{}\n\n{}", parameter ? "parameter" : "local variable", m_Path, line + 1, declaration);
			Sci(SCI_CALLTIPSHOW, start, reinterpret_cast<sptr_t>(tip.c_str()));
			return true;
		}
		query = word;
		hint = HintBefore(start);
	}
	else if (m_Language == SourceLanguage::Kconfig || m_Language == SourceLanguage::Rst) {
		auto link = FindLinkAt(pos);
		if (link.Kind != LinkKind::Identifier)
			return false;
		query = link.Target;
		hint = link.Hint;
	}
	else if (m_Language == SourceLanguage::Makefile && word.starts_with("CONFIG_")) {
		query = word;
	}
	else {
		return false;
	}
	// word(...): its arguments, for a macro's expansion
	std::optional<std::string> callArguments;
	if (IsCLike())
		if (auto call = CallArgumentsAfter(end))
			callArguments = std::move(call->first);
	auto text = Frame()->DescribeSymbol(this, query, hint, callArguments, fullExpansion);
	if (text.empty())
		return false;
	Sci(SCI_CALLTIPSHOW, start, reinterpret_cast<sptr_t>(text.c_str()));
	return true;
}

LRESULT CSourceView::OnDwellEnd(int, LPNMHDR, BOOL&) {
	m_TipPosition = -1;
	Sci(SCI_CALLTIPCANCEL);
	return 0;
}

//
// Find in the file
//

bool CSourceView::IsFindVisible() const {
	return m_FindBar.IsWindow() && m_FindBar.IsWindowVisible();
}

void CSourceView::ShowFind() {
	if (!m_FindBar.IsWindow()) {
		m_FindBar.Create(m_hWnd, this, Frame()->UIFont());
		m_hWndToolBar = m_FindBar;
		WTLHelper::ApplyMode(m_FindBar);   // its buttons in the current mode's colors
	}
	// the selection (within a line) or the word at the caret, which is then the first match; else the last text
	m_FindStart = Sci(SCI_GETSELECTIONSTART);
	auto text = SelectedText();
	if (text.empty()) {
		text = WordAtCaret().first;
		if (!text.empty())
			m_FindStart = Sci(SCI_WORDSTARTPOSITION, Sci(SCI_GETCURRENTPOS), 1);
	}
	if (!text.empty())
		m_FindBar.SetText(ToWide(text));
	if (!m_FindBar.IsWindowVisible()) {
		m_FindBar.ShowWindow(SW_SHOWNOACTIVATE);
		UpdateLayout();
	}
	m_FindBar.FocusText();
	m_FindValid = false;
	RunFind(0);
}

void CSourceView::FindNext(int direction) {
	if (!m_FindBar.IsWindow() || m_FindBar.Options().Pattern.empty()) {
		ShowFind();
		return;
	}
	RunFind(direction);
}

void CSourceView::OnFind(int direction) {
	if (direction == 0)
		m_FindStart = Sci(SCI_GETSELECTIONSTART);   // incremental: from where the search started
	RunFind(direction);
}

void CSourceView::OnFindClose() {
	ClearFindHighlights();
	m_FindValid = false;
	if (m_FindBar.IsWindow()) {
		m_FindBar.ShowWindow(SW_HIDE);
		UpdateLayout();
	}
	m_Sci.SetFocus();
}

void CSourceView::ClearFindHighlights() {
	Sci(SCI_SETINDICATORCURRENT, IndicatorFind);
	Sci(SCI_INDICATORCLEARRANGE, 0, Sci(SCI_GETLENGTH));
	if (m_Ruler.IsWindow())
		m_Ruler.SetMarks(COverviewRuler::Lane::Find, {});
}

void CSourceView::RunFind(int direction) {
	auto options = m_FindBar.Options();
	if (!m_FindValid || !SameOptions(options, m_FindOptions)) {
		// all the matches again, highlighted
		ClearFindHighlights();
		m_FindMatches.clear();
		m_FindOptions = options;
		m_FindValid = true;
		if (options.Pattern.empty()) {
			m_FindBar.SetStatus(L"");
			return;
		}
		TextMatcher matcher;
		std::string error;
		if (!matcher.Compile(options, error)) {
			m_FindBar.SetStatus(ToWide(error));
			m_FindValid = false;
			return;
		}
		auto length = static_cast<size_t>(Sci(SCI_GETLENGTH));
		auto text = reinterpret_cast<char const*>(Sci(SCI_GETCHARACTERPOINTER));
		matcher.FindAll({ text, length }, [&](size_t offset, size_t size) {
			m_FindMatches.emplace_back(static_cast<Sci_Position>(offset), static_cast<Sci_Position>(size));
			return m_FindMatches.size() < 100'000;
			});
		Sci(SCI_SETINDICATORCURRENT, IndicatorFind);
		std::vector<uint32_t> lines;
		for (auto [start, size] : m_FindMatches) {
			Sci(SCI_INDICATORFILLRANGE, start, size);
			auto line = static_cast<uint32_t>(Sci(SCI_LINEFROMPOSITION, start));
			if (lines.empty() || lines.back() != line)
				lines.push_back(line);
		}
		if (m_Ruler.IsWindow())
			m_Ruler.SetMarks(COverviewRuler::Lane::Find, std::move(lines));
	}
	if (m_FindMatches.empty()) {
		m_FindBar.SetStatus(L"No results");
		if (direction != 0)
			::MessageBeep(MB_OK);
		return;
	}

	// which one: from where the search started, or after / before the selection (wrapping around)
	auto count = m_FindMatches.size();
	size_t index = 0;
	auto selStart = Sci(SCI_GETSELECTIONSTART);
	auto first = [&](auto pred) {
		auto it = std::ranges::find_if(m_FindMatches, pred);
		return it == m_FindMatches.end() ? count : static_cast<size_t>(it - m_FindMatches.begin());
	};
	if (direction == 0) {
		index = first([&](auto const& m) { return m.first >= m_FindStart; });
		if (index == count)
			index = 0;
	}
	else if (direction > 0) {
		index = first([&](auto const& m) { return m.first > selStart; });
		if (index == count)
			index = 0;
	}
	else {
		index = count;
		for (size_t i = count; i-- > 0;) {
			if (m_FindMatches[i].first < selStart) {
				index = i;
				break;
			}
		}
		if (index == count)
			index = count - 1;
	}
	auto [start, size] = m_FindMatches[index];
	auto line = Sci(SCI_LINEFROMPOSITION, start);
	Sci(SCI_ENSUREVISIBLEENFORCEPOLICY, line);
	Sci(SCI_SETSEL, start, start + size);
	Sci(SCI_SCROLLRANGE, start + size, start);
	m_FindBar.SetStatus(std::format(L"{} of {}{}", index + 1, count, count >= 100'000 ? L"+" : L""));
}

