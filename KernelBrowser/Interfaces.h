#pragma once

#include <Resolver.h>
#include <string>
#include <string_view>

class CSourceView;

// p->a.b at b: where the expression starts and the members after it
struct MemberAccess {
	std::string Root;                   // a variable, or a function's name when RootIsCall (its result)
	intptr_t RootPosition{ -1 };        // in the view
	bool RootIsCall{ false };
	std::string RootArguments;          // a call's: container_of(ptr, struct foo, member) names its type
	std::string CastType;               // ((struct foo *)p)->a: the type, with no root
	bool CastTag{ false };
	std::vector<std::string> Members;   // a, b: the last one is looked up
};

// posted by the indexing thread
const UINT WM_INDEX_PROGRESS = WM_APP + 1;     // wParam: done, lParam: total
const UINT WM_INDEX_DONE = WM_APP + 2;         // lParam: IndexStats* (the frame deletes it)

//
// What the views need from the frame. Views don't know CMainFrame: they call back through this.
//
struct IMainFrame {
	// whether Ctrl+hover should turn the word into a link
	virtual bool HasDefinition(std::string_view word) = 0;
	virtual void GoToDefinition(CSourceView* view, std::string const& word, LookupHint hint) = 0;
	virtual void OpenInclude(CSourceView* view, std::string const& include, bool system) = 0;
	// a Makefile's foo.o or dir/, a Kconfig's source "path" ("./path" is relative to the view's file)
	virtual void OpenRelatedPath(CSourceView* view, std::string const& target) = 0;
	// the hover's text: where the best definition is and what it looks like; "" for none
	// the hover's text; callArguments: the word is called (word(...)), with these (a macro's expansion is added)
	// sizeof(...), offsetof(type, member), offsetofend, sizeof_field: the number; localPrefix: a local's declaration
	// before its name, when the argument is one (sizeof(p), sizeof(*p))
	virtual std::string DescribeSize(CSourceView* view, std::string const& word, std::string const& arguments,
		std::optional<std::string> const& localPrefix) = 0;
	// fullExpansion: a macro's, all the way (Shift with the hover), instead of its one level
	virtual std::string DescribeSymbol(CSourceView* view, std::string const& word, LookupHint hint,
		std::optional<std::string> const& callArguments = {}, bool fullExpansion = false) = 0;
	virtual void CaretLineChanged(CSourceView* view, int line) = 0;
	// opens the file (if it isn't) and selects there, with a history entry
	virtual void NavigateTo(std::string const& path, int line, int column, int length) = 0;
	// the member p->a.b names (through the types of p and a); nullopt if a type along the way isn't known
	virtual std::optional<DefinitionLocation> ResolveMember(CSourceView* view, struct MemberAccess const& access) = 0;
	// the hover's text for a definition already chosen
	virtual std::string DescribeDefinition(DefinitionLocation const& definition, size_t others) = 0;
	virtual void SetStatusText(int pane, PCWSTR text) = 0;
	// a click on a blame mark: the commit's message
	virtual void ShowCommit(CSourceView* view, std::string const& commit, int line) = 0;
	// what a commit changed in a file (path: the file's in that commit): a diff from its parent's
	virtual void ShowCommitChange(CSourceView* view, std::string const& commit, std::string const& path) = 0;
	// a right-click on a blame mark: the commit's menu (show it in a tab, its change to the file, its message)
	virtual void ShowBlameMenu(CSourceView* view, std::string const& commit, std::string const& path, int line, POINT screen) = 0;
	// the font for everything but the code (the find bar's)
	virtual HFONT UIFont() const = 0;
	// the editor's right-click menu for what's at the caret (screen coordinates)
	virtual void ShowContextMenu(CSourceView* view, POINT screen) = 0;
};

enum StatusPane {
	StatusMessage,
	StatusVersion,
	StatusIndex,
	StatusPosition,
};
