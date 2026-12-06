#pragma once
// Pure file-type classification for Overseer's built-in pop-out text/markdown editor (no Win32).
#include "zc/types.h"

enum EditorMdMode : u8 {
    ED_MD_RAW = 0,
    ED_MD_PREVIEW = 1,
    ED_MD_SPLIT = 2,
};

// True for plain-text, markdown, data (json/xml/yaml/toml/csv/ini) and source code files that open in the
// built-in editor. Binary / office / media / archive / executable files return false and use the external handler.
bool editor_supports_file(const char* path);
// True for markdown files (.md, .markdown, .mdown, .mkd, .mdx).
bool editor_is_markdown(const char* path);
// Maps path extension or well-known filename to HlLang (text/highlight.h).
u8 editor_lang_for_path(const char* path);
// Human-readable language name for the status bar ("Markdown", "JSON", "XML", "C++", "Plain Text", ...).
const char* editor_lang_label(const char* path, u8 hl_lang);
// Line comment prefix for Ctrl+/ ("// ", "# ", "-- ", "; ", or nullptr if unsupported).
const char* editor_line_comment(u8 hl_lang);
// Default indent width in spaces for a file type.
u32 editor_indent_width(u8 hl_lang, bool is_md);
// True when sampled file bytes look binary (e.g. NUL bytes or high ratio of non-text control bytes).
bool editor_looks_binary(const char* data, u32 len);
// Extracts an optional 1-based line number from a markdown link target such as "foo.md#L42", "foo.md#L10-L20",
// "foo.cpp:42", or "foo.cpp:42:7". Returns 0 if no line number is present.
u32 editor_extract_link_line(const char* url, u32 len);
