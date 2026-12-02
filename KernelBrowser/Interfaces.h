#pragma once

#include <Resolver.h>
#include <string>
#include <string_view>

class CSourceView;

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
	virtual std::string DescribeSymbol(CSourceView* view, std::string const& word, LookupHint hint) = 0;
	virtual void CaretLineChanged(CSourceView* view, int line) = 0;
	// opens the file (if it isn't) and selects there, with a history entry
	virtual void NavigateTo(std::string const& path, int line, int column, int length) = 0;
	virtual void SetStatusText(int pane, PCWSTR text) = 0;
};

enum StatusPane {
	StatusMessage,
	StatusVersion,
	StatusIndex,
	StatusPosition,
};
