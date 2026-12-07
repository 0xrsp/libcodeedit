#pragma once
// Dear ImGui code editor canvas widget (ce_ui): virtualized monospace rendering, incremental syntax
// highlighting, word wrap, bracket matching, search highlights, autocomplete popup, diagnostic squiggles &
// tooltips, optional Vim modal input/cursor, IME positioning, and overlay scrollbars.
#include "ce/complete.h"
#include "ce/highlight.h"
#include "ce/text_edit.h"
#include "ce/vim_mode.h"
#include "imgui.h"

struct CodeCanvas {
    HlCache hl;
    TextComplete comp;

    // Cached visual wrap layout (when word_wrap is enabled)
    Vec<u32> wrap_line;
    Vec<u32> wrap_start;
    Vec<u32> wrap_end;
    Vec<u32> line_first_vrow;
    u64 wrap_gen;
    u64 wrap_load_gen;
    u32 wrap_text_bytes;  // buffer size the rows were built for (byte shift when only the last edit is re-wrapped)
    u32 wrap_tab_w;
    f32 wrap_width;
    f32 wrap_font_sz;

    // Cached widest line (for horizontal scrollbar without per-frame O(N) scans)
    u32 max_line_idx;
    u32 max_line_bytes;
    u64 max_line_gen;
    u64 seen_edit_gen;
    u64 seen_load_gen;

    // Scroll & interaction state
    f32 scroll_y;
    f32 scroll_x;
    f32 last_doc_h;
    f32 last_total_h;
    f32 last_max_scroll_y;
    f32 last_line_h;
    f32 last_pad_t;
    bool active;
    bool focus_request;
    bool scroll_to_cursor;
    bool dragging_sel;
    bool copied_whole_line;
    u64 last_copied_hash;
    f64 blink_t;

    // Built-in overlay scrollbar fade & drag state
    ImGuiID sb_drag_id;
    f32 sb_drag_grab;
    f32 vsb_alpha;
    f32 hsb_alpha;
};

struct CodeCanvasTheme {
    ImFont* mono = nullptr;         // null => ImGui::GetFont()
    f32 font_size = 0.0f;           // <= 0 => ImGui::GetFontSize()
    f32 line_height_mult = 1.48f;
    f32 ui_scale = 1.0f;
    bool border = false;

    ImU32 bg = 0;
    ImU32 border_col = 0;
    ImU32 gutter_bg = 0;
    ImU32 gutter_border = 0;
    ImU32 line_num = 0;
    ImU32 line_num_cur = 0;
    ImU32 active_line_bg = 0;
    ImU32 sel_bg = 0;
    ImU32 cursor = 0;
    ImU32 cursor_text = 0;
    ImU32 bracket_bg = 0;
    ImU32 bracket_border = 0;
    ImU32 match_bg = 0;
    ImU32 cur_match_bg = 0;
    ImU32 cur_match_border = 0;
    ImU32 mark_error = 0;
    ImU32 mark_warn = 0;
    ImU32 popup_bg = 0;
    ImU32 popup_border = 0;
    ImU32 popup_sel_bg = 0;
    ImU32 popup_hl = 0;
    ImU32 popup_text = 0;
    ImU32 popup_dim = 0;
    ImU32 scrollbar = 0;
    ImU32 scrollbar_hovered = 0;
    ImU32 scrollbar_active = 0;
    ImU32 scrollbar_track = 0;
    ImU32 syntax[HL_CLASS_COUNT] = {};
};

struct CodeCanvasOpts {
    bool word_wrap = false;
    bool show_gutter = true;
    bool show_vscrollbar = true;    // off when the host draws one scrollbar for several synced panes
    bool read_only = false;
    bool blink_cursor = true;
    bool allow_completion = true;
    bool allow_auto_pairs = true;
    bool show_context_menu = true;
    bool block_input = false;       // e.g. floating overlay above the canvas has focus/hover
    bool vim_enabled = false;
    VimState* vim = nullptr;
    TextSearch* search = nullptr;
    bool show_search_matches = false;
    u32 comp_min_prefix = 2u;
};

struct CodeCanvasHooks {
    void* user = nullptr;
    void (*wake_in)(void* user, f64 seconds) = nullptr;
    void (*copy)(void* user, const char* utf8) = nullptr;
    const char* (*paste)(void* user) = nullptr;
    CompleteNamesFn names = nullptr;
    void* names_user = nullptr;
};

struct CodeCanvasEvents {
    bool edited;
    bool scroll_changed;
    bool context_menu_find;
    bool context_menu_goto;
    bool vim_action_fired;
    VimAction vim_action;
    char toast[128];
};

void code_canvas_init(CodeCanvas* cv);
void code_canvas_free(CodeCanvas* cv);
void code_canvas_reset_caches(CodeCanvas* cv);
void code_canvas_default_theme(CodeCanvasTheme* t, bool dark = true);

// Maps a 0-based logical line to its Y offset inside the document (for scroll sync with preview panes).
f32 code_canvas_y_for_line(const CodeCanvas* cv, const TextBuf* buf, u32 line);

// Formats a single-line diagnostic summary for automated UI tests (cursor, selection, completion, marks).
void code_canvas_state(const CodeCanvas* cv, const TextBuf* buf, char* out, u32 cap);

// Draws the code editor inside `w` x `h` (ImGui sizing conventions) and handles input. Returns true if `buf` changed.
bool code_canvas_draw(CodeCanvas* cv, TextBuf* buf, const char* id, f32 w, f32 h,
                      const CodeCanvasTheme* theme, const CodeCanvasOpts* opts = nullptr,
                      const CodeCanvasHooks* hooks = nullptr, CodeCanvasEvents* out = nullptr);
