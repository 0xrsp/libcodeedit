#pragma once
// Pure UTF-8 text buffer, selection, undo/redo, VS Code-style editing operations, language-aware auto-indent,
// auto-closing pairs, diagnostic marks, and search/replace (no Win32, no ImGui).
#include "zc/vec.h"

constexpr u32 TEXT_BUF_MAX_BYTES = 16u * 1024u * 1024u;

enum TextCoalesce : u8 {
    TEXT_COAL_NONE = 0,     // never coalesces with previous undo op
    TEXT_COAL_INSERT = 1,   // sequential character typing
    TEXT_COAL_DELETE = 2,   // sequential backspace / delete
};

struct TextUndoOp {
    u32 pos;                // byte offset where replacement happened
    u32 del_off, del_len;   // slice in undo_bytes of removed text
    u32 ins_off, ins_len;   // slice in undo_bytes of inserted text
    u32 cur_before, anc_before;
    u32 cur_after, anc_after;
    u32 group_id;
    u64 state_before, state_after;
    u8 coalesce;            // TextCoalesce
};

enum TextMarkSev : u8 {
    TEXT_MARK_ERROR = 0,
    TEXT_MARK_WARNING = 1,
};

struct TextMark {
    u32 line;               // 0-based
    u32 col;                // 0-based byte column; UINT32_MAX = whole line
    u32 msg, msg_len;       // slice in TextBuf.mark_text
    u8 sev;                 // TextMarkSev
};

struct TextBuf {
    Vec<char> text;         // UTF-8 normalized to '\n'; always NUL-terminated at text.data[text.count]
    Vec<u32> lines;         // byte offsets of each line start; lines.count >= 1, lines.data[0] == 0
    u32 cursor;             // byte offset in [0, text.count]
    u32 anchor;             // byte offset in [0, text.count]; anchor == cursor => no selection
    u32 desired_col;        // preferred UTF-8 char column for vertical movement (UINT32_MAX = unset)
    u32 tab_width;          // spaces per indent level (default 4)
    u8 hl_lang;             // HlLang (0 = HL_NONE; enables language-aware auto-indent)
    bool use_tabs;          // indent with '\t' (auto-detected on load, overridable)
    bool auto_close_pairs;  // auto-close (), [], {}, "", '' and wrap selection on type_char
    bool crlf;              // original file used CRLF; preserved on serialize
    bool has_bom;           // original file had UTF-8 BOM; preserved on serialize
    u64 edit_gen;           // bumped on every mutation to text
    u64 load_gen;           // bumped on text_buf_load
    u64 cur_state_id;       // state id of current buffer content (tracks undo back to saved state)
    u64 saved_state_id;     // state id when loaded or last saved
    u64 next_state_id;
    f64 last_edit_time_s;   // optional timestamp (seconds) for time-bounded undo coalescing

    // Last mutation line span (for incremental cache invalidation)
    u32 last_edit_line;
    u32 last_edit_del_lines;
    u32 last_edit_ins_lines;

    // Undo / redo history
    Vec<TextUndoOp> undo;
    Vec<char> undo_bytes;
    u32 undo_pos;           // number of applied ops in undo[0..undo_pos)
    u32 group_depth;
    u32 cur_group_id;
    u32 next_group_id;
    bool coalesce_broken;

    // Diagnostic marks (errors / warnings)
    Vec<TextMark> marks;
    Vec<char> mark_text;
};

struct TextMatch {
    u32 start;
    u32 len;
};

struct TextSearch {
    Vec<TextMatch> matches;
    i32 current;            // index into matches, -1 if none
    char query[256];
    bool case_sensitive;
    bool whole_word;
    u64 buf_gen;            // edit_gen this match list was built for
};

// Lifecycle
void text_buf_init(TextBuf* b, u32 tab_width = 4, u8 hl_lang = 0);
void text_buf_free(TextBuf* b);
// Loads raw file bytes (handles UTF-8 BOM, CRLF / CR -> LF normalization, detects use_tabs, resets undo/marks/dirty).
bool text_buf_load(TextBuf* b, const char* raw, u32 len);
// Serializes buffer back to raw bytes (restores BOM and CRLF if recorded).
bool text_buf_serialize(const TextBuf* b, Vec<char>* out);
void text_buf_mark_saved(TextBuf* b);
bool text_buf_dirty(const TextBuf* b);
const char* text_buf_cstr(const TextBuf* b);

// Diagnostic marks
void text_buf_clear_marks(TextBuf* b);
bool text_buf_add_mark(TextBuf* b, u32 line, u32 col, u8 sev, const char* msg, u32 msg_len);

