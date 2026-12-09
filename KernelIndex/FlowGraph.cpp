#include "pch.h"
#include "FlowGraph.h"
#include "CParser.h"
#include "CodeText.h"
#include <tree_sitter/api.h>
#include <set>

extern "C" TSLanguage const* tree_sitter_c(void);

namespace {
	using namespace std::string_view_literals;

	constexpr std::string_view NoReturnCalls[] = {
		"BUG"sv, "panic"sv, "do_exit"sv, "make_task_dead"sv, "kthread_exit"sv, "kthread_complete_and_exit"sv,
		"complete_and_exit"sv, "do_group_exit"sv, "unreachable"sv, "__builtin_unreachable"sv, "__builtin_trap"sv,
		"fortify_panic"sv, "__stack_chk_fail"sv, "usercopy_abort"sv, "cpu_startup_entry"sv, "__fortify_panic"sv,
		"machine_halt"sv, "machine_power_off"sv, "BUG_FUNC"sv, "ASSERT_NOT_REACHED"sv,
	};

	constexpr std::string_view Keywords[] = {
		"if"sv, "else"sv, "while"sv, "for"sv, "do"sv, "switch"sv, "case"sv, "default"sv, "return"sv, "goto"sv,
		"break"sv, "continue"sv, "sizeof"sv, "typeof"sv, "__typeof__"sv, "_Alignof"sv, "alignof"sv, "defined"sv,
		"asm"sv, "__asm__"sv, "volatile"sv, "__volatile__"sv, "_Generic"sv, "_Static_assert"sv, "static_assert"sv,
	};

	std::string_view Type(TSNode node) {
		return ts_node_type(node);
	}

	TSNode Field(TSNode node, std::string_view name) {
		return ts_node_child_by_field_name(node, name.data(), static_cast<uint32_t>(name.size()));
	}

	std::string_view Trim(std::string_view s) {
		while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r'))
			s.remove_prefix(1);
		while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
			s.remove_suffix(1);
		return s;
	}

	// a statement's text as lines: each trimmed, the next ones indented, a long one cut
	std::vector<std::string> Format(std::string_view text, size_t maxLines) {
		std::vector<std::string> lines;
		size_t total = 0;
		while (!text.empty()) {
			auto end = text.find('\n');
			auto line = Trim(text.substr(0, end));
			text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
			if (line.empty())
				continue;
			total++;
			if (lines.size() < maxLines)
				lines.push_back((lines.empty() ? std::string() : std::string("    ")) + std::string(line));
		}
		if (total > maxLines && !lines.empty())
			lines.back() = "    ...";
		return lines;
	}

	// iterator macros and scoped blocks (scoped_guard(...) { }) made parsable: the macro's name turned into while or if,
	// padded with spaces (every offset kept)
	enum class Rewrite : uint8_t { Loop, Scope };

	std::unordered_map<uint32_t, Rewrite> RewriteMacroBlocks(std::string& text, size_t from) {
		std::unordered_map<uint32_t, Rewrite> rewrites;
		auto blanked = BlankCommentsAndStrings(text);
		auto size = blanked.size();
		auto previousChar = [&](size_t at) -> std::pair<char, size_t> {
			while (at > 0) {
				auto c = blanked[--at];
				if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
					return { c, at };
			}
			return { '\0', 0 };
		};
		for (size_t i = from; i < size;) {
			if (!IsIdentStart(blanked[i]) || (i > 0 && IsIdentChar(blanked[i - 1]))) {
				i++;
				continue;
			}
			auto start = i;
			while (i < size && IsIdentChar(blanked[i]))
				i++;
			std::string_view name(blanked.data() + start, i - start);
			if (std::ranges::find(Keywords, name) != std::end(Keywords))
				continue;
			auto open = i;
			while (open < size && (blanked[open] == ' ' || blanked[open] == '\t'))
				open++;
			if (open >= size || blanked[open] != '(')
				continue;
			// its statement position: after ; { } ) : or else/do
			auto [before, at] = previousChar(start);
			bool statement = before == ';' || before == '{' || before == '}' || before == ')' || before == ':';
			if (!statement && IsIdentChar(before)) {
				auto wordEnd = at + 1;
				auto wordStart = wordEnd;
				while (wordStart > 0 && IsIdentChar(blanked[wordStart - 1]))
					wordStart--;
				auto word = std::string_view(blanked).substr(wordStart, wordEnd - wordStart);
				statement = word == "else" || word == "do";
			}
			if (!statement)
				continue;
			int depth = 0;
			size_t close = open;
			for (; close < size; close++) {
				if (blanked[close] == '(')
					depth++;
				else if (blanked[close] == ')' && --depth == 0)
					break;
			}
			if (close >= size)
				break;
			auto next = close + 1;
			while (next < size && (blanked[next] == ' ' || blanked[next] == '\t' || blanked[next] == '\r' || blanked[next] == '\n'))
				next++;
			if (next >= size)
				continue;
			auto c = blanked[next];
			bool block = c == '{' || IsIdentStart(c);
			// do { } while_each_thread(g, t);
			bool doTail = c == ';' && before == '}' && name.starts_with("while_") && name.size() >= 5;
			if (!block && !doTail)
				continue;
			if ((doTail || IsIteratorMacro(name)) && name.size() >= 5) {
				text.replace(start, name.size(), "while" + std::string(name.size() - 5, ' '));
				rewrites[static_cast<uint32_t>(start)] = Rewrite::Loop;
			}
			else if (block && name.size() >= 2) {
				text.replace(start, name.size(), "if" + std::string(name.size() - 2, ' '));
				rewrites[static_cast<uint32_t>(start)] = Rewrite::Scope;
			}
		}
		return rewrites;
	}

