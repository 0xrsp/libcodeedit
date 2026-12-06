#pragma once
// Table-driven syntax highlighter (pure, no Win32/ImGui): one row per language plus line-based modes for
// diff, markdown, config files, and markup. Supports both whole-buffer tokenization (hl_tokenize) and
// incremental per-line state caching (HlCache) for large editors.
#include "zc/vec.h"

enum HlClass : u8 {
    HL_TEXT,
    HL_KEYWORD,
    HL_TYPE,
    HL_STRING,
    HL_COMMENT,
    HL_NUMBER,          // numbers and constants (true, null, ...)
    HL_PUNCT,
    HL_FUNCTION,        // identifier followed by '(' / cmdlets / macros
    HL_PREPROC,         // #include, decorators, annotations, attributes
    HL_TAG,             // markup tags, CSS selectors
    HL_ATTR,            // markup attributes, JSON / config keys, CSS properties, -Parameters
    HL_VARIABLE,        // $var
    HL_ADDED,           // diff +
    HL_REMOVED,         // diff -
    HL_META,            // diff headers, fences, front matter
    HL_HEADING,         // markdown headings, diff hunk headers, ini sections
    HL_CLASS_COUNT
};

enum HlLang : u8 {
    HL_NONE, HL_C, HL_PYTHON, HL_JS, HL_TS, HL_JSON, HL_BASH, HL_POWERSHELL, HL_RUST, HL_GO, HL_JAVA, HL_CSHARP,
    HL_HTML, HL_CSS, HL_YAML, HL_TOML, HL_INI, HL_DIFF, HL_SQL, HL_MARKDOWN, HL_SIMPBUILD, HL_LANG_COUNT
};

struct HlSpan {
    u32 start, len;
    u8 cls;             // HlClass
};

// Cross-line lexer state carried from the end of one line to the start of the next.
struct HlLineState {
    u8 mode;            // 0 = normal, 1..N mode-specific multiline state
    u8 aux;             // quote char, fence char, raw-string delim len / rust hash count
    u16 depth;          // CSS brace depth or markup tag depth
    u32 delim_hash;     // C++ raw string delimiter hash
};

inline bool hl_state_eq(HlLineState a, HlLineState b) {
    return a.mode == b.mode && a.aux == b.aux && a.depth == b.depth && a.delim_hash == b.delim_hash;
}

// Incremental syntax cache for large text buffers: tracks per-line entry states lazily up to the visible
// window and tokenizes only the visible line range.
struct HlCache {
    Vec<HlLineState> line_states;   // entry state of each line up to states_valid
    Vec<HlSpan> vis_spans;          // spans covering [vis_first, vis_last) with buffer-relative offsets
    Vec<u32> vis_line_first;        // index in vis_spans for each line in [vis_first, vis_last)
    u64 edit_gen;
    u8 lang;
    u32 states_valid;               // number of lines whose entry state is valid (line_states[0..states_valid))
    u32 dirty_from;                 // lowest line index modified since last state sync (UINT32_MAX = clean)
    u32 vis_first, vis_last;        // cached visible line range [vis_first, vis_last)
    u64 vis_gen;
};

// Fence info / file extension ("cpp", "c++", "py", "tsx", "ps1", "sh", "yml", ...) -> HlLang; HL_NONE if unknown.
u8 hl_lang_from_name(const char* name, u32 len);
const char* hl_lang_name(u8 lang);          // display name ("C++", "Python", ...); "" for HL_NONE
const char* hl_lang_keywords(u8 lang);      // space-separated keywords, or ""
const char* hl_lang_types(u8 lang);         // space-separated built-in types, or ""
const char* hl_lang_consts(u8 lang);        // space-separated constants, or ""
const char* hl_lang_line_comment(u8 lang);  // "// ", "# ", "-- ", "; ", or nullptr
bool hl_lang_nocase(u8 lang);
bool hl_lang_is_ident_char(u8 lang, char c);

// Appends the spans of text[0..len) to out. HL_NONE adds nothing. False when memory ran out.
bool hl_tokenize(u8 lang, const char* text, u32 len, Vec<HlSpan>* out);

// Tokenizes a single line [0..line_len) (without '\n') given `in_state`, producing `*out_state` and appending
// spans shifted by `base_offset` into `out` (if non-null).
bool hl_lex_line(u8 lang, const char* line, u32 line_len, HlLineState in_state, HlLineState* out_state,
                 u32 base_offset, Vec<HlSpan>* out);

// Incremental cache lifecycle & updates.
void hl_cache_free(HlCache* c);
void hl_cache_reset(HlCache* c);
// Notifies the cache that lines starting at `from_line` changed (`removed_lines` replaced by `added_lines`).
void hl_cache_invalidate(HlCache* c, u32 from_line, u32 removed_lines, u32 added_lines);
// Ensures `vis_spans` and `vis_line_first` are up to date for lines [vis_first, vis_last).
bool hl_cache_prepare(HlCache* c, u8 lang, const char* text, u32 text_len, const u32* line_starts,
                      u32 line_count, u64 edit_gen, u32 vis_first, u32 vis_last);
