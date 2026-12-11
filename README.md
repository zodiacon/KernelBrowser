# Linux Kernel Source Code Browser

A native Windows (C++/WTL) browser for the Linux kernel sources. It reads any kernel version straight from a git repository with no checkout, indexes it in the background, and then lets you navigate it the way an IDE would: Ctrl+Click to a definition, find references, call and type hierarchies, struct layouts as `pahole` shows them, Kconfig-aware hovers, history and blame.

Version 0.3. Windows 10 or later, x64.

![Hovering a macro's call in fs/open.c: its definition and what the call expands to](docs/images/macro-hover.png)

## Quick start

1. **Get a tree.** *File → Clone Kernel Repository* clones the stable or mainline tree from kernel.org (cloning needs [Git for Windows](https://git-scm.com/download/win)), or *File → Open Repository or Folder* (Ctrl+O) opens a clone you already have, or a plain source folder such as an extracted tarball.
2. **Pick a version** in the *Version* box (any tag of a git repository; a folder's version comes from its top-level `Makefile`) and an **Architecture** (x86 by default; it decides which `arch/` wins when a symbol is defined by several).
3. **Wait for the index.** The first time a version is opened it's indexed in the background: about 50 s for a full tree on a 16-core machine. Files that didn't change between versions are indexed once, so the next tag takes seconds. You can browse meanwhile.
4. **Navigate.** Ctrl+Click or F12 on anything, Ctrl+P for a file, Ctrl+T for a symbol, Shift+F12 for references, hover for details, right-click for everything else.

From the command line: `KernelBrowser.exe [repository-or-folder] [path/in/tree.c[:line]]`

## Keyboard shortcuts

| Keys | Does |
|---|---|
| **Ctrl+Click**, **F12** | Go to definition |
| **Shift+F12** | Find all references |
| **Ctrl+I** | Quick info (the hover) at the caret |
| **Alt+Left / Alt+Right** | Back / forward |
| **Ctrl+P** | Go to file |
| **Ctrl+T** | Go to symbol |
| **Ctrl+Shift+O** | Go to symbol in this file |
| **Ctrl+G** | Go to line |
| **Ctrl+Shift+P** | Command palette |
| **Ctrl+F**, **F3 / Shift+F3** | Find in file, next / previous |
| **Ctrl+Shift+F** | Find in files |
| **F8 / Shift+F8** | Next / previous result |
| **Shift+Alt+H** | Call hierarchy |
| **Shift+Alt+G** | Call graph |
| **Shift+Alt+W** | Flow graph |
| **Ctrl+Alt+T** | Type hierarchy |
| **Ctrl+Shift+E** | Expand macro |
| **Alt+O** | Header / source file |
| **Alt+L** | Show the current file in the tree |
| **Ctrl+F2**, **F2 / Shift+F2** | Toggle bookmark, next / previous |
| **Ctrl+Shift+D** | Compare with version |
| **Ctrl+Shift+H** | File history |
| **Ctrl+Alt+Shift+H** | Symbol history |
| **Ctrl+Shift+B** | Blame |
| **Ctrl+Shift+G** | The caret line's change |
| **Ctrl+Shift+C** | Copy location (`path:line`) |
| **Ctrl+\\**, **F6** | Split editor, switch group |
| **Ctrl+Enter** | Open the selected file, result or symbol in the other group |
| **Shift+F10** | Right-click menu |

## Features

### Navigation

- **Go to definition** of a function, struct, macro, variable, field, `#include` path or Kconfig option. **Ctrl+hover** underlines what has one. When several definitions are plausible (other architectures, `#ifdef` variants) a menu lists them, best first.
- **Locals and parameters**: F12, Ctrl+Click and hover go to the declaration in the function.
- **Members**: on `p->field` or `s.field` the type of `p` is followed through chains like `rq->curr->mm_cid.active` to the right struct's member, typedefs included. `p` can be a local, a parameter, a global, `current`, a function's result, a cast (`((struct foo *)p)->x`), `container_of()` and the `list_entry()` family, or a macro, read through its body (`this_rq()->curr` is `runqueues`' type). When a type can't be followed, every member of that name is offered.
- **Kconfig and Makefiles**: `CONFIG_FOO` (in C, Makefiles and Kconfig files) goes to its `config FOO` entry. In a Makefile `foo.o` opens `foo.c` (or `.S`, `.rs`) and `dir/` its Makefile; in Kconfig `source "path"` opens the file.
- **Header / source** (Alt+O): the same folder first, then `include/linux/` (or `include/net/` for `net/` and the like) for a `.c`; for a header in `include/`, the shallowest source of that name (`include/linux/bitmap.h` is `lib/bitmap.c`'s). A menu offers the candidates when they're equally good.
- **The palette** is one box: no prefix for the menu commands, `/` files, `#` symbols (by the start of their name, then containing the text), `@` this file's symbols, `:` a line, `?` the list.
- **The outline** under the file tree lists the current file's functions, macros, types and variables, members under their struct. It follows the caret, and selecting an item shows it.
- **The overview ruler** right of each editor shows the whole file: bookmarks (blue), find matches (amber), the file's lines in the results (purple), the caret's line and the part on screen. Clicking or dragging in it scrolls.
- **Bookmarks** (Go → Bookmarks) are kept per tree with their lines' text: in another version a bookmark moves to where its line is now. *List Bookmarks* puts them in the results.
- **Split editor** (Ctrl+\\) opens a second group of tabs on the right. Files open in the group with the focus; *Move Tab to Other Group* moves one across; closing the right group's last tab closes it.
- **Sessions**: the tabs, and where you were in each, come back the next time the same tree is opened. Each tab's file is read when it's first shown, so a long session opens quickly. *File → Recent Repositories* lists the last ten trees.

### Hover

Hovering an identifier (or Ctrl+I) shows its definition: the kernel-doc comment, the signature, a macro's body, a struct's first lines or a Kconfig entry. On top of that:

- **Exports**: a function or variable exported to modules says so (`EXPORT_SYMBOL`, `_GPL`, a namespace, `_FOR_MODULES`); the outline marks them too.
- **Macro calls** show what the call expands to, one level, with its arguments in place (`#x`, `a ## b`, variadic arguments, GNU's `, ##__VA_ARGS__`). Press **Shift** while the tip is up (or hover with Shift held) to see it expanded all the way.
- **Structs and unions** show their layout (see [Struct layout](#struct-layout-and-padding)); a member shows its offset, size and cache line.
- **`sizeof` and `offsetof`**: `sizeof(struct foo)`, `sizeof(foo_t)`, `sizeof(*p)` (typed by the local's declaration), `offsetof(struct foo, a.b)`, `offsetofend` and `sizeof_field` show the number.
- **Kconfig options** (`CONFIG_FOO`, or `FOO` in a Kconfig file): see [Kconfig and .config](#kconfig-and-config).

### Search

- **Find References** (Shift+F12): the index knows which files use an identifier, and those are searched for its whole-word uses in code (not comments or strings). Definitions are listed first.
  - On a **struct member** (`file->f_op->read`, or the member's declaration) only that struct's member is listed: reads, calls, stores and `.read =` initializers, each access chain followed through the types. Uses whose type can't be followed come last, marked "type not known".
  - On a **parameter or local**, its uses in its function only.
  - On a **`CONFIG_` option**, its Kconfig uses too (`depends on FOO`, `select FOO`, `if FOO`).
  - Documentation (`.rst`) that mentions a symbol is included.
- **Find in Files** (Ctrl+Shift+F): text or a regular expression (PCRE2), match case, whole word, code only, and a file filter such as `*.c;*.h`, `drivers/net`, `arch/*/mm/*.c` or `!tools`. The whole tree takes about a second.
- **Find in file** (Ctrl+F): match case, whole word, regular expression; every match highlighted. Enter / Shift+Enter in the box go next and previous, Escape closes the bar.
- **Results** go to the pane under the editors. Clicking a column header sorts by it (again to reverse). Ctrl+C copies the selected hit; *Search → Export Results* saves them all.

### Call and type hierarchy, graphs

- **Call hierarchy** (Shift+Alt+H) of the function at the caret, or the one it's in: *Calls to* (callers grouped by function, the kernel proper first, then the chosen architecture) and *Calls from*; each node expands further.
- **Calls through function pointers** count. A function stored in a struct's member (`.open = ext4_file_open`, or `ops->open = ext4_file_open;`) shows "through .open of struct file_operations", which expands to the functions calling `->open(` on that member; a call like `file->f_op->read(...)` expands to every function stored in `file_operations.read`. Access chains are followed through parameters, locals, later names in a declaration list, globals, return types, macros with their arguments (`GET_OPS(dev)->open`), `container_of()`, casts and anonymous unions; a pointer copied to a local first (`open = f->f_op->open; ... open(inode, f)`) counts as a call. Those still unresolved are listed last, marked "type not known".

  ![Callers of ext4_file_open: through .open of struct file_operations, including do_dentry_open](docs/images/call-hierarchy.png)

- **Type hierarchy** (Ctrl+Alt+T) on a struct: what it contains (members of struct and typedef types), the structs embedding it and those pointing to it.
- **Flow graph** (Shift+Alt+W) of the function at the caret, or the one it's in, in a tab: its blocks of code and the ways between them, true in green, false in red, a switch's cases in orange, back to a loop's condition in blue, `goto` dashed. Iterator macros (`list_for_each_entry`, `for_each_cpu`...) are loops, `scoped_guard` blocks run once, `BUG()` and `panic()` don't return; with a `.config` loaded, the `#if` branches it leaves out aren't there (otherwise each is a dotted way). Double-click a block to go to its code; the caption has the cyclomatic complexity; right-click to copy it or save it as SVG.
- **Call graph** (Shift+Alt+G) in a tab: the function, its callers on the left and its callees on the right; right-click a node to add its callers or callees, the functions stored in a member, or to open its flow graph. Macros are hidden unless asked for.
- The bottom pane's *Call Hierarchy* and *History* tabs fill themselves for the caret's function or the current file when switched to empty.

### Macro expansion

**Go → Expand Macro** (Ctrl+Shift+E) expands the macro at the caret, with its call's arguments, or the selected code, through the index, into a C tab of its own: one level, then all the way, laid out in lines, with the macros used and where each is defined. A macro isn't expanded in its own expansion, `#` and `##` work, and `__VA_OPT__` works as C23 has it.

Each macro's definition is the one that applies: the file's own, then `include/`'s and the architecture's (not `tools/` copies or other architectures'), in the `#if` branch a usual build takes (with a `.config` loaded, its own). Hover and Ctrl+Click work in the expansion, and switching versions expands it again with that version's index.

### Struct layout and padding

Layouts are worked out from the source for the architecture picked: x86-64 by default; 32-bit ones such as arm or i386 have 4-byte pointers and `long`s, and a loaded `.config`'s `CONFIG_64BIT` decides too.

- **Hover** a struct's or union's name to see its layout as `pahole` shows it: each member's offset and size (bitfield widths, anonymous structs and unions indented), the holes alignment leaves, the padding at the end, the size, and cache-line boundaries. A typedef of a struct shows its struct's layout.
- **Go → Struct Layout** opens it in a tab: sortable by each column, holes in another color, Enter going to a member's declaration, copy or save as CSV. *Edit → Copy Layout* copies the table.

  ![The layout of struct kioctx on x86-64: 8 holes (156 bytes), cache-line boundaries](docs/images/struct-layout.png)

- **Go → Compare Layout** compares it with another version, architecture or `.config`: both sides' offsets and sizes, members matched by name, each row saying what changed (added, removed, moved, grew, shrank, retyped). A version that isn't indexed is read from git and laid out with this version's types (approximate, marked ~).
- **Go → Padding Report** lays out every struct and union of the version (the kernel's own, and of `arch/` only the architecture picked): about 10 s for 7.x's 97,000, over 99% laid out completely. Listed most wasted first: size, members, holes and their bytes, end padding, waste and its share, cache lines. Filter by name or path; the right-click menu opens a layout, shows the incomplete ones (with what each stops at), saves as CSV, and **compares with** another version, architecture or `.config` side by side (x86-64 against 32-bit arm: 98,000 structs in 13 s), filtered to the changed ones or those whose waste changed by at least 4, 8, 16 or 64 bytes.

  ![The Padding Report for v7.3.8: 99,175 structs and unions, most wasted first](docs/images/padding-report.png)

What's understood: member types' sizes from the index; array sizes from macros, enumerators and `CONFIG_` options (the `.config`'s value, else the Kconfig default); members declared by macros (`DECLARE_BITMAP`, `struct_group`, `DECLARE_FLEX_ARRAY`, `DECLARE_KFIFO`, ACPI's `ACPI_OBJECT_COMMON_HEADER`); types that are a macro's call (`STRUCT_KFIFO_PTR(u8)`); types made by macros, also across headers (`seqcount_spinlock_t`, `class_mutex_t`); `__packed`, `__aligned`, cache-line alignment, `struct foo;` members (`-fms-extensions`).

It's an approximation: with a `.config` loaded its `#if`s are followed; without one, debugging and sanitizer options (`CONFIG_DEBUG_*`, `LOCKDEP`, `KASAN`, `PREEMPT_RT`...) count as off and every other `#if` takes its first branch. A member whose size can't be known ends the layout there, and says so.

### Kconfig and .config

- **View → Load .config** (a configured build's) dims the code its `#if`s leave out; a `.config` at the tree's root is loaded by itself. `=m` options count for `IS_ENABLED()` and `IS_MODULE()` but not for `#ifdef`, as in a real build; a condition depending on something from a header (`BITS_PER_LONG`) isn't dimmed either way.
- **Hovering an option** shows its type and defaults, the `if`, `menu` and `choice` blocks it's in, its value in the loaded `.config`, the values of what it depends on and whether that allows it ("dependencies not met: it can't be enabled, unless selected"), and the options that select or imply it, with their values and `if` conditions.

### System calls and ioctls

- **Go → System Calls** lists the architecture's syscall table (`arch/x86/entry/syscalls/syscall_64.tbl`, the generic `scripts/syscall.tbl`...) in the results: number, ABI, name and entry point, each opening its `SYSCALL_DEFINE`. **System Calls in a Tab** adds the parameters and where each is defined, with a picker for the architecture's other tables (`syscall_32.tbl`).
- **Search → Ioctl Commands** finds every `_IO`/`_IOR`/`_IOW`/`_IOWR` command in the user-space headers (`include/uapi` and the architecture's). **Ioctl Commands in a Tab** decodes them: type and number (`'f'` is 0x66, `KVMIO` 0xae), argument size, and the value as the architecture packs it (`FIONBIO` is 0x4004667E on x86; alpha, mips, powerpc, sparc and parisc have their own layouts). DRM's `DRM_IOWR(nr, type)` and the like are included. The filter box takes a name or a value (`0xC0186201`), which is taken apart and matched.

  ![The ioctl commands tab filtered to BTRFS_IOC: each command decoded, with its argument's size and value on x86](docs/images/ioctls.png)

- **Find Handlers** (the ioctl tab's right-click menu): the `case`s and comparisons on a command with their functions, the tables naming it with their handler (`DRM_IOCTL_DEF_DRV(AMDGPU_GEM_CREATE, ...)`, `{ CMD, handler }`), and where those functions are installed (`.unlocked_ioctl = kvm_vcpu_ioctl`), or else what calls them.

### History (git repositories)

- **Compare with Version** (Ctrl+Shift+D): a side-by-side diff tab against another version.
- **File History** (Ctrl+Shift+H): the releases the file changed in, followed back through renames (the same content anywhere, a similar file with the same name or folder, or a similar one with the same extension). Enter shows that release's change; *Commits in This Release* lists the commits that changed the file.
- **Symbol History** (Ctrl+Alt+Shift+H): the releases the definition at the caret changed in (its own text, not the rest of the file), following it when it moved to another file. A struct's history shows its size in each release ("232 bytes (+8)"), and *Compare Layouts* puts two releases' layouts side by side.
- **Compare Tree with Version**: the files added, changed, removed or renamed between two versions, in the selected folder or the whole tree; Enter opens a diff.
- **Blame** (Ctrl+Shift+B): who changed each line last, in a margin, going back 20 releases. Clicking shows the commit's message; Ctrl+Click (or *Line's Change*, Ctrl+Shift+G) opens what that commit changed in the file; right-click opens the commit in a tab with its message and changed files.

### Cloning

*File → Clone Kernel Repository* runs Git for Windows without a checkout (Kernel Browser reads the history itself). A whole clone is 5-6 GB; instead you can take only the history **since one of the last ten releases** (stable since the tenth release back: about 4 minutes and 1.1 GB) or **since a date** (stable since two months back: 90 seconds, 470 MB). Only the tags of the releases it has come with it, and only the stable branches that matter. Progress shows in the status bar (*File → Cancel Clone* stops it), and the clone opens when it's done.

### Other files

- **Documentation (`.rst`)** is highlighted; its sections are the outline; Ctrl+Click, F12 and hover follow `:c:func:`, `:c:type:` and the other `:c:` roles, plain `foo()` and `struct foo`, `.. kernel-doc::` and `.. include::` paths, `:doc:` and `:ref:` links, and `Documentation/...` paths.
- Assembly, device trees, Makefiles, Kconfig and Rust files are highlighted.

### Right-click menus

In the code (or Shift+F10), the menu is titled with what's under the caret (function, struct, member of which struct, parameter, local...) and offers what applies: Go to Definition, Find All References, Quick Info, Call or Type Hierarchy, Call or Flow Graph, Symbol History, Expand Macro, Struct Layout, Copy, Copy Location, Toggle Bookmark, Header/Source, Blame and Line's Change. The file tree, tabs, results, call hierarchy and History panes have their own (Open, Open to the Side, Copy Path, File History, Compare Folder with Version, Close Others...).

### Options

*Code Font* (monospaced fonts only), *Interface Font*, *Reset Fonts*, *Tab Width* (2, 3, 4, 6 or 8 columns; 4 by default, though the kernel is written for 8) and *Dark Mode*.

## Indexes

Each repository or folder has its own index in `%LOCALAPPDATA%\KernelBrowser\<name>-<hash>.db` (about 1 GB for a full tree). **Index → Manage Indexes** lists them with their trees, versions, sizes and dates; deleting one frees its space (the open tree's is rebuilt at once). An index can be deleted at any time; it's rebuilt when needed.

## Building

Visual Studio 18 (toolset v145), x64.

```
git clone --recurse-submodules https://github.com/zodiacon/KernelBrowser.git
msbuild KernelBrowser.sln -p:Configuration=Release -p:Platform=x64
```

Dependencies come from vcpkg in manifest mode (`vcpkg.json`, static triplet `x64-windows-static`) through Visual Studio's MSBuild integration (`vcpkg integrate install`): Scintilla, Lexilla, tree-sitter and tree-sitter-c, SQLite, PCRE2, libgit2, WIL, WTL, Detours (for WTLHelper) and GoogleTest. [WTLHelper](https://github.com/zodiacon/wtlhelper) is a submodule (its `WTLHelper` and `CommandPalette` libraries are built); `Directory.Build.props` puts its projects on the same manifest and triplet.

| Project | What |
|---|---|
| `KernelIndex` | Static library, no UI: source providers (git through libgit2, plain folder), the C parser (tree-sitter plus a kernel-macro pre-pass), the SQLite symbol and reference index, the indexer, definition ranking, struct layout and the threaded text search. |
| `KernelIndex.Tests` | GoogleTest tests. `KernelIndex.Tests.exe --index <tree> [version] [db]` indexes a real tree and prints timings and sample lookups. |
| `KernelBrowser` | The WTL application. |
| `wtlhelper` | Submodule: WTL helpers, controls, dark mode and the command palette. |

## License

MIT; see [LICENSE.txt](LICENSE.txt).