	struct TooManyBlocks {};

	class Builder {
	public:
		Builder(std::string_view source, uint32_t firstLine, FlowOptions const& options,
			std::unordered_map<uint32_t, Rewrite> const& rewrites) :
			m_Source(source), m_FirstLine(firstLine), m_Options(options), m_Rewrites(rewrites) {
			m_LineStarts.push_back(0);
			for (size_t i = 0; i < source.size(); i++)
				if (source[i] == '\n')
					m_LineStarts.push_back(static_cast<uint32_t>(i + 1));
		}

		FlowGraph Build(TSNode body, size_t headerEnd) {
			auto entry = NewBlock(FlowBlockKind::Entry);
			auto exit = NewBlock(FlowBlockKind::Exit);
			AddLines(entry, 0, static_cast<uint32_t>(headerEnd), 8);
			{
				auto& e = m_Graph.Blocks[exit];
				e.Lines.push_back("exit");
				e.Line = e.EndLine = LineOf(ts_node_end_byte(body) ? ts_node_end_byte(body) - 1 : 0);
				e.Ending = FlowEnd::End;
			}
			m_Graph.Entry = entry;
			m_Graph.Exit = exit;
			m_Current = NewBlock();
			Edge(entry, m_Current);
			try {
				LowerChildren(body);
				if (m_Current != npos)
					Edge(m_Current, exit);
			}
			catch (TooManyBlocks const&) {
				m_Graph.Truncated = true;
				auto rest = NewBlockUnchecked();
				m_Graph.Blocks[rest].Lines.push_back("... (the rest of the function: too many blocks)");
				if (m_Current != npos)
					Edge(m_Current, rest);
				m_Current = npos;
			}
			// gotos to their labels: one never seen goes to the exit
			for (auto const& [from, label] : m_Gotos) {
				auto it = m_Labels.find(label);
				Edge(from, it == m_Labels.end() ? exit : it->second, FlowEdgeKind::Goto, it == m_Labels.end() ? label : std::string());
			}
			RemoveEmptyBlocks();
			m_Graph.Parsed = true;
			return std::move(m_Graph);
		}

	private:
		static constexpr size_t npos = SIZE_MAX;

		uint32_t LineOf(uint32_t offset) const {
			auto it = std::ranges::upper_bound(m_LineStarts, offset);
			return m_FirstLine + static_cast<uint32_t>(it - m_LineStarts.begin() - 1);
		}

		std::string_view Text(uint32_t start, uint32_t end) const {
			end = std::min<uint32_t>(end, static_cast<uint32_t>(m_Source.size()));
			return start < end ? m_Source.substr(start, end - start) : std::string_view();
		}

		std::string_view Text(TSNode node) const {
			return Text(ts_node_start_byte(node), ts_node_end_byte(node));
		}

		size_t NewBlockUnchecked(FlowBlockKind kind = FlowBlockKind::Code) {
			m_Graph.Blocks.push_back({ kind });
			m_CaseOnly.push_back(false);
			return m_Graph.Blocks.size() - 1;
		}

		size_t NewBlock(FlowBlockKind kind = FlowBlockKind::Code) {
			if (m_Graph.Blocks.size() >= m_Options.MaxBlocks)
				throw TooManyBlocks{};
			return NewBlockUnchecked(kind);
		}

		void Edge(size_t from, size_t to, FlowEdgeKind kind = FlowEdgeKind::Plain, std::string label = {}) {
			m_Graph.Edges.push_back({ from, to, kind, std::move(label) });
		}

		size_t Current() {
			if (m_Current == npos)
				m_Current = NewBlock();     // code nothing leads to (after a return, say)
			return m_Current;
		}

		void AddLines(size_t block, uint32_t start, uint32_t end, size_t maxLines = 0) {
			auto lines = Format(Text(start, end), maxLines ? maxLines : m_Options.MaxLinesPerStatement);
			if (lines.empty())
				return;
			auto& b = m_Graph.Blocks[block];
			auto first = LineOf(start), last = LineOf(end > start ? end - 1 : start);
			if (b.Lines.empty())
				b.Line = first, b.EndLine = last;
			else
				b.Line = std::min(b.Line, first), b.EndLine = std::max(b.EndLine, last);
			for (auto& line : lines)
				b.Lines.push_back(std::move(line));
			m_CaseOnly[block] = false;
		}

		void AddLine(size_t block, std::string line, uint32_t offset) {
			auto& b = m_Graph.Blocks[block];
			auto at = LineOf(offset);
			if (b.Lines.empty())
				b.Line = b.EndLine = at;
			else
				b.Line = std::min(b.Line, at), b.EndLine = std::max(b.EndLine, at);
			b.Lines.push_back(std::move(line));
		}

		void Append(TSNode node) {
			AddLines(Current(), ts_node_start_byte(node), ts_node_end_byte(node));
		}

		// the named children that are the node's content (not its condition, name or alternative)
		template<typename F>
		void ForContent(TSNode node, F&& f) {
			auto count = ts_node_child_count(node);
			for (uint32_t i = 0; i < count; i++) {
				auto child = ts_node_child(node, i);
				if (!ts_node_is_named(child) || Type(child) == "comment")
					continue;
				if (auto field = ts_node_field_name_for_child(node, i)) {
					std::string_view name(field);
					if (name == "condition" || name == "name" || name == "alternative" || name == "value")
						continue;
				}
				f(child);
			}
		}

