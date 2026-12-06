// Pure Vim modal keybinding engine operating on TextBuf (no Win32, no ImGui, no STL).
#include "ce/vim_mode.h"
#include <stdio.h>
#include <string.h>

namespace {

constexpr u32 VIM_MAX_COUNT = 99999u;
constexpr u32 VIM_EOL_COL   = 0x7FFFFFFFu;
constexpr u32 VIM_MAX_REC   = 4096u;

enum MotionType : u8 {
    MOT_EXCLUSIVE = 0,
    MOT_INCLUSIVE = 1,
    MOT_LINEWISE  = 2,
};

struct MotionResult {
    bool ok;
    u32 target;
    u8 type;
    bool keep_col;
    bool set_eol;
};

static inline u32 min_u32(u32 a, u32 b) { return a < b ? a : b; }
static inline u32 max_u32(u32 a, u32 b) { return a > b ? a : b; }

static u32 encode_utf8(u32 cp, char out[4]) {
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp >= 0xD800u && cp <= 0xDFFFu) return 0;
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    if (cp <= 0x10FFFFu) {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        return 4;
    }
    return 0;
}

static inline bool is_hws(char c) { return c == ' ' || c == '\t'; }
static inline bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static inline bool is_word_char(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80u;
}

static inline u8 word_class(u8 c, bool big_word) {
    if (is_ws((char)c)) return 0;
    if (big_word) return 1;
    return is_word_char(c) ? 1 : 2;
}

static inline bool is_bracket_char(char c) {
    return c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}';
}

static inline u32 eff_count(const VimState* v) {
    return v->count > 0 ? v->count : 1u;
}

static inline u32 buf_tab_width(const TextBuf* b) {
    return (b->tab_width >= 1u && b->tab_width <= 16u) ? b->tab_width : 4u;
}

static bool is_blank_line(const TextBuf* b, u32 line) {
    return text_buf_first_nonblank(b, line) == text_buf_line_end(b, line);
}

// Normal/Visual invariant: cursor never rests on '\n' or EOF on a non-empty line.
static u32 clamp_normal_offset(const TextBuf* b, u32 off) {
    if (off > b->text.count) off = b->text.count;
    const u32 line = text_buf_line_of(b, off);
    const u32 ls = text_buf_line_start(b, line);
    const u32 le = text_buf_line_end(b, line);
    if (le == ls) return ls;
    if (off >= le) return text_utf8_prev(b->text.data, b->text.count, le);
    return off;
}

static void clamp_normal_cursor(TextBuf* b) {
    b->cursor = clamp_normal_offset(b, b->cursor);
}

static void set_yank(VimState* v, const char* data, u32 len, bool linewise, VimAction* out) {
    v->yank_reg.count = 0;
    const u32 extra = (linewise && (len == 0 || data[len - 1] != '\n')) ? 1u : 0u;
    if (vec_reserve(&v->yank_reg, len + extra + 1u)) {
        if (len > 0) vec_append(&v->yank_reg, data, len);
        if (extra) vec_push(&v->yank_reg, '\n');
        v->yank_reg.data[v->yank_reg.count] = '\0';
    }
    v->yank_linewise = linewise;
    if (out) out->kind = VIM_ACT_CLIP_YANK;
}

static void update_pending_display(VimState* v) {
    char* p = v->pending_display;
    const u32 cap = (u32)sizeof(v->pending_display);
    u32 n = 0;
    if (v->mode == VIM_NORMAL || v->mode == VIM_VISUAL || v->mode == VIM_VISUAL_LINE) {
        if (v->count > 0) {
            const int w = snprintf(p + n, cap - n, "%u", v->count);
            if (w > 0) n += min_u32((u32)w, cap - 1u - n);
        }
        if (v->pending_op && n + 1u < cap) p[n++] = v->pending_op;
        if (v->pending_prefix && n + 1u < cap) p[n++] = v->pending_prefix;
    }
    p[n] = '\0';
}

static void clear_pending(VimState* v) {
    v->count = 0;
    v->pending_op = 0;
    v->pending_prefix = 0;
}

// --- Dot-repeat recording ---

static u64 pack_key(u16 key, u32 cp, bool ctrl, bool shift, bool alt) {
    return (u64)key | ((u64)cp << 16)
         | ((u64)(ctrl ? 1u : 0u) << 48)
         | ((u64)(shift ? 1u : 0u) << 49)
         | ((u64)(alt ? 1u : 0u) << 50);
}

static void unpack_key(u64 ev, u16* key, u32* cp, bool* ctrl, bool* shift, bool* alt) {
    *key = (u16)(ev & 0xFFFFu);
    *cp = (u32)((ev >> 16) & 0xFFFFFFFFu);
    *ctrl = ((ev >> 48) & 1u) != 0;
    *shift = ((ev >> 49) & 1u) != 0;
    *alt = ((ev >> 50) & 1u) != 0;
}

static void rec_start(VimState* v) {
    if (v->replaying) return;
    v->cur_rec.count = 0;
    v->recording = true;
}

static void rec_push(VimState* v, u16 key, u32 cp, bool ctrl, bool shift, bool alt) {
    if (v->replaying || !v->recording) return;
    if (v->cur_rec.count < VIM_MAX_REC) vec_push(&v->cur_rec, pack_key(key, cp, ctrl, shift, alt));
}

static void rec_commit(VimState* v) {
    if (v->replaying || !v->recording) return;
    v->last_rec.count = 0;
    if (v->cur_rec.count > 0) vec_append(&v->last_rec, v->cur_rec.data, v->cur_rec.count);
    v->cur_rec.count = 0;
    v->recording = false;
}

static void rec_abort(VimState* v) {
    if (v->replaying) return;
    v->cur_rec.count = 0;
    v->recording = false;
}

// --- Word & paragraph motions ---

static u32 move_word_forward(const TextBuf* b, u32 pos, u32 count, bool big_word, bool for_op) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (len == 0 || !s) return 0;

    for (u32 iter = 0; iter < count; ++iter) {
        if (pos >= len) break;
        const bool last_op_step = for_op && (iter + 1u == count);
        const u32 start_line_end = text_buf_line_end(b, text_buf_line_of(b, pos));

        if (s[pos] == '\n') {
            ++pos;
            while (pos < len && is_hws(s[pos])) ++pos;
        } else if (is_hws(s[pos])) {
            while (pos < len && is_hws(s[pos])) ++pos;
            if (pos < len && s[pos] == '\n') {
                if (last_op_step) break;
                ++pos;
                while (pos < len && is_hws(s[pos])) ++pos;
            }
        } else {
            const u8 cls = word_class((u8)s[pos], big_word);
            while (pos < len && s[pos] != '\n' && word_class((u8)s[pos], big_word) == cls) {
                pos = text_utf8_next(s, len, pos);
            }
            while (pos < len && is_hws(s[pos])) ++pos;
            if (pos < len && s[pos] == '\n') {
                if (last_op_step) {
                    pos = start_line_end;
                    break;
                }
                ++pos;
                while (pos < len && is_hws(s[pos])) ++pos;
            }
        }
    }
    return for_op ? min_u32(pos, len) : clamp_normal_offset(b, pos);
}

static u32 move_word_end(const TextBuf* b, u32 pos, u32 count, bool big_word) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (len == 0 || !s) return 0;

    for (u32 iter = 0; iter < count; ++iter) {
        u32 p = text_utf8_next(s, len, pos);
        if (p >= len) {
            pos = clamp_normal_offset(b, len);
            break;
        }
        while (p < len && is_ws(s[p])) ++p;
        if (p >= len) {
            pos = clamp_normal_offset(b, len);
            break;
        }
        const u8 cls = word_class((u8)s[p], big_word);
        for (;;) {
            const u32 n = text_utf8_next(s, len, p);
            if (n < len && word_class((u8)s[n], big_word) == cls) {
                p = n;
            } else {
                break;
            }
        }
        pos = p;
    }
    return clamp_normal_offset(b, pos);
}

static u32 move_word_backward(const TextBuf* b, u32 pos, u32 count, bool big_word) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (len == 0 || !s) return 0;

    for (u32 iter = 0; iter < count; ++iter) {
        if (pos == 0) break;
        u32 p = text_utf8_prev(s, len, pos);
        bool hit_empty_line = false;
        while (is_ws(s[p])) {
            if (s[p] == '\n' && (p == 0 || s[p - 1] == '\n')) {
                hit_empty_line = true;
                break;
            }
            if (p == 0) break;
            p = text_utf8_prev(s, len, p);
        }
        if (hit_empty_line || (p == 0 && is_ws(s[0]))) {
            pos = p;
            continue;
        }
        const u8 cls = word_class((u8)s[p], big_word);
        while (p > 0) {
            const u32 prev = text_utf8_prev(s, len, p);
            if (word_class((u8)s[prev], big_word) == cls) {
                p = prev;
            } else {
                break;
            }
        }
        pos = p;
    }
    return pos;
}

static u32 move_paragraph(const TextBuf* b, u32 cur, u32 count, bool forward, bool for_op) {
    const u32 nlines = text_buf_line_count(b);
    u32 line = text_buf_line_of(b, cur);

    for (u32 iter = 0; iter < count; ++iter) {
        if (forward) {
            if (line + 1u >= nlines) {
                return for_op ? b->text.count : clamp_normal_offset(b, text_buf_line_end(b, nlines - 1u));
            }
            while (line < nlines && is_blank_line(b, line)) ++line;
            while (line < nlines && !is_blank_line(b, line)) ++line;
            if (line >= nlines) {
                return for_op ? b->text.count : clamp_normal_offset(b, text_buf_line_end(b, nlines - 1u));
            }
        } else {
            if (line == 0) return 0;
            if (is_blank_line(b, line)) {
                while (line > 0 && is_blank_line(b, line)) --line;
            }
            while (line > 0 && !is_blank_line(b, line)) --line;
        }
    }
    return text_buf_line_start(b, line);
}

