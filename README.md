# Kernel Browser

A native Windows (C++/WTL) browser for the Linux kernel sources: syntax highlighting, Ctrl+Click (or F12) to go to the definition of a function, struct, macro, variable or field, Back/Forward history, and any version of the kernel straight from a git repository, without a checkout.

## Using it

- **File → Clone Kernel Repository** clones the stable or mainline tree from kernel.org (or any URL) with Git for Windows: without a checkout (Kernel Browser reads the history itself), and if wanted only the history since a date, which keeps it a few GB. Progress shows in the status bar (File → Cancel Clone stops it); the clone opens when it's done.
- **File → Recent Repositories** lists the last ten trees opened (the palette has them too); each opens with its tabs as they were.
- **File → Open Repository or Folder** (Ctrl+O): a kernel git clone (any tag can then be picked in *Version*) or a plain source folder, such as an extracted tarball. The folder's version is read from its top-level `Makefile`.
- **Index → Manage Indexes** lists the indexes (one per repository or folder) with their trees, versions, sizes and dates; deleting one frees its space (the open tree's is made again at once).
- The first time a version is opened it's indexed in the background (about 50 s for a full tree on a 16-core machine). Contents that didn't change between versions are indexed once, so the next tag takes seconds.
- **Ctrl+hover** underlines identifiers that have a definition, and `#include` paths. **Ctrl+Click** or **F12** goes there. When several definitions are plausible (other architectures, `#ifdef` variants), a menu lists them, best first.
- **Architecture** picks which `arch/` wins when a symbol is defined by several (x86 by default).
- **Shift+F12** finds all references to the identifier at the caret: the index knows which files use it, and those are searched for its whole-word uses in code (not comments or strings). The definitions are listed first. Results go to the pane under the editors; **F8 / Shift+F8** step through them. On a struct's member (`file->f_op->read`, or the member's declaration) it lists only that struct's member: reads, calls, stores and `.read =` initializers, each `x->a->read` followed through the types to its struct, so other structs' `read` members are left out; uses whose type can't be followed come last, marked "type not known".
- **Ctrl+Shift+F** searches files: text or a regular expression (PCRE2), match case, whole word, code only, and a file filter such as `*.c;*.h`, `drivers/net`, `arch/*/mm/*.c` or `!tools`. The whole tree takes about a second.
- **Ctrl+P** goes to a file, **Ctrl+T** to a symbol (functions, structs, macros... by the start of their name, then containing the text), **Ctrl+Shift+O** to a symbol in the current file, **Ctrl+G** to a line, and **Ctrl+Shift+P** opens the command palette with every menu command. It's one palette: `/` files, `#` symbols, `@` this file's symbols, `:` a line, `?` the list.
- **Ctrl+F** finds in the current file (match case, whole word, regular expression), highlighting every match; **F3 / Shift+F3** (or Enter / Shift+Enter in the box) go to the next and previous one, Escape closes the bar.
- **Hovering** an identifier (or **Ctrl+I** at the caret) shows its definition: the kernel-doc comment, the signature, a macro's body, a struct's first lines or a Kconfig entry. On a macro's call it also shows what the call expands to, one level, with its arguments in place (`#x`, `a ## b` and variadic arguments, GNU's `, ##__VA_ARGS__` too).
- The **outline** under the file tree lists the current file's functions, macros, types and variables, members under their struct; it follows the caret, and selecting an item shows it.
- **View → Load .config** (a configured build's) dims the code its `#if`s leave out; a `.config` at the tree's root is loaded by itself. Options set to `=m` count for `IS_ENABLED()` and `IS_MODULE()` but not for `#ifdef`, as in a real build; a condition that depends on something from a header (`BITS_PER_LONG`, an architecture's macro) isn't dimmed either way.
- **Locals**: F12, Ctrl+Click and hover on a parameter or local variable go to its declaration in the function.
- **Members**: on `p->field` or `s.field`, F12, Ctrl+Click and hover follow the type of `p` through chains like `rq->curr->mm_cid.active` to the right struct's member, typedefs included: `p` can be a local, a parameter, a global, `current`, a function's result, a cast (`((struct foo *)p)->x`), `container_of()` and the `list_entry()` family, or a macro, read through its body (`this_rq()->curr` is `runqueues`' type). When a type can't be followed, the choice of every member of that name is offered as before.
- **Shift+Alt+H** shows the call hierarchy of the function at the caret in the bottom pane: *Calls to* (its callers, grouped by function, the kernel proper first, then the chosen architecture) and *Calls from* (what it calls); each expands further. Calls through function pointers count too: a function stored in a struct's member (`.open = ext4_file_open` in `ext4_file_operations`, or `ops->open = ext4_file_open;`) shows "through .open of struct file_operations", which expands to the functions calling `->open(` on that struct's member, and a call like `file->f_op->read(...)` expands to every function stored in `file_operations.read`. Each `x->a->open` is followed through the types (a parameter's or local's declaration, a later name in a declaration list, a global, a function's return type, a macro's expansion with its arguments (`GET_OPS(dev)->open`), `container_of()`, a cast, an anonymous union's member (`entry->c.ops->open`)), and a pointer copied to a local first (`open = f->f_op->open; ... open(inode, f)`, as `do_dentry_open` does) counts as a call. Those whose struct still can't be worked out are listed after the rest, marked "type not known". Enter or a double click goes to the call, or to the callee.
- The tabs (and where you were in each) come back the next time the same tree is opened; each tab's file is read when it's first shown, so a long session opens quickly.
- **Kconfig and Makefiles**: `CONFIG_FOO` (in C, Makefiles and Kconfig files) goes to its `config FOO` entry; in a Makefile `foo.o` opens `foo.c` (or `.S`, `.rs`) and `dir/` its Makefile; in Kconfig `source "path"` opens the file.
- **Documentation (`.rst`)** is highlighted (sections, directives, roles, literals, emphasis, comments, literal blocks), its sections are the outline, and Ctrl+Click, F12 and hover follow `:c:func:`, `:c:type:`, `:c:macro:` and the other `:c:` roles, a plain `foo()` or `struct foo` (which the docs build links too), `.. kernel-doc::` and `.. include::` paths, `:doc:` and `:ref:` links (to their `.. _label:`) and `Documentation/...` paths in the text. Find References lists the documents that mention a symbol too.
- **History** (a git repository): *Compare with Version* (Ctrl+Shift+D) lists the other versions in the palette and opens a side by side diff tab; *File History* (Ctrl+Shift+H) lists the releases the file changed in, following it back through renames (Enter shows that release's change, each side at its own path); *Function History* (Ctrl+Alt+Shift+H) the releases the function at the caret changed in (its own text, not the rest of the file); *Compare Tree with Version* lists the files that changed between this version and another (added, changed, removed, renamed: renames are found), in the folder selected in the file tree when the tree has the focus, else in the whole tree; Enter on one opens its diff (a renamed file against its old path); *Blame* (Ctrl+Shift+B) shows who changed each line last in a margin, going back 20 releases (older lines say "before vX"), and a click on it shows the commit's message; Ctrl+click (or *Line's Change*, Ctrl+Shift+G, for the caret's line) opens what that commit changed in the file, the line as it was before it on the left.
- **Edit**: *Copy*, *Copy Path* and *Copy Location* (Ctrl+Shift+C: path:line); in the results, Ctrl+C copies the selected hit and **Search → Export Results** saves them all.
- Find References on a `CONFIG_` option includes its Kconfig uses (`depends on FOO`, `select FOO`, `if FOO`).
- **Options**: *Code Font* (monospaced fonts only) for the editors, *Interface Font* for everything else (the trees, tabs, panes, palette, find bar), *Reset Fonts*, *Tab Width* (2, 3, 4, 6 or 8 columns; 4 by default, though the kernel's code is written for 8), and *Dark Mode*.
- **Bookmarks** (Go → Bookmarks): **Ctrl+F2** sets or removes one on the caret's line (a mark in the margin), **F2 / Shift+F2** go to the next and previous one across files, *List Bookmarks* puts them in the results pane. They're kept per tree, with their lines' text: in another version a bookmark moves to where its line is now (the nearest line with that text).
- **Alt+O** switches between a source file and its header: the same folder first, then `include/linux/` (or `include/net/` for `net/` and the like) for a `.c`, and for a header in `include/` the shallowest source of that name (`include/linux/bitmap.h` is `lib/bitmap.c`'s); a menu offers the candidates when they're as good as each other.
- **Window → Split Editor** (Ctrl+\) opens a second group of tabs on the right with the current file; files open in the group with the focus. **F6** switches groups, *Move Tab to Other Group* moves the current file across, and closing the right group's last tab (or Split Editor again) closes it. Both groups come back with the session. **Ctrl+Enter** (or Ctrl+double-click) on a file in the tree, a result, a call in the call hierarchy, a release in History or a file or symbol in the palette opens it in the other group (splitting the editor when it isn't).
- **Alt+Left / Alt+Right** go back and forward. **Alt+L** shows the current file in the tree.
- Command line: `KernelBrowser.exe [repository-or-folder] [path/in/tree.c[:line]]`

## Building

Visual Studio 18 (toolset v145), x64.

```
git clone --recurse-submodules <this repo>
msbuild KernelBrowser.sln -p:Configuration=Release -p:Platform=x64
```

Dependencies come from vcpkg in manifest mode (`vcpkg.json`, static triplet `x64-windows-static`) through Visual Studio's MSBuild integration (`vcpkg integrate install`): Scintilla, Lexilla, tree-sitter and tree-sitter-c, SQLite, PCRE2, libgit2, WIL, WTL, Detours (for WTLHelper) and GoogleTest. [WTLHelper](https://github.com/zodiacon/wtlhelper) is a submodule (its `WTLHelper` and `CommandPalette` libraries are built); `Directory.Build.props` puts its projects on the same manifest and triplet.

## Layout

| Project | What |
|---|---|
| `KernelIndex` | Static library, no UI: source providers (git through libgit2, plain folder), the C parser (tree-sitter plus a kernel-macro pre-pass), the SQLite symbol and reference index, the indexer, the definition ranking and the threaded text search. |
| `KernelIndex.Tests` | GoogleTest tests. `KernelIndex.Tests.exe --index <tree> [version] [db]` indexes a real tree and prints timings and sample lookups. |
| `KernelBrowser` | The WTL application. |
| `wtlhelper` | Submodule: WTL helpers, controls, dark mode and the command palette. |

The index is kept in `%LOCALAPPDATA%\KernelBrowser\<name>-<hash>.db`, one per repository or folder. It can be deleted at any time and is rebuilt.
