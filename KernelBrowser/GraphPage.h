#pragma once

#include <NodeGraphControl.h>
#include <FlowGraph.h>
#include <WTLHelper.h>
#include "CallTreeView.h"
#include "Utf8.h"
#include <map>

//
// A tab among the editors with a graph (WTLHelper's NodeGraphControl, laid out by LayoutLayered):
// - a function's flow (FlowGraph): its blocks of code, the ways between them colored by kind (true green, false red, a
//   case orange, back to a loop's condition blue, goto purple; dotted from an #if);
// - a call graph: a function, its callers above and its callees below, more of either added from a node's right-click
//   menu (callees found now, callers and the functions stored in a member in the background: AddChildren).
// A double click goes to a node's code.
//
class CGraphPage : public CWindowImpl<CGraphPage> {
public:
	DECLARE_WND_CLASS_EX(L"KernelBrowser_GraphPage", CS_HREDRAW | CS_VREDRAW, -1)

	enum class Kind { Flow, Calls };

	std::function<void(CGraphPage*)> OnDestroyed;
	std::function<void(std::string const& path, uint32_t line)> OnOpen;
	std::function<void(int node, POINT screen)> OnContextMenu;     // node: an index (Info), -1 for the canvas
	// a call graph's: a node's callees now, and its callers (or the functions stored in a member) in the background,
	// answered with AddChildren(request, ...); 0: not asked
	std::function<std::vector<CCallTreeView::Node>(CCallTreeView::Node const&)> FindCallees;
	std::function<UINT_PTR(CCallTreeView::Node const&)> RequestChildren;
	std::string Key;            // which (version, function, kind): an open one is shown again rather than another made

	struct Info {
		std::string Name;       // a call graph's function (or member); empty for a block
		std::string Path;
		uint32_t Line{ 0 };
		bool Function{ false }; // a function with a body: it has a flow graph
		bool Pointer{ false };
		bool CanCallees{ false }, CanCallers{ false };
		std::wstring Text;
	};

