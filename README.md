# Kernel Browser

A native Windows (C++/WTL) browser for the Linux kernel sources: syntax highlighting, Ctrl+Click (or F12) to go to the definition of a function, struct, macro, variable or field, Back/Forward history, and any version of the kernel straight from a git repository, without a checkout.

## Using it

- **File → Open Repository or Folder** (Ctrl+O): a kernel git clone (any tag can then be picked in *Version*) or a plain source folder, such as an extracted tarball. The folder's version is read from its top-level `Makefile`.
- The first time a version is opened it's indexed in the background (about 30 s for a full tree on a 16-core machine). Contents that didn't change between versions are indexed once, so the next tag takes seconds.
- **Ctrl+hover** underlines identifiers that have a definition, and `#include` paths. **Ctrl+Click** or **F12** goes there. When several definitions are plausible (other architectures, `#ifdef` variants), a menu lists them, best first.
- **Architecture** picks which `arch/` wins when a symbol is defined by several (x86 by default).
- **Alt+Left / Alt+Right** go back and forward. **Alt+L** shows the current file in the tree.
- Command line: `KernelBrowser.exe [repository-or-folder] [path/in/tree.c[:line]]`

## Building

Visual Studio 18 (toolset v145), x64.

```
git clone --recurse-submodules <this repo>
msbuild KernelBrowser.sln -p:Configuration=Release -p:Platform=x64
```

Dependencies come from vcpkg in manifest mode (`vcpkg.json`, static triplet `x64-windows-static`) through Visual Studio's MSBuild integration (`vcpkg integrate install`): Scintilla, Lexilla, tree-sitter and tree-sitter-c, SQLite, libgit2, WIL, WTL, Detours (for WTLHelper) and GoogleTest. [WTLHelper](https://github.com/zodiacon/wtlhelper) is a submodule; `Directory.Build.props` puts its project on the same manifest and triplet.

## Layout

| Project | What |
|---|---|
| `KernelIndex` | Static library, no UI: source providers (git through libgit2, plain folder), the C parser (tree-sitter plus a kernel-macro pre-pass), the SQLite symbol index, the indexer and the definition ranking. |
| `KernelIndex.Tests` | GoogleTest tests. `KernelIndex.Tests.exe --index <tree> [version] [db]` indexes a real tree and prints timings and sample lookups. |
| `KernelBrowser` | The WTL application. |
| `wtlhelper` | Submodule: WTL helpers, controls and dark mode. |

The index is kept in `%LOCALAPPDATA%\KernelBrowser\<name>-<hash>.db`, one per repository or folder. It can be deleted at any time and is rebuilt.