		void LowerChildren(TSNode node) {
			ForContent(node, [&](TSNode child) { Lower(child); });
		}

		void Lower(TSNode node) {
			auto type = Type(node);
			if (type == "compound_statement")
				LowerChildren(node);
			else if (type == "if_statement")
				LowerIf(node);
			else if (type == "while_statement")
				LowerWhile(node);
			else if (type == "for_statement")
				LowerFor(node);
			else if (type == "do_statement")
				LowerDo(node);
			else if (type == "switch_statement")
				LowerSwitch(node);
			else if (type == "case_statement")
				LowerCase(node);
			else if (type == "labeled_statement")
				LowerLabel(node);
			else if (type == "return_statement") {
				auto block = Current();
				Append(node);
				m_Graph.Blocks[block].Ending = FlowEnd::Return;
				Edge(block, m_Graph.Exit);
				m_Current = npos;
			}
			else if (type == "goto_statement") {
				auto block = Current();
				Append(node);
				m_Graph.Blocks[block].Ending = FlowEnd::Goto;
				m_Gotos.emplace_back(block, std::string(Text(Field(node, "label"))));
				m_Current = npos;
			}
			else if (type == "break_statement")
				Jump(node, m_Breaks, FlowEnd::Break);
			else if (type == "continue_statement")
				Jump(node, m_Continues, FlowEnd::Continue);
			else if (type == "attributed_statement") {
				auto count = ts_node_named_child_count(node);
				if (count)
					Lower(ts_node_named_child(node, count - 1));
			}
			else if (type == "preproc_if" || type == "preproc_ifdef")
				LowerPreprocessor(node);
			else if (type == "expression_statement") {
				auto block = Current();
				Append(node);
				if (IsNoReturn(node)) {
					m_Graph.Blocks[block].Ending = FlowEnd::NoReturn;
					m_Current = npos;
				}
			}
			else if (type == ";" || type == "comment")
				return;
			else
				Append(node);
		}

		struct Target {
			size_t Block;
			FlowEdgeKind Kind;
		};

		void Jump(TSNode node, std::vector<Target> const& targets, FlowEnd ending) {
			auto block = Current();
			Append(node);
			m_Graph.Blocks[block].Ending = ending;
			if (!targets.empty())
				Edge(block, targets.back().Block, targets.back().Kind);
			m_Current = npos;
		}

		bool IsNoReturn(TSNode statement) const {
			if (ts_node_named_child_count(statement) == 0)
				return false;
			auto call = ts_node_named_child(statement, 0);
			if (Type(call) != "call_expression")
				return false;
			auto function = Field(call, "function");
			return !ts_node_is_null(function) && Type(function) == "identifier" && IsNoReturnCall(Text(function));
		}

		// the text from the statement's start to the end of its condition: if (x), while (x), switch (x), a macro's call
		void AddHeader(size_t block, TSNode node, TSNode end) {
			AddLines(block, ts_node_start_byte(node), ts_node_end_byte(end));
		}

		Rewrite const* RewriteAt(TSNode node) const {
			auto it = m_Rewrites.find(ts_node_start_byte(node));
			return it == m_Rewrites.end() ? nullptr : &it->second;
		}

		void LowerIf(TSNode node) {
			auto condition = Field(node, "condition");
			auto consequence = Field(node, "consequence");
			if (auto rewrite = RewriteAt(node); rewrite && *rewrite == Rewrite::Scope) {
				// scoped_guard(...) { }: its block runs once
				AddHeader(Current(), node, condition);
				if (!ts_node_is_null(consequence))
					Lower(consequence);
				return;
			}
			auto test = Current();
			AddHeader(test, node, condition);
			m_Graph.Blocks[test].Ending = FlowEnd::Branch;
			m_Graph.Decisions++;
			auto join = NewBlock();
			auto then = NewBlock();
			Edge(test, then, FlowEdgeKind::True);
			m_Current = then;
			if (!ts_node_is_null(consequence))
				Lower(consequence);
			if (m_Current != npos)
				Edge(m_Current, join);
			auto alternative = Field(node, "alternative");
			if (!ts_node_is_null(alternative)) {
				auto otherwise = NewBlock();
				Edge(test, otherwise, FlowEdgeKind::False);
				m_Current = otherwise;
				if (Type(alternative) == "else_clause") {
					if (ts_node_named_child_count(alternative))
						Lower(ts_node_named_child(alternative, ts_node_named_child_count(alternative) - 1));
				}
				else
					Lower(alternative);
				if (m_Current != npos)
					Edge(m_Current, join);
			}
			else
				Edge(test, join, FlowEdgeKind::False);
			m_Current = join;
		}

		static bool IsConstant(std::string_view condition, std::string_view value) {
			// (1), (true), (0)
			while (!condition.empty() && (condition.front() == '(' || condition.front() == ' '))
				condition.remove_prefix(1);
			while (!condition.empty() && (condition.back() == ')' || condition.back() == ' '))
				condition.remove_suffix(1);
			return condition == value;
		}

