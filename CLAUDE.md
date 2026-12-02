# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

A Linux kernel source browser for Windows in C++23/WTL: Scintilla views with Lexilla's C lexer, Ctrl+Click/F12 go-to-definition backed by a SQLite index built with tree-sitter, and any kernel version read straight from git through libgit2. `README.md` has the user-facing side.

## Build and test

MSBuild only (no CMake). VS 18, toolset v145, x64, static CRT (`/MT`, `/MTd`) everywhere: WTLHelper uses the static CRT, and a project on the DLL runtime fails to link (LNK2038).

```powershell
msbuild KernelBrowser.sln -p:Configuration=Debug -p:Platform=x64 -m
x64\Debug\KernelIndex.Tests.exe                    # GoogleTest; --gtest_filter=Parser.* etc.
x64\Release\KernelIndex.Tests.exe --index C:\src\linux        # index a real tree, print timings and lookups
```

- vcpkg runs in manifest mode (`vcpkg.json`, `builtin-baseline` pinned) through the user-wide MSBuild integration, triplet `x64-windows-static` (`VcpkgUseStatic`). `Directory.Build.props` turns on the manifest for every project under the root, including the `wtlhelper` submodule's `WTLHelper.vcxproj`, which isn't edited.
- If the integration fails while bootstrapping or installing (the vcpkg clone being updated, say) and the packages are already in `vcpkg_installed\`, add `-p:VcpkgManifestInstall=false -p:VcpkgAutoBootstrap=false`.
- `wtlhelper` is a git submodule (`git submodule update --init`). Its own `CLAUDE.md` describes it. Don't change it from here: other apps use it.
- Every `.cpp` includes `pch.h` first. New files must be added to their `.vcxproj` (and `.filters` if present).

## Architecture

**`KernelIndex/`** (static lib, no UI, unit-tested):
- `SourceProvider.h`: `ISourceProvider` is a tree in one version, with paths relative to the root and `/` separators. `GitSourceProvider` (libgit2) reads tags' trees and blobs with no checkout. Its `SourceFile::Key` is the blob OID. `FolderSourceProvider` reads a folder; its key is path|size|mtime, and its one version comes from the top-level Makefile. `OpenSource` picks between them. A provider isn't thread safe: indexing threads use `CreateReader()`, one per thread, and the indexer opens its own provider.
- `CParser`: `Prescan` blanks kernel annotations (`__init`, `__user`, `__aligned(8)`...) keeping every byte offset and line, and collects definer-macro definitions (`SYSCALL_DEFINE3(openat...)` → `sys_openat`, `DEFINE_MUTEX(x)`...). Then tree-sitter-c parses, and `TreeWalker` collects functions, declarations, macros, structs/unions/enums, members (with their struct as `Scope`), enumerators, typedefs and file-scope variables. Function bodies aren't entered. `#ifndef __KERNEL__` branches (user-space shims) are skipped. The kernel-specific tables live in `KernelMacros.cpp`, following `scripts/tags.sh`: extend those, not the walker, for new macros.
- `SymbolDb` (SQLite, WAL): `versions`, `blobs` (by key), `files` (version + path → blob), `names`, `defs` (per blob), `refs` (name + blob: the blob's code uses the identifier). Definitions and references belong to blobs, so a file unchanged across tags is indexed once. `refs` only narrows Find References to the files to search (about 1,500 for `task_struct`); the lines come from searching them. `SearchSymbols` (quick open) uses `CROSS JOIN` to keep SQLite starting from `names`: otherwise it plans from the version's files and goes through every definition (seconds instead of milliseconds). Bump `SchemaVersion` when the schema changes: an older database is dropped and rebuilt. Use one connection per thread: the indexer writes while the UI reads.
- `CodeText`: `BlankCommentsAndStrings` (comments, literals and `#include <...>` paths to spaces, offsets kept) and `CollectIdentifiers`, used for `refs` and for code-only searches.
- `TextSearch`: `TextMatcher` (literal, or PCRE2 with JIT; `^`/`$` per line; whole word; case) and `TextSearch::Run`, which searches a file list on one thread per reader (the caller creates the readers on its own thread) and hands hits over in batches. `MatchesFileFilter` is the Find in Files filter syntax (`*.c;*.h`, `drivers/net`, `!tools`).
- `Kconfig`: `ParseKconfig` gives `config`/`menuconfig` entries as `SymbolKind::Config` definitions named `CONFIG_FOO` (so C's `CONFIG_FOO` resolves through the same lookup), each ending before the next entry; `BlankMakefileComments` for Makefiles' identifiers.
- `Indexer::IndexVersion`: registers the version's files, parses new C blobs (and Kconfig files), collects the identifiers of C, assembly and Makefile blobs on a thread pool, writes from the calling thread in batched transactions, takes a `stop_token`, and reports progress.
- `Resolver`: `RankDefinitions` filters by `LookupHint` (after `struct`/`union`/`enum` → tags, after `->`/`.` → members, otherwise no members) and scores by kind and path: same file or directory, preferred `arch/`, `asm-generic` below the preferred arch, `tools/`/`samples/`/`scripts/` last. `IsConfident` decides between jumping and showing the picker.

**`KernelBrowser/`** (WTL app):
- `CMainFrame` owns the provider, the UI's `SymbolDb` connection, the indexing `std::jthread` (it posts `WM_INDEX_PROGRESS`/`WM_INDEX_DONE`), the Back/Forward history and the settings (`HKCU\Software\KernelBrowser`). Layout: a tool bar (`ToolbarHelper`, `ToolBarButtons` in `MainFrm.h`, tooltips from the string table's "prompt\ntip") and `CToolPanel` (version and arch combos, drawing its own labels, since rebar band text isn't themed in dark mode) in a rebar, the tool bar's band fixed at its buttons' width and minimized so the panel gets the rest; then a `CCustomSplitterWindow` with `CFileTree` (lazy, system icons) and a `CNativeCustomTabView` of `CSourceView`s.
- Searches (Find References, Find in Files) run on `m_SearchThread`, which posts `WM_SEARCH_HITS`/`WM_SEARCH_PROGRESS`/`WM_SEARCH_DONE` with a generation number: a stopped search's late messages are dropped (and freed). `CResultsView` is the pane under the editors (`m_EditorSplitter`, hidden until a search): a caption and a virtual list view, sorted when the search is done.
- Quick open is WTLHelper's `CCommandPalettePopup` (`wtlhelper/CommandPalette`, built from the submodule): the menu's commands with no prefix, then providers `/` files (filtered by the control), `#` symbols (`CMDPPF_NOFILTER`: the prefix query on every keystroke, the substring one after a 250 ms pause), `@` the file's symbols, `:` a line. `PreTranslateMessage` leaves the palette's keys alone, or the frame's accelerators would fire while typing there.
- `CSourceView` picks its lexer by `SourceLanguage` (cpp for C, assembly and device trees; makefile; bash for Kconfig; rust; none for text), and parses its own text for the outline (`CParser`, `ParseKconfig`) in `SetText`, so the outline needs no index. The find bar (`CFindBar`) is the view's `m_hWndToolBar`: `CFrameWindowImpl::UpdateLayout` puts it on top, sending it `WM_SIZE` with no size, on which it stretches over the parent. Matches are found with `TextMatcher` over `SCI_GETCHARACTERPOINTER` and highlighted with indicator 10. Hover is Scintilla's dwell (`SCN_DWELLSTART`) and a call tip with the frame's `DescribeSymbol`. A loaded `.config` dims lines through indicator 11 (`INDIC_TEXTFORE`), from `FindInactiveLines` (`KernelIndex/KernelConfig`), not Lexilla's preprocessor tracking: that can't do `IS_ENABLED()` for `=m` and takes every unknown macro for 0. The evaluator knows the config, the file's own `#define`s and include guards, and calls anything else unknown (not dimmed, nor the branches after it). Parameters and locals are found by `FindLocalDeclaration` (a lexical look back through the enclosing function for `type [*]name` followed by `; = , ) [`, or `DEFINE_X(name)`), before the index is asked.
- `COutlineView` (under the file tree, `m_LeftSplitter`): the active view's definitions, containers holding what starts within their lines; selections it makes while following the caret don't navigate (`m_Syncing`).
- `CSourceView` (`CFrameView` from WTLHelper) hosts Scintilla through the direct function pointer, subclassed with `CContainedWindow` (`ALT_MSG_MAP(1)`) for Ctrl+hover (link indicators 8 and 9) and Ctrl+click. Views talk to the frame only through `IMainFrame` (`Interfaces.h`).
- Icons (`res/*.ico`, `IDI_*`): menu items get a 32-bit alpha bitmap (`hbmpItem`, `SetMenuIcons`), which the menus draw themselves in both modes (no owner drawing); the tabs an image list by file type (`CreateTabImages`). Both are made at the window's DPI when it's created.
- Dark mode is WTLHelper's (`WTLHelper::InitDarkMode`/`SwitchToMode`). Windows that paint themselves handle `WTLHelper::ThemeChangedMessage`.
- When driving the app from another process (tests, automation), don't send messages that carry pointers, such as `SB_GETTEXT` or `TCM_GETITEM`: they aren't marshaled, and the control writes into a foreign address and crashes the app. The window title carries the active file's path for this.

## Plan (next steps)

`.rst` highlighting and `:c:func:`/`kernel-doc::` links, call hierarchy, version diffs and git blame, member resolution through local type inference, and an optional clangd "precise mode". The database is about 1 GB for a full tree, mostly struct members and references: there's room to shrink it.
