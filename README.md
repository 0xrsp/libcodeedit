# libcodeedit

Shared C-style C++ code editor core and Dear ImGui canvas for native Windows apps built with `clang-cl` and `simpbuild`.

## Targets

- **`ce_core`** (pure, no `<windows.h>` / ImGui):
  - `ce/highlight.h` — table-driven 19-language syntax highlighter + incremental per-line state cache
  - `ce/text_edit.h` — UTF-8 `TextBuf`, undo/redo coalescing & groups, `TextSearch`, `TextMark` diagnostics, language-aware auto-indent, auto-close pairs, bracket matching
  - `ce/complete.h` — multi-language autocomplete engine (buffer locals, language keywords/types/constants, host symbol callback, prefix + acronym ranking)
  - `ce/vim_mode.h` — modal Vim keybinding state machine
  - `ce/editor_files.h` — extension/filename language classification and binary sniffing
- **`ce_ui`** (Dear ImGui widget, `ce_core` + `zc_ui` + host `imgui`):
  - `ce/code_canvas.h` — virtualized monospace canvas, word wrap, completion popup, diagnostic squiggles/tooltips, IME positioning, overlay scrollbars

## Build and test

```sh
simpbuild build -c release
build\sb-release\codeedit-tests.exe
build\sb-release\ce-example-editor.exe --shot editor.png --after 400 --exit-after 800
```