// Line & position queries
u32 text_buf_line_count(const TextBuf* b);
u32 text_buf_line_start(const TextBuf* b, u32 line);
u32 text_buf_line_end(const TextBuf* b, u32 line);          // excludes '\n'
u32 text_buf_line_end_incl_nl(const TextBuf* b, u32 line);  // includes '\n' if present
u32 text_buf_line_of(const TextBuf* b, u32 offset);
void text_buf_pos_of(const TextBuf* b, u32 offset, u32* out_line, u32* out_col);   // 0-based line & UTF-8 char col
u32 text_buf_offset_of(const TextBuf* b, u32 line, u32 col);                       // clamps to valid UTF-8 boundary
u32 text_buf_first_nonblank(const TextBuf* b, u32 line);
bool text_buf_sel_range(const TextBuf* b, u32* a, u32* z);                         // true if selection non-empty
bool text_buf_find_matching_bracket(const TextBuf* b, u32 offset, u32* out_match);

// UTF-8 & word helpers
u32 text_utf8_prev(const char* s, u32 len, u32 off);
u32 text_utf8_next(const char* s, u32 len, u32 off);
u32 text_word_left(const TextBuf* b, u32 off);
u32 text_word_right(const TextBuf* b, u32 off);
void text_word_bounds(const TextBuf* b, u32 off, u32* out_a, u32* out_b);

// Low-level undo-recorded editing
bool text_buf_replace(TextBuf* b, u32 start, u32 end, const char* ins, u32 ins_len, u8 coalesce = TEXT_COAL_NONE,
                      f64 now_s = 0.0);
void text_buf_begin_group(TextBuf* b);
void text_buf_end_group(TextBuf* b);
void text_buf_break_coalesce(TextBuf* b);
bool text_buf_undo(TextBuf* b);
bool text_buf_redo(TextBuf* b);

// Navigation & selection
void text_buf_set_cursor(TextBuf* b, u32 offset, bool extend_sel);
void text_buf_goto_line(TextBuf* b, u32 one_based_line);
void text_buf_move_left(TextBuf* b, bool extend_sel);
void text_buf_move_right(TextBuf* b, bool extend_sel);
void text_buf_move_up(TextBuf* b, bool extend_sel);
void text_buf_move_down(TextBuf* b, bool extend_sel);
void text_buf_move_word_left(TextBuf* b, bool extend_sel);
void text_buf_move_word_right(TextBuf* b, bool extend_sel);
void text_buf_move_home(TextBuf* b, bool extend_sel);       // VS Code smart home (first non-blank <-> col 0)
void text_buf_move_end(TextBuf* b, bool extend_sel);
void text_buf_move_doc_start(TextBuf* b, bool extend_sel);
void text_buf_move_doc_end(TextBuf* b, bool extend_sel);
void text_buf_move_page(TextBuf* b, i32 delta_lines, bool extend_sel);
void text_buf_select_all(TextBuf* b);
void text_buf_select_word(TextBuf* b, u32 offset);
void text_buf_select_line(TextBuf* b, u32 line);

// VS Code-style editing commands
bool text_buf_insert_text(TextBuf* b, const char* s, u32 len, u8 coalesce = TEXT_COAL_INSERT, f64 now_s = 0.0);
// Like text_buf_insert_text, plus auto-close brackets/quotes, selection wrapping, and closer step-over
// when `b->auto_close_pairs` is enabled.
bool text_buf_type_char(TextBuf* b, const char* s, u32 len, f64 now_s = 0.0);
bool text_buf_insert_newline(TextBuf* b);                   // smart language-aware auto-indent + bracket pair split
bool text_buf_backspace(TextBuf* b, f64 now_s = 0.0);       // pair-delete + leading-space tab-stop dedent
bool text_buf_delete(TextBuf* b, f64 now_s = 0.0);
bool text_buf_delete_word_left(TextBuf* b);
bool text_buf_delete_word_right(TextBuf* b);
bool text_buf_indent(TextBuf* b, bool dedent);              // Tab / Shift+Tab
bool text_buf_move_lines(TextBuf* b, i32 dir);              // Alt+Up (-1) / Alt+Down (+1)
bool text_buf_delete_lines(TextBuf* b);                     // Ctrl+Shift+K
bool text_buf_insert_line_below(TextBuf* b);                // Ctrl+Enter
bool text_buf_insert_line_above(TextBuf* b);                // Ctrl+Shift+Enter
bool text_buf_toggle_comment(TextBuf* b, const char* prefix); // Ctrl+/

// Clipboard helpers (VS Code behavior: no selection => whole current line)
bool text_buf_copy_text(const TextBuf* b, Vec<char>* out, bool* out_whole_line);
bool text_buf_cut_text(TextBuf* b, Vec<char>* out, bool* out_whole_line);
bool text_buf_paste_text(TextBuf* b, const char* s, u32 len, bool whole_line = false);

// Search & replace
void text_search_free(TextSearch* s);
void text_search_run(TextSearch* s, const TextBuf* b, const char* query, bool case_sensitive, bool whole_word);
bool text_search_step(TextSearch* s, TextBuf* b, bool forward);
bool text_search_replace_one(TextSearch* s, TextBuf* b, const char* repl, u32 repl_len);
u32 text_search_replace_all(TextSearch* s, TextBuf* b, const char* repl, u32 repl_len);