		// a loop's condition block: the current one if nothing's in it yet, else a new one
		size_t LoopHead() {
			size_t head;
			if (m_Current != npos && m_Graph.Blocks[m_Current].Lines.empty() && m_Current != m_Graph.Entry)
				head = m_Current;
			else {
				head = NewBlock();
				if (m_Current != npos)
					Edge(m_Current, head);
			}
			m_Graph.Blocks[head].Kind = FlowBlockKind::LoopHead;
			m_Graph.Blocks[head].Ending = FlowEnd::Loop;
			return head;
		}

		void LoopBody(size_t head, TSNode body, bool infinite, size_t continueTarget, FlowEdgeKind continueKind) {
			auto after = NewBlock();
			auto first = NewBlock();
			Edge(head, first, infinite ? FlowEdgeKind::Plain : FlowEdgeKind::True);
			if (!infinite) {
				Edge(head, after, FlowEdgeKind::False);
				m_Graph.Decisions++;
			}
			m_Breaks.push_back({ after, FlowEdgeKind::Plain });
			m_Continues.push_back({ continueTarget, continueKind });
			m_Current = first;
			if (!ts_node_is_null(body))
				Lower(body);
			if (m_Current != npos)
				Edge(m_Current, head, FlowEdgeKind::Back);
			m_Breaks.pop_back();
			m_Continues.pop_back();
			m_Current = after;
		}

		void LowerWhile(TSNode node) {
			auto condition = Field(node, "condition");
			auto head = LoopHead();
			AddHeader(head, node, condition);
			bool macro = RewriteAt(node) != nullptr;
			bool infinite = !macro && (IsConstant(Text(condition), "1") || IsConstant(Text(condition), "true"));
			LoopBody(head, Field(node, "body"), infinite, head, FlowEdgeKind::Back);
		}

		void LowerFor(TSNode node) {
			auto body = Field(node, "body");
			auto head = LoopHead();
			// for (init; condition; update): the whole header
			AddLines(head, ts_node_start_byte(node), ts_node_is_null(body) ? ts_node_end_byte(node) : ts_node_start_byte(body));
			auto condition = Field(node, "condition");
			bool infinite = ts_node_is_null(condition) || IsConstant(Text(condition), "1") || IsConstant(Text(condition), "true");
			LoopBody(head, body, infinite, head, FlowEdgeKind::Back);
		}

		void LowerDo(TSNode node) {
			auto condition = Field(node, "condition");
			auto body = Field(node, "body");
			auto conditionText = ts_node_is_null(condition) ? std::string_view() : Text(condition);
			auto after = NewBlock();
			if (IsConstant(conditionText, "0") || IsConstant(conditionText, "false")) {
				// do { } while (0): its body once, break leaves it
				m_Breaks.push_back({ after, FlowEdgeKind::Plain });
				m_Continues.push_back({ after, FlowEdgeKind::Plain });
				if (!ts_node_is_null(body))
					Lower(body);
				if (m_Current != npos)
					Edge(m_Current, after);
				m_Breaks.pop_back();
				m_Continues.pop_back();
				m_Current = after;
				return;
			}
			// the body (where the condition goes back to), then the condition
			auto first = NewBlock();
			if (m_Current != npos)
				Edge(m_Current, first);
			auto test = NewBlock(FlowBlockKind::LoopHead);
			m_Graph.Blocks[test].Ending = FlowEnd::Loop;
			// "while (x)", or the macro that ends it (while_each_thread(g, t))
			if (auto start = ts_node_end_byte(body); !ts_node_is_null(condition))
				AddLines(test, start, ts_node_end_byte(condition));
			bool infinite = IsConstant(conditionText, "1") || IsConstant(conditionText, "true");
			m_Breaks.push_back({ after, FlowEdgeKind::Plain });
			m_Continues.push_back({ test, FlowEdgeKind::Plain });
			m_Current = first;
			if (!ts_node_is_null(body))
				Lower(body);
			if (m_Current != npos)
				Edge(m_Current, test);
			m_Breaks.pop_back();
			m_Continues.pop_back();
			Edge(test, first, infinite ? FlowEdgeKind::Back : FlowEdgeKind::True);
			if (!infinite) {
				Edge(test, after, FlowEdgeKind::False);
				m_Graph.Decisions++;
			}
			m_Current = after;
		}

		struct Switch {
			size_t Head;
			bool Default{ false };
		};

		void LowerSwitch(TSNode node) {
			auto condition = Field(node, "condition");
			auto head = Current();
			AddHeader(head, node, condition);
			m_Graph.Blocks[head].Ending = FlowEnd::Switch;
			auto after = NewBlock();
			m_Switches.push_back({ head });
			m_Breaks.push_back({ after, FlowEdgeKind::Plain });
			m_Current = npos;
			auto body = Field(node, "body");
			if (!ts_node_is_null(body))
				Lower(body);
			if (m_Current != npos)
				Edge(m_Current, after);
			if (!m_Switches.back().Default)
				Edge(head, after, FlowEdgeKind::Case, "no case");
			m_Breaks.pop_back();
			m_Switches.pop_back();
			m_Current = after;
		}

		void LowerCase(TSNode node) {
			auto value = Field(node, "value");
			std::string label = ts_node_is_null(value) ? "default:" : "case " + std::string(Trim(Text(value))) + ":";
			if (!m_Switches.empty()) {
				auto& sw = m_Switches.back();
				if (ts_node_is_null(value))
					sw.Default = true;
				else
					m_Graph.Decisions++;
				// case A: case B: share a block
				if (m_Current == npos || !m_CaseOnly[m_Current]) {
					auto block = NewBlock();
					if (m_Current != npos)
						Edge(m_Current, block);     // falling through
					Edge(sw.Head, block, FlowEdgeKind::Case);
					m_Current = block;
				}
				AddLine(m_Current, std::move(label), ts_node_start_byte(node));
				m_CaseOnly[m_Current] = true;
			}
			else
				AddLine(Current(), std::move(label), ts_node_start_byte(node));
			LowerChildren(node);
		}

