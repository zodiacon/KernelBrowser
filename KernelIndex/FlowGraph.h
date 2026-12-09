#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//
// A function's control flow, from its C text: the blocks of statements that run one after another, and the ways from
// one to another. A block ends at a decision (if, a loop's condition, switch, #if) or where the code leaves it (return,
// goto, break, continue, a call that doesn't return).
//
enum class FlowBlockKind : uint8_t {
	Entry,          // the function's header
	Exit,           // where the returns (and the end of the body) lead
	Code,
	LoopHead,       // a loop's condition (while, for, an iterator macro): its body's end and continue lead back here
};

enum class FlowEnd : uint8_t {
	Fallthrough,    // into the next block
	Branch,         // if: true or false
	Preprocessor,   // #if: which branch is compiled (no .config, or one that doesn't tell)
	Switch,
	Loop,           // a loop's condition: into the body or out of the loop
	Return,
	Goto,
	Break,
	Continue,
	NoReturn,       // BUG(), panic()...: the code doesn't go on
	End,            // the end of the body (Exit has this)
};

enum class FlowEdgeKind : uint8_t {
	Plain,
	True,
	False,
	Case,           // a case of a switch (the block starts with its labels), or past it when there's no default
	Back,           // the end of a loop's body, or continue, to its condition
	Goto,
};

struct FlowBlock {
	FlowBlockKind Kind{ FlowBlockKind::Code };
	FlowEnd Ending{ FlowEnd::Fallthrough };
	uint32_t Line{ 0 }, EndLine{ 0 };   // 0-based, in the file (the text's first line is firstLine)
	std::string Label;                  // a goto label it starts with
	std::vector<std::string> Lines;     // what's shown: statements trimmed, a long one cut, a long block cut
};

struct FlowEdge {
	size_t From{ 0 }, To{ 0 };
	FlowEdgeKind Kind{ FlowEdgeKind::Plain };
	std::string Label;
};

struct FlowGraph {
	std::vector<FlowBlock> Blocks;      // Entry first, Exit second, the others in the order of the code
	std::vector<FlowEdge> Edges;
	size_t Entry{ 0 }, Exit{ 1 };
	uint32_t Decisions{ 0 };            // ifs, loop conditions, cases: the cyclomatic complexity is this + 1
	bool Truncated{ false };            // more blocks than the limit: the rest of the code is one block
	bool Parsed{ false };               // the text had a function body
};

struct FlowOptions {
	// a line (0-based, of the file) a .config leaves out: #if branches that are all out or all in aren't decisions
	std::function<bool(uint32_t)> Inactive;
	size_t MaxBlocks{ 3000 };
	size_t MaxLinesPerBlock{ 24 };
	size_t MaxLinesPerStatement{ 8 };
};

// text: a function's definition (its header and body), whose first line is firstLine in its file
FlowGraph BuildFlowGraph(std::string_view text, uint32_t firstLine = 0, FlowOptions const& options = {});

// Calls whose function never returns (BUG, panic, do_exit...)
bool IsNoReturnCall(std::string_view name) noexcept;
// An iterator macro used as a loop's header (list_for_each_entry(pos, head, member) { ... }, while_each_thread)
bool IsIteratorMacro(std::string_view name) noexcept;

//
// Layout (from TotalPE's flow graphs): the blocks in layers from the entry down, a block below the blocks that lead to
// it, not counting the edges that close loops; the order in each layer keeps edges short, and an edge that skips layers
// gets bends in the layers it crosses. Works for any directed graph with an entry (a call graph too).
//
struct FlowSize {
	float Width{ 0 }, Height{ 0 };
};

struct FlowPoint {
	float X{ 0 }, Y{ 0 };
};

struct FlowLayoutOptions {
	float HorizontalGap{ 40 };      // between the nodes of a layer
	float VerticalGap{ 60 };        // between layers
	bool LeftToRight{ false };      // the layers from left to right (the gaps' names as if top to bottom)
	bool AlignStart{ false };       // the nodes at their layer's start (top, or left), not its middle; LeftToRight sets it
	size_t Sink{ SIZE_MAX };        // a node in a layer of its own after all the others (a function's exit)
};

struct FlowLayout {
	std::vector<FlowPoint> Nodes;                   // the center of each node
	std::vector<std::vector<FlowPoint>> Edges;      // by edge: the bends from its start to its end (none: straight)
	std::vector<bool> Back;                         // by edge: it closes a loop (goes up)
};

struct LayoutEdge {
	size_t From{ 0 }, To{ 0 };
};

// sizes: one per node; entry: where the layers start (nodes not reached from it start layers of their own)
FlowLayout LayoutLayered(std::span<const FlowSize> sizes, std::span<const LayoutEdge> edges, size_t entry,
	FlowLayoutOptions options = {});