static bool find_char_on_line(const TextBuf* b, u32 cur, char op, char target_ch, u32 count, bool repeating,
                              u32* out_pos) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (len == 0 || !s) return false;

    const u32 line = text_buf_line_of(b, cur);
    const u32 ls = text_buf_line_start(b, line);
    const u32 le = text_buf_line_end(b, line);
    const bool forward = (op == 'f' || op == 't');
    const bool till = (op == 't' || op == 'T');

    u32 p = cur;
    if (forward) {
        if (p >= le) return false;
        p = text_utf8_next(s, len, p);
        // When repeating t<c> with ';', skip past an immediately adjacent match.
        if (repeating && till && p < le && s[p] == target_ch) {
            p = text_utf8_next(s, len, p);
        }
        u32 found = 0;
        u32 match = 0;
        while (p < le) {
            if (s[p] == target_ch) {
                match = p;
                if (++found == count) {
                    *out_pos = till ? text_utf8_prev(s, len, match) : match;
                    return true;
                }
            }
            p = text_utf8_next(s, len, p);
        }
    } else {
        if (p <= ls) return false;
        p = text_utf8_prev(s, len, p);
        if (repeating && till && p > ls && s[p] == target_ch) {
            p = text_utf8_prev(s, len, p);
        }
        u32 found = 0;
        for (;;) {
            if (s[p] == target_ch) {
                if (++found == count) {
                    *out_pos = till ? text_utf8_next(s, len, p) : p;
                    return true;
                }
            }
            if (p <= ls) break;
            p = text_utf8_prev(s, len, p);
        }
    }
    return false;
}

static bool find_matching_bracket_vim(const TextBuf* b, u32 cur, u32* out_match) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (len == 0 || !s) return false;

    const u32 line = text_buf_line_of(b, cur);
    const u32 le = text_buf_line_end(b, line);
    u32 p = cur;
    if (p < le && !is_bracket_char(s[p])) {
        while (p < le && !is_bracket_char(s[p])) p = text_utf8_next(s, len, p);
    }
    if (p >= le || !is_bracket_char(s[p])) return false;
    return text_buf_find_matching_bracket(b, p, out_match);
}

// --- Text objects ---

static bool find_text_object_word(const TextBuf* b, u32 cur, bool around, u32* out_a, u32* out_z) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (len == 0 || !s) return false;

    const u32 line = text_buf_line_of(b, cur);
    const u32 ls = text_buf_line_start(b, line);
    const u32 le = text_buf_line_end(b, line);
    if (ls == le) return false;
    if (cur >= le) cur = text_utf8_prev(s, len, le);

    const u8 cls = word_class((u8)s[cur], false);
    u32 a = cur;
    u32 z = text_utf8_next(s, len, cur);
    while (a > ls) {
        const u32 prev = text_utf8_prev(s, len, a);
        if (word_class((u8)s[prev], false) == cls) a = prev;
        else break;
    }
    while (z < le && word_class((u8)s[z], false) == cls) {
        z = text_utf8_next(s, len, z);
    }

    if (around) {
        if (cls == 0) {
            if (z < le) {
                const u8 ncls = word_class((u8)s[z], false);
                while (z < le && word_class((u8)s[z], false) == ncls) z = text_utf8_next(s, len, z);
            } else if (a > ls) {
                const u8 pcls = word_class((u8)s[text_utf8_prev(s, len, a)], false);
                while (a > ls) {
                    const u32 prev = text_utf8_prev(s, len, a);
                    if (word_class((u8)s[prev], false) == pcls) a = prev;
                    else break;
                }
            }
        } else {
            if (z < le && is_hws(s[z])) {
                while (z < le && is_hws(s[z])) ++z;
            } else if (a > ls && is_hws(s[a - 1u])) {
                while (a > ls && is_hws(s[a - 1u])) --a;
            }
        }
    }
    *out_a = a;
    *out_z = z;
    return true;
}

static bool is_escaped_quote(const char* s, u32 ls, u32 pos, char q) {
    if (q == '`') return false;
    u32 bs = 0;
    u32 p = pos;
    while (p > ls && s[p - 1u] == '\\') {
        ++bs;
        --p;
    }
    return (bs & 1u) != 0;
}

static bool find_text_object_quote(const TextBuf* b, u32 cur, char q, bool around, u32* out_a, u32* out_z) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (len == 0 || !s) return false;

    const u32 line = text_buf_line_of(b, cur);
    const u32 ls = text_buf_line_start(b, line);
    const u32 le = text_buf_line_end(b, line);

    u32 qpos[128];
    u32 qcnt = 0;
    for (u32 p = ls; p < le && qcnt < ARRAY_COUNT(qpos); ++p) {
        if (s[p] == q && !is_escaped_quote(s, ls, p, q)) qpos[qcnt++] = p;
    }
    if (qcnt < 2u) return false;

    u32 open_p = 0, close_p = 0;
    bool found = false;
    // Prefer pair containing cursor.
    for (u32 i = 0; i + 1u < qcnt; i += 2u) {
        if (cur >= qpos[i] && cur <= qpos[i + 1u]) {
            open_p = qpos[i];
            close_p = qpos[i + 1u];
            found = true;
            break;
        }
    }
    // Otherwise pick the first pair after cursor on the same line.
    if (!found) {
        for (u32 i = 0; i + 1u < qcnt; i += 2u) {
            if (qpos[i] > cur) {
                open_p = qpos[i];
                close_p = qpos[i + 1u];
                found = true;
                break;
            }
        }
    }
    if (!found) return false;

    *out_a = around ? open_p : (open_p + 1u);
    *out_z = around ? (close_p + 1u) : close_p;
    return true;
}

static bool find_text_object_delim(const TextBuf* b, u32 cur, char open_ch, char close_ch, bool around, u32 count,
                                   u32* out_a, u32* out_z) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (len == 0 || !s) return false;

    u32 open_pos = 0;
    u32 close_pos = 0;
    bool have_pair = false;

    for (u32 level = 0; level < count; ++level) {
        bool found_open = false;
        u32 search_start = 0;

        if (!have_pair) {
            if (cur < len && s[cur] == open_ch) {
                open_pos = cur;
                found_open = true;
            } else if (cur < len && s[cur] == close_ch) {
                // Scan backward from cur - 1 for matching open_ch.
                i32 depth = 0;
                if (cur > 0) {
                    for (u32 p = cur; p-- > 0;) {
                        if (s[p] == close_ch) ++depth;
                        else if (s[p] == open_ch) {
                            if (depth == 0) {
                                open_pos = p;
                                found_open = true;
                                break;
                            }
                            --depth;
                        }
                    }
                }
            } else {
                search_start = cur;
            }
        } else {
            if (open_pos == 0) return false;
            search_start = open_pos;
        }

        if (!found_open) {
            i32 depth = 0;
            for (u32 p = search_start; p-- > 0;) {
                if (s[p] == close_ch) {
                    ++depth;
                } else if (s[p] == open_ch) {
                    if (depth == 0) {
                        open_pos = p;
                        found_open = true;
                        break;
                    }
                    --depth;
                }
            }
        }

        // If nothing encloses cursor on the first level, look ahead on the current line.
        if (!found_open && !have_pair) {
            const u32 line = text_buf_line_of(b, cur);
            const u32 le = text_buf_line_end(b, line);
            for (u32 p = cur; p < le; ++p) {
                if (s[p] == open_ch) {
                    open_pos = p;
                    found_open = true;
                    break;
                }
            }
        }
        if (!found_open) return false;

        // Match forward from open_pos + 1.
        i32 depth = 0;
        bool found_close = false;
        for (u32 p = open_pos + 1u; p < len; ++p) {
            if (s[p] == open_ch) {
                ++depth;
            } else if (s[p] == close_ch) {
                if (depth == 0) {
                    close_pos = p;
                    found_close = true;
                    break;
                }
                --depth;
            }
        }
        if (!found_close) return false;
        have_pair = true;
    }

    *out_a = around ? open_pos : (open_pos + 1u);
    *out_z = around ? (close_pos + 1u) : close_pos;
    return true;
}

static bool resolve_text_object(const TextBuf* b, u32 cur, char prefix, u32 cp, u32 count, u32* out_a, u32* out_z) {
    const bool around = (prefix == 'a');
    switch (cp) {
        case 'w': return find_text_object_word(b, cur, around, out_a, out_z);
        case '"': return find_text_object_quote(b, cur, '"', around, out_a, out_z);
        case '\'': return find_text_object_quote(b, cur, '\'', around, out_a, out_z);
        case '`': return find_text_object_quote(b, cur, '`', around, out_a, out_z);
        case '(': case ')': case 'b': return find_text_object_delim(b, cur, '(', ')', around, count, out_a, out_z);
        case '[': case ']':           return find_text_object_delim(b, cur, '[', ']', around, count, out_a, out_z);
        case '{': case '}': case 'B': return find_text_object_delim(b, cur, '{', '}', around, count, out_a, out_z);
        case '<': case '>':           return find_text_object_delim(b, cur, '<', '>', around, count, out_a, out_z);
        default: return false;
    }
}

// --- Insert mode group helpers ---

static void enter_insert(VimState* v, TextBuf* b, bool already_grouped) {
    if (!already_grouped && !v->in_insert_group) {
        text_buf_begin_group(b);
        v->in_insert_group = true;
    }
    b->anchor = b->cursor;
    b->desired_col = UINT32_MAX;
    v->mode = VIM_INSERT;
    clear_pending(v);
}

static void exit_insert(VimState* v, TextBuf* b) {
    if (v->in_insert_group) {
        text_buf_end_group(b);
        v->in_insert_group = false;
    }
    const u32 line = text_buf_line_of(b, b->cursor);
    const u32 ls = text_buf_line_start(b, line);
    if (b->cursor > ls) {
        b->cursor = text_utf8_prev(b->text.data, b->text.count, b->cursor);
    }
    clamp_normal_cursor(b);
    b->anchor = b->cursor;
    b->desired_col = UINT32_MAX;
    v->mode = VIM_NORMAL;
    clear_pending(v);
    rec_commit(v);
}

// --- Linewise & charwise edit operations ---