		size_t LabelBlock(std::string const& name) {
			auto [it, added] = m_Labels.try_emplace(name, npos);
			if (added)
				it->second = NewBlock();
			return it->second;
		}

		void LowerLabel(TSNode node) {
			auto name = std::string(Text(Field(node, "label")));
			auto block = LabelBlock(name);
			if (m_Current != npos)
				Edge(m_Current, block);
			m_Current = block;
			auto& b = m_Graph.Blocks[block];
			b.Label = name;
			AddLine(block, name + ":", ts_node_start_byte(node));
			ForContent(node, [&](TSNode child) {
				if (Type(child) != "statement_identifier")
					Lower(child);
				});
		}

		// #if, #ifdef: with a .config, the branch it compiles; else each branch a way from the directive
		void LowerPreprocessor(TSNode node) {
			struct Branch {
				TSNode Node;
				bool Else{ false };
			};
			std::vector<Branch> branches;
			for (auto at = node; !ts_node_is_null(at);) {
				auto type = Type(at);
				branches.push_back({ at, type == "preproc_else" });
				if (type == "preproc_else")
					break;
				at = Field(at, "alternative");
			}
			auto directive = [&](TSNode n) {
				auto text = Text(n);
				return std::string(Trim(text.substr(0, text.find('\n'))));
			};
			if (m_Options.Inactive) {
				// a branch is compiled when the line after its directive is
				std::vector<bool> active;
				for (auto const& b : branches)
					active.push_back(!m_Options.Inactive(LineOf(ts_node_start_byte(b.Node)) + 1));
				auto count = std::ranges::count(active, true);
				if (count <= 1) {
					for (size_t i = 0; i < branches.size(); i++)
						if (active[i])
							LowerChildren(branches[i].Node);
					return;
				}
			}
			// test after test: #if a, #elif b, #else
			auto join = NewBlock();
			auto test = Current();
			bool hasElse = false;
			for (size_t i = 0; i < branches.size(); i++) {
				auto const& b = branches[i];
				if (b.Else) {
					hasElse = true;
					auto block = NewBlock();
					Edge(test, block, FlowEdgeKind::False);
					m_Graph.Edges.back().Label = "#else";
					m_Current = block;
				}
				else {
					if (i > 0) {
						auto next = NewBlock();
						Edge(test, next, FlowEdgeKind::False);
						test = next;
					}
					AddLine(test, directive(b.Node), ts_node_start_byte(b.Node));
					m_Graph.Blocks[test].Ending = FlowEnd::Preprocessor;
					m_Current = NewBlock();
					Edge(test, m_Current, FlowEdgeKind::True);
				}
				LowerChildren(b.Node);
				if (m_Current != npos)
					Edge(m_Current, join);
			}
			if (!hasElse)
				Edge(test, join, FlowEdgeKind::False);
			m_Current = join;
		}

		// blocks with nothing in them (joins, an empty then): their ways in go where they lead
		void RemoveEmptyBlocks() {
			auto& blocks = m_Graph.Blocks;
			auto& edges = m_Graph.Edges;
			auto n = blocks.size();
			std::vector<bool> removed(n, false);
			std::vector<size_t> redirect(n, npos);     // a removed block: where its ways in went
			auto follow = [&](size_t to) {
				for (size_t steps = 0; to != npos && removed[to] && steps < n; steps++)
					to = redirect[to];
				return to;
			};
			for (size_t i = 0; i < n; i++) {
				if (i == m_Graph.Entry || i == m_Graph.Exit || !blocks[i].Lines.empty())
					continue;
				std::vector<size_t> out;
				for (size_t e = 0; e < edges.size(); e++)
					if (edges[e].From == i)
						out.push_back(e);
				if (out.size() > 1)
					continue;
				size_t target = out.empty() ? npos : follow(edges[out[0]].To);
				if (!out.empty() && (target == i || target == npos))
					continue;
				auto outKind = out.empty() ? FlowEdgeKind::Plain : edges[out[0]].Kind;
				bool hasIncoming = false;
				for (auto& e : edges)
					if (e.To == i)
						hasIncoming = true;
				if (target == npos && hasIncoming)
					continue;   // nowhere to send them
				for (auto& e : edges) {
					if (e.To != i)
						continue;
					e.To = target;
					if (e.Kind == FlowEdgeKind::Plain)
						e.Kind = outKind;
				}
				if (!out.empty())
					edges.erase(edges.begin() + out[0]);
				removed[i] = true;
				redirect[i] = target;
			}
			for (auto& e : edges)
				e.To = follow(e.To);
			// the edges left: those between blocks that stay, each once
			std::vector<size_t> index(n, npos);
			std::vector<FlowBlock> kept;
			for (size_t i = 0; i < n; i++)
				if (!removed[i]) {
					index[i] = kept.size();
					kept.push_back(std::move(blocks[i]));
				}
			std::vector<FlowEdge> keptEdges;
			for (auto& e : edges) {
				if (e.To == npos || index[e.From] == npos || index[e.To] == npos)
					continue;
				FlowEdge edge{ index[e.From], index[e.To], e.Kind, std::move(e.Label) };
				if (std::ranges::any_of(keptEdges, [&](FlowEdge const& k) { return k.From == edge.From && k.To == edge.To && k.Kind == edge.Kind; }))
					continue;
				keptEdges.push_back(std::move(edge));
			}
			m_Graph.Entry = index[m_Graph.Entry];
			m_Graph.Exit = index[m_Graph.Exit];
			blocks = std::move(kept);
			edges = std::move(keptEdges);
			// a long block: its start and its end (where the decision is)
			auto max = std::max<size_t>(m_Options.MaxLinesPerBlock, 4);
			for (auto& b : blocks) {
				if (b.Lines.size() <= max)
					continue;
				auto omitted = b.Lines.size() - (max - 1);
				auto last = std::move(b.Lines.back());
				b.Lines.resize(max - 2);
				b.Lines.push_back(std::format("... ({} more lines)", omitted));
				b.Lines.push_back(std::move(last));
			}
		}

