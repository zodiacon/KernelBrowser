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
	virtual void SetStatusText(int pane, PCWSTR text) = 0;
};

enum StatusPane {
	StatusMessage,
	StatusVersion,
	StatusIndex,
	StatusPosition,
};