static void op_yank_lines(VimState* v, const TextBuf* b, u32 l0, u32 l1, VimAction* out) {
    const u32 nlines = text_buf_line_count(b);
    if (l0 >= nlines) l0 = nlines - 1u;
    if (l1 >= nlines) l1 = nlines - 1u;
    if (l0 > l1) { const u32 t = l0; l0 = l1; l1 = t; }

    const u32 start = text_buf_line_start(b, l0);
    const u32 end = text_buf_line_end(b, l1);
    set_yank(v, b->text.data ? b->text.data + start : "", end - start, true, out);
}

static void op_delete_lines(VimState* v, TextBuf* b, u32 l0, u32 l1, VimAction* out) {
    const u32 nlines = text_buf_line_count(b);
    if (l0 >= nlines) l0 = nlines - 1u;
    if (l1 >= nlines) l1 = nlines - 1u;
    if (l0 > l1) { const u32 t = l0; l0 = l1; l1 = t; }

    op_yank_lines(v, b, l0, l1, out);

    u32 del_a = text_buf_line_start(b, l0);
    u32 del_z = text_buf_line_end_incl_nl(b, l1);
    if (l1 + 1u == nlines && l0 > 0) {
        // Deleting through the final line: also remove the '\n' before l0.
        del_a = text_buf_line_start(b, l0) - 1u;
        del_z = text_buf_line_end(b, l1);
    }
    if (del_z > del_a) {
        text_buf_replace(b, del_a, del_z, "", 0, TEXT_COAL_NONE);
    }
    const u32 new_nlines = text_buf_line_count(b);
    const u32 target_line = min_u32(l0, new_nlines - 1u);
    b->cursor = clamp_normal_offset(b, text_buf_first_nonblank(b, target_line));
    b->anchor = b->cursor;
    b->desired_col = UINT32_MAX;
}

static void op_change_lines(VimState* v, TextBuf* b, u32 l0, u32 l1, VimAction* out) {
    const u32 nlines = text_buf_line_count(b);
    if (l0 >= nlines) l0 = nlines - 1u;
    if (l1 >= nlines) l1 = nlines - 1u;
    if (l0 > l1) { const u32 t = l0; l0 = l1; l1 = t; }

    op_yank_lines(v, b, l0, l1, out);

    if (!v->in_insert_group) {
        text_buf_begin_group(b);
        v->in_insert_group = true;
    }
    // Keep l0's leading indentation; clear rest of [l0..l1].
    const u32 fnb = text_buf_first_nonblank(b, l0);
    const u32 end = text_buf_line_end(b, l1);
    if (end > fnb) {
        text_buf_replace(b, fnb, end, "", 0, TEXT_COAL_NONE);
    }
    b->cursor = fnb;
    enter_insert(v, b, true);
}

static void op_indent_lines(TextBuf* b, u32 l0, u32 l1, bool dedent, u32 repeats) {
    const u32 nlines = text_buf_line_count(b);
    if (l0 >= nlines) l0 = nlines - 1u;
    if (l1 >= nlines) l1 = nlines - 1u;
    if (l0 > l1) { const u32 t = l0; l0 = l1; l1 = t; }

    const u32 tw = buf_tab_width(b);
    char spaces[16];
    memset(spaces, ' ', sizeof(spaces));

    text_buf_begin_group(b);
    for (u32 r = 0; r < repeats; ++r) {
        for (u32 line = l0; line <= l1; ++line) {
            const u32 ls = text_buf_line_start(b, line);
            const u32 le = text_buf_line_end(b, line);
            if (!dedent) {
                if (ls == le) continue;
                text_buf_replace(b, ls, ls, spaces, tw, TEXT_COAL_NONE);
            } else {
                if (ls == le) continue;
                if (b->text.data[ls] == '\t') {
                    text_buf_replace(b, ls, ls + 1u, "", 0, TEXT_COAL_NONE);
                } else {
                    u32 n = 0;
                    while (n < tw && ls + n < le && b->text.data[ls + n] == ' ') ++n;
                    if (n > 0) text_buf_replace(b, ls, ls + n, "", 0, TEXT_COAL_NONE);
                }
            }
        }
    }
    text_buf_end_group(b);

    b->cursor = clamp_normal_offset(b, text_buf_first_nonblank(b, l0));
    b->anchor = b->cursor;
    b->desired_col = UINT32_MAX;
}

static void apply_operator_range(VimState* v, TextBuf* b, char op, u32 start, u32 end, bool linewise, VimAction* out) {
    if (start > end) { const u32 t = start; start = end; end = t; }

    if (op == '>' || op == '<') {
        const u32 l0 = text_buf_line_of(b, start);
        const u32 end_for_line = (end > start && !linewise) ? text_utf8_prev(b->text.data, b->text.count, end) : end;
        const u32 l1 = text_buf_line_of(b, end_for_line);
        op_indent_lines(b, l0, l1, op == '<', 1u);
        return;
    }

    if (linewise) {
        const u32 l0 = text_buf_line_of(b, start);
        const u32 l1 = text_buf_line_of(b, end);
        if (op == 'd') {
            op_delete_lines(v, b, l0, l1, out);
        } else if (op == 'c') {
            op_change_lines(v, b, l0, l1, out);
        } else if (op == 'y') {
            op_yank_lines(v, b, l0, l1, out);
            b->cursor = clamp_normal_offset(b, text_buf_line_start(b, l0));
            b->anchor = b->cursor;
        }
        return;
    }

    if (op == 'y') {
        set_yank(v, b->text.data ? b->text.data + start : "", end - start, false, out);
        b->cursor = clamp_normal_offset(b, start);
        b->anchor = b->cursor;
        b->desired_col = UINT32_MAX;
    } else if (op == 'd') {
        set_yank(v, b->text.data ? b->text.data + start : "", end - start, false, out);
        if (end > start) text_buf_replace(b, start, end, "", 0, TEXT_COAL_NONE);
        b->cursor = clamp_normal_offset(b, start);
        b->anchor = b->cursor;
        b->desired_col = UINT32_MAX;
    } else if (op == 'c') {
        set_yank(v, b->text.data ? b->text.data + start : "", end - start, false, out);
        if (!v->in_insert_group) {
            text_buf_begin_group(b);
            v->in_insert_group = true;
        }
        if (end > start) text_buf_replace(b, start, end, "", 0, TEXT_COAL_NONE);
        b->cursor = start;
        enter_insert(v, b, true);
    }
}

static void op_paste(VimState* v, TextBuf* b, bool before, u32 count, const char* sys_clipboard) {
    const char* src = nullptr;
    u32 src_len = 0;
    bool linewise = false;

    if (v->yank_reg.count > 0) {
        src = v->yank_reg.data;
        src_len = v->yank_reg.count;
        linewise = v->yank_linewise;
    } else if (sys_clipboard && sys_clipboard[0]) {
        src = sys_clipboard;
        src_len = (u32)strlen(sys_clipboard);
        linewise = false;
    } else {
        return;
    }

    if (linewise) {
        // Strip single trailing '\n' from register body.
        u32 body_len = src_len;
        if (body_len > 0 && src[body_len - 1u] == '\n') --body_len;

        Vec<char> ins = {};
        const u32 line = text_buf_line_of(b, b->cursor);
        u32 ins_pos = 0;
        u32 target_line = 0;

        if (!before) {
            ins_pos = text_buf_line_end(b, line);
            for (u32 i = 0; i < count; ++i) {
                vec_push(&ins, '\n');
                if (body_len > 0) vec_append(&ins, src, body_len);
            }
            target_line = line + 1u;
        } else {
            ins_pos = text_buf_line_start(b, line);
            for (u32 i = 0; i < count; ++i) {
                if (body_len > 0) vec_append(&ins, src, body_len);
                vec_push(&ins, '\n');
            }
            target_line = line;
        }
        if (ins.count > 0) {
            text_buf_replace(b, ins_pos, ins_pos, ins.data, ins.count, TEXT_COAL_NONE);
        }
        vec_free(&ins);

        const u32 nlines = text_buf_line_count(b);
        b->cursor = clamp_normal_offset(b, text_buf_first_nonblank(b, min_u32(target_line, nlines - 1u)));
        b->anchor = b->cursor;
        b->desired_col = UINT32_MAX;
    } else {
        const u32 line = text_buf_line_of(b, b->cursor);
        const u32 ls = text_buf_line_start(b, line);
        const u32 le = text_buf_line_end(b, line);
        u32 ins_pos = b->cursor;
        if (!before && ls < le && ins_pos < le) {
            ins_pos = text_utf8_next(b->text.data, b->text.count, ins_pos);
        }
        Vec<char> ins = {};
        if (src_len > 0) {
            vec_reserve(&ins, src_len * count);
            for (u32 i = 0; i < count; ++i) vec_append(&ins, src, src_len);
            text_buf_replace(b, ins_pos, ins_pos, ins.data, ins.count, TEXT_COAL_NONE);
            // Cursor lands on the last inserted character.
            const u32 end_pos = ins_pos + ins.count;
            b->cursor = clamp_normal_offset(b, text_utf8_prev(b->text.data, b->text.count, end_pos));
        }
        vec_free(&ins);
        b->anchor = b->cursor;
        b->desired_col = UINT32_MAX;
    }
}

static void op_toggle_case(TextBuf* b, u32 start, u32 end, bool advance_after) {
    if (start >= end || !b->text.data) return;
    Vec<char> toggled = {};
    vec_reserve(&toggled, end - start);
    for (u32 p = start; p < end; ++p) {
        char c = b->text.data[p];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        else if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        vec_push(&toggled, c);
    }
    text_buf_replace(b, start, end, toggled.data, toggled.count, TEXT_COAL_NONE);
    vec_free(&toggled);

    b->cursor = clamp_normal_offset(b, advance_after ? end : start);
    b->anchor = b->cursor;
    b->desired_col = UINT32_MAX;
}

