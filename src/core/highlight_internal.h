#pragma once
// Language rows and line-lexing helpers shared by the highlighter files. Not for external callers.
#include "ce/highlight.h"

enum HlMode : u8 { HM_CODE, HM_MARKUP, HM_CONFIG, HM_DIFF, HM_MARKDOWN, HM_SIMPBUILD };

enum HlFlags : u32 {
    HF_HASH_COMMENT = 1 << 0,       // '#' starts a comment (at a word start)
    HF_SLASH_COMMENT = 1 << 1,      // "//" and "/* */"
    HF_DASH_COMMENT = 1 << 2,       // "--" (SQL)
    HF_PS_BLOCK = 1 << 3,           // "<# #>" (PowerShell)
    HF_PREPROC = 1 << 4,            // '#' at line start is a directive (C)
    HF_TRIPLE = 1 << 5,             // """ / ''' strings (Python)
    HF_BACKTICK = 1 << 6,           // `...` strings (JS template, Go raw), may span lines
    HF_SINGLE_QUOTE = 1 << 7,       // '...' strings
    HF_DOLLAR_VAR = 1 << 8,         // $name, ${...} (shells)
    HF_DOLLAR_IDENT = 1 << 9,       // '$' is an identifier char (JS, Java)
    HF_DASH_IDENT = 1 << 10,        // '-' inside identifiers (CSS, cmdlets)
    HF_DASH_PARAM = 1 << 11,        // -Name at a word start is a parameter / operator (PowerShell)
    HF_NOCASE = 1 << 12,            // case-insensitive keywords
    HF_AT_META = 1 << 13,           // @name is a decorator / annotation
    HF_UPPER_TYPE = 1 << 14,        // Capitalized identifiers are types
    HF_LIFETIME = 1 << 15,          // 'a lifetimes and name! macros (Rust)
    HF_VERBATIM = 1 << 16,          // @"..." strings (C#)
    HF_JSON_KEYS = 1 << 17,         // "key": is an attribute
    HF_CSS = 1 << 18,               // selectors / properties by brace depth, #hex
    HF_STR_PREFIX = 1 << 19,        // r"", b"", f"" prefixes (Python, Rust)
    HF_CPP_RAW = 1 << 20,           // R"delim(...)delim" raw strings (C++)
};

// Cross-line mode values inside HlLineState.mode.
enum HlCodeStateMode : u8 {
    HL_CS_NORMAL = 0,
    HL_CS_BLOCK_COMMENT = 1,        // /* ... */
    HL_CS_PS_COMMENT = 2,           // <# ... #>
    HL_CS_TRIPLE_DQ = 3,            // """ ... """
    HL_CS_TRIPLE_SQ = 4,            // ''' ... '''
    HL_CS_BACKTICK = 5,             // ` ... `
    HL_CS_SHELL_DQ = 6,             // multiline "..." in shells
    HL_CS_SHELL_SQ = 7,             // multiline '...' in shells
    HL_CS_RUST_RAW = 8,             // r#"..."# (aux = hash count)
    HL_CS_CPP_RAW = 9,              // R"delim(...)delim" (aux = delim len, delim_hash = FNV1a hash)
    HL_CS_PREPROC_CONT = 10,        // #directive ... \ continuation
};

enum HlMarkupStateMode : u8 {
    HL_MS_NORMAL = 0,
    HL_MS_COMMENT = 1,              // <!-- ... -->
    HL_MS_META = 2,                 // <? ... ?> or <! ... >
    HL_MS_TAG = 3,                  // inside <tag ... >
};

enum HlMdStateMode : u8 {
    HL_MD_NORMAL = 0,
    HL_MD_FENCE = 1,                // inside ``` / ~~~ fenced block
};

struct HlLangDef {
    u8 lang, mode;
    u32 flags;
    const char* display;
    const char* aliases;            // space-separated, lowercase
    const char* keywords;           // space-separated
    const char* types;
    const char* consts;
    const char* line_comment;       // e.g. "// ", "# ", "-- ", or nullptr
};

const HlLangDef* hl_lang_def(u8 lang);
bool hl_in_list(const char* list, const char* w, u32 n, bool nocase);
bool hl_push(Vec<HlSpan>* out, u32 start, u32 len, u8 cls);
u32 hl_fnv1a(const char* s, u32 n);

bool hl_code_line(const HlLangDef* def, const char* t, u32 len, HlLineState in_st, HlLineState* out_st,
                  u32 base_off, Vec<HlSpan>* out);
bool hl_markup_line(const char* t, u32 len, HlLineState in_st, HlLineState* out_st, u32 base_off, Vec<HlSpan>* out);
bool hl_config_line(const HlLangDef* def, const char* t, u32 len, u32 base_off, Vec<HlSpan>* out);
bool hl_diff_line(const char* t, u32 len, u32 base_off, Vec<HlSpan>* out);
bool hl_markdown_line(const char* t, u32 len, HlLineState in_st, HlLineState* out_st, u32 base_off, Vec<HlSpan>* out);
bool hl_simpbuild_line(const char* t, u32 len, u32 base_off, Vec<HlSpan>* out);