	HWND Create(HWND parent, std::wstring title, HFONT font) {
		m_Title = std::move(title);
		m_Font = font;
		CWindowImpl::Create(parent, rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
		m_Graph.Create(m_hWnd, 0, 0, 0, 0, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP,
			NGCS_GRID | NGCS_READONLY | NGCS_HIGHLIGHT);
		m_Graph.SetMinimapVisible(true);
		Layout();
		return m_hWnd;
	}

	Kind GraphKind() const noexcept { return m_Kind; }
	std::wstring const& Title() const noexcept { return m_Title; }

	void ShowFlow(FlowGraph const& graph, std::string const& path) {
		m_Kind = Kind::Flow;
		m_Items.clear();
		m_Links.clear();
		for (size_t i = 0; i < graph.Blocks.size(); i++) {
			auto const& b = graph.Blocks[i];
			Item item;
			for (auto const& line : b.Lines) {
				if (!item.Text.empty())
					item.Text += L'\n';
				item.Text += ToWide(line);
			}
			item.Path = path;
			item.Line = b.Line;
			item.Look = b.Kind == FlowBlockKind::Entry ? Look::Entry : b.Kind == FlowBlockKind::Exit ? Look::Exit :
				b.Kind == FlowBlockKind::LoopHead ? Look::Loop : b.Ending == FlowEnd::NoReturn ? Look::NoReturn : Look::Code;
			item.Tooltip = std::format(L"Lines {}-{}{}\nDouble-click to go to the code", b.Line + 1, b.EndLine + 1, EndingText(b.Ending));
			m_Items.push_back(std::move(item));
		}
		for (auto const& e : graph.Edges) {
			Link link{ e.From, e.To, e.Kind, ToWide(e.Label) };
			link.Dotted = e.From < graph.Blocks.size() && graph.Blocks[e.From].Ending == FlowEnd::Preprocessor;
			m_Links.push_back(std::move(link));
		}
		m_Entry = graph.Entry;
		m_Exit = graph.Exit;
		auto branches = std::ranges::count_if(graph.Blocks, [](FlowBlock const& b) { return b.Ending == FlowEnd::Branch; });
		auto loops = std::ranges::count_if(graph.Blocks, [](FlowBlock const& b) { return b.Kind == FlowBlockKind::LoopHead; });
		m_Summary = std::format(L"{} blocks, {} if{}, {} loop{}, cyclomatic complexity {}{}", graph.Blocks.size(),
			branches, branches == 1 ? L"" : L"s", loops, loops == 1 ? L"" : L"s", graph.Decisions + 1,
			graph.Truncated ? L" (cut: too many blocks)" : L"");
		Rebuild(true);
	}

	// a call graph: the function, its callees and its callers (asked for)
	void ShowCalls(CCallTreeView::Node root) {
		m_Kind = Kind::Calls;
		m_Calls.clear();
		m_CallEdges.clear();
		m_CallIndex.clear();
		m_Pending.clear();
		AddCall(std::move(root));
		Expand(0, false, false);
		Expand(0, true, false);
		RebuildCalls(true);
	}

	// a background request's answer: a node's callers, or the functions stored in a member
	void AddChildren(UINT_PTR request, std::vector<CCallTreeView::Node> children) {
		auto it = m_Pending.find(request);
		if (it == m_Pending.end())
			return;
		auto [index, callers] = it->second;
		m_Pending.erase(it);
		m_Calls[index].Pending = false;
		size_t added = 0;
		for (auto& child : children) {
			if (m_Calls.size() >= MaxCalls)
				break;
			auto before = m_Calls.size();
			auto c = AddCall(std::move(child));
			added += m_Calls.size() - before;
			if (callers)
				m_CallEdges.insert({ c, index });
			else
				m_CallEdges.insert({ index, c });
		}
		if (callers && children.empty())
			m_Calls[index].NoCallers = true;
		RebuildCalls(false, index);
	}

	bool IsWaiting(UINT_PTR request) const {
		return m_Pending.contains(request);
	}

	// the background requests were stopped
	void DropRequests() {
		for (auto& [request, pending] : m_Pending)
			m_Calls[pending.first].Pending = false, (pending.second ? m_Calls[pending.first].Callers : m_Calls[pending.first].Callees) = false;
		m_Pending.clear();
		UpdateSummary();
	}

	// the node selected (with the keyboard's menu), -1 when none
	int SelectedNode() const {
		auto selected = m_Graph.GetSelectedNodes();
		return selected.empty() ? -1 : IndexOf(selected.front());
	}

	std::optional<Info> NodeInfo(int index) const {
		if (index < 0 || index >= static_cast<int>(m_Items.size()))
			return std::nullopt;
		auto const& item = m_Items[index];
		Info info{ {}, item.Path, item.Line };
		info.Text = item.Text;
		if (m_Kind == Kind::Calls && index < static_cast<int>(m_Calls.size())) {
			auto const& call = m_Calls[index];
			info.Name = call.Node.Pointer ? call.Node.Member : call.Node.Name;
			info.Pointer = call.Node.Pointer;
			info.Function = !call.Node.Pointer && call.Node.Kind == SymbolKind::Function;
			info.CanCallees = !call.Callees && !call.Pending;
			info.CanCallers = !call.Callers && !call.Pending;
		}
		return info;
	}

	// a call graph's node: its callees (callers false) or its callers added
	void Expand(int index, bool callers, bool rebuild = true) {
		if (m_Kind != Kind::Calls || index < 0 || index >= static_cast<int>(m_Calls.size()))
			return;
		auto& call = m_Calls[index];
		if (callers ? call.Callers : call.Callees)
			return;
		(callers ? call.Callers : call.Callees) = true;
		auto node = call.Node;
		if (callers || node.Pointer) {
			// in the background: the callers (of a member: the calls through it), or what a member holds
			node.Callers = callers;
			UINT_PTR request = RequestChildren ? RequestChildren(node) : 0;
			if (request) {
				m_Pending[request] = { static_cast<size_t>(index), callers };
				call.Pending = true;
			}
			UpdateSummary();
			return;
		}
		if (FindCallees) {
			for (auto& callee : FindCallees(node)) {
				if (m_Calls.size() >= MaxCalls)
					break;
				if (callee.Kind == SymbolKind::Macro && !m_ShowMacros)
					continue;
				auto c = AddCall(std::move(callee));
				m_CallEdges.insert({ static_cast<size_t>(index), c });
			}
		}
		if (rebuild)
			RebuildCalls(false, index);
	}

	bool ShowMacros() const noexcept { return m_ShowMacros; }
	void SetShowMacros(bool show) {
		m_ShowMacros = show;
		if (m_Kind != Kind::Calls || m_Calls.empty())
			return;
		// the callees found again for the nodes that have them
		std::vector<size_t> expanded;
		for (size_t i = 0; i < m_Calls.size(); i++)
			if (m_Calls[i].Callees && !m_Calls[i].Node.Pointer)
				expanded.push_back(i);
		if (!show) {
			// the macros and what's only reached through them go
			std::vector<bool> keep(m_Calls.size(), true);
			for (size_t i = 1; i < m_Calls.size(); i++)
				if (m_Calls[i].Node.Kind == SymbolKind::Macro)
					keep[i] = false;
			Retain(keep);
		}
		else {
			for (auto i : expanded) {
				m_Calls[i].Callees = false;
				Expand(static_cast<int>(i), false, false);
			}
		}
		RebuildCalls(false);
	}

	void FitToWindow() {
		m_Graph.FitInView();
	}

	bool SaveSvg(std::wstring const& path) {
		return m_Graph.GetModel()->SaveSvg(path.c_str());
	}

	// every node's text, the call graph's edges as caller -> callee
	std::wstring AllText() const {
		std::wstring text;
		if (m_Kind == Kind::Flow) {
			for (size_t i = 0; i < m_Items.size(); i++) {
				text += std::format(L"[{}] line {}\n", i, m_Items[i].Line + 1);
				std::wstring_view block = m_Items[i].Text;
				while (!block.empty()) {
					auto end = block.find(L'\n');
					text += L"    " + std::wstring(block.substr(0, end)) + L"\n";
					block.remove_prefix(end == std::wstring_view::npos ? block.size() : end + 1);
				}
				for (auto const& link : m_Links)
					if (link.From == i)
						text += std::format(L"  -> [{}] {}\n", link.To, KindText(link.Kind));
			}
		}
		else {
			for (auto [from, to] : m_CallEdges)
				text += ToWide(CallName(m_Calls[from].Node)) + L" -> " + ToWide(CallName(m_Calls[to].Node)) + L"\n";
		}
		return text;
	}

	void SetFont(HFONT font) {
		m_Font = font;
		Layout();
		Invalidate();
	}

	BEGIN_MSG_MAP(CGraphPage)
		MESSAGE_HANDLER(WM_PAINT, OnPaint)
		MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
		MESSAGE_HANDLER(WM_SIZE, OnSize)
		MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
		MESSAGE_HANDLER(WTLHelper::ThemeChangedMessage, OnThemeChanged)
		NOTIFY_CODE_HANDLER(NGCN_NODEDBLCLICK, OnNodeDoubleClick)
		NOTIFY_CODE_HANDLER(NGCN_CONTEXTMENU, OnGraphContextMenu)
	END_MSG_MAP()

private:
	static constexpr size_t MaxCalls = 400;
	// the code's size in the nodes (Consolas, 12 units): a character, a line, the room around the text
	static constexpr float CharWidth = 6.7f;
	static constexpr float LineHeight = 14.5f;
	static constexpr float PadX = 20.0f;
	static constexpr float PadY = 14.0f;

	enum class Look { Code, Entry, Exit, Loop, NoReturn, Root, Function, Macro, Pointer };

	struct Item {
		std::wstring Text;
		std::string Path;
		uint32_t Line{ 0 };
		Look Look{ Look::Code };
		std::wstring Tooltip;
	};

	struct Link {
		size_t From{ 0 }, To{ 0 };
		FlowEdgeKind Kind{ FlowEdgeKind::Plain };
		std::wstring Label;
		bool Dotted{ false };
	};

	struct Call {
		CCallTreeView::Node Node;
		bool Callees{ false }, Callers{ false };     // asked for
		bool Pending{ false };
		bool NoCallers{ false };
	};

	static PCWSTR EndingText(FlowEnd end) {
		switch (end) {
			case FlowEnd::Branch: return L", then a decision";
			case FlowEnd::Preprocessor: return L", then #if: which branch is compiled";
			case FlowEnd::Switch: return L", then a switch";
			case FlowEnd::Loop: return L": a loop's condition";
			case FlowEnd::Return: return L", returns";
			case FlowEnd::Goto: return L", goes to a label";
			case FlowEnd::Break: return L", leaves the loop or switch";
			case FlowEnd::Continue: return L", goes on with the loop";
			case FlowEnd::NoReturn: return L", doesn't return";
			default: return L"";
		}
	}

	static PCWSTR KindText(FlowEdgeKind kind) {
		switch (kind) {
			case FlowEdgeKind::True: return L"true";
			case FlowEdgeKind::False: return L"false";
			case FlowEdgeKind::Case: return L"case";
			case FlowEdgeKind::Back: return L"back";
			case FlowEdgeKind::Goto: return L"goto";
			default: return L"";
		}
	}

	static std::string CallKey(CCallTreeView::Node const& node) {
		if (node.Pointer)
			return "*" + node.Struct + "." + node.Member + "|" + node.MemberPath + ":" + std::to_string(node.MemberLine);
		return node.Path + ":" + std::to_string(node.Line);
	}

	static std::string CallName(CCallTreeView::Node const& node) {
		if (node.Pointer)
			return (node.Struct.empty() ? std::string("?") : node.Struct) + "." + node.Member;
		return node.Name;
	}

	size_t AddCall(CCallTreeView::Node node) {
		auto key = CallKey(node);
		if (auto it = m_CallIndex.find(key); it != m_CallIndex.end())
			return it->second;
		m_CallIndex[key] = m_Calls.size();
		m_Calls.push_back({ std::move(node) });
		return m_Calls.size() - 1;
	}

	// keeps the nodes marked and what the root still reaches through edges between them
	void Retain(std::vector<bool> const& keep) {
		std::vector<size_t> index(m_Calls.size(), SIZE_MAX);
		std::vector<Call> calls;
		for (size_t i = 0; i < m_Calls.size(); i++)
			if (keep[i]) {
				index[i] = calls.size();
				calls.push_back(std::move(m_Calls[i]));
			}
		std::set<std::pair<size_t, size_t>> edges;
		for (auto [from, to] : m_CallEdges)
			if (index[from] != SIZE_MAX && index[to] != SIZE_MAX)
				edges.insert({ index[from], index[to] });
		// connected to the root
		std::vector<bool> reached(calls.size(), false);
		std::vector<size_t> stack{ 0 };
		reached[0] = true;
		while (!stack.empty()) {
			auto v = stack.back();
			stack.pop_back();
			for (auto [from, to] : edges) {
				auto other = from == v ? to : to == v ? from : SIZE_MAX;
				if (other != SIZE_MAX && !reached[other]) {
					reached[other] = true;
					stack.push_back(other);
				}
			}
		}
		std::vector<size_t> final(calls.size(), SIZE_MAX);
		m_Calls.clear();
		for (size_t i = 0; i < calls.size(); i++)
			if (reached[i]) {
				final[i] = m_Calls.size();
				m_Calls.push_back(std::move(calls[i]));
			}
		m_CallEdges.clear();
		for (auto [from, to] : edges)
			if (final[from] != SIZE_MAX && final[to] != SIZE_MAX)
				m_CallEdges.insert({ final[from], final[to] });
		m_CallIndex.clear();
		for (size_t i = 0; i < m_Calls.size(); i++)
			m_CallIndex[CallKey(m_Calls[i].Node)] = i;
		// requests in flight: for the node where it is now, dropped when it's gone
		for (auto it = m_Pending.begin(); it != m_Pending.end();) {
			auto& at = it->second.first;
			auto moved = at < index.size() && index[at] != SIZE_MAX ? final[index[at]] : SIZE_MAX;
			if (moved == SIZE_MAX)
				it = m_Pending.erase(it);
			else {
				at = moved;
				++it;
			}
		}
	}

	void RebuildCalls(bool first, size_t focus = SIZE_MAX) {
		m_Items.clear();
		m_Links.clear();
		for (size_t i = 0; i < m_Calls.size(); i++) {
			auto const& call = m_Calls[i];
			auto const& node = call.Node;
			Item item;
			item.Path = node.Pointer && !node.MemberPath.empty() ? node.MemberPath : node.Path;
			item.Line = node.Pointer && !node.MemberPath.empty() ? node.MemberLine : node.Line;
			if (node.Pointer) {
				item.Text = ToWide(CallName(node)) + L"\nfunction pointer";
				item.Look = Look::Pointer;
			}
			else {
				item.Text = ToWide(node.Name) + (node.Kind == SymbolKind::Macro ? L"  (macro)" : L"") +
					std::format(L"\n{}:{}", ToWide(node.Path), node.Line + 1);
				item.Look = i == 0 ? Look::Root : node.Kind == SymbolKind::Macro ? Look::Macro : Look::Function;
			}
			if (node.Uncertain)
				item.Text += L"\n(maybe another struct's)";
			if (call.Pending)
				item.Text += L"\n...";
			std::wstring more;
			if (!call.Callers)
				more += L"\nRight-click: Show Callers";
			if (!call.Callees)
				more += L"\nRight-click: Show Callees";
			if (call.NoCallers)
				more += L"\nNo callers found";
			item.Tooltip = L"Double-click to go to the definition" + more;
			m_Items.push_back(std::move(item));
		}
		for (auto [from, to] : m_CallEdges) {
			Link link{ from, to };
			link.Dotted = m_Calls[from].Node.Uncertain || m_Calls[to].Node.Uncertain;
			m_Links.push_back(std::move(link));
		}
		m_Entry = 0;
		m_Exit = SIZE_MAX;
		UpdateSummary(false);
		Rebuild(first, focus);
	}

	void UpdateSummary(bool repaint = true) {
		if (m_Kind == Kind::Calls) {
			auto functions = std::ranges::count_if(m_Calls, [](Call const& c) { return !c.Node.Pointer; });
			auto pointers = m_Calls.size() - functions;
			m_Summary = std::format(L"{} function{}", functions, functions == 1 ? L"" : L"s");
			if (pointers)
				m_Summary += std::format(L", {} function pointer{}", pointers, pointers == 1 ? L"" : L"s");
			if (!m_Pending.empty())
				m_Summary += L", finding callers...";
			if (m_Calls.size() >= MaxCalls)
				m_Summary += std::format(L" (at most {})", MaxCalls);
			if (!m_ShowMacros)
				m_Summary += L"    macros hidden";
		}
		if (repaint && m_hWnd) {
			CRect rc;
			GetClientRect(&rc);
			rc.bottom = CaptionHeight();
			InvalidateRect(&rc);
		}
	}

	int IndexOf(NodeGraphCtrl::NodeId id) const {
		auto node = m_Graph.GetModel()->GetNode(id);
		return node && node->UserData ? static_cast<int>(reinterpret_cast<uintptr_t>(node->UserData) - 1) : -1;
	}

	void Rebuild(bool first, size_t focus = SIZE_MAX) {
		auto model = m_Graph.GetModel();
		model->Clear();
		m_NodeIds.clear();

		std::vector<FlowSize> sizes;
		for (auto const& item : m_Items) {
			size_t lines = 1, longest = 0, current = 0;
			for (auto c : item.Text) {
				if (c == L'\n') {
					lines++;
					current = 0;
				}
				else
					longest = std::max(longest, ++current);
			}
			sizes.push_back({ std::max(longest * CharWidth + PadX, 60.0f), lines * LineHeight + PadY });
		}
		std::vector<LayoutEdge> edges;
		for (auto const& link : m_Links)
			edges.push_back({ link.From, link.To });
		FlowLayoutOptions options;
		if (m_Kind == Kind::Calls) {
			// callers on the left, callees in columns to the right
			options.LeftToRight = true;
			options.HorizontalGap = 14;
			options.VerticalGap = 90;
		}
		options.Sink = m_Exit;
		auto layout = LayoutLayered(sizes, edges, m_Entry, options);

		for (size_t i = 0; i < m_Items.size(); i++) {
			auto id = model->AddNode(m_Items[i].Text, layout.Nodes[i].X, layout.Nodes[i].Y, sizes[i].Width, sizes[i].Height);
			m_NodeIds.push_back(id);
			auto node = model->GetNode(id);
			node->UserData = reinterpret_cast<void*>(static_cast<uintptr_t>(i + 1));
			node->Tooltip = m_Items[i].Tooltip;
		}
		for (size_t i = 0; i < m_Links.size(); i++) {
			auto const& link = m_Links[i];
			if (link.From >= m_NodeIds.size() || link.To >= m_NodeIds.size())
				continue;
			auto id = model->AddEdge(m_NodeIds[link.From], m_NodeIds[link.To], link.Label);
			auto edge = model->GetEdge(id);
			edge->UserData = reinterpret_cast<void*>(static_cast<uintptr_t>(i + 1));
			for (auto const& bend : layout.Edges[i])
				edge->Waypoints.push_back({ bend.X, bend.Y });
		}
		ApplyStyles();

		if (first) {
			m_Shown = false;
			ShowStart();
		}
		else if (focus < m_NodeIds.size())
			m_Graph.EnsureVisible(m_NodeIds[focus]);     // the node expanded stays in view
		m_Graph.Invalidate();
	}

	struct Palette {
		COLORREF Canvas, Fill, Border, Text, Entry, Loop, Stop, Macro, Pointer, MacroFill, PointerFill;
		COLORREF Plain, True, False, Case, Back, Goto;
	};

	static Palette Colors() {
		if (WTLHelper::IsDarkMode())
			return { RGB(30, 30, 32), RGB(40, 42, 48), RGB(95, 100, 112), RGB(222, 224, 228), RGB(90, 160, 235), RGB(110, 140, 230),
				RGB(235, 75, 75), RGB(150, 150, 160), RGB(190, 130, 230), RGB(46, 46, 50), RGB(48, 40, 58),
				RGB(125, 150, 205), RGB(70, 200, 95), RGB(235, 75, 75), RGB(225, 165, 60), RGB(110, 140, 230), RGB(190, 130, 230) };
		return { RGB(246, 247, 249), RGB(255, 255, 255), RGB(160, 165, 178), RGB(30, 32, 36), RGB(30, 110, 210), RGB(70, 90, 200),
			RGB(200, 40, 40), RGB(140, 140, 150), RGB(140, 70, 190), RGB(244, 244, 246), RGB(246, 238, 252),
			RGB(110, 125, 160), RGB(30, 150, 60), RGB(205, 50, 50), RGB(205, 125, 20), RGB(70, 90, 200), RGB(140, 70, 190) };
	}

	void ApplyStyles() {
		auto model = m_Graph.GetModel();
		auto colors = Colors();
		m_Graph.SetBackgroundColor(colors.Canvas);
		for (size_t i = 0; i < m_NodeIds.size() && i < m_Items.size(); i++) {
			auto node = model->GetNode(m_NodeIds[i]);
			if (!node)
				continue;
			auto& style = node->Style;
			style.Code = true;
			style.CornerRadius = 4.0f;
			style.FillColor = colors.Fill;
			style.BorderColor = colors.Border;
			style.TextColor = colors.Text;
			style.BorderWidth = 1.2f;
			switch (m_Items[i].Look) {
				case Look::Entry:
				case Look::Root:
					style.BorderColor = colors.Entry;
					style.BorderWidth = 2.5f;
					break;
				case Look::Exit:
					style.BorderColor = colors.Entry;
					style.CornerRadius = 12.0f;
					break;
				case Look::Loop:
					style.BorderColor = colors.Loop;
					style.BorderWidth = 2.0f;
					break;
				case Look::NoReturn:
					style.BorderColor = colors.Stop;
					style.BorderWidth = 2.0f;
					break;
				case Look::Macro:
					style.FillColor = colors.MacroFill;
					style.BorderColor = colors.Macro;
					break;
				case Look::Pointer:
					style.FillColor = colors.PointerFill;
					style.BorderColor = colors.Pointer;
					break;
				default:
					break;
			}
		}
		for (auto const& edge : model->Edges()) {
			auto index = reinterpret_cast<uintptr_t>(edge.UserData);
			if (!index || index > m_Links.size())
				continue;
			auto const& link = m_Links[index - 1];
			auto e = model->GetEdge(edge.Id);
			auto& style = e->Style;
			style.Width = m_Kind == Kind::Flow ? 2.0f : 1.4f;
			switch (link.Kind) {
				case FlowEdgeKind::True: style.Color = colors.True; break;
				case FlowEdgeKind::False: style.Color = colors.False; break;
				case FlowEdgeKind::Case: style.Color = colors.Case; break;
				case FlowEdgeKind::Back: style.Color = colors.Back; break;
				case FlowEdgeKind::Goto: style.Color = colors.Goto; break;
				default: style.Color = colors.Plain; break;
			}
			style.Line = link.Dotted ? NodeGraphCtrl::EdgeLine::Dot : link.Kind == FlowEdgeKind::Goto ? NodeGraphCtrl::EdgeLine::Dash :
				NodeGraphCtrl::EdgeLine::Solid;
			e->Tooltip = m_Kind == Kind::Calls ? L"Calls" : link.Dotted ? L"#if: compiled or not" : EdgeTip(link.Kind);
		}
	}

	static PCWSTR EdgeTip(FlowEdgeKind kind) {
		switch (kind) {
			case FlowEdgeKind::True: return L"True";
			case FlowEdgeKind::False: return L"False";
			case FlowEdgeKind::Case: return L"A case of the switch";
			case FlowEdgeKind::Back: return L"Back to the loop's condition";
			case FlowEdgeKind::Goto: return L"goto";
			default: return L"The code goes on here";
		}
	}

	// the whole graph if it's big enough to read, else the entry at its top
	void ShowStart() {
		if (m_Shown || m_NodeIds.empty() || !m_Graph.m_hWnd)
			return;
		CRect rc;
		m_Graph.GetClientRect(&rc);
		if (rc.Width() < 50 || rc.Height() < 50)
			return;
		m_Shown = true;
		m_Graph.FitInView();
		auto model = m_Graph.GetModel();
		if (m_Graph.GetZoom() > 1.0f) {
			// small: at its size, in the middle
			float left = FLT_MAX, top = FLT_MAX, right = -FLT_MAX, bottom = -FLT_MAX;
			for (auto const& n : model->Nodes()) {
				left = std::min(left, n.X - n.Width * 0.5f);
				top = std::min(top, n.Y - n.Height * 0.5f);
				right = std::max(right, n.X + n.Width * 0.5f);
				bottom = std::max(bottom, n.Y + n.Height * 0.5f);
			}
			m_Graph.CenterOn((left + right) * 0.5f, (top + bottom) * 0.5f, 1.0f);
			return;
		}
		const float zoom = 0.8f;
		if (m_Graph.GetZoom() >= zoom || m_Entry >= m_NodeIds.size())
			return;
		auto node = model->GetNode(m_NodeIds[m_Entry]);
		if (!node)
			return;
		// (the zoom is DIPs per graph unit)
		auto pixels = zoom * ::GetDpiForWindow(m_hWnd) / 96.0f;
		if (m_Kind == Kind::Calls)
			m_Graph.CenterOn(node->X + node->Width * 0.5f + (rc.Width() * 0.5f - Scale(260)) / pixels, node->Y, zoom);
		else
			m_Graph.CenterOn(node->X, node->Y - node->Height * 0.5f + (rc.Height() * 0.5f - Scale(40)) / pixels, zoom);
	}

	int Scale(int value) const {
		return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96);
	}

