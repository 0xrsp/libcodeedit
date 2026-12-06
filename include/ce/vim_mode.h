#pragma once
// Pure Vim modal keybinding state machine operating on TextBuf (no Win32, no ImGui).
#include "ce/text_edit.h"

enum VimMode : u8 {
    VIM_NORMAL = 0,
    VIM_INSERT = 1,
    VIM_VISUAL = 2,
    VIM_VISUAL_LINE = 3,
    VIM_COMMAND = 4,
    VIM_SEARCH = 5,
};

// Pure key enum (maps cleanly from ImGuiKey in editor_view.cpp and direct test calls in tests/).
enum VimKey : u16 {
    VKEY_NONE = 0,
    VKEY_ESC,
    VKEY_ENTER,
    VKEY_BACKSPACE,
    VKEY_DELETE,
    VKEY_TAB,
    VKEY_LEFT,
    VKEY_RIGHT,
    VKEY_UP,
    VKEY_DOWN,
    VKEY_HOME,
    VKEY_END,
    VKEY_PAGEUP,
    VKEY_PAGEDOWN,
};

enum VimActionKind : u8 {
    VIM_ACT_NONE = 0,
    VIM_ACT_SAVE,           // :w
    VIM_ACT_CLOSE,          // :q
    VIM_ACT_FORCE_CLOSE,    // :q!
    VIM_ACT_SAVE_CLOSE,     // :wq / :x
    VIM_ACT_CLIP_YANK,      // yank/delete wrote to yank_reg; host may copy yank_reg to OS clipboard
    VIM_ACT_SET_WRAP,       // :set wrap / :set nowrap (flag = enabled)
};

struct VimAction {
    u8 kind;                // VimActionKind
    bool flag;
    char msg[128];
};

struct VimState {
    u8 mode;                // VimMode
    u32 count;              // numeric prefix (0 = none)
    char pending_op;        // 0, 'd', 'c', 'y', '>', '<'
    char pending_prefix;    // 0, 'g', 'r', 'f', 'F', 't', 'T', 'i', 'a'
    u32 visual_anchor;      // byte offset where visual / visual-line started
    char last_find_op;      // 'f', 'F', 't', 'T' for ; and ,
    char last_find_ch;
    Vec<char> yank_reg;     // unnamed register
    bool yank_linewise;
    char cmd_buf[256];      // ':' command or '/' '?' search input
    u32 cmd_len;
    bool search_backward;
    char last_search[256];
    bool last_search_backward;
    char status_msg[128];
    char pending_display[32];
    bool in_insert_group;

    // Dot-repeat ('.') recording: packed key events (key | (codepoint << 16) in two u32s or struct)
    Vec<u64> cur_rec;
    Vec<u64> last_rec;
    bool recording;
    bool replaying;
};

void vim_init(VimState* v);
void vim_free(VimState* v);
void vim_reset(VimState* v);
const char* vim_mode_name(u8 mode);

// Syncs TextBuf's selection (anchor/cursor) to match Visual / Visual-Line mode for rendering.
void vim_sync_selection(const VimState* v, TextBuf* b);

// Handles a single key or typed character. Pass key != VKEY_NONE for special keys, or key == VKEY_NONE with
// codepoint > 0 for printable UTF-8/ASCII characters (or Ctrl+<letter> with codepoint = lowercase letter + ctrl=true).
// Returns true if the input was consumed by Vim.
bool vim_handle_input(VimState* v, TextBuf* b, u16 key, u32 codepoint, bool ctrl, bool shift, bool alt,
                      u32 page_lines, const char* sys_clipboard, VimAction* out);