		std::string_view m_Source;
		uint32_t m_FirstLine;
		FlowOptions const& m_Options;
		std::unordered_map<uint32_t, Rewrite> const& m_Rewrites;
		std::vector<uint32_t> m_LineStarts;
		FlowGraph m_Graph;
		std::vector<bool> m_CaseOnly;               // by block: only case labels so far
		size_t m_Current{ npos };                   // npos: what follows isn't reached (after a return)
		std::vector<Target> m_Breaks, m_Continues;
		std::vector<Switch> m_Switches;
		std::unordered_map<std::string, size_t> m_Labels;
		std::vector<std::pair<size_t, std::string>> m_Gotos;
	};

	TSNode FindBody(TSNode node, int depth = 0) {
		auto type = Type(node);
		if (type == "function_definition") {
			auto body = Field(node, "body");
			if (!ts_node_is_null(body))
				return body;
		}
		if (type == "compound_statement")
			return node;
		if (depth > 3)
			return TSNode{};
		auto count = ts_node_named_child_count(node);
		for (uint32_t i = 0; i < count; i++) {
			auto found = FindBody(ts_node_named_child(node, i), depth + 1);
			if (!ts_node_is_null(found))
				return found;
		}
		return TSNode{};
	}
}

bool IsNoReturnCall(std::string_view name) noexcept {
	return std::ranges::find(NoReturnCalls, name) != std::end(NoReturnCalls);
}

bool IsIteratorMacro(std::string_view name) noexcept {
	return name.find("for_each") != std::string_view::npos || name.find("foreach") != std::string_view::npos ||
		name.starts_with("while_each");
}

FlowGraph BuildFlowGraph(std::string_view text, uint32_t firstLine, FlowOptions const& options) {
	FlowGraph graph;
	// the body: the first '{' outside of parentheses (a header has none)
	auto blanked = BlankCommentsAndStrings(text);
	size_t brace = std::string::npos;
	int depth = 0;
	for (size_t i = 0; i < blanked.size(); i++) {
		auto c = blanked[i];
		if (c == '(')
			depth++;
		else if (c == ')')
			depth--;
		else if (c == '{' && depth == 0) {
			brace = i;
			break;
		}
		else if (c == ';' && depth == 0)
			return graph;   // a prototype
	}
	if (brace == std::string::npos)
		return graph;

	// parsed as void f() { ... }: the header (SYSCALL_DEFINE3(...), annotations) out of the way, offsets kept
	auto parsed = CParser::Prescan(text).Text;
	if (brace >= 8) {
		for (size_t i = 0; i < brace; i++)
			if (parsed[i] != '\n')
				parsed[i] = ' ';
		parsed.replace(0, 8, "void f()");
	}
	auto rewrites = RewriteMacroBlocks(parsed, brace + 1);

	auto parser = ts_parser_new();
	ts_parser_set_language(parser, tree_sitter_c());
	auto tree = ts_parser_parse_string(parser, nullptr, parsed.data(), static_cast<uint32_t>(parsed.size()));
	if (tree) {
		auto body = FindBody(ts_tree_root_node(tree));
		if (!ts_node_is_null(body)) {
			Builder builder(text, firstLine, options, rewrites);
			graph = builder.Build(body, brace);
		}
		ts_tree_delete(tree);
	}
	ts_parser_delete(parser);
	return graph;
}

//
// Layout (TotalPE's LayoutFlowGraph, for any graph)
//

namespace {
	// Depth first from the entry: an edge to a node still being visited closes a loop ('back'). 'order': the order in which
	// the nodes were found.
	void FindLoops(size_t n, std::span<const LayoutEdge> edges, size_t entry, std::vector<std::vector<size_t>>& succ,
		std::set<std::pair<size_t, size_t>>& back, std::vector<float>& order) {
		std::vector<std::vector<size_t>> all(n);
		for (auto const& e : edges)
			if (e.From != e.To && e.From < n && e.To < n && std::ranges::find(all[e.From], e.To) == all[e.From].end())
				all[e.From].push_back(e.To);

		succ.assign(n, {});
		order.assign(n, 0.0f);
		std::vector<uint8_t> state(n, 0);   // 1: on the stack, 2: done
		size_t counter = 0;

		auto visit = [&](size_t root) {
			std::vector<std::pair<size_t, size_t>> stack;   // node, next successor to look at
			state[root] = 1;
			order[root] = static_cast<float>(counter++);
			stack.push_back({ root, 0 });
			while (!stack.empty()) {
				auto& [v, next] = stack.back();
				if (next == all[v].size()) {
					state[v] = 2;
					stack.pop_back();
					continue;
				}
				auto w = all[v][next++];
				if (state[w] == 1) {
					back.insert({ v, w });
					continue;
				}
				succ[v].push_back(w);
				if (state[w] == 0) {
					state[w] = 1;
					order[w] = static_cast<float>(counter++);
					stack.push_back({ w, 0 });
				}
			}
		};
		if (n)
			visit(std::min(entry, n - 1));
		// what the entry doesn't reach: from the nodes nothing leads to first
		std::vector<size_t> incoming(n, 0);
		for (auto const& e : edges)
			if (e.From != e.To && e.From < n && e.To < n)
				incoming[e.To]++;
		for (size_t i = 0; i < n; i++)
			if (state[i] == 0 && incoming[i] == 0)
				visit(i);
		for (size_t i = 0; i < n; i++)
			if (state[i] == 0)
				visit(i);
	}