	int CaptionHeight() const {
		CClientDC dc(m_hWnd);
		auto old = dc.SelectFont(m_Font);
		TEXTMETRIC tm{};
		dc.GetTextMetrics(&tm);
		dc.SelectFont(old);
		return tm.tmHeight + Scale(8);
	}

	void Layout() {
		if (!m_Graph)
			return;
		CRect rc;
		GetClientRect(&rc);
		auto caption = CaptionHeight();
		m_Graph.SetWindowPos(nullptr, 0, caption, rc.Width(), std::max(0, static_cast<int>(rc.Height()) - caption), SWP_NOZORDER | SWP_NOACTIVATE);
		ShowStart();
	}

	void OnFinalMessage(HWND) override {
		if (OnDestroyed)
			OnDestroyed(this);
		delete this;
	}

	LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL&) {
		CPaintDC dc(m_hWnd);
		CRect rc;
		GetClientRect(&rc);
		rc.bottom = CaptionHeight();
		auto dark = WTLHelper::IsDarkMode();
		dc.FillSolidRect(&rc, dark ? DarkMode::getBackgroundColor() : ::GetSysColor(COLOR_BTNFACE));
		dc.SetBkMode(TRANSPARENT);
		auto old = dc.SelectFont(m_Font);
		rc.left += Scale(8);
		dc.SetTextColor(dark ? DarkMode::getTextColor() : ::GetSysColor(COLOR_BTNTEXT));
		dc.DrawText(m_Title.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		CRect measure(rc);
		dc.DrawText(m_Title.c_str(), -1, &measure, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
		rc.left = measure.right + Scale(16);
		dc.SetTextColor(dark ? DarkMode::getDisabledTextColor() : ::GetSysColor(COLOR_GRAYTEXT));
		dc.DrawText(m_Summary.c_str(), -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
		dc.SelectFont(old);
		return 0;
	}

	LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL&) {
		return 1;
	}

	LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&) {
		Layout();
		return 0;
	}

	LRESULT OnSetFocus(UINT, WPARAM, LPARAM, BOOL&) {
		m_Graph.SetFocus();
		return 0;
	}

	LRESULT OnThemeChanged(UINT, WPARAM, LPARAM, BOOL& handled) {
		ApplyStyles();
		m_Graph.Invalidate();
		Invalidate();
		handled = FALSE;
		return 0;
	}

	LRESULT OnNodeDoubleClick(int, LPNMHDR hdr, BOOL&) {
		if (hdr->hwndFrom != m_Graph.m_hWnd)
			return 0;
		auto index = IndexOf(reinterpret_cast<NodeGraphCtrl::NODEGRAPHNOTIFY*>(hdr)->NodeId);
		if (index >= 0 && index < static_cast<int>(m_Items.size()) && OnOpen && !m_Items[index].Path.empty())
			OnOpen(m_Items[index].Path, m_Items[index].Line);
		return 1;
	}

	LRESULT OnGraphContextMenu(int, LPNMHDR hdr, BOOL&) {
		if (hdr->hwndFrom != m_Graph.m_hWnd || !OnContextMenu)
			return 0;
		auto info = reinterpret_cast<NodeGraphCtrl::NODEGRAPHCONTEXTMENUNOTIFY*>(hdr);
		auto index = info->NodeId == NodeGraphCtrl::InvalidNode ? -1 : IndexOf(info->NodeId);
		OnContextMenu(index, info->ScreenPt);
		return 1;
	}

	NodeGraphCtrl::CNodeGraphControl m_Graph;
	HFONT m_Font{ nullptr };
	Kind m_Kind{ Kind::Flow };
	std::wstring m_Title, m_Summary;
	std::vector<Item> m_Items;
	std::vector<Link> m_Links;
	size_t m_Entry{ 0 }, m_Exit{ SIZE_MAX };
	std::vector<NodeGraphCtrl::NodeId> m_NodeIds;     // by item
	bool m_Shown{ false };                              // fit to the window once it had a size
	// the call graph
	std::vector<Call> m_Calls;                          // the root first
	std::set<std::pair<size_t, size_t>> m_CallEdges;    // caller, callee
	std::map<std::string, size_t> m_CallIndex;
	std::map<UINT_PTR, std::pair<size_t, bool>> m_Pending;     // request: the node, callers (else a member's functions)
	bool m_ShowMacros{ false };
};