static void op_join_lines(TextBuf* b, u32 count) {
    const u32 joins = (count <= 2u) ? 1u : (count - 1u);
    const u32 cur_line = text_buf_line_of(b, b->cursor);
    if (cur_line + 1u >= text_buf_line_count(b)) return;

    if (joins > 1u) text_buf_begin_group(b);
    u32 last_join_pos = b->cursor;
    for (u32 i = 0; i < joins; ++i) {
        if (cur_line + 1u >= text_buf_line_count(b)) break;
        const u32 ls = text_buf_line_start(b, cur_line);
        const u32 le = text_buf_line_end(b, cur_line);
        const u32 next_fnb = text_buf_first_nonblank(b, cur_line + 1u);
        const u32 next_le = text_buf_line_end(b, cur_line + 1u);

        const bool next_blank = (next_fnb == next_le);
        const bool need_space = !next_blank && (le > ls) && !is_hws(b->text.data[le - 1u]);
        text_buf_replace(b, le, next_fnb, need_space ? " " : "", need_space ? 1u : 0u, TEXT_COAL_NONE);
        last_join_pos = le;
    }
    if (joins > 1u) text_buf_end_group(b);

    b->cursor = clamp_normal_offset(b, last_join_pos);
    b->anchor = b->cursor;
    b->desired_col = UINT32_MAX;
}

// --- Vertical motion helper ---

static u32 move_vertical(TextBuf* b, i32 delta_lines) {
    const u32 nlines = text_buf_line_count(b);
    u32 cur_line = 0, cur_col = 0;
    text_buf_pos_of(b, b->cursor, &cur_line, &cur_col);
    if (b->desired_col == UINT32_MAX) b->desired_col = cur_col;

    i64 target_line = (i64)cur_line + (i64)delta_lines;
    if (target_line < 0) target_line = 0;
    if (target_line >= (i64)nlines) target_line = (i64)nlines - 1;

    const u32 off = text_buf_offset_of(b, (u32)target_line, b->desired_col);
    return clamp_normal_offset(b, off);
}

// --- Motion evaluator (shared by Normal, Operator-pending, Visual, Visual-Line) ---

static MotionResult eval_motion(VimState* v, TextBuf* b, u16 key, u32 cp, bool ctrl, u32 count,
                                u32 page_lines, bool for_op, char op) {
    MotionResult r = {};
    const char* s = b->text.data;
    const u32 len = b->text.count;
    const u32 cur = b->cursor;

    // Special keys
    if (key != VKEY_NONE) {
        switch (key) {
            case VKEY_LEFT: {
                const u32 ls = text_buf_line_start(b, text_buf_line_of(b, cur));
                u32 p = cur;
                for (u32 i = 0; i < count && p > ls; ++i) p = text_utf8_prev(s, len, p);
                r = { true, p, MOT_EXCLUSIVE, false, false };
                return r;
            }
            case VKEY_RIGHT: {
                const u32 le = text_buf_line_end(b, text_buf_line_of(b, cur));
                u32 p = cur;
                for (u32 i = 0; i < count && p < le; ++i) p = text_utf8_next(s, len, p);
                r = { true, for_op ? p : clamp_normal_offset(b, p), MOT_EXCLUSIVE, false, false };
                return r;
            }
            case VKEY_UP: {
                const u32 t = move_vertical(b, -(i32)count);
                r = { true, t, MOT_LINEWISE, true, false };
                return r;
            }
            case VKEY_DOWN: {
                const u32 t = move_vertical(b, (i32)count);
                r = { true, t, MOT_LINEWISE, true, false };
                return r;
            }
            case VKEY_HOME: {
                const u32 ls = text_buf_line_start(b, text_buf_line_of(b, cur));
                r = { true, ls, MOT_EXCLUSIVE, false, false };
                return r;
            }
            case VKEY_END: {
                const u32 le = text_buf_line_end(b, text_buf_line_of(b, cur));
                r = { true, clamp_normal_offset(b, le), MOT_INCLUSIVE, false, true };
                return r;
            }
            case VKEY_PAGEUP: {
                const u32 pg = page_lines > 0 ? page_lines : 20u;
                const u32 t = move_vertical(b, -(i32)(pg * count));
                r = { true, t, MOT_LINEWISE, true, false };
                return r;
            }
            case VKEY_PAGEDOWN: {
                const u32 pg = page_lines > 0 ? page_lines : 20u;
                const u32 t = move_vertical(b, (i32)(pg * count));
                r = { true, t, MOT_LINEWISE, true, false };
                return r;
            }
            default:
                return r;
        }
    }

    // Ctrl + letter motions
    if (ctrl) {
        const u32 pg = page_lines > 0 ? page_lines : 20u;
        const u32 half = max_u32(1u, pg / 2u);
        switch (cp) {
            case 'd': r = { true, move_vertical(b, (i32)(half * count)), MOT_LINEWISE, true, false }; return r;
            case 'u': r = { true, move_vertical(b, -(i32)(half * count)), MOT_LINEWISE, true, false }; return r;
            case 'f': r = { true, move_vertical(b, (i32)(pg * count)), MOT_LINEWISE, true, false }; return r;
            case 'b': r = { true, move_vertical(b, -(i32)(pg * count)), MOT_LINEWISE, true, false }; return r;
            default: return r;
        }
    }

    // Printable character motions
    switch (cp) {
        case 'h': {
            const u32 ls = text_buf_line_start(b, text_buf_line_of(b, cur));
            u32 p = cur;
            for (u32 i = 0; i < count && p > ls; ++i) p = text_utf8_prev(s, len, p);
            r = { true, p, MOT_EXCLUSIVE, false, false };
            return r;
        }
        case 'l': {
            const u32 le = text_buf_line_end(b, text_buf_line_of(b, cur));
            u32 p = cur;
            for (u32 i = 0; i < count && p < le; ++i) p = text_utf8_next(s, len, p);
            r = { true, for_op ? p : clamp_normal_offset(b, p), MOT_EXCLUSIVE, false, false };
            return r;
        }
        case 'j': {
            r = { true, move_vertical(b, (i32)count), MOT_LINEWISE, true, false };
            return r;
        }
        case 'k': {
            r = { true, move_vertical(b, -(i32)count), MOT_LINEWISE, true, false };
            return r;
        }
        case 'w':
        case 'W': {
            const bool big = (cp == 'W');
            // Vim special case: cw / cW starting on non-whitespace changes to end of current word(s).
            if (for_op && op == 'c' && cur < len && !is_ws(s[cur])) {
                u32 t = cur;
                const u8 cls = word_class((u8)s[t], big);
                for (;;) {
                    const u32 n = text_utf8_next(s, len, t);
                    if (n < len && s[n] != '\n' && word_class((u8)s[n], big) == cls) t = n;
                    else break;
                }
                if (count > 1u) t = move_word_end(b, t, count - 1u, big);
                r = { true, t, MOT_INCLUSIVE, false, false };
                return r;
            }
            const u32 t = move_word_forward(b, cur, count, big, for_op);
            r = { true, t, MOT_EXCLUSIVE, false, false };
            return r;
        }
        case 'b':
        case 'B': {
            const u32 t = move_word_backward(b, cur, count, cp == 'B');
            r = { true, t, MOT_EXCLUSIVE, false, false };
            return r;
        }
        case 'e':
        case 'E': {
            const u32 t = move_word_end(b, cur, count, cp == 'E');
            r = { true, t, MOT_INCLUSIVE, false, false };
            return r;
        }
        case '0': {
            const u32 ls = text_buf_line_start(b, text_buf_line_of(b, cur));
            r = { true, ls, MOT_EXCLUSIVE, false, false };
            return r;
        }
        case '^': {
            const u32 line = text_buf_line_of(b, cur);
            const u32 fnb = clamp_normal_offset(b, text_buf_first_nonblank(b, line));
            r = { true, fnb, MOT_EXCLUSIVE, false, false };
            return r;
        }
        case '$': {
            const u32 line = text_buf_line_of(b, cur);
            const u32 target_line = min_u32(line + (count > 1u ? count - 1u : 0u), text_buf_line_count(b) - 1u);
            const u32 le = text_buf_line_end(b, target_line);
            r = { true, clamp_normal_offset(b, le), MOT_INCLUSIVE, false, true };
            return r;
        }
        case 'G': {
            const u32 nlines = text_buf_line_count(b);
            const u32 target_line = (v->count > 0) ? min_u32(v->count - 1u, nlines - 1u) : (nlines - 1u);
            const u32 t = clamp_normal_offset(b, text_buf_first_nonblank(b, target_line));
            r = { true, t, MOT_LINEWISE, false, false };
            return r;
        }
        case '{': {
            const u32 t = move_paragraph(b, cur, count, false, for_op);
            r = { true, t, MOT_EXCLUSIVE, false, false };
            return r;
        }
        case '}': {
            const u32 t = move_paragraph(b, cur, count, true, for_op);
            r = { true, t, MOT_EXCLUSIVE, false, false };
            return r;
        }
        case '%': {
            u32 match = 0;
            if (find_matching_bracket_vim(b, cur, &match)) {
                r = { true, match, MOT_INCLUSIVE, false, false };
            }
            return r;
        }
        case ';':
        case ',': {
            if (!v->last_find_op) return r;
            char fop = v->last_find_op;
            if (cp == ',') {
                if (fop == 'f') fop = 'F';
                else if (fop == 'F') fop = 'f';
                else if (fop == 't') fop = 'T';
                else if (fop == 'T') fop = 't';
            }
            u32 pos = 0;
            if (find_char_on_line(b, cur, fop, v->last_find_ch, count, true, &pos)) {
                const u8 mtype = (fop == 'f' || fop == 't') ? MOT_INCLUSIVE : MOT_EXCLUSIVE;
                r = { true, pos, mtype, false, false };
            }
            return r;
        }
        default:
            return r;
    }
}

static void apply_motion_or_op(VimState* v, TextBuf* b, MotionResult m, VimAction* out) {
    if (!m.ok) {
        clear_pending(v);
        rec_abort(v);
        return;
    }
    if (v->pending_op) {
        const char op = v->pending_op;
        const u32 cur = b->cursor;
        u32 start = min_u32(cur, m.target);
        u32 end = max_u32(cur, m.target);
        const bool linewise = (m.type == MOT_LINEWISE);
        if (m.type == MOT_INCLUSIVE && end < b->text.count && b->text.data[end] != '\n') {
            end = text_utf8_next(b->text.data, b->text.count, end);
        }
        clear_pending(v);
        apply_operator_range(v, b, op, start, end, linewise, out);
        if (op == 'y') rec_abort(v);
        else if (op != 'c') rec_commit(v);
        return;
    }

    b->cursor = m.target;
    if (m.set_eol) b->desired_col = VIM_EOL_COL;
    else if (!m.keep_col) b->desired_col = UINT32_MAX;
    clear_pending(v);
    rec_abort(v);
}

