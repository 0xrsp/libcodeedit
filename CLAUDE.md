# libcodeedit

Shared C-style C++ code editor library for the Win32 / Dear ImGui apps (`K:\source\multi-acc-ade`,
`K:\source\peregrine-decomp`, and future ones). Uses `libzcomms` (`third_party/libzcomms`).

## Git

- All work happens on `dev`; never commit to `main` unless the user asks.
- Do NOT add yourself as co-author: no `Co-Authored-By` trailer, no "Generated with Claude" lines.
- Commit messages: short one-line subject.

## Layout

- `include/ce/<name>.h` — public headers (`#include "ce/<name>.h"`). Header types are unique library-wide.
- `src/core/*.cpp` — `ce_core` static library (pure: no `<windows.h>`, no `imgui.h`).
- `src/ui/*.cpp` — `ce_ui` static library (Dear ImGui code editor canvas + completion popup).
- `tests/*.cpp` — `codeedit-tests.exe` using `zc/test.h`.
- `examples/*.cpp` — `ce-example-editor.exe` smoke app (`--shot` / `--exit-after`).

## Code style

- C-style C++ matching `libzcomms` / `multi-acc-ade` / `peregrine-decomp`: plain structs + free functions,
  `Vec<T>`, fixed arrays, fixed-width types from `zc/types.h`.
- No exceptions (`/EHs-c-`), RTTI (`/GR-`), iostreams, smart pointers, or STL containers.
- UTF-8 `char` everywhere inside; bounds-checked fixed buffers; untrusted text degrades cleanly.
- Keep both debug and release builds warning-free at `/W4`.
