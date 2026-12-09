#pragma once

#include <CallHierarchy.h>
#include <WTLHelper.h>

//
// The call hierarchy of a function: "Calls to" (its callers, and theirs as they're expanded) and "Calls from" (its
// callees, and theirs). Callers are found in the background (the host answers with AddCallers); callees right away.
// Enter or a double click goes to a caller's first call, or to a callee's definition.
//
class CCallTreeView : public CWindowImpl<CCallTreeView> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_CallTree", CS_HREDRAW | CS_VREDRAW, -1)

	struct Node {
		std::string Name;
		SymbolKind Kind{ SymbolKind::Function };
		std::string Path;
		uint32_t Line{ 0 }, Column{ 0 };        // the definition
		bool HasSite{ false };                  // a caller: where it calls
		uint32_t SiteLine{ 0 }, SiteColumn{ 0 }, Calls{ 0 };
		bool Callers{ true };                   // what its children are: its callers, or its callees
		bool Loaded{ false };
		// a function pointer: a struct's member a function is stored in (calls to: the initializer; calls from:
		// the call through it); Path and Line are where
		bool Pointer{ false };
		std::string Struct, Member, Object;
		// the member's definition (which struct's member it is); empty when its type wasn't known
		std::string MemberPath;
		uint32_t MemberLine{ 0 };
		// found through a member whose struct wasn't known: maybe another struct's
		bool Uncertain{ false };
	};

	struct IHost {
		// a node activated: Enter or a double click (with Ctrl: in the other tab group)
		virtual void OpenLocation(std::string const& path, int line, int column, int length) = 0;
		// a node's children found in the background (a function's callers, a pointer's callers or the functions
		// stored in it), then given with AddChildren(request, ...)
		virtual void RequestChildren(UINT_PTR request, Node const& node) = 0;
		virtual std::vector<Node> FindCallees(Node const& node) = 0;
	};

	HWND Create(HWND parent, HFONT font, IHost* host);
	void ShowRoot(Node root);
	void AddChildren(UINT_PTR request, std::vector<Node> children);
	void Clear();
	bool IsEmpty() const { return m_Nodes.empty(); }
	// a line of text in place of a tree (what fills it)
	void ShowMessage(PCWSTR text);
	void SetFont(HFONT font) { m_Tree.SetFont(font); }
	bool IsWaiting(UINT_PTR request) const { return m_Pending.contains(request); }

	BEGIN_MSG_MAP(CCallTreeView)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		NOTIFY_CODE_HANDLER(TVN_ITEMEXPANDING, OnItemExpanding)
		NOTIFY_CODE_HANDLER(NM_DBLCLK, OnActivate)
		NOTIFY_CODE_HANDLER(TVN_KEYDOWN, OnKeyDown)
		NOTIFY_CODE_HANDLER(NM_RCLICK, OnRightClick)
	END_MSG_MAP()

	// a right-click: the item under it selected first (screen coordinates); opening it, its text
	std::function<void(POINT)> OnContextMenu;
	void ActivateSelected() { Activate(m_Tree.GetSelectedItem()); }
	bool HasLocation() const;
	std::optional<Node> SelectedNode() const;
	std::wstring SelectedText() const;

private:
	static constexpr LPARAM NoNode = -1;

	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&);
	LRESULT OnItemExpanding(int, LPNMHDR, BOOL&);
	LRESULT OnActivate(int, LPNMHDR, BOOL&);
	LRESULT OnKeyDown(int, LPNMHDR, BOOL&);

	HTREEITEM Insert(HTREEITEM parent, Node node, std::wstring const& text, bool expandable);
	void InsertMessage(HTREEITEM parent, PCWSTR text);
	void Load(HTREEITEM item);
	void Activate(HTREEITEM item);
	LRESULT OnRightClick(int, LPNMHDR, BOOL&);
	static std::wstring NodeText(Node const& node);

	CTreeViewCtrl m_Tree;
	IHost* m_Host{ nullptr };
	std::deque<Node> m_Nodes;
	std::unordered_map<UINT_PTR, HTREEITEM> m_Pending;
	UINT_PTR m_NextRequest{ 0 };
};