	// Places the nodes of one layer, in their order, as close to the wanted positions as the distance between them allows:
	// the least squares fit with a minimum distance, found by pooling neighbors that are out of order.
	template<typename Distance>
	void Place(std::vector<size_t> const& layer, std::vector<float> const& wanted, Distance distance, std::vector<float>& x) {
		auto k = layer.size();
		std::vector<float> offset(k, 0.0f);
		for (size_t i = 1; i < k; i++)
			offset[i] = offset[i - 1] + distance(layer[i - 1], layer[i]);

		struct Pool {
			float Sum;
			int Count;
			size_t First;
			float Mean() const { return Sum / Count; }
		};
		std::vector<Pool> pools;
		for (size_t i = 0; i < k; i++) {
			pools.push_back({ wanted[layer[i]] - offset[i], 1, i });
			while (pools.size() > 1 && pools[pools.size() - 2].Mean() > pools.back().Mean()) {
				auto last = pools.back();
				pools.pop_back();
				pools.back().Sum += last.Sum;
				pools.back().Count += last.Count;
			}
		}
		for (size_t p = 0; p < pools.size(); p++) {
			auto end = p + 1 < pools.size() ? pools[p + 1].First : k;
			for (auto i = pools[p].First; i < end; i++)
				x[layer[i]] = pools[p].Mean() + offset[i];
		}
	}
}