// --- Search helpers ---

static bool is_whole_word_match(const char* text, u32 tlen, u32 pos, u32 qlen) {
    if (pos > 0 && is_word_char((u8)text[pos - 1u])) return false;
    if (pos + qlen < tlen && is_word_char((u8)text[pos + qlen])) return false;
    return true;
}

static bool search_once(const TextBuf* b, u32 cur, const char* query, u32 qlen, bool backward, bool whole_word,
                        u32* out_pos, bool* out_wrapped) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (!s || len == 0 || qlen == 0 || qlen > len) return false;

    const u32 max_start = len - qlen;
    *out_wrapped = false;

    if (!backward) {
        const u32 start = text_utf8_next(s, len, cur);
        for (u32 p = start; p <= max_start; ++p) {
            if (memcmp(s + p, query, qlen) == 0 && (!whole_word || is_whole_word_match(s, len, p, qlen))) {
                *out_pos = p;
                return true;
            }
        }
        const u32 wrap_end = min_u32(cur, max_start);
        for (u32 p = 0; p <= wrap_end; ++p) {
            if (memcmp(s + p, query, qlen) == 0 && (!whole_word || is_whole_word_match(s, len, p, qlen))) {
                *out_pos = p;
                *out_wrapped = true;
                return true;
            }
        }
    } else {
        if (cur > 0) {
            const u32 start = min_u32(cur - 1u, max_start);
            for (u32 p = start + 1u; p-- > 0;) {
                if (memcmp(s + p, query, qlen) == 0 && (!whole_word || is_whole_word_match(s, len, p, qlen))) {
                    *out_pos = p;
                    return true;
                }
            }
        }
        for (u32 p = max_start + 1u; p-- > cur;) {
            if (memcmp(s + p, query, qlen) == 0 && (!whole_word || is_whole_word_match(s, len, p, qlen))) {
                *out_pos = p;
                *out_wrapped = true;
                return true;
            }
        }
    }
    return false;
}

static void vim_do_search(VimState* v, TextBuf* b, bool backward, bool whole_word, u32 count) {
    const u32 qlen = (u32)strlen(v->last_search);
    if (qlen == 0) {
        snprintf(v->status_msg, sizeof(v->status_msg), "No previous search pattern");
        return;
    }

    u32 pos = b->cursor;
    bool wrapped = false;
    bool found_any = false;
    for (u32 i = 0; i < count; ++i) {
        u32 next_pos = 0;
        bool step_wrap = false;
        if (!search_once(b, pos, v->last_search, qlen, backward, whole_word, &next_pos, &step_wrap)) {
            found_any = false;
            break;
        }
        pos = next_pos;
        if (step_wrap) wrapped = true;
        found_any = true;
    }

    if (!found_any) {
        snprintf(v->status_msg, sizeof(v->status_msg), "Pattern not found: %s", v->last_search);
        return;
    }
    b->cursor = clamp_normal_offset(b, pos);
    b->desired_col = UINT32_MAX;
    if (wrapped) {
        snprintf(v->status_msg, sizeof(v->status_msg), "%s",
                 backward ? "Search hit TOP, continuing at BOTTOM" : "Search hit BOTTOM, continuing at TOP");
    } else {
        v->status_msg[0] = '\0';
    }
}

static void vim_search_word_under_cursor(VimState* v, TextBuf* b, bool backward, u32 count) {
    const char* s = b->text.data;
    const u32 len = b->text.count;
    if (!s || len == 0) {
        snprintf(v->status_msg, sizeof(v->status_msg), "No word under cursor");
        return;
    }
    const u32 line = text_buf_line_of(b, b->cursor);
    const u32 ls = text_buf_line_start(b, line);
    const u32 le = text_buf_line_end(b, line);
    u32 p = b->cursor;
    while (p < le && !is_word_char((u8)s[p])) p = text_utf8_next(s, len, p);
    if (p >= le) {
        snprintf(v->status_msg, sizeof(v->status_msg), "No word under cursor");
        return;
    }
    u32 a = p;
    u32 z = text_utf8_next(s, len, p);
    while (a > ls) {
        const u32 prev = text_utf8_prev(s, len, a);
        if (is_word_char((u8)s[prev])) a = prev;
        else break;
    }
    while (z < le && is_word_char((u8)s[z])) z = text_utf8_next(s, len, z);

    const u32 wlen = z - a;
    if (wlen == 0 || wlen >= sizeof(v->last_search)) {
        snprintf(v->status_msg, sizeof(v->status_msg), "No word under cursor");
        return;
    }
    memcpy(v->last_search, s + a, wlen);
    v->last_search[wlen] = '\0';
    v->last_search_backward = backward;
    vim_do_search(v, b, backward, true, count);
}

// --- Command-line (':') execution ---

static void exec_command(VimState* v, TextBuf* b, VimAction* out) {
    const char* p = v->cmd_buf;
    while (*p == ' ' || *p == '\t') ++p;
    u32 len = (u32)strlen(p);
    while (len > 0 && (p[len - 1u] == ' ' || p[len - 1u] == '\t')) --len;
    if (len == 0) return;

    char cmd[256];
    if (len >= sizeof(cmd)) len = (u32)sizeof(cmd) - 1u;
    memcpy(cmd, p, len);
    cmd[len] = '\0';

    // Numeric line jump: :<number>
    bool all_digits = true;
    u32 line_num = 0;
    for (u32 i = 0; i < len; ++i) {
        if (cmd[i] < '0' || cmd[i] > '9') {
            all_digits = false;
            break;
        }
        if (line_num < 100000000u) line_num = line_num * 10u + (u32)(cmd[i] - '0');
    }
    if (all_digits) {
        const u32 nlines = text_buf_line_count(b);
        const u32 target_line = (line_num <= 1u) ? 0u : min_u32(line_num - 1u, nlines - 1u);
        b->cursor = clamp_normal_offset(b, text_buf_first_nonblank(b, target_line));
        b->anchor = b->cursor;
        b->desired_col = UINT32_MAX;
        return;
    }

    if (strcmp(cmd, "w") == 0 || strcmp(cmd, "write") == 0) {
        if (out) out->kind = VIM_ACT_SAVE;
    } else if (strcmp(cmd, "q") == 0 || strcmp(cmd, "quit") == 0) {
        if (out) out->kind = VIM_ACT_CLOSE;
    } else if (strcmp(cmd, "q!") == 0 || strcmp(cmd, "quit!") == 0) {
        if (out) out->kind = VIM_ACT_FORCE_CLOSE;
    } else if (strcmp(cmd, "wq") == 0 || strcmp(cmd, "wq!") == 0 ||
               strcmp(cmd, "x") == 0 || strcmp(cmd, "xit") == 0) {
        if (out) out->kind = VIM_ACT_SAVE_CLOSE;
    } else if (strcmp(cmd, "set wrap") == 0) {
        if (out) { out->kind = VIM_ACT_SET_WRAP; out->flag = true; }
    } else if (strcmp(cmd, "set nowrap") == 0) {
        if (out) { out->kind = VIM_ACT_SET_WRAP; out->flag = false; }
    } else if (strcmp(cmd, "noh") == 0 || strcmp(cmd, "nohlsearch") == 0) {
        v->status_msg[0] = '\0';
    } else {
        snprintf(v->status_msg, sizeof(v->status_msg), "Not an editor command: %s", cmd);
    }
}

// --- Mode handlers ---

static bool handle_command_or_search(VimState* v, TextBuf* b, u16 key, u32 cp, bool ctrl, bool alt, VimAction* out) {
    if (key == VKEY_ESC || (ctrl && (cp == '[' || cp == 'c'))) {
        v->cmd_len = 0;
        v->cmd_buf[0] = '\0';
        v->mode = VIM_NORMAL;
        return true;
    }
    if (key == VKEY_BACKSPACE || (ctrl && cp == 'h')) {
        if (v->cmd_len == 0) {
            v->mode = VIM_NORMAL;
            return true;
        }
        v->cmd_len = text_utf8_prev(v->cmd_buf, v->cmd_len, v->cmd_len);
        v->cmd_buf[v->cmd_len] = '\0';
        return true;
    }
    if (key == VKEY_ENTER) {
        const bool is_search = (v->mode == VIM_SEARCH);
        v->mode = VIM_NORMAL;
        if (is_search) {
            if (v->cmd_len > 0) {
                memcpy(v->last_search, v->cmd_buf, v->cmd_len + 1u);
                v->last_search_backward = v->search_backward;
            }
            v->cmd_len = 0;
            v->cmd_buf[0] = '\0';
            if (v->last_search[0]) vim_do_search(v, b, v->search_backward, false, 1u);
        } else {
            exec_command(v, b, out);
            v->cmd_len = 0;
            v->cmd_buf[0] = '\0';
        }
        return true;
    }
    if (key == VKEY_NONE && cp >= 0x20u && !ctrl && !alt) {
        char utf8[4];
        const u32 n = encode_utf8(cp, utf8);
        if (n > 0 && v->cmd_len + n < sizeof(v->cmd_buf)) {
            memcpy(v->cmd_buf + v->cmd_len, utf8, n);
            v->cmd_len += n;
            v->cmd_buf[v->cmd_len] = '\0';
        }
        return true;
    }
    return true;
}

static bool handle_insert(VimState* v, TextBuf* b, u16 key, u32 cp, bool ctrl, bool shift, bool alt, u32 page_lines) {
    if (key == VKEY_ESC || (ctrl && (cp == '[' || cp == 'c'))) {
        rec_push(v, VKEY_ESC, 0, false, false, false);
        exit_insert(v, b);
        return true;
    }
    if (key != VKEY_NONE) {
        rec_push(v, key, cp, ctrl, shift, alt);
        switch (key) {
            case VKEY_ENTER:     text_buf_insert_newline(b); return true;
            case VKEY_BACKSPACE: text_buf_backspace(b); return true;
            case VKEY_DELETE:    text_buf_delete(b); return true;
            case VKEY_TAB:       text_buf_indent(b, shift); return true;
            case VKEY_LEFT:      text_buf_move_left(b, shift); return true;
            case VKEY_RIGHT:     text_buf_move_right(b, shift); return true;
            case VKEY_UP:        text_buf_move_up(b, shift); return true;
            case VKEY_DOWN:      text_buf_move_down(b, shift); return true;
            case VKEY_HOME:      text_buf_move_home(b, shift); return true;
            case VKEY_END:       text_buf_move_end(b, shift); return true;
            case VKEY_PAGEUP:    text_buf_move_page(b, -(i32)(page_lines > 0 ? page_lines : 20u), shift); return true;
            case VKEY_PAGEDOWN:  text_buf_move_page(b, (i32)(page_lines > 0 ? page_lines : 20u), shift); return true;
            default:             return false;
        }
    }
    if (ctrl && !alt) {
        if (cp == 'w') {
            rec_push(v, key, cp, ctrl, shift, alt);
            text_buf_delete_word_left(b);
            return true;
        }
        if (cp == 'u') {
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 ls = text_buf_line_start(b, text_buf_line_of(b, b->cursor));
            if (b->cursor > ls) text_buf_replace(b, ls, b->cursor, "", 0, TEXT_COAL_DELETE);
            return true;
        }
        if (cp == 'h') {
            rec_push(v, key, cp, ctrl, shift, alt);
            text_buf_backspace(b);
            return true;
        }
        return false;
    }
    if (cp >= 0x20u && !ctrl && !alt) {
        char utf8[4];
        const u32 n = encode_utf8(cp, utf8);
        if (n > 0) {
            rec_push(v, key, cp, ctrl, shift, alt);
            text_buf_insert_text(b, utf8, n);
        }
        return true;
    }
    return false;
}

static bool handle_visual(VimState* v, TextBuf* b, u16 key, u32 cp, bool ctrl, bool alt, u32 page_lines,
                          const char* sys_clipboard, VimAction* out) {
    if (alt) return false;
    const bool linewise = (v->mode == VIM_VISUAL_LINE);

    if (key == VKEY_ESC || (ctrl && (cp == '[' || cp == 'c'))) {
        clear_pending(v);
        v->mode = VIM_NORMAL;
        b->anchor = b->cursor;
        return true;
    }

    // Handle pending prefix ('g', 'f'/'F'/'t'/'T', 'i'/'a').
    if (v->pending_prefix) {
        const char pref = v->pending_prefix;
        const u32 cnt = eff_count(v);
        if (pref == 'g') {
            const u32 raw_count = v->count;
            clear_pending(v);
            if (key == VKEY_NONE && !ctrl && cp == 'g') {
                const u32 nlines = text_buf_line_count(b);
                const u32 target_line = (raw_count > 0) ? min_u32(raw_count - 1u, nlines - 1u) : 0u;
                b->cursor = clamp_normal_offset(b, text_buf_first_nonblank(b, target_line));
                b->desired_col = UINT32_MAX;
            }
            return true;
        }
        if (pref == 'f' || pref == 'F' || pref == 't' || pref == 'T') {
            clear_pending(v);
            if (key == VKEY_NONE && !ctrl && cp >= 0x20u && cp < 0x80u) {
                v->last_find_op = pref;
                v->last_find_ch = (char)cp;
                u32 pos = 0;
                if (find_char_on_line(b, b->cursor, pref, (char)cp, cnt, false, &pos)) {
                    b->cursor = pos;
                    b->desired_col = UINT32_MAX;
                }
            }
            return true;
        }
        if (pref == 'i' || pref == 'a') {
            clear_pending(v);
            if (key == VKEY_NONE && !ctrl) {
                u32 oa = 0, oz = 0;
                if (resolve_text_object(b, b->cursor, pref, cp, cnt, &oa, &oz) && oz > oa) {
                    v->visual_anchor = oa;
                    b->cursor = text_utf8_prev(b->text.data, b->text.count, oz);
                    b->desired_col = UINT32_MAX;
                }
            }
            return true;
        }
        clear_pending(v);
    }

    // Count digits
    if (key == VKEY_NONE && !ctrl && cp >= '0' && cp <= '9') {
        if (cp != '0' || v->count > 0) {
            const u32 next = v->count * 10u + (cp - '0');
            v->count = min_u32(next, VIM_MAX_COUNT);
            return true;
        }
    }

    // Visual-specific commands
    if (key == VKEY_NONE && !ctrl) {
        const u32 cnt = eff_count(v);
        if (cp == 'v') {
            clear_pending(v);
            if (v->mode == VIM_VISUAL) {
                v->mode = VIM_NORMAL;
                b->anchor = b->cursor;
            } else {
                v->mode = VIM_VISUAL;
            }
            return true;
        }
        if (cp == 'V') {
            clear_pending(v);
            if (v->mode == VIM_VISUAL_LINE) {
                v->mode = VIM_NORMAL;
                b->anchor = b->cursor;
            } else {
                v->mode = VIM_VISUAL_LINE;
            }
            return true;
        }
        if (cp == 'o' || cp == 'O') {
            clear_pending(v);
            const u32 tmp = b->cursor;
            b->cursor = clamp_normal_offset(b, v->visual_anchor);
            v->visual_anchor = tmp;
            b->desired_col = UINT32_MAX;
            return true;
        }
        if (cp == 'g' || cp == 'f' || cp == 'F' || cp == 't' || cp == 'T' || cp == 'i' || cp == 'a') {
            v->pending_prefix = (char)cp;
            return true;
        }
        if (cp == ':') {
            clear_pending(v);
            v->mode = VIM_COMMAND;
            v->cmd_len = 0;
            v->cmd_buf[0] = '\0';
            v->status_msg[0] = '\0';
            return true;
        }

        // Compute visual range for operators.
        const u32 anc = min_u32(v->visual_anchor, b->text.count);
        const u32 cur = min_u32(b->cursor, b->text.count);
        const u32 lo = min_u32(anc, cur);
        const u32 hi = max_u32(anc, cur);
        const u32 l0 = text_buf_line_of(b, lo);
        const u32 l1 = text_buf_line_of(b, hi);
        const u32 sel_z = (hi < b->text.count) ? text_utf8_next(b->text.data, b->text.count, hi) : hi;

        if (cp == 'd' || cp == 'x') {
            clear_pending(v);
            v->mode = VIM_NORMAL;
            if (linewise) op_delete_lines(v, b, l0, l1, out);
            else apply_operator_range(v, b, 'd', lo, sel_z, false, out);
            return true;
        }
        if (cp == 'c' || cp == 's') {
            clear_pending(v);
            if (linewise) op_change_lines(v, b, l0, l1, out);
            else apply_operator_range(v, b, 'c', lo, sel_z, false, out);
            return true;
        }
        if (cp == 'y') {
            clear_pending(v);
            v->mode = VIM_NORMAL;
            if (linewise) {
                op_yank_lines(v, b, l0, l1, out);
                b->cursor = clamp_normal_offset(b, text_buf_line_start(b, l0));
                b->anchor = b->cursor;
            } else {
                apply_operator_range(v, b, 'y', lo, sel_z, false, out);
            }
            return true;
        }
        if (cp == '>' || cp == '<') {
            clear_pending(v);
            v->mode = VIM_NORMAL;
            op_indent_lines(b, l0, l1, cp == '<', cnt);
            return true;
        }
        if (cp == '~') {
            clear_pending(v);
            v->mode = VIM_NORMAL;
            const u32 ta = linewise ? text_buf_line_start(b, l0) : lo;
            const u32 tz = linewise ? text_buf_line_end(b, l1) : sel_z;
            op_toggle_case(b, ta, tz, false);
            return true;
        }
        if (cp == 'p' || cp == 'P') {
            clear_pending(v);
            v->mode = VIM_NORMAL;
            // Snapshot paste source before replacing selection (which updates yank_reg).
            Vec<char> paste_buf = {};
            bool paste_lw = false;
            if (v->yank_reg.count > 0) {
                vec_append(&paste_buf, v->yank_reg.data, v->yank_reg.count);
                paste_lw = v->yank_linewise;
            } else if (sys_clipboard && sys_clipboard[0]) {
                vec_append(&paste_buf, sys_clipboard, (u32)strlen(sys_clipboard));
            }
            if (paste_buf.count > 0) {
                text_buf_begin_group(b);
                if (linewise) {
                    const u32 rep_a = text_buf_line_start(b, l0);
                    const u32 rep_z = text_buf_line_end(b, l1);
                    op_yank_lines(v, b, l0, l1, out);
                    u32 body_len = paste_buf.count;
                    if (paste_lw && body_len > 0 && paste_buf.data[body_len - 1u] == '\n') --body_len;
                    text_buf_replace(b, rep_a, rep_z, paste_buf.data, body_len, TEXT_COAL_NONE);
                    b->cursor = clamp_normal_offset(b, text_buf_first_nonblank(b, l0));
                } else {
                    set_yank(v, b->text.data ? b->text.data + lo : "", sel_z - lo, false, out);
                    text_buf_replace(b, lo, sel_z, paste_buf.data, paste_buf.count, TEXT_COAL_NONE);
                    const u32 end_pos = lo + paste_buf.count;
                    b->cursor = clamp_normal_offset(b, text_utf8_prev(b->text.data, b->text.count, end_pos));
                }
                text_buf_end_group(b);
                b->anchor = b->cursor;
                b->desired_col = UINT32_MAX;
            }
            vec_free(&paste_buf);
            return true;
        }
    }

    // Motions in Visual mode
    const u32 cnt = eff_count(v);
    const MotionResult m = eval_motion(v, b, key, cp, ctrl, cnt, page_lines, false, 0);
    if (m.ok) {
        b->cursor = m.target;
        if (m.set_eol) b->desired_col = VIM_EOL_COL;
        else if (!m.keep_col) b->desired_col = UINT32_MAX;
        clear_pending(v);
        return true;
    }
    return false;
}