FlowLayout LayoutLayered(std::span<const FlowSize> sizes, std::span<const LayoutEdge> edges, size_t entry, FlowLayoutOptions options) {
	if (options.LeftToRight) {
		// laid out top to bottom with the sizes turned, then turned back
		std::vector<FlowSize> turned;
		for (auto const& s : sizes)
			turned.push_back({ s.Height, s.Width });
		options.LeftToRight = false;
		options.AlignStart = true;
		auto layout = LayoutLayered(turned, edges, entry, options);
		auto turn = [](FlowPoint& p) { std::swap(p.X, p.Y); };
		std::ranges::for_each(layout.Nodes, turn);
		for (auto& bends : layout.Edges)
			std::ranges::for_each(bends, turn);
		return layout;
	}
	auto n = sizes.size();
	FlowLayout result;
	result.Nodes.resize(n);
	result.Edges.resize(edges.size());
	result.Back.resize(edges.size(), false);
	if (n == 0)
		return result;

	std::vector<std::vector<size_t>> forward;
	std::set<std::pair<size_t, size_t>> back;
	std::vector<float> order;
	FindLoops(n, edges, entry, forward, back, order);

	// layers: one below the lowest of the nodes that lead to the node, not counting the edges that close loops
	std::vector<size_t> layerOf(n, 0), pending(n, 0);
	for (size_t v = 0; v < n; v++)
		for (auto w : forward[v])
			pending[w]++;
	std::vector<size_t> ready;
	for (size_t i = 0; i < n; i++)
		if (pending[i] == 0)
			ready.push_back(i);
	size_t layers = 1;
	while (!ready.empty()) {
		auto v = ready.back();
		ready.pop_back();
		for (auto w : forward[v]) {
			layerOf[w] = std::max(layerOf[w], layerOf[v] + 1);
			layers = std::max(layers, layerOf[w] + 1);
			if (--pending[w] == 0)
				ready.push_back(w);
		}
	}
	if (options.Sink < n && forward[options.Sink].empty()) {
		size_t last = 0;
		for (size_t v = 0; v < n; v++)
			if (v != options.Sink)
				last = std::max(last, layerOf[v]);
		layerOf[options.Sink] = n > 1 ? last + 1 : 0;
		layers = layerOf[options.Sink] + 1;
	}

	// the graph laid out: the nodes, and a node in every layer an edge crosses, from the upper node to the lower. An edge that
	// closes a loop is reversed, so that it goes down too.
	std::vector<std::vector<size_t>> succ(n), pred(n);
	std::vector<float> width(n), height(n);
	for (size_t i = 0; i < n; i++) {
		width[i] = sizes[i].Width;
		height[i] = sizes[i].Height;
	}
	constexpr float BendWidth = 8.0f;
	std::vector<std::vector<size_t>> chains(edges.size());     // the bends of the edges, from the upper node to the lower
	std::vector<bool> reversed(edges.size(), false);

	auto link = [&](size_t upper, size_t lower) {
		if (std::ranges::find(succ[upper], lower) == succ[upper].end()) {
			succ[upper].push_back(lower);
			pred[lower].push_back(upper);
		}
	};
	for (size_t i = 0; i < edges.size(); i++) {
		auto const& e = edges[i];
		if (e.From == e.To || e.From >= n || e.To >= n)
			continue;
		reversed[i] = back.contains({ e.From, e.To });
		auto upper = reversed[i] ? e.To : e.From;
		auto lower = reversed[i] ? e.From : e.To;
		if (layerOf[lower] <= layerOf[upper])
			continue;

		auto previous = upper;
		for (auto l = layerOf[upper] + 1; l < layerOf[lower]; l++) {
			auto bend = width.size();
			width.push_back(BendWidth);
			height.push_back(0.0f);
			layerOf.push_back(l);
			order.push_back(order[upper] + 0.5f);
			succ.emplace_back();
			pred.emplace_back();
			link(previous, bend);
			chains[i].push_back(bend);
			previous = bend;
		}
		link(previous, lower);
	}

	auto total = width.size();
	std::vector<std::vector<size_t>> layer(layers);
	for (size_t i = 0; i < total; i++)
		layer[layerOf[i]].push_back(i);
	for (auto& l : layer)
		std::ranges::stable_sort(l, [&](size_t a, size_t b) { return order[a] < order[b]; });

	// the order in the layers: sweep down and up, putting each node at the average place of its neighbors
	std::vector<float> index(total), key(total);
	auto reindex = [&](std::vector<size_t> const& l) {
		for (size_t i = 0; i < l.size(); i++)
			index[l[i]] = static_cast<float>(i);
	};
	for (auto const& l : layer)
		reindex(l);
	auto sweep = [&](size_t l, std::vector<std::vector<size_t>> const& neighbors) {
		for (auto v : layer[l]) {
			if (neighbors[v].empty()) {
				key[v] = index[v];
				continue;
			}
			float sum = 0;
			for (auto w : neighbors[v])
				sum += index[w];
			key[v] = sum / neighbors[v].size();
		}
		std::ranges::stable_sort(layer[l], [&](size_t a, size_t b) { return key[a] < key[b]; });
		reindex(layer[l]);
	};
	for (int pass = 0; pass < 4; pass++) {
		for (size_t l = 1; l < layers; l++)
			sweep(l, pred);
		for (size_t l = layers - 1; l-- > 0;)
			sweep(l, succ);
	}

	// vertical: the layers one below another; a layer of bends only has no height
	std::vector<float> top(layers), layerHeight(layers, 0.0f);
	for (size_t l = 0; l < layers; l++)
		for (auto v : layer[l])
			layerHeight[l] = std::max(layerHeight[l], height[v]);
	float y = 0;
	for (size_t l = 0; l < layers; l++) {
		top[l] = y;
		y += layerHeight[l] + options.VerticalGap;
	}

	// horizontal: side by side in each layer to start with, then pulled towards the nodes they're connected to. Bends can
	// be closer to what's next to them than nodes are.
	auto distance = [&](size_t a, size_t b) {
		bool bend = a >= n || b >= n;
		return (width[a] + width[b]) * 0.5f + options.HorizontalGap * (bend ? 0.35f : 1.0f);
	};
	std::vector<float> x(total, 0.0f);
	for (auto const& l : layer) {
		float span = 0;
		for (size_t i = 1; i < l.size(); i++)
			span += distance(l[i - 1], l[i]);
		float at = -span * 0.5f;
		for (size_t i = 0; i < l.size(); i++) {
			if (i)
				at += distance(l[i - 1], l[i]);
			x[l[i]] = at;
		}
	}
	auto pull = [&](size_t l, std::vector<std::vector<size_t>> const& neighbors) {
		for (auto v : layer[l]) {
			if (neighbors[v].empty()) {
				key[v] = x[v];
				continue;
			}
			float sum = 0;
			for (auto w : neighbors[v])
				sum += x[w];
			key[v] = sum / neighbors[v].size();
		}
		Place(layer[l], key, distance, x);
	};
	for (int pass = 0; pass < 6; pass++) {
		for (size_t l = 1; l < layers; l++)
			pull(l, pred);
		for (size_t l = layers - 1; l-- > 0;)
			pull(l, succ);
	}
	for (size_t l = 1; l < layers; l++)
		pull(l, pred);

	float left = x[0] - width[0] * 0.5f;
	for (size_t i = 1; i < total; i++)
		left = std::min(left, x[i] - width[i] * 0.5f);
	auto center = [&](size_t v) {
		auto l = layerOf[v];
		return FlowPoint{ x[v] - left, top[l] + (options.AlignStart ? height[v] : layerHeight[l]) * 0.5f };
	};
	for (size_t i = 0; i < n; i++)
		result.Nodes[i] = center(i);
	for (size_t i = 0; i < edges.size(); i++) {
		auto const& e = edges[i];
		for (auto bend : chains[i])
			result.Edges[i].push_back(center(bend));
		if (reversed[i])
			std::ranges::reverse(result.Edges[i]);
		result.Back[i] = reversed[i];
		if (!reversed[i] || e.From >= n || e.To >= n || !chains[i].empty())
			continue;
		// a loop's way back between neighboring layers: out of the right of the lower node and into the right of the
		// upper, not over the edge going down between them
		auto from = result.Nodes[e.From], to = result.Nodes[e.To];
		auto side = std::max(from.X + width[e.From] * 0.5f, to.X + width[e.To] * 0.5f) + options.HorizontalGap * 0.4f;
		result.Edges[i].push_back({ side, from.Y });
		result.Edges[i].push_back({ side, to.Y });
	}
	return result;
}