static void replay_dot(VimState* v, TextBuf* b, u32 override_count, u32 page_lines, const char* sys_clipboard,
                       VimAction* out) {
    if (v->replaying || v->last_rec.count == 0) return;
    v->replaying = true;
    clear_pending(v);

    u32 start_idx = 0;
    if (override_count > 0) {
        // Skip leading count digits from the recorded sequence and substitute override_count.
        while (start_idx < v->last_rec.count) {
            u16 rk = 0;
            u32 rcp = 0;
            bool rctrl = false, rshift = false, ralt = false;
            unpack_key(v->last_rec.data[start_idx], &rk, &rcp, &rctrl, &rshift, &ralt);
            if (rk == VKEY_NONE && !rctrl && !ralt && rcp >= '0' && rcp <= '9') {
                if (start_idx == 0 && rcp == '0') break;
                ++start_idx;
            } else {
                break;
            }
        }
        v->count = override_count;
    }

    bool skip_post_op_digits = false;
    for (u32 i = start_idx; i < v->last_rec.count; ++i) {
        u16 rk = 0;
        u32 rcp = 0;
        bool rctrl = false, rshift = false, ralt = false;
        unpack_key(v->last_rec.data[i], &rk, &rcp, &rctrl, &rshift, &ralt);
        if (skip_post_op_digits) {
            if (v->mode == VIM_NORMAL && rk == VKEY_NONE && !rctrl && !ralt && rcp >= '0' && rcp <= '9') {
                if (rcp != '0' || i > start_idx + 1u) continue;
            }
            skip_post_op_digits = false;
        }
        const bool was_idle_op = (override_count > 0 && i == start_idx && v->mode == VIM_NORMAL &&
                                  rk == VKEY_NONE && !rctrl && !ralt &&
                                  (rcp == 'd' || rcp == 'c' || rcp == '>' || rcp == '<'));
        VimAction sub = {};
        vim_handle_input(v, b, rk, rcp, rctrl, rshift, ralt, page_lines, sys_clipboard, &sub);
        if (sub.kind != VIM_ACT_NONE && out) *out = sub;
        if (was_idle_op) skip_post_op_digits = true;
    }

    // Safety: ensure insert group is closed if a recorded sequence lacked Esc.
    if (v->mode == VIM_INSERT) exit_insert(v, b);
    v->replaying = false;
}

static bool handle_normal(VimState* v, TextBuf* b, u16 key, u32 cp, bool ctrl, bool shift, bool alt, u32 page_lines,
                          const char* sys_clipboard, VimAction* out) {
    if (alt) return false;

    if (key == VKEY_ESC || (ctrl && (cp == '[' || cp == 'c'))) {
        clear_pending(v);
        rec_abort(v);
        v->status_msg[0] = '\0';
        return true;
    }

    // Clear stale status messages on fresh Normal-mode keystrokes.
    if (!v->pending_op && !v->pending_prefix && v->count == 0) {
        v->status_msg[0] = '\0';
    }

    // --- Pending prefix handling ('g', 'r', 'f'/'F'/'t'/'T', 'i'/'a') ---
    if (v->pending_prefix) {
        const char pref = v->pending_prefix;
        const u32 cnt = eff_count(v);

        if (pref == 'r') {
            clear_pending(v);
            if (key == VKEY_ENTER || (key == VKEY_NONE && !ctrl && cp >= 0x20u)) {
                rec_push(v, key, cp, ctrl, shift, alt);
                const u32 line = text_buf_line_of(b, b->cursor);
                const u32 le = text_buf_line_end(b, line);
                if (b->cursor < le) {
                    u32 end = b->cursor;
                    u32 avail = 0;
                    while (avail < cnt && end < le) {
                        end = text_utf8_next(b->text.data, b->text.count, end);
                        ++avail;
                    }
                    if (avail == cnt) {
                        if (key == VKEY_ENTER) {
                            text_buf_replace(b, b->cursor, end, "\n", 1u, TEXT_COAL_NONE);
                            b->cursor = clamp_normal_offset(b, text_buf_first_nonblank(b, line + 1u));
                        } else {
                            char utf8[4];
                            const u32 n = encode_utf8(cp, utf8);
                            if (n > 0) {
                                Vec<char> rep = {};
                                vec_reserve(&rep, n * avail);
                                for (u32 i = 0; i < avail; ++i) vec_append(&rep, utf8, n);
                                const u32 start = b->cursor;
                                text_buf_replace(b, start, end, rep.data, rep.count, TEXT_COAL_NONE);
                                b->cursor = clamp_normal_offset(b, start + n * (avail - 1u));
                                vec_free(&rep);
                            }
                        }
                        b->anchor = b->cursor;
                        b->desired_col = UINT32_MAX;
                        rec_commit(v);
                    } else {
                        rec_abort(v);
                    }
                } else {
                    rec_abort(v);
                }
            } else {
                rec_abort(v);
            }
            return true;
        }

        if (pref == 'g') {
            v->pending_prefix = 0;
            if (key == VKEY_NONE && !ctrl && cp == 'g') {
                rec_push(v, key, cp, ctrl, shift, alt);
                const u32 nlines = text_buf_line_count(b);
                const u32 target_line = (v->count > 0) ? min_u32(v->count - 1u, nlines - 1u) : 0u;
                const u32 t = clamp_normal_offset(b, text_buf_first_nonblank(b, target_line));
                const MotionResult m = { true, t, MOT_LINEWISE, false, false };
                apply_motion_or_op(v, b, m, out);
            } else {
                clear_pending(v);
                rec_abort(v);
            }
            return true;
        }

        if (pref == 'f' || pref == 'F' || pref == 't' || pref == 'T') {
            v->pending_prefix = 0;
            if (key == VKEY_NONE && !ctrl && cp >= 0x20u && cp < 0x80u) {
                rec_push(v, key, cp, ctrl, shift, alt);
                v->last_find_op = pref;
                v->last_find_ch = (char)cp;
                u32 pos = 0;
                if (find_char_on_line(b, b->cursor, pref, (char)cp, cnt, false, &pos)) {
                    const u8 mtype = (pref == 'f' || pref == 't') ? MOT_INCLUSIVE : MOT_EXCLUSIVE;
                    const MotionResult m = { true, pos, mtype, false, false };
                    apply_motion_or_op(v, b, m, out);
                } else {
                    clear_pending(v);
                    rec_abort(v);
                }
            } else {
                clear_pending(v);
                rec_abort(v);
            }
            return true;
        }

        if ((pref == 'i' || pref == 'a') && v->pending_op) {
            const char op = v->pending_op;
            v->pending_prefix = 0;
            if (key == VKEY_NONE && !ctrl) {
                rec_push(v, key, cp, ctrl, shift, alt);
                u32 oa = 0, oz = 0;
                if (resolve_text_object(b, b->cursor, pref, cp, cnt, &oa, &oz)) {
                    clear_pending(v);
                    apply_operator_range(v, b, op, oa, oz, false, out);
                    if (op == 'y') rec_abort(v);
                    else if (op != 'c') rec_commit(v);
                } else {
                    clear_pending(v);
                    rec_abort(v);
                }
            } else {
                clear_pending(v);
                rec_abort(v);
            }
            return true;
        }

        clear_pending(v);
        rec_abort(v);
    }

    // --- Count prefix digits ---
    if (key == VKEY_NONE && !ctrl && cp >= '0' && cp <= '9') {
        if (cp != '0' || v->count > 0) {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 next = v->count * 10u + (cp - '0');
            v->count = min_u32(next, VIM_MAX_COUNT);
            return true;
        }
    }

    const u32 cnt = eff_count(v);

    // --- Operator-pending mode ---
    if (v->pending_op) {
        const char op = v->pending_op;

        // Doubled operator: dd, cc, yy, >>, <<
        if (key == VKEY_NONE && !ctrl && (char)cp == op) {
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 l0 = text_buf_line_of(b, b->cursor);
            const u32 l1 = min_u32(l0 + cnt - 1u, text_buf_line_count(b) - 1u);
            clear_pending(v);
            if (op == 'd') {
                op_delete_lines(v, b, l0, l1, out);
                rec_commit(v);
            } else if (op == 'c') {
                op_change_lines(v, b, l0, l1, out);
            } else if (op == 'y') {
                op_yank_lines(v, b, l0, l1, out);
                rec_abort(v);
            } else if (op == '>' || op == '<') {
                op_indent_lines(b, l0, l1, op == '<', 1u);
                rec_commit(v);
            }
            return true;
        }

        // Prefix after operator: g, f/F/t/T, i/a (text objects)
        if (key == VKEY_NONE && !ctrl &&
            (cp == 'g' || cp == 'f' || cp == 'F' || cp == 't' || cp == 'T' || cp == 'i' || cp == 'a')) {
            rec_push(v, key, cp, ctrl, shift, alt);
            v->pending_prefix = (char)cp;
            return true;
        }

        // Motion target for operator
        const MotionResult m = eval_motion(v, b, key, cp, ctrl, cnt, page_lines, true, op);
        if (m.ok) {
            rec_push(v, key, cp, ctrl, shift, alt);
            apply_motion_or_op(v, b, m, out);
            return true;
        }

        // Invalid key cancels operator-pending mode.
        clear_pending(v);
        rec_abort(v);
        return true;
    }

    // --- Ctrl commands in Normal mode ---
    if (ctrl) {
        if (cp == 'r') {
            clear_pending(v);
            rec_abort(v);
            for (u32 i = 0; i < cnt; ++i) {
                if (!text_buf_redo(b)) break;
            }
            clamp_normal_cursor(b);
            b->anchor = b->cursor;
            b->desired_col = UINT32_MAX;
            return true;
        }
        const MotionResult m = eval_motion(v, b, key, cp, ctrl, cnt, page_lines, false, 0);
        if (m.ok) {
            apply_motion_or_op(v, b, m, out);
            return true;
        }
        return false;
    }

    // --- Special key motions in Normal mode ---
    if (key != VKEY_NONE) {
        const MotionResult m = eval_motion(v, b, key, cp, ctrl, cnt, page_lines, false, 0);
        if (m.ok) {
            apply_motion_or_op(v, b, m, out);
            return true;
        }
        return false;
    }

    // --- Printable commands in Normal mode ---
    switch (cp) {
        // Operators
        case 'd': case 'c': case '>': case '<': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            v->pending_op = (char)cp;
            return true;
        }
        case 'y': {
            rec_abort(v);
            v->pending_op = 'y';
            return true;
        }

        // Prefixes
        case 'g': case 'f': case 'F': case 't': case 'T': {
            rec_abort(v);
            v->pending_prefix = (char)cp;
            return true;
        }
        case 'r': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            v->pending_prefix = 'r';
            return true;
        }

        // Entering Insert mode
        case 'i': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            enter_insert(v, b, false);
            return true;
        }
        case 'I': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            b->cursor = text_buf_first_nonblank(b, text_buf_line_of(b, b->cursor));
            enter_insert(v, b, false);
            return true;
        }
        case 'a': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 le = text_buf_line_end(b, text_buf_line_of(b, b->cursor));
            if (b->cursor < le) b->cursor = text_utf8_next(b->text.data, b->text.count, b->cursor);
            enter_insert(v, b, false);
            return true;
        }
        case 'A': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            b->cursor = text_buf_line_end(b, text_buf_line_of(b, b->cursor));
            enter_insert(v, b, false);
            return true;
        }
        case 'o': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            text_buf_begin_group(b);
            v->in_insert_group = true;
            text_buf_insert_line_below(b);
            enter_insert(v, b, true);
            return true;
        }
        case 'O': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            text_buf_begin_group(b);
            v->in_insert_group = true;
            text_buf_insert_line_above(b);
            enter_insert(v, b, true);
            return true;
        }
        case 's': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 le = text_buf_line_end(b, text_buf_line_of(b, b->cursor));
            u32 end = b->cursor;
            for (u32 i = 0; i < cnt && end < le; ++i) end = text_utf8_next(b->text.data, b->text.count, end);
            clear_pending(v);
            apply_operator_range(v, b, 'c', b->cursor, end, false, out);
            return true;
        }
        case 'S': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 l0 = text_buf_line_of(b, b->cursor);
            const u32 l1 = min_u32(l0 + cnt - 1u, text_buf_line_count(b) - 1u);
            clear_pending(v);
            op_change_lines(v, b, l0, l1, out);
            return true;
        }
        case 'C': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 line = text_buf_line_of(b, b->cursor);
            const u32 target_line = min_u32(line + cnt - 1u, text_buf_line_count(b) - 1u);
            const u32 end = text_buf_line_end(b, target_line);
            clear_pending(v);
            apply_operator_range(v, b, 'c', b->cursor, end, false, out);
            return true;
        }

        // Direct Normal-mode edits
        case 'x': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 le = text_buf_line_end(b, text_buf_line_of(b, b->cursor));
            u32 end = b->cursor;
            for (u32 i = 0; i < cnt && end < le; ++i) end = text_utf8_next(b->text.data, b->text.count, end);
            clear_pending(v);
            if (end > b->cursor) apply_operator_range(v, b, 'd', b->cursor, end, false, out);
            rec_commit(v);
            return true;
        }
        case 'X': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 ls = text_buf_line_start(b, text_buf_line_of(b, b->cursor));
            u32 start = b->cursor;
            for (u32 i = 0; i < cnt && start > ls; ++i) start = text_utf8_prev(b->text.data, b->text.count, start);
            clear_pending(v);
            if (b->cursor > start) apply_operator_range(v, b, 'd', start, b->cursor, false, out);
            rec_commit(v);
            return true;
        }
        case 'D': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 line = text_buf_line_of(b, b->cursor);
            const u32 target_line = min_u32(line + cnt - 1u, text_buf_line_count(b) - 1u);
            const u32 end = text_buf_line_end(b, target_line);
            clear_pending(v);
            apply_operator_range(v, b, 'd', b->cursor, end, false, out);
            rec_commit(v);
            return true;
        }
        case 'Y': {
            rec_abort(v);
            const u32 l0 = text_buf_line_of(b, b->cursor);
            const u32 l1 = min_u32(l0 + cnt - 1u, text_buf_line_count(b) - 1u);
            clear_pending(v);
            op_yank_lines(v, b, l0, l1, out);
            return true;
        }
        case 'p':
        case 'P': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            clear_pending(v);
            op_paste(v, b, cp == 'P', cnt, sys_clipboard);
            rec_commit(v);
            return true;
        }
        case 'J': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            clear_pending(v);
            op_join_lines(b, cnt);
            rec_commit(v);
            return true;
        }
        case '~': {
            if (!v->recording) rec_start(v);
            rec_push(v, key, cp, ctrl, shift, alt);
            const u32 le = text_buf_line_end(b, text_buf_line_of(b, b->cursor));
            u32 end = b->cursor;
            for (u32 i = 0; i < cnt && end < le; ++i) end = text_utf8_next(b->text.data, b->text.count, end);
            clear_pending(v);
            op_toggle_case(b, b->cursor, end, true);
            rec_commit(v);
            return true;
        }

        // Undo & dot repeat
        case 'u': {
            clear_pending(v);
            rec_abort(v);
            for (u32 i = 0; i < cnt; ++i) {
                if (!text_buf_undo(b)) break;
            }
            clamp_normal_cursor(b);
            b->anchor = b->cursor;
            b->desired_col = UINT32_MAX;
            return true;
        }
        case '.': {
            const u32 override_cnt = v->count;
            clear_pending(v);
            rec_abort(v);
            replay_dot(v, b, override_cnt, page_lines, sys_clipboard, out);
            return true;
        }

        // Visual modes
        case 'v':
        case 'V': {
            clear_pending(v);
            rec_abort(v);
            v->mode = (cp == 'V') ? VIM_VISUAL_LINE : VIM_VISUAL;
            v->visual_anchor = b->cursor;
            return true;
        }

        // Search & command-line
        case '/':
        case '?': {
            clear_pending(v);
            rec_abort(v);
            v->mode = VIM_SEARCH;
            v->search_backward = (cp == '?');
            v->cmd_len = 0;
            v->cmd_buf[0] = '\0';
            v->status_msg[0] = '\0';
            return true;
        }
        case 'n':
        case 'N': {
            clear_pending(v);
            rec_abort(v);
            const bool dir = (cp == 'n') ? v->last_search_backward : !v->last_search_backward;
            vim_do_search(v, b, dir, false, cnt);
            return true;
        }
        case '*':
        case '#': {
            clear_pending(v);
            rec_abort(v);
            vim_search_word_under_cursor(v, b, cp == '#', cnt);
            return true;
        }
        case ':': {
            clear_pending(v);
            rec_abort(v);
            v->mode = VIM_COMMAND;
            v->cmd_len = 0;
            v->cmd_buf[0] = '\0';
            v->status_msg[0] = '\0';
            return true;
        }

        default: break;
    }

    // Standard motions
    const MotionResult m = eval_motion(v, b, key, cp, ctrl, cnt, page_lines, false, 0);
    if (m.ok) {
        apply_motion_or_op(v, b, m, out);
        return true;
    }

    // Unrecognized printable key in Normal mode: consume and clear pending state.
    clear_pending(v);
    rec_abort(v);
    return true;
}

} // namespace

void vim_init(VimState* v) {
    *v = {};
}

void vim_free(VimState* v) {
    vec_free(&v->yank_reg);
    vec_free(&v->cur_rec);
    vec_free(&v->last_rec);
    *v = {};
}

void vim_reset(VimState* v) {
    v->mode = VIM_NORMAL;
    v->count = 0;
    v->pending_op = 0;
    v->pending_prefix = 0;
    v->visual_anchor = 0;
    v->cmd_buf[0] = '\0';
    v->cmd_len = 0;
    v->search_backward = false;
    v->status_msg[0] = '\0';
    v->pending_display[0] = '\0';
    v->in_insert_group = false;
    v->cur_rec.count = 0;
    v->recording = false;
    v->replaying = false;
}

const char* vim_mode_name(u8 mode) {
    switch (mode) {
        case VIM_NORMAL:      return "NORMAL";
        case VIM_INSERT:      return "INSERT";
        case VIM_VISUAL:      return "VISUAL";
        case VIM_VISUAL_LINE: return "V-LINE";
        case VIM_COMMAND:     return "COMMAND";
        case VIM_SEARCH:      return "SEARCH";
        default:              return "NORMAL";
    }
}

// Contract: b->cursor stays at the exact logical Vim cursor byte offset;
// b->anchor is v->visual_anchor in VIM_VISUAL / VIM_VISUAL_LINE, or b->cursor in Normal/Command/Search.
// In VIM_INSERT, b->anchor is managed by TextBuf (allowing Shift+Arrow selection).
void vim_sync_selection(const VimState* v, TextBuf* b) {
    if (v->mode == VIM_VISUAL || v->mode == VIM_VISUAL_LINE) {
        b->anchor = min_u32(v->visual_anchor, b->text.count);
    } else if (v->mode != VIM_INSERT) {
        b->anchor = b->cursor;
    }
}

bool vim_handle_input(VimState* v, TextBuf* b, u16 key, u32 codepoint, bool ctrl, bool shift, bool alt,
                      u32 page_lines, const char* sys_clipboard, VimAction* out) {
    if (out) *out = {};
    if (ctrl && codepoint >= 'A' && codepoint <= 'Z') codepoint += 32u;

    bool consumed = false;
    switch (v->mode) {
        case VIM_NORMAL:
            consumed = handle_normal(v, b, key, codepoint, ctrl, shift, alt, page_lines, sys_clipboard, out);
            break;
        case VIM_INSERT:
            consumed = handle_insert(v, b, key, codepoint, ctrl, shift, alt, page_lines);
            break;
        case VIM_VISUAL:
        case VIM_VISUAL_LINE:
            consumed = handle_visual(v, b, key, codepoint, ctrl, alt, page_lines, sys_clipboard, out);
            break;
        case VIM_COMMAND:
        case VIM_SEARCH:
            consumed = handle_command_or_search(v, b, key, codepoint, ctrl, alt, out);
            break;
        default:
            v->mode = VIM_NORMAL;
            break;
    }

    vim_sync_selection(v, b);
    update_pending_display(v);
    return consumed;
}
