// Dear ImGui code editor canvas widget (ce/code_canvas.h).
#include "ce/code_canvas.h"
#include "ce/editor_files.h"
#include "zc/str.h"
#include "zc/timer.h"
#include "imgui_internal.h"
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {

constexpr u32 COMP_POPUP_ROWS = 10u;

struct Metrics {
    ImFont* font;
    ImFontBaked* baked;
    f32 font_sz;
    f32 space_w;
    f32 line_h;
    f32 scale;
    u32 tab_w;
    f32 gutter_w;
    f32 text_pad_l;
    f32 text_pad_r;
    f32 text_pad_t;
    f32 avail_text_w;
};

static f32 sc_px(f32 v, f32 scale) { return floorf(v * scale + 0.5f); }

static u64 fnv1a_bytes(const char* s, u32 n) {
    u64 h = 14695981039346656037ull;
    for (u32 i = 0; i < n; ++i) h = (h ^ (u8)s[i]) * 1099511628211ull;
    return h;
}

static u32 encode_utf8(u32 cp, char out[4]) {
    if (cp < 0x80u) { out[0] = (char)cp; return 1u; }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2u;
    }
    if (cp >= 0xD800u && cp <= 0xDFFFu) return 0u;
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3u;
    }
    if (cp <= 0x10FFFFu) {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        return 4u;
    }
    return 0u;
}

static bool is_bracket_char(char c) {
    return c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}';
}

static f32 char_advance(ImFontBaked* baked, f32 space_w, u32 tab_w, const char* text, u32 len, u32 off,
                        f32 cur_x, u32* out_next) {
    const u8 b = (u8)text[off];
    if (b == '\t') {
        if (out_next) *out_next = off + 1u;
        const f32 tab_px = space_w * (f32)tab_w;
        return tab_px > 0.0f ? (floorf(cur_x / tab_px) + 1.0f) * tab_px - cur_x : space_w * 4.0f;
    }
    if (b < 0x80u) {
        if (out_next) *out_next = off + 1u;
        return baked->GetCharAdvance((ImWchar)b);
    }
    unsigned int cp = 0;
    const int n = ImTextCharFromUtf8(&cp, text + off, text + len);
    if (out_next) *out_next = off + (n > 0 ? (u32)n : 1u);
    return baked->GetCharAdvance((ImWchar)cp);
}

static f32 measure_row_x(const Metrics& m, const char* text, u32 row_start, u32 stop_off) {
    f32 x = 0.0f;
    u32 i = row_start;
    while (i < stop_off) {
        u32 next = i + 1u;
        x += char_advance(m.baked, m.space_w, m.tab_w, text, stop_off, i, x, &next);
        i = next;
    }
    return x;
}

static ImU32 with_alpha(ImU32 col, f32 mul) {
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(col);
    v.w *= mul;
    return ImGui::ColorConvertFloat4ToU32(v);
}

// ---- Wrap & widest-line caches -----------------------------------------------------------------------------

struct WrapCtx {
    const Metrics* m;
    const char* text;
    f32 max_w;
    f32 ascii_adv[0x80];  // the wrap walks every byte it lays out, so ASCII skips the per-glyph font lookup
};

static void wrap_ctx_init(WrapCtx* w, const TextBuf* buf, const Metrics& m, f32 max_w) {
    w->m = &m;
    w->text = text_buf_cstr(buf);
    w->max_w = max_w;
    for (u32 c = 0; c < 0x80u; ++c) w->ascii_adv[c] = m.baked->GetCharAdvance((ImWchar)c);
}

// Appends the visual rows of line ln (bytes [ls, le)) to the row arrays. False when out of memory.
static bool wrap_line_rows(const WrapCtx& w, u32 ln, u32 ls, u32 le, Vec<u32>* rows_line, Vec<u32>* rows_start,
                           Vec<u32>* rows_end) {
    const Metrics& m = *w.m;
    const char* text = w.text;
    bool ok = true;
    auto push_row = [&](u32 s, u32 e) {
        ok = vec_push(rows_line, ln) && vec_push(rows_start, s) && vec_push(rows_end, e) && ok;
    };
    if (ls >= le) {
        push_row(ls, ls);
        return ok;
    }
    u32 pos = ls;
    while (pos < le) {
        u32 i = pos;
        u32 last_break = 0;
        f32 cx = 0.0f;
        bool wrapped = false;
        while (i < le) {
            u32 next_i = i + 1u;
            const u8 b = (u8)text[i];
            const f32 adv = (b < 0x80u && b != '\t')
                                ? w.ascii_adv[b]
                                : char_advance(m.baked, m.space_w, m.tab_w, text, le, i, cx, &next_i);
            if (i > pos && cx + adv > w.max_w) {
                const u32 cut = (last_break > pos) ? last_break : i;
                push_row(pos, cut);
                pos = cut;
                wrapped = true;
                break;
            }
            cx += adv;
            if (b == ' ' || b == '\t') last_break = next_i;
            i = next_i;
        }
        if (!wrapped) {
            push_row(pos, le);
            pos = le;
        }
    }
    return ok;
}

// Replaces v[at, at + remove_n) with src[0, n).
static bool splice_u32(Vec<u32>* v, u32 at, u32 remove_n, const u32* src, u32 n) {
    const u64 new_count = (u64)v->count - remove_n + n;
    if (new_count > 0xFFFFFFFFu || !vec_reserve(v, (u32)new_count)) return false;
    const u32 tail = v->count - at - remove_n;
    memmove(v->data + at + n, v->data + at + remove_n, (size_t)tail * sizeof(u32));
    if (n > 0) memcpy(v->data + at, src, (size_t)n * sizeof(u32));
    v->count = (u32)new_count;
    return true;
}

// Re-wraps only the lines touched by the buffer's last edit, given a cache built right before that edit (one
// edit_gen step). Rows of untouched lines are kept; those after the edit shift by the edit's line / byte delta.
// False leaves the cache inconsistent: the caller rebuilds it in full.
static bool rewrap_last_edit(CodeCanvas* cv, const TextBuf* buf, const WrapCtx& w) {
    const u32 lc = text_buf_line_count(buf);
    const u32 old_lc = cv->line_first_vrow.count;
    const u32 old_rows = cv->wrap_line.count;
    const u32 l0 = buf->last_edit_line;
    const u32 del = buf->last_edit_del_lines;
    const u32 ins = buf->last_edit_ins_lines;
    if ((u64)l0 + del >= old_lc || (u64)l0 + ins >= lc || (u64)old_lc - del + ins != lc) return false;
    if (cv->wrap_start.count != old_rows || cv->wrap_end.count != old_rows) return false;

    // Old lines [l0, l0 + del] became new lines [l0, l0 + ins].
    const u32 vr_a = cv->line_first_vrow.data[l0];
    const u32 vr_b = l0 + del + 1u < old_lc ? cv->line_first_vrow.data[l0 + del + 1u] : old_rows;
    if (vr_a > vr_b || vr_b > old_rows) return false;

    Vec<u32> rows_line = {}, rows_start = {}, rows_end = {}, firsts = {};
    bool ok = true;
    for (u32 ln = l0; ok && ln <= l0 + ins; ++ln) {
        ok = vec_push(&firsts, vr_a + rows_line.count) &&
             wrap_line_rows(w, ln, text_buf_line_start(buf, ln), text_buf_line_end(buf, ln), &rows_line,
                            &rows_start, &rows_end);
    }
    const u32 n = rows_line.count;
    ok = ok && splice_u32(&cv->wrap_line, vr_a, vr_b - vr_a, rows_line.data, n) &&
         splice_u32(&cv->wrap_start, vr_a, vr_b - vr_a, rows_start.data, n) &&
         splice_u32(&cv->wrap_end, vr_a, vr_b - vr_a, rows_end.data, n) &&
         splice_u32(&cv->line_first_vrow, l0, del + 1u, firsts.data, ins + 1u);
    if (ok) {
        // Deltas may be negative: u32 wrap-around arithmetic lands on the right values.
        const u32 line_delta = ins - del;
        const u32 byte_delta = buf->text.count - cv->wrap_text_bytes;
        const u32 row_delta = n - (vr_b - vr_a);
        for (u32 r = vr_a + n; r < cv->wrap_line.count; ++r) {
            cv->wrap_line.data[r] += line_delta;
            cv->wrap_start.data[r] += byte_delta;
            cv->wrap_end.data[r] += byte_delta;
        }
        for (u32 ln = l0 + ins + 1u; ln < lc; ++ln) cv->line_first_vrow.data[ln] += row_delta;
    }
    vec_free(&rows_line);
    vec_free(&rows_start);
    vec_free(&rows_end);
    vec_free(&firsts);
    return ok;
}

static void ensure_wrap_cache(CodeCanvas* cv, const TextBuf* buf, const Metrics& m, bool word_wrap) {
    if (!word_wrap) return;
    const f32 max_w = m.avail_text_w > m.space_w * 4.0f ? m.avail_text_w : m.space_w * 4.0f;
    const bool same_layout = cv->wrap_line.count > 0 && cv->wrap_gen != 0xFFFFFFFFFFFFFFFFull &&
                             cv->wrap_load_gen == buf->load_gen && cv->wrap_tab_w == m.tab_w &&
                             fabsf(cv->wrap_width - max_w) < 0.5f && fabsf(cv->wrap_font_sz - m.font_sz) < 0.05f;
    if (same_layout && cv->wrap_gen == buf->edit_gen) return;

    WrapCtx w;
    wrap_ctx_init(&w, buf, m, max_w);
    if (!(same_layout && cv->wrap_gen + 1u == buf->edit_gen && rewrap_last_edit(cv, buf, w))) {
        cv->wrap_line.count = 0;
        cv->wrap_start.count = 0;
        cv->wrap_end.count = 0;
        cv->line_first_vrow.count = 0;
        const u32 lc = text_buf_line_count(buf);
        bool ok = vec_reserve(&cv->line_first_vrow, lc) && vec_reserve(&cv->wrap_line, lc) &&
                  vec_reserve(&cv->wrap_start, lc) && vec_reserve(&cv->wrap_end, lc);
        for (u32 ln = 0; ok && ln < lc; ++ln) {
            ok = vec_push(&cv->line_first_vrow, cv->wrap_line.count) &&
                 wrap_line_rows(w, ln, text_buf_line_start(buf, ln), text_buf_line_end(buf, ln), &cv->wrap_line,
                                &cv->wrap_start, &cv->wrap_end);
        }
        if (!ok) {  // out of memory: no wrap rows means unwrapped layout (vrow_count / vrow_info fall back)
            cv->wrap_line.count = 0;
            cv->wrap_start.count = 0;
            cv->wrap_end.count = 0;
            cv->line_first_vrow.count = 0;
        }
    }
    cv->wrap_gen = buf->edit_gen;
    cv->wrap_load_gen = buf->load_gen;
    cv->wrap_text_bytes = buf->text.count;
    cv->wrap_tab_w = m.tab_w;
    cv->wrap_width = max_w;
    cv->wrap_font_sz = m.font_sz;
}

static u32 vrow_count(const CodeCanvas* cv, const TextBuf* buf, bool word_wrap) {
    if (word_wrap && cv->wrap_line.count > 0) return cv->wrap_line.count;
    return text_buf_line_count(buf);
}

static void vrow_info(const CodeCanvas* cv, const TextBuf* buf, bool word_wrap, u32 vr,
                      u32* out_line, u32* out_start, u32* out_end, bool* out_first) {
    if (word_wrap && vr < cv->wrap_line.count) {
        const u32 ln = cv->wrap_line.data[vr];
        *out_line = ln;
        *out_start = cv->wrap_start.data[vr];
        *out_end = cv->wrap_end.data[vr];
        *out_first = (vr == 0 || cv->wrap_line.data[vr - 1u] != ln);
        return;
    }
    const u32 lc = text_buf_line_count(buf);
    const u32 ln = vr < lc ? vr : (lc > 0 ? lc - 1u : 0u);
    *out_line = ln;
    *out_start = text_buf_line_start(buf, ln);
    *out_end = text_buf_line_end(buf, ln);
    *out_first = true;
}

static u32 vrow_of_offset(const CodeCanvas* cv, const TextBuf* buf, bool word_wrap, u32 off) {
    const u32 ln = text_buf_line_of(buf, off);
    if (!word_wrap || ln >= cv->line_first_vrow.count) return ln;
    u32 vr = cv->line_first_vrow.data[ln];
    while (vr + 1u < cv->wrap_line.count && cv->wrap_line.data[vr + 1u] == ln && off >= cv->wrap_start.data[vr + 1u]) {
        ++vr;
    }
    return vr;
}

static f32 estimate_max_line_width(CodeCanvas* cv, const TextBuf* buf, const Metrics& m, u32 first_vr, u32 last_vr) {
    const char* text = text_buf_cstr(buf);
    const u32 lc = text_buf_line_count(buf);
    if (cv->max_line_gen != buf->edit_gen || cv->max_line_idx >= lc) {
        u32 best_ln = 0;
        u32 best_bytes = 0;
        for (u32 ln = 0; ln < lc; ++ln) {
            const u32 len = text_buf_line_end(buf, ln) - text_buf_line_start(buf, ln);
            if (len > best_bytes) {
                best_bytes = len;
                best_ln = ln;
            }
        }
        cv->max_line_idx = best_ln;
        cv->max_line_bytes = best_bytes;
        cv->max_line_gen = buf->edit_gen;
    }
    f32 max_w = 0.0f;
    if (cv->max_line_bytes > 0 && cv->max_line_idx < lc) {
        max_w = measure_row_x(m, text, text_buf_line_start(buf, cv->max_line_idx),
                              text_buf_line_end(buf, cv->max_line_idx));
    }
    for (u32 vr = first_vr; vr < last_vr && vr < lc; ++vr) {
        const f32 w = measure_row_x(m, text, text_buf_line_start(buf, vr), text_buf_line_end(buf, vr));
        if (w > max_w) max_w = w;
    }
    return max_w;
}

// ---- Overlay scrollbars ------------------------------------------------------------------------------------

static f32 step_fade(f32 cur, bool want_visible, f32 dt) {
    const f32 target = want_visible ? 1.0f : 0.0f;
    const f32 speed = want_visible ? 12.0f : 4.0f;
    if (fabsf(target - cur) < 0.01f) return target;
    const f32 step = dt > 0.0f ? (dt * speed) : 1.0f;
    if (cur < target) return cur + step < target ? cur + step : target;
    return cur - step > target ? cur - step : target;
}

static bool draw_overlay_vscrollbar(CodeCanvas* cv, ImDrawList* dl, ImGuiID id, ImRect pane, f32* scroll_y,
                                    f32 max_scroll_y, f32 view_h, bool pane_hovered, const CodeCanvasTheme& th,
                                    f32 scale, bool* out_scrolled) {
    if (max_scroll_y < 1.0f || pane.GetHeight() <= sc_px(24.0f, scale)) return false;
    const ImGuiIO& io = ImGui::GetIO();
    const f32 hit_w = sc_px(12.0f, scale);
    const f32 margin = sc_px(2.0f, scale);
    const ImRect track(pane.Max.x - hit_w, pane.Min.y + margin, pane.Max.x, pane.Max.y - margin);
    const f32 track_len = track.GetHeight();
    const f32 total = view_h + max_scroll_y;
    f32 thumb_len = total > 0.0f ? track_len * view_h / total : track_len;
    const f32 min_len = sc_px(28.0f, scale) < track_len ? sc_px(28.0f, scale) : track_len;
    if (thumb_len < min_len) thumb_len = min_len;

    const f32 frac = ImSaturate(*scroll_y / max_scroll_y);
    const f32 thumb_y0 = track.Min.y + (track_len - thumb_len) * frac;
    const ImRect thumb(track.Min.x, thumb_y0, track.Max.x, thumb_y0 + thumb_len);

    const bool dragging = (cv->sb_drag_id == id);
    const bool over_track = track.Contains(io.MousePos) && (pane_hovered || dragging);
    bool consumed = false;

    if (dragging) {
        if (!io.MouseDown[0]) {
            cv->sb_drag_id = 0;
        } else {
            const f32 range = track_len - thumb_len;
            const f32 nf = range > 0.0f ? ImSaturate((io.MousePos.y - cv->sb_drag_grab - track.Min.y) / range) : 0.0f;
            *scroll_y = floorf(nf * max_scroll_y + 0.5f);
            if (out_scrolled) *out_scrolled = true;
            consumed = true;
        }
    } else if (over_track && io.MouseClicked[0] && cv->sb_drag_id == 0) {
        const bool on_thumb = io.MousePos.y >= thumb.Min.y && io.MousePos.y <= thumb.Max.y;
        cv->sb_drag_id = id;
        cv->sb_drag_grab = on_thumb ? (io.MousePos.y - thumb.Min.y) : (thumb_len * 0.5f);
        const f32 range = track_len - thumb_len;
        const f32 nf = range > 0.0f ? ImSaturate((io.MousePos.y - cv->sb_drag_grab - track.Min.y) / range) : 0.0f;
        *scroll_y = floorf(nf * max_scroll_y + 0.5f);
        if (out_scrolled) *out_scrolled = true;
        consumed = true;
    }

    const bool active_bar = dragging || over_track;
    cv->vsb_alpha = step_fade(cv->vsb_alpha, pane_hovered || active_bar || (out_scrolled && *out_scrolled), io.DeltaTime);
    if (cv->vsb_alpha > 0.0f) {
        const f32 th_w = sc_px(active_bar ? 7.0f : 4.0f, scale);
        const f32 edge = pane.Max.x - margin;
        const f32 nf = ImSaturate(*scroll_y / max_scroll_y);
        const f32 ty = track.Min.y + (track_len - thumb_len) * nf;
        if (active_bar && th.scrollbar_track) {
            dl->AddRectFilled(ImVec2(edge - th_w, track.Min.y), ImVec2(edge, track.Max.y),
                              with_alpha(th.scrollbar_track, cv->vsb_alpha), th_w * 0.5f);
        }
        const ImU32 bar_col = dragging ? th.scrollbar_active : (active_bar ? th.scrollbar_hovered : th.scrollbar);
        dl->AddRectFilled(ImVec2(edge - th_w, ty), ImVec2(edge, ty + thumb_len),
                          with_alpha(bar_col, cv->vsb_alpha), th_w * 0.5f);
    }
    return consumed || over_track;
}

static bool draw_overlay_hscrollbar(CodeCanvas* cv, ImDrawList* dl, ImGuiID id, ImRect pane, f32 left_x,
                                    f32* scroll_x, f32 max_scroll_x, f32 view_w, bool pane_hovered,
                                    const CodeCanvasTheme& th, f32 scale) {
    if (max_scroll_x < 1.0f || pane.Max.x - left_x <= sc_px(36.0f, scale)) return false;
    const ImGuiIO& io = ImGui::GetIO();
    const f32 hit_h = sc_px(12.0f, scale);
    const f32 margin = sc_px(2.0f, scale);
    const ImRect track(left_x + margin, pane.Max.y - hit_h, pane.Max.x - sc_px(12.0f, scale), pane.Max.y);
    const f32 track_len = track.GetWidth();
    const f32 total = view_w + max_scroll_x;
    f32 thumb_len = total > 0.0f ? track_len * view_w / total : track_len;
    const f32 min_len = sc_px(28.0f, scale) < track_len ? sc_px(28.0f, scale) : track_len;
    if (thumb_len < min_len) thumb_len = min_len;

    const f32 frac = ImSaturate(*scroll_x / max_scroll_x);
    const f32 thumb_x0 = track.Min.x + (track_len - thumb_len) * frac;
    const ImRect thumb(thumb_x0, track.Min.y, thumb_x0 + thumb_len, track.Max.y);

    const bool dragging = (cv->sb_drag_id == id);
    const bool over_track = track.Contains(io.MousePos) && (pane_hovered || dragging);
    bool consumed = false;

    if (dragging) {
        if (!io.MouseDown[0]) {
            cv->sb_drag_id = 0;
        } else {
            const f32 range = track_len - thumb_len;
            const f32 nf = range > 0.0f ? ImSaturate((io.MousePos.x - cv->sb_drag_grab - track.Min.x) / range) : 0.0f;
            *scroll_x = floorf(nf * max_scroll_x + 0.5f);
            consumed = true;
        }
    } else if (over_track && io.MouseClicked[0] && cv->sb_drag_id == 0) {
        const bool on_thumb = io.MousePos.x >= thumb.Min.x && io.MousePos.x <= thumb.Max.x;
        cv->sb_drag_id = id;
        cv->sb_drag_grab = on_thumb ? (io.MousePos.x - thumb.Min.x) : (thumb_len * 0.5f);
        const f32 range = track_len - thumb_len;
        const f32 nf = range > 0.0f ? ImSaturate((io.MousePos.x - cv->sb_drag_grab - track.Min.x) / range) : 0.0f;
        *scroll_x = floorf(nf * max_scroll_x + 0.5f);
        consumed = true;
    }

    const bool active_bar = dragging || over_track;
    cv->hsb_alpha = step_fade(cv->hsb_alpha, pane_hovered || active_bar, io.DeltaTime);
    if (cv->hsb_alpha > 0.0f) {
        const f32 th_h = sc_px(active_bar ? 7.0f : 4.0f, scale);
        const f32 edge = pane.Max.y - margin;
        const f32 nf = ImSaturate(*scroll_x / max_scroll_x);
        const f32 tx = track.Min.x + (track_len - thumb_len) * nf;
        if (active_bar && th.scrollbar_track) {
            dl->AddRectFilled(ImVec2(track.Min.x, edge - th_h), ImVec2(track.Max.x, edge),
                              with_alpha(th.scrollbar_track, cv->hsb_alpha), th_h * 0.5f);
        }
        const ImU32 bar_col = dragging ? th.scrollbar_active : (active_bar ? th.scrollbar_hovered : th.scrollbar);
        dl->AddRectFilled(ImVec2(tx, edge - th_h), ImVec2(tx + thumb_len, edge),
                          with_alpha(bar_col, cv->hsb_alpha), th_h * 0.5f);
    }
    return consumed || over_track;
}

// ---- Selection, Clipboard & Marks --------------------------------------------------------------------------

static bool compute_sel_range(const TextBuf* buf, const CodeCanvasOpts& o, u32* out_a, u32* out_b) {
    const char* text = text_buf_cstr(buf);
    const u32 len = buf->text.count;
    if (o.vim_enabled && o.vim && o.vim->mode == VIM_VISUAL) {
        const u32 anc = o.vim->visual_anchor <= len ? o.vim->visual_anchor : len;
        const u32 cur = buf->cursor <= len ? buf->cursor : len;
        const u32 a = anc < cur ? anc : cur;
        u32 b = anc < cur ? cur : anc;
        if (b < len) b = text_utf8_next(text, len, b);
        *out_a = a;
        *out_b = b;
        return b > a;
    }
    if (o.vim_enabled && o.vim && o.vim->mode == VIM_VISUAL_LINE) {
        u32 la = text_buf_line_of(buf, o.vim->visual_anchor);
        u32 lb = text_buf_line_of(buf, buf->cursor);
        if (la > lb) { const u32 tmp = la; la = lb; lb = tmp; }
        *out_a = text_buf_line_start(buf, la);
        *out_b = text_buf_line_end_incl_nl(buf, lb);
        return true;
    }
    return text_buf_sel_range(buf, out_a, out_b);
}

static void host_copy(const CodeCanvasHooks* hooks, const char* s) {
    if (hooks && hooks->copy) hooks->copy(hooks->user, s);
    else ImGui::SetClipboardText(s);
}

static const char* host_paste(const CodeCanvasHooks* hooks) {
    if (hooks && hooks->paste) return hooks->paste(hooks->user);
    return ImGui::GetClipboardText();
}

static void host_wake_in(const CodeCanvasHooks* hooks, f64 sec) {
    if (hooks && hooks->wake_in) hooks->wake_in(hooks->user, sec);
}

static void do_copy(CodeCanvas* cv, const TextBuf* buf, const CodeCanvasOpts& o, const CodeCanvasHooks* hooks) {
    if (o.vim_enabled && o.vim && (o.vim->mode == VIM_VISUAL || o.vim->mode == VIM_VISUAL_LINE)) {
        u32 a = 0, b = 0;
        if (compute_sel_range(buf, o, &a, &b) && b > a) {
            Vec<char> tmp = {};
            if (vec_append(&tmp, text_buf_cstr(buf) + a, b - a) && vec_push(&tmp, '\0')) {
                host_copy(hooks, tmp.data);
                cv->last_copied_hash = fnv1a_bytes(tmp.data, b - a);
                cv->copied_whole_line = (o.vim->mode == VIM_VISUAL_LINE);
            }
            vec_free(&tmp);
        }
        return;
    }
    Vec<char> tmp = {};
    bool whole_line = false;
    if (text_buf_copy_text(buf, &tmp, &whole_line)) {
        const u32 n = tmp.count;
        if (vec_push(&tmp, '\0')) {
            host_copy(hooks, tmp.data);
            cv->last_copied_hash = fnv1a_bytes(tmp.data, n);
            cv->copied_whole_line = whole_line;
        }
    }
    vec_free(&tmp);
}

static void do_cut(CodeCanvas* cv, TextBuf* buf, const CodeCanvasHooks* hooks) {
    Vec<char> tmp = {};
    bool whole_line = false;
    if (text_buf_cut_text(buf, &tmp, &whole_line)) {
        const u32 n = tmp.count;
        if (vec_push(&tmp, '\0')) {
            host_copy(hooks, tmp.data);
            cv->last_copied_hash = fnv1a_bytes(tmp.data, n);
            cv->copied_whole_line = whole_line;
        }
    }
    vec_free(&tmp);
}

static void do_paste(const CodeCanvas* cv, TextBuf* buf, const CodeCanvasHooks* hooks) {
    const char* clip = host_paste(hooks);
    if (!clip || !clip[0]) return;
    const u32 len = (u32)strlen(clip);
    const bool whole = cv->copied_whole_line && (fnv1a_bytes(clip, len) == cv->last_copied_hash);
    text_buf_paste_text(buf, clip, len, whole);
}

static bool line_has_error_mark(const TextBuf* buf, u32 li) {
    for (u32 i = 0; i < buf->marks.count; ++i) {
        if (buf->marks.data[i].line == li && buf->marks.data[i].sev == TEXT_MARK_ERROR) return true;
    }
    return false;
}

static void mark_span(const TextBuf* buf, const TextMark& m, u32* a, u32* b) {
    const u32 s = text_buf_line_start(buf, m.line);
    const u32 end = text_buf_line_end(buf, m.line);
    const char* text = text_buf_cstr(buf);
    if (m.col == UINT32_MAX || m.col >= end - s) {
        *a = text_buf_first_nonblank(buf, m.line);
        *b = end;
        if (m.col != UINT32_MAX && *a < end) *a = text_utf8_prev(text, end, end);
        return;
    }
    u32 i = s + m.col;
    while (i > s && ((u8)text[i] & 0xC0u) == 0x80u) --i;
    *a = i;
    if (hl_lang_is_ident_char(buf->hl_lang, text[i])) {
        while (i < end && hl_lang_is_ident_char(buf->hl_lang, text[i])) ++i;
        *b = i;
    } else {
        *b = text_utf8_next(text, end, i);
    }
}

static void draw_squiggle(ImDrawList* dl, f32 x0, f32 x1, f32 y, ImU32 col, f32 amp) {
    ImVec2 pts[256];
    u32 n = 0;
    const f32 step = amp * 1.5f;
    for (f32 x = x0; n < 256u; x += step) {
        const f32 cx = x < x1 ? x : x1;
        pts[n] = ImVec2(cx, (n & 1u) ? y - amp : y);
        ++n;
        if (cx >= x1) break;
    }
    if (n >= 2u) dl->AddPolyline(pts, (int)n, col, 1.0f);
}

// ---- Hit Testing & Keyboard --------------------------------------------------------------------------------

static u32 hit_test_canvas(const CodeCanvas* cv, const TextBuf* buf, const Metrics& m, bool word_wrap,
                           ImVec2 pane_pos, ImVec2 mouse) {
    const u32 total = vrow_count(cv, buf, word_wrap);
    if (total == 0) return 0u;
    const f32 rel_y = (mouse.y - (pane_pos.y + m.text_pad_t)) + cv->scroll_y;
    i32 vr = (i32)floorf(rel_y / m.line_h);
    if (vr < 0) vr = 0;
    if ((u32)vr >= total) vr = (i32)(total - 1u);

    u32 ln = 0, r_start = 0, r_end = 0;
    bool first = false;
    vrow_info(cv, buf, word_wrap, (u32)vr, &ln, &r_start, &r_end, &first);

    const f32 text_x0 = pane_pos.x + m.gutter_w + m.text_pad_l;
    const f32 target_x = (mouse.x - text_x0) + cv->scroll_x;
    if (target_x <= 0.0f) return r_start;

    const char* text = text_buf_cstr(buf);
    f32 cx = 0.0f;
    u32 i = r_start;
    while (i < r_end) {
        u32 next_i = i + 1u;
        const f32 adv = char_advance(m.baked, m.space_w, m.tab_w, text, r_end, i, cx, &next_i);
        if (target_x < cx + adv * 0.5f) return i;
        cx += adv;
        i = next_i;
    }
    return r_end;
}

static bool handle_completion_keys(CodeCanvas* cv, TextBuf* buf, ImGuiID canvas_id) {
    if (!cv->comp.open || cv->comp.count == 0) return false;
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl || io.KeyAlt) return false;

    auto kp = [&](ImGuiKey k, bool rep = true) {
        return ImGui::IsKeyPressed(k, rep ? ImGuiInputFlags_Repeat : ImGuiInputFlags_None, canvas_id);
    };

    if (kp(ImGuiKey_DownArrow)) { complete_move(&cv->comp, 1, COMP_POPUP_ROWS); return true; }
    if (kp(ImGuiKey_UpArrow)) { complete_move(&cv->comp, -1, COMP_POPUP_ROWS); return true; }
    if (kp(ImGuiKey_PageDown)) { complete_move(&cv->comp, (i32)COMP_POPUP_ROWS - 1, COMP_POPUP_ROWS); return true; }
    if (kp(ImGuiKey_PageUp)) { complete_move(&cv->comp, -(i32)COMP_POPUP_ROWS + 1, COMP_POPUP_ROWS); return true; }
    if (kp(ImGuiKey_Enter, false) || kp(ImGuiKey_KeypadEnter, false) || kp(ImGuiKey_Tab, false)) {
        complete_accept(&cv->comp, buf, (u32)(cv->comp.sel >= 0 ? cv->comp.sel : 0));
        return true;
    }
    if (kp(ImGuiKey_Escape, false)) {
        complete_close(&cv->comp);
        return true;
    }
    return false;
}

static bool handle_keyboard(CodeCanvas* cv, TextBuf* buf, const CodeCanvasOpts& o, const CodeCanvasHooks* hooks,
                            ImGuiID canvas_id, u32 page_lines, CodeCanvasEvents* ev) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool ctrl = io.KeyCtrl;
    const bool shift = io.KeyShift;
    const bool alt = io.KeyAlt;
    const f64 now_s = ImGui::GetTime();

    ImGui::SetNextFrameWantCaptureKeyboard(true);
    ImGui::SetKeyOwner(ImGuiKey_Tab, canvas_id, ImGuiInputFlags_LockThisFrame);
    ImGui::SetKeyOwner(ImGuiKey_Escape, canvas_id, ImGuiInputFlags_LockThisFrame);
    ImGui::SetKeyOwner(ImGuiKey_LeftAlt, canvas_id, ImGuiInputFlags_LockThisFrame);
    ImGui::SetKeyOwner(ImGuiKey_RightAlt, canvas_id, ImGuiInputFlags_LockThisFrame);

    auto kp = [&](ImGuiKey k, bool rep = true) -> bool {
        return ImGui::IsKeyPressed(k, rep ? ImGuiInputFlags_Repeat : ImGuiInputFlags_None, canvas_id);
    };

    CompleteOpts co = {};
    co.names = hooks ? hooks->names : nullptr;
    co.user = hooks ? hooks->names_user : nullptr;
    co.min_prefix = o.comp_min_prefix;

    bool any_input = false;
    bool typed_ident = false;

    if (o.vim_enabled && o.vim) {
        const bool allow_comp = o.allow_completion && !o.read_only && o.vim->mode == VIM_INSERT;
        if (allow_comp && handle_completion_keys(cv, buf, canvas_id)) return true;

        if (ctrl && !alt && !shift) {
            if (kp(ImGuiKey_C, false) && (o.vim->mode == VIM_VISUAL || o.vim->mode == VIM_VISUAL_LINE)) {
                do_copy(cv, buf, o, hooks);
                str_copy(ev->toast, sizeof(ev->toast), "Copied to clipboard");
                return true;
            }
            if (!o.read_only && kp(ImGuiKey_V, true) && o.vim->mode == VIM_INSERT) {
                do_paste(cv, buf, hooks);
                complete_close(&cv->comp);
                return true;
            }
            if (allow_comp && kp(ImGuiKey_Space, false)) {
                cv->comp.forced = true;
                complete_build(&cv->comp, buf, &co);
                return true;
            }
        }

        auto send_vim = [&](u16 vkey, u32 cp, bool c, bool s, bool a) {
            if (o.read_only && o.vim->mode == VIM_INSERT && vkey != VKEY_ESC) return;
            VimAction act = {};
            const char* clip = host_paste(hooks);
            if (vim_handle_input(o.vim, buf, vkey, cp, c, s, a, page_lines, clip, &act)) {
                any_input = true;
                if (act.kind != VIM_ACT_NONE) {
                    ev->vim_action_fired = true;
                    ev->vim_action = act;
                    if (act.kind == VIM_ACT_CLIP_YANK && o.vim->yank_reg.count > 0) {
                        Vec<char> tmp = {};
                        if (vec_append(&tmp, o.vim->yank_reg.data, o.vim->yank_reg.count) && vec_push(&tmp, '\0')) {
                            host_copy(hooks, tmp.data);
                            cv->last_copied_hash = fnv1a_bytes(tmp.data, o.vim->yank_reg.count);
                            cv->copied_whole_line = o.vim->yank_linewise;
                        }
                        vec_free(&tmp);
                    }
                }
                if (act.msg[0]) str_copy(ev->toast, sizeof(ev->toast), act.msg);
            }
        };

        if (kp(ImGuiKey_Escape, false)) {
            complete_close(&cv->comp);
            send_vim(VKEY_ESC, 0, ctrl, shift, alt);
        }
        if (kp(ImGuiKey_Enter) || kp(ImGuiKey_KeypadEnter)) send_vim(VKEY_ENTER, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_Backspace)) send_vim(VKEY_BACKSPACE, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_Delete)) send_vim(VKEY_DELETE, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_Tab)) send_vim(VKEY_TAB, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_LeftArrow)) send_vim(VKEY_LEFT, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_RightArrow)) send_vim(VKEY_RIGHT, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_UpArrow)) send_vim(VKEY_UP, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_DownArrow)) send_vim(VKEY_DOWN, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_Home)) send_vim(VKEY_HOME, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_End)) send_vim(VKEY_END, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_PageUp)) send_vim(VKEY_PAGEUP, 0, ctrl, shift, alt);
        if (kp(ImGuiKey_PageDown)) send_vim(VKEY_PAGEDOWN, 0, ctrl, shift, alt);

        if (ctrl && !alt) {
            for (int k = ImGuiKey_A; k <= ImGuiKey_Z; ++k) {
                if (kp((ImGuiKey)k)) send_vim(VKEY_NONE, (u32)('a' + (k - ImGuiKey_A)), true, shift, false);
            }
            if (kp(ImGuiKey_LeftBracket, false)) send_vim(VKEY_NONE, '[', true, shift, false);
        }

        if (!(ctrl && !alt)) {
            for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
                const u32 cp = (u32)io.InputQueueCharacters[i];
                if (cp >= 0x20u && cp != 0x7Fu) {
                    send_vim(VKEY_NONE, cp, false, shift, false);
                    if (o.vim->mode == VIM_INSERT && cp < 0x80u && hl_lang_is_ident_char(buf->hl_lang, (char)cp)) {
                        typed_ident = true;
                    }
                }
            }
        }
        if (allow_comp) complete_refresh(&cv->comp, buf, typed_ident, &co);
        else complete_close(&cv->comp);
        return any_input;
    }

    // ---- Standard VS Code keybindings ----
    const bool allow_comp = o.allow_completion && !o.read_only;
    if (allow_comp && handle_completion_keys(cv, buf, canvas_id)) return true;

    if (kp(ImGuiKey_Escape, false)) {
        if (cv->comp.open) { complete_close(&cv->comp); return true; }
        if (buf->anchor != buf->cursor) { text_buf_set_cursor(buf, buf->cursor, false); return true; }
    }

    if (ctrl && !alt) {
        if (!o.read_only && !shift && kp(ImGuiKey_Z)) { text_buf_undo(buf); complete_close(&cv->comp); return true; }
        if (!o.read_only && ((!shift && kp(ImGuiKey_Y)) || (shift && kp(ImGuiKey_Z)))) {
            text_buf_redo(buf); complete_close(&cv->comp); return true;
        }
        if (!shift && kp(ImGuiKey_A, false)) { text_buf_select_all(buf); complete_close(&cv->comp); return true; }
        if (!shift && kp(ImGuiKey_C, false)) { do_copy(cv, buf, o, hooks); return true; }
        if (!o.read_only && !shift && kp(ImGuiKey_X, false)) { do_cut(cv, buf, hooks); complete_close(&cv->comp); return true; }
        if (!o.read_only && !shift && kp(ImGuiKey_V)) { do_paste(cv, buf, hooks); complete_close(&cv->comp); return true; }
        if (!shift && kp(ImGuiKey_D, false)) { text_buf_select_word(buf, buf->cursor); return true; }
        if (!o.read_only && shift && kp(ImGuiKey_K)) { text_buf_delete_lines(buf); complete_close(&cv->comp); return true; }
        if (!o.read_only && !shift && kp(ImGuiKey_Slash, false)) {
            if (const char* pfx = editor_line_comment(buf->hl_lang)) {
                text_buf_toggle_comment(buf, pfx);
                complete_close(&cv->comp);
                return true;
            }
        }
        if (!o.read_only && (kp(ImGuiKey_Enter) || kp(ImGuiKey_KeypadEnter))) {
            if (shift) text_buf_insert_line_above(buf);
            else text_buf_insert_line_below(buf);
            complete_close(&cv->comp);
            return true;
        }
        if (!o.read_only && kp(ImGuiKey_Backspace)) { text_buf_delete_word_left(buf); any_input = true; }
        else if (!o.read_only && kp(ImGuiKey_Delete)) { text_buf_delete_word_right(buf); any_input = true; }
        else if (kp(ImGuiKey_Home)) { text_buf_move_doc_start(buf, shift); complete_close(&cv->comp); return true; }
        else if (kp(ImGuiKey_End)) { text_buf_move_doc_end(buf, shift); complete_close(&cv->comp); return true; }
        else if (kp(ImGuiKey_LeftArrow)) { text_buf_move_word_left(buf, shift); complete_close(&cv->comp); return true; }
        else if (kp(ImGuiKey_RightArrow)) { text_buf_move_word_right(buf, shift); complete_close(&cv->comp); return true; }
        else if (allow_comp && kp(ImGuiKey_Space, false)) {
            cv->comp.forced = true;
            complete_build(&cv->comp, buf, &co);
            return true;
        }
        if (allow_comp) complete_refresh(&cv->comp, buf, false, &co);
        return any_input;
    }

    if (alt && !ctrl && !o.read_only) {
        if (kp(ImGuiKey_UpArrow)) { text_buf_move_lines(buf, -1); complete_close(&cv->comp); return true; }
        if (kp(ImGuiKey_DownArrow)) { text_buf_move_lines(buf, 1); complete_close(&cv->comp); return true; }
        return false;
    }

    if (!o.read_only && kp(ImGuiKey_Tab)) { text_buf_indent(buf, shift); complete_close(&cv->comp); return true; }
    if (!o.read_only && (kp(ImGuiKey_Enter) || kp(ImGuiKey_KeypadEnter))) {
        text_buf_insert_newline(buf); complete_close(&cv->comp); return true;
    }
    if (!o.read_only && kp(ImGuiKey_Backspace)) { text_buf_backspace(buf, now_s); any_input = true; }
    if (!o.read_only && kp(ImGuiKey_Delete)) { text_buf_delete(buf, now_s); any_input = true; }
    if (kp(ImGuiKey_LeftArrow)) { text_buf_move_left(buf, shift); any_input = true; }
    if (kp(ImGuiKey_RightArrow)) { text_buf_move_right(buf, shift); any_input = true; }
    if (kp(ImGuiKey_UpArrow)) { text_buf_move_up(buf, shift); any_input = true; }
    if (kp(ImGuiKey_DownArrow)) { text_buf_move_down(buf, shift); any_input = true; }
    if (kp(ImGuiKey_Home)) { text_buf_move_home(buf, shift); any_input = true; }
    if (kp(ImGuiKey_End)) { text_buf_move_end(buf, shift); any_input = true; }
    if (kp(ImGuiKey_PageUp)) { text_buf_move_page(buf, -(i32)page_lines, shift); any_input = true; }
    if (kp(ImGuiKey_PageDown)) { text_buf_move_page(buf, (i32)page_lines, shift); any_input = true; }

    if (!o.read_only && io.InputQueueCharacters.Size > 0) {
        buf->auto_close_pairs = o.allow_auto_pairs;
        char utf8_batch[256];
        u32 blen = 0;
        for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
            const u32 cp = (u32)io.InputQueueCharacters[i];
            if (cp < 0x20u || cp == 0x7Fu) continue;
            if (cp == '}' || cp == ')' || cp == ']' || cp == '{' || cp == '(' || cp == '[' ||
                cp == '"' || cp == '\'' || cp == ':') {
                if (blen > 0) {
                    text_buf_insert_text(buf, utf8_batch, blen, TEXT_COAL_INSERT, now_s);
                    blen = 0;
                    any_input = true;
                }
                const char ech = (char)cp;
                text_buf_type_char(buf, &ech, 1u, now_s);
                any_input = true;
                continue;
            }
            if (blen + 4u >= sizeof(utf8_batch)) {
                text_buf_insert_text(buf, utf8_batch, blen, TEXT_COAL_INSERT, now_s);
                blen = 0;
                any_input = true;
            }
            blen += encode_utf8(cp, utf8_batch + blen);
            if (cp < 0x80u && hl_lang_is_ident_char(buf->hl_lang, (char)cp)) typed_ident = true;
        }
        if (blen > 0) {
            text_buf_insert_text(buf, utf8_batch, blen, TEXT_COAL_INSERT, now_s);
            any_input = true;
        }
    }

    if (allow_comp) complete_refresh(&cv->comp, buf, typed_ident, &co);
    else complete_close(&cv->comp);
    return any_input;
}

// ---- Completion Popup Rendering ----------------------------------------------------------------------------

static void draw_completion_popup(CodeCanvas* cv, TextBuf* buf, const char* id, const Metrics& m,
                                  ImVec2 caret, f32 word_x_off, ImGuiWindow* parent_win,
                                  const CodeCanvasTheme& th) {
    if (!cv->comp.open || cv->comp.count == 0) return;
    const ImGuiStyle& st = ImGui::GetStyle();
    const f32 row_h = ImGui::GetTextLineHeightWithSpacing();
    const u32 rows = cv->comp.count < COMP_POPUP_ROWS ? cv->comp.count : COMP_POPUP_ROWS;
    u32 widest = 16u;
    bool any_detail = false;
    for (u32 i = 0; i < cv->comp.count; ++i) {
        const u32 dlen = cv->comp.cands[i].detail_len;
        if (dlen > 0) any_detail = true;
        const u32 total_l = cv->comp.cands[i].len + (dlen > 0 ? (dlen + 2u) : 0u);
        if (total_l > widest) widest = total_l;
    }
    if (widest > 64u) widest = 64u;
    (void)any_detail;

    const ImVec2 pad(m.space_w * 0.5f, m.space_w * 0.4f);
    const f32 kind_w = m.space_w * 9.0f;
    const ImVec2 size((f32)widest * m.space_w + kind_w + pad.x * 2.0f + st.ScrollbarSize,
                      (f32)rows * row_h + pad.y * 2.0f);
    ImVec2 pos(caret.x - word_x_off - pad.x, caret.y + m.line_h);
    const ImGuiViewport* vp = parent_win->Viewport;
    if (pos.y + size.y > vp->WorkPos.y + vp->WorkSize.y) pos.y = caret.y - size.y;
    if (pos.x + size.x > vp->WorkPos.x + vp->WorkSize.x) pos.x = vp->WorkPos.x + vp->WorkSize.x - size.x;
    if (pos.x < vp->WorkPos.x) pos.x = vp->WorkPos.x;

    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, pad);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(st.ItemSpacing.x, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, th.popup_bg);
    ImGui::PushStyleColor(ImGuiCol_Border, th.popup_border);
    ImGui::PushStyleColor(ImGuiCol_Header, th.popup_sel_bg);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, th.popup_sel_bg);

    char name[96];
    snprintf(name, sizeof(name), "##ce_comp_%s", id);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    const ImGuiWindowFlags extra = cv->comp.count > COMP_POPUP_ROWS ? ImGuiWindowFlags_AlwaysVerticalScrollbar : 0;

    if (ImGui::Begin(name, nullptr, flags | extra)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        const f32 label_x = ImGui::GetContentRegionAvail().x - m.space_w * 8.0f;
        const char* buf_s = text_buf_cstr(buf);
        const u32 wn = buf->cursor >= cv->comp.word_start ? (buf->cursor - cv->comp.word_start) : 0u;
        const char* typed = buf_s + cv->comp.word_start;

        for (u32 i = 0; i < cv->comp.count; ++i) {
            ImGui::PushID((int)i);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##c", (i32)i == cv->comp.sel, 0, ImVec2(0.0f, row_h))) {
                complete_accept(&cv->comp, buf, i);
                cv->focus_request = true;
                ImGui::FocusWindow(parent_win);
            }
            if ((i32)i == cv->comp.sel && cv->comp.scroll) ImGui::SetScrollHereY();

            ImDrawList* dl = ImGui::GetWindowDrawList();
            const f32 ty = p.y + (row_h - ImGui::GetTextLineHeight()) * 0.5f;
            const CompleteCand& c = cv->comp.cands[i];
            const char* s = complete_cand_text(&cv->comp, i);
            u32 hl = 0;
            if (wn > 0 && c.tier <= COMP_TIER_CI_PREFIX && c.len >= wn) hl = wn;
            (void)typed;

            ImU32 base_col = th.popup_text;
            if (c.kind == COMP_SYMBOL) base_col = th.syntax[HL_FUNCTION];
            else if (c.kind == COMP_KEYWORD) base_col = th.syntax[HL_KEYWORD];
            else if (c.kind == COMP_TYPE) base_col = th.syntax[HL_TYPE];

            if (hl > 0) {
                dl->AddText(m.font, m.font_sz, ImVec2(p.x, ty), th.popup_hl, s, s + hl);
                const f32 hl_w = m.font->CalcTextSizeA(m.font_sz, FLT_MAX, 0.0f, s, s + hl).x;
                dl->AddText(m.font, m.font_sz, ImVec2(p.x + hl_w, ty), base_col, s + hl, s + c.len);
            } else {
                dl->AddText(m.font, m.font_sz, ImVec2(p.x, ty), base_col, s, s + c.len);
            }

            const char* det = complete_cand_detail(&cv->comp, i);
            if (det[0]) {
                const f32 name_w = m.font->CalcTextSizeA(m.font_sz, FLT_MAX, 0.0f, s, s + c.len).x;
                const f32 dx = p.x + name_w + m.space_w * 1.5f;
                if (dx < p.x + label_x - m.space_w * 2.0f) {
                    dl->AddText(m.font, m.font_sz, ImVec2(dx, ty), th.popup_dim, det);
                }
            }
            dl->AddText(m.font, m.font_sz, ImVec2(p.x + label_x, ty), th.popup_dim, complete_kind_label(c.kind));
            ImGui::PopID();
        }
        cv->comp.scroll = false;
    }
    ImGui::End();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(3);
}

}  // namespace

// ---- Public API --------------------------------------------------------------------------------------------

void code_canvas_init(CodeCanvas* cv) {
    if (!cv) return;
    *cv = {};
    cv->hl.dirty_from = UINT32_MAX;
    cv->hl.edit_gen = 0xFFFFFFFFFFFFFFFFull;
    cv->hl.vis_gen = 0xFFFFFFFFFFFFFFFFull;
    cv->wrap_gen = 0xFFFFFFFFFFFFFFFFull;
    cv->max_line_gen = 0xFFFFFFFFFFFFFFFFull;
    cv->seen_edit_gen = 0xFFFFFFFFFFFFFFFFull;
    cv->seen_load_gen = 0xFFFFFFFFFFFFFFFFull;
    cv->blink_t = timer_now();
}

void code_canvas_free(CodeCanvas* cv) {
    if (!cv) return;
    hl_cache_free(&cv->hl);
    complete_free(&cv->comp);
    vec_free(&cv->wrap_line);
    vec_free(&cv->wrap_start);
    vec_free(&cv->wrap_end);
    vec_free(&cv->line_first_vrow);
    *cv = {};
}

void code_canvas_reset_caches(CodeCanvas* cv) {
    if (!cv) return;
    hl_cache_reset(&cv->hl);
    complete_close(&cv->comp);
    cv->wrap_gen = 0xFFFFFFFFFFFFFFFFull;
    cv->max_line_gen = 0xFFFFFFFFFFFFFFFFull;
    cv->seen_edit_gen = 0xFFFFFFFFFFFFFFFFull;
    cv->seen_load_gen = 0xFFFFFFFFFFFFFFFFull;
}

void code_canvas_default_theme(CodeCanvasTheme* t, bool dark) {
    if (!t) return;
    *t = {};
    t->line_height_mult = 1.48f;
    t->ui_scale = 1.0f;
    if (dark) {
        t->bg = IM_COL32(28, 29, 34, 255);
        t->border_col = IM_COL32(64, 67, 78, 255);
        t->gutter_bg = IM_COL32(23, 24, 28, 255);
        t->gutter_border = IM_COL32(52, 55, 64, 255);
        t->line_num = IM_COL32(125, 132, 148, 180);
        t->line_num_cur = IM_COL32(226, 230, 238, 255);
        t->active_line_bg = IM_COL32(255, 255, 255, 12);
        t->sel_bg = IM_COL32(66, 133, 244, 80);
        t->cursor = IM_COL32(115, 178, 255, 255);
        t->cursor_text = IM_COL32(20, 22, 26, 255);
        t->bracket_bg = IM_COL32(115, 178, 255, 40);
        t->bracket_border = IM_COL32(115, 178, 255, 140);
        t->match_bg = IM_COL32(229, 179, 62, 50);
        t->cur_match_bg = IM_COL32(229, 179, 62, 110);
        t->cur_match_border = IM_COL32(229, 179, 62, 230);
        t->mark_error = IM_COL32(255, 107, 107, 255);
        t->mark_warn = IM_COL32(229, 179, 62, 255);
        t->popup_bg = IM_COL32(36, 38, 46, 255);
        t->popup_border = IM_COL32(76, 80, 94, 255);
        t->popup_sel_bg = IM_COL32(56, 88, 140, 220);
        t->popup_hl = IM_COL32(120, 190, 255, 255);
        t->popup_text = IM_COL32(226, 230, 238, 255);
        t->popup_dim = IM_COL32(148, 154, 168, 255);
        t->scrollbar = IM_COL32(160, 168, 184, 90);
        t->scrollbar_hovered = IM_COL32(180, 188, 204, 160);
        t->scrollbar_active = IM_COL32(200, 208, 224, 210);
        t->scrollbar_track = IM_COL32(255, 255, 255, 24);

        t->syntax[HL_TEXT] = IM_COL32(226, 230, 238, 255);
        t->syntax[HL_KEYWORD] = IM_COL32(198, 138, 248, 255);
        t->syntax[HL_TYPE] = IM_COL32(94, 212, 224, 255);
        t->syntax[HL_STRING] = IM_COL32(152, 214, 134, 255);
        t->syntax[HL_COMMENT] = IM_COL32(124, 132, 148, 255);
        t->syntax[HL_NUMBER] = IM_COL32(238, 174, 108, 255);
        t->syntax[HL_PUNCT] = IM_COL32(162, 170, 186, 255);
        t->syntax[HL_FUNCTION] = IM_COL32(114, 180, 252, 255);
        t->syntax[HL_PREPROC] = IM_COL32(232, 140, 194, 255);
        t->syntax[HL_TAG] = IM_COL32(240, 128, 138, 255);
        t->syntax[HL_ATTR] = IM_COL32(228, 196, 120, 255);
        t->syntax[HL_VARIABLE] = IM_COL32(240, 140, 146, 255);
        t->syntax[HL_ADDED] = IM_COL32(108, 203, 95, 255);
        t->syntax[HL_REMOVED] = IM_COL32(255, 107, 107, 255);
        t->syntax[HL_META] = IM_COL32(142, 152, 170, 255);
        t->syntax[HL_HEADING] = IM_COL32(114, 180, 252, 255);
    } else {
        t->bg = IM_COL32(255, 255, 255, 255);
        t->border_col = IM_COL32(204, 208, 216, 255);
        t->gutter_bg = IM_COL32(246, 247, 249, 255);
        t->gutter_border = IM_COL32(222, 226, 232, 255);
        t->line_num = IM_COL32(112, 120, 134, 180);
        t->line_num_cur = IM_COL32(31, 35, 40, 255);
        t->active_line_bg = IM_COL32(0, 0, 0, 9);
        t->sel_bg = IM_COL32(9, 105, 218, 56);
        t->cursor = IM_COL32(9, 105, 218, 255);
        t->cursor_text = IM_COL32(255, 255, 255, 255);
        t->bracket_bg = IM_COL32(9, 105, 218, 36);
        t->bracket_border = IM_COL32(9, 105, 218, 140);
        t->match_bg = IM_COL32(157, 93, 0, 44);
        t->cur_match_bg = IM_COL32(157, 93, 0, 92);
        t->cur_match_border = IM_COL32(157, 93, 0, 230);
        t->mark_error = IM_COL32(196, 43, 28, 255);
        t->mark_warn = IM_COL32(157, 93, 0, 255);
        t->popup_bg = IM_COL32(248, 249, 251, 255);
        t->popup_border = IM_COL32(200, 206, 216, 255);
        t->popup_sel_bg = IM_COL32(214, 230, 252, 255);
        t->popup_hl = IM_COL32(9, 105, 218, 255);
        t->popup_text = IM_COL32(31, 35, 40, 255);
        t->popup_dim = IM_COL32(96, 104, 116, 255);
        t->scrollbar = IM_COL32(80, 88, 102, 80);
        t->scrollbar_hovered = IM_COL32(80, 88, 102, 150);
        t->scrollbar_active = IM_COL32(60, 68, 82, 200);
        t->scrollbar_track = IM_COL32(0, 0, 0, 20);

        t->syntax[HL_TEXT] = IM_COL32(31, 35, 40, 255);
        t->syntax[HL_KEYWORD] = IM_COL32(130, 80, 223, 255);
        t->syntax[HL_TYPE] = IM_COL32(14, 116, 144, 255);
        t->syntax[HL_STRING] = IM_COL32(17, 109, 52, 255);
        t->syntax[HL_COMMENT] = IM_COL32(110, 119, 129, 255);
        t->syntax[HL_NUMBER] = IM_COL32(180, 83, 9, 255);
        t->syntax[HL_PUNCT] = IM_COL32(96, 104, 116, 255);
        t->syntax[HL_FUNCTION] = IM_COL32(9, 105, 218, 255);
        t->syntax[HL_PREPROC] = IM_COL32(191, 57, 137, 255);
        t->syntax[HL_TAG] = IM_COL32(207, 34, 46, 255);
        t->syntax[HL_ATTR] = IM_COL32(154, 103, 0, 255);
        t->syntax[HL_VARIABLE] = IM_COL32(207, 34, 46, 255);
        t->syntax[HL_ADDED] = IM_COL32(15, 123, 15, 255);
        t->syntax[HL_REMOVED] = IM_COL32(196, 43, 28, 255);
        t->syntax[HL_META] = IM_COL32(96, 104, 116, 255);
        t->syntax[HL_HEADING] = IM_COL32(9, 105, 218, 255);
    }
}

f32 code_canvas_y_for_line(const CodeCanvas* cv, const TextBuf* buf, u32 line) {
    if (!cv || !buf) return 0.0f;
    const f32 lh = cv->last_line_h > 1.0f ? cv->last_line_h : 20.0f;
    const f32 pt = cv->last_pad_t;
    const u32 lc = text_buf_line_count(buf);
    if (line >= lc) return pt + (f32)(cv->wrap_line.count ? cv->wrap_line.count : lc) * lh;
    if (cv->wrap_line.count > 0 && line < cv->line_first_vrow.count) {
        return pt + (f32)cv->line_first_vrow.data[line] * lh;
    }
    return pt + (f32)line * lh;
}

void code_canvas_state(const CodeCanvas* cv, const TextBuf* buf, char* out, u32 cap) {
    if (!out || !cap) return;
    if (!cv || !buf) { out[0] = 0; return; }
    u32 ln = 0, col = 0;
    text_buf_pos_of(buf, buf->cursor, &ln, &col);
    u32 sa = 0, sz = 0;
    text_buf_sel_range(buf, &sa, &sz);
    int n = snprintf(out, cap, "active=%d cur=%u:%u sel=%u lines=%u undo=%u/%u comp=%u marks=%u",
                     cv->active ? 1 : 0, ln + 1u, col + 1u, sz - sa, text_buf_line_count(buf),
                     buf->undo_pos, buf->undo.count, cv->comp.open ? cv->comp.count : 0u, buf->marks.count);
    if (cv->comp.open && cv->comp.count > 0 && n > 0 && (u32)n < cap) {
        const u32 idx = cv->comp.sel >= 0 ? (u32)cv->comp.sel : 0u;
        n += snprintf(out + n, cap - (u32)n, " first=\"%s\"", complete_cand_text(&cv->comp, idx));
    }
    if (n <= 0 || (u32)n + 10u >= cap) return;
    u32 w = (u32)n;
    const char* lead = " text=\"";
    for (const char* p = lead; *p && w + 1u < cap; ++p) out[w++] = *p;
    const char* txt = text_buf_cstr(buf);
    for (u32 i = 0; i < buf->text.count && w + 3u < cap; ++i) {
        const char c = txt[i];
        out[w++] = c == '\n' ? '|' : c == '"' ? '\'' : c;
    }
    out[w++] = '"';
    out[w] = '\0';
}

bool code_canvas_draw(CodeCanvas* cv, TextBuf* buf, const char* id, f32 w, f32 h,
                      const CodeCanvasTheme* theme_in, const CodeCanvasOpts* opts_in,
                      const CodeCanvasHooks* hooks, CodeCanvasEvents* out) {
    CodeCanvasEvents dummy = {};
    if (!out) out = &dummy;
    else *out = {};
    if (!cv || !buf || !id) return false;

    CodeCanvasTheme def_theme;
    if (!theme_in) {
        code_canvas_default_theme(&def_theme, true);
        theme_in = &def_theme;
    }
    const CodeCanvasTheme& th = *theme_in;
    CodeCanvasOpts o = opts_in ? *opts_in : CodeCanvasOpts{};
    const u64 gen_before = buf->edit_gen;

    const f32 scale = th.ui_scale > 0.0f ? th.ui_scale : 1.0f;
    Metrics m = {};
    m.font = th.mono ? th.mono : ImGui::GetFont();
    m.font_sz = th.font_size > 0.0f ? th.font_size : ImGui::GetFontSize();
    m.baked = m.font->GetFontBaked(m.font_sz);
    m.space_w = m.baked->GetCharAdvance((ImWchar)' ');
    if (m.space_w < 1.0f) m.space_w = m.font_sz * 0.6f;
    m.line_h = floorf(m.font_sz * (th.line_height_mult > 0.5f ? th.line_height_mult : 1.48f) + 0.5f);
    if (m.line_h < 1.0f) m.line_h = 1.0f;
    m.scale = scale;
    m.tab_w = buf->tab_width ? buf->tab_width : 4u;

    const u32 lc = text_buf_line_count(buf);
    if (o.show_gutter) {
        char digits_buf[16];
        snprintf(digits_buf, sizeof(digits_buf), "%u", lc);
        u32 digits = (u32)strlen(digits_buf);
        if (digits < 3u) digits = 3u;
        m.gutter_w = sc_px(m.space_w * (f32)(digits + 1u) + 16.0f * scale, 1.0f);
    } else {
        m.gutter_w = 0.0f;
    }
    m.text_pad_l = sc_px(10.0f, scale);
    m.text_pad_r = sc_px(14.0f, scale);
    m.text_pad_t = sc_px(6.0f, scale);

    if (cv->focus_request) ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, th.bg);
    if (th.border && th.border_col) ImGui::PushStyleColor(ImGuiCol_Border, th.border_col);
    const ImGuiChildFlags cflags = th.border ? ImGuiChildFlags_Borders : ImGuiChildFlags_None;
    const bool visible = ImGui::BeginChild(id, ImVec2(w, h), cflags,
                                           ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                           ImGuiWindowFlags_NoNav);
    if (th.border && th.border_col) ImGui::PopStyleColor();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    if (!visible) {
        ImGui::EndChild();
        return false;
    }

    ImGuiWindow* win = ImGui::GetCurrentWindow();
    ImGuiContext& g = *GImGui;
    const ImRect inner = win->InnerRect;
    const f32 pane_w = inner.GetWidth();
    const f32 pane_h = inner.GetHeight();
    if (pane_w <= 2.0f || pane_h <= 2.0f) {
        ImGui::EndChild();
        return false;
    }
    const ImVec2 pane_pos = inner.Min;
    m.avail_text_w = pane_w - m.gutter_w - m.text_pad_l - m.text_pad_r;
    if (m.avail_text_w < m.space_w * 4.0f) m.avail_text_w = m.space_w * 4.0f;

    const ImGuiID canvas_id = ImGui::GetID("##ce_canvas_id");
    if (cv->focus_request) {
        ImGui::SetWindowFocus();
        ImGui::ClearActiveID();
        cv->focus_request = false;
        cv->active = true;
        cv->scroll_to_cursor = true;
        cv->blink_t = timer_now();
    }

    char comp_name[96];
    snprintf(comp_name, sizeof(comp_name), "##ce_comp_%s", id);
    ImGuiWindow* comp_win = cv->comp.open ? ImGui::FindWindowByName(comp_name) : nullptr;
    const bool comp_hovered = comp_win && comp_win->WasActive && g.HoveredWindow == comp_win;
    const bool comp_focused = comp_win && g.NavWindow == comp_win;

    const bool any_popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    const bool win_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_None);
    const bool canvas_focused = !o.block_input && !any_popup && !ImGui::IsAnyItemActive() &&
                                (win_focused || comp_focused);
    cv->active = canvas_focused;
    const bool canvas_hovered = !o.block_input && !any_popup && !comp_hovered &&
                                ImGui::IsWindowHovered(ImGuiHoveredFlags_None) && inner.Contains(ImGui::GetIO().MousePos);

    ensure_wrap_cache(cv, buf, m, o.word_wrap);

    // ---- Keyboard ----
    if (canvas_focused) {
        u32 page_lines = (u32)(pane_h / m.line_h);
        if (page_lines < 1u) page_lines = 1u;
        const u32 prev_cur = buf->cursor;
        const bool typed = handle_keyboard(cv, buf, o, hooks, canvas_id, page_lines, out);
        if (typed || buf->edit_gen != gen_before || buf->cursor != prev_cur) {
            cv->blink_t = timer_now();
            cv->scroll_to_cursor = true;
        }
    } else {
        complete_close(&cv->comp);
    }

    if (buf->edit_gen != gen_before) {
        out->edited = true;
        ensure_wrap_cache(cv, buf, m, o.word_wrap);
    }

    // ---- Scroll bounds & cursor follow ----
    const u32 total_vrows = vrow_count(cv, buf, o.word_wrap);
    const f32 doc_h = m.text_pad_t + (f32)total_vrows * m.line_h;
    const f32 content_h = doc_h + pane_h * 0.30f;
    const f32 max_scroll_y = content_h > pane_h ? (content_h - pane_h) : 0.0f;
    cv->scroll_y = ImClamp(cv->scroll_y, 0.0f, max_scroll_y);
    cv->last_max_scroll_y = max_scroll_y;
    cv->last_doc_h = doc_h;
    cv->last_total_h = content_h;
    cv->last_line_h = m.line_h;
    cv->last_pad_t = m.text_pad_t;

    u32 first_vr = (u32)(cv->scroll_y > 0.0f ? floorf(cv->scroll_y / m.line_h) : 0.0f);
    u32 vis_rows = (u32)ceilf(pane_h / m.line_h) + 2u;
    u32 last_vr = first_vr + vis_rows;
    if (last_vr > total_vrows) last_vr = total_vrows;

    f32 max_scroll_x = 0.0f;
    if (!o.word_wrap) {
        const f32 max_w = estimate_max_line_width(cv, buf, m, first_vr, last_vr);
        const f32 total_w = max_w + m.space_w * 4.0f;
        max_scroll_x = total_w > m.avail_text_w ? (total_w - m.avail_text_w) : 0.0f;
        cv->scroll_x = ImClamp(cv->scroll_x, 0.0f, max_scroll_x);
    } else {
        cv->scroll_x = 0.0f;
    }

    if (cv->scroll_to_cursor) {
        const u32 cur_vr = vrow_of_offset(cv, buf, o.word_wrap, buf->cursor);
        u32 cln = 0, crs = 0, cre = 0;
        bool cfirst = false;
        vrow_info(cv, buf, o.word_wrap, cur_vr, &cln, &crs, &cre, &cfirst);
        const u32 clamp_cur = buf->cursor < crs ? crs : (buf->cursor > cre ? cre : buf->cursor);
        const f32 cur_x = measure_row_x(m, text_buf_cstr(buf), crs, clamp_cur);
        const f32 cur_y = (f32)cur_vr * m.line_h;
        f32 margin_y = m.line_h * 2.0f;
        if (margin_y > pane_h * 0.25f) margin_y = pane_h * 0.25f;

        const f32 old_sy = cv->scroll_y;
        if (cur_y < cv->scroll_y + margin_y) {
            cv->scroll_y = cur_y - margin_y;
        } else if (cur_y + m.line_h > cv->scroll_y + pane_h - m.text_pad_t - margin_y) {
            cv->scroll_y = cur_y + m.line_h - (pane_h - m.text_pad_t - margin_y);
        }
        cv->scroll_y = ImClamp(cv->scroll_y, 0.0f, max_scroll_y);
        if (fabsf(cv->scroll_y - old_sy) > 0.5f) out->scroll_changed = true;

        if (!o.word_wrap) {
            f32 margin_x = m.space_w * 6.0f;
            if (margin_x > m.avail_text_w * 0.25f) margin_x = m.avail_text_w * 0.25f;
            if (cur_x < cv->scroll_x + margin_x) cv->scroll_x = cur_x - margin_x;
            else if (cur_x + m.space_w > cv->scroll_x + m.avail_text_w - margin_x) {
                cv->scroll_x = cur_x + m.space_w - (m.avail_text_w - margin_x);
            }
            cv->scroll_x = ImClamp(cv->scroll_x, 0.0f, max_scroll_x);
        }
        cv->scroll_to_cursor = false;

        first_vr = (u32)(cv->scroll_y > 0.0f ? floorf(cv->scroll_y / m.line_h) : 0.0f);
        last_vr = first_vr + vis_rows;
        if (last_vr > total_vrows) last_vr = total_vrows;
    }

    // ---- Mouse wheel & selection ----
    const ImGuiIO& io = ImGui::GetIO();
    if (canvas_hovered) {
        if (io.MouseWheel != 0.0f) {
            if (io.KeyShift && !o.word_wrap) {
                cv->scroll_x = ImClamp(cv->scroll_x - io.MouseWheel * m.space_w * 6.0f, 0.0f, max_scroll_x);
            } else {
                const f32 old_sy = cv->scroll_y;
                cv->scroll_y = ImClamp(cv->scroll_y - io.MouseWheel * m.line_h * 3.0f, 0.0f, max_scroll_y);
                if (fabsf(cv->scroll_y - old_sy) > 0.5f) out->scroll_changed = true;
            }
        }
        if (io.MouseWheelH != 0.0f && !o.word_wrap) {
            cv->scroll_x = ImClamp(cv->scroll_x - io.MouseWheelH * m.space_w * 6.0f, 0.0f, max_scroll_x);
        }
    }

    const ImGuiID vsb_id = ImGui::GetID("##ce_vsb");
    const ImGuiID hsb_id = ImGui::GetID("##ce_hsb");
    if (!o.show_vscrollbar && cv->sb_drag_id == vsb_id) cv->sb_drag_id = 0;
    const bool on_vsb = o.show_vscrollbar && (max_scroll_y >= 1.0f) &&
        ImRect(inner.Max.x - sc_px(12.0f, scale), inner.Min.y, inner.Max.x, inner.Max.y).Contains(io.MousePos);
    const bool on_hsb = (!o.word_wrap && max_scroll_x >= 1.0f) &&
        ImRect(inner.Min.x + m.gutter_w, inner.Max.y - sc_px(12.0f, scale), inner.Max.x, inner.Max.y).Contains(io.MousePos);
    const bool sb_busy = (cv->sb_drag_id == vsb_id || cv->sb_drag_id == hsb_id || on_vsb || on_hsb);

    if (canvas_hovered && !sb_busy) {
        ImGui::SetMouseCursor(io.MousePos.x >= pane_pos.x + m.gutter_w ? ImGuiMouseCursor_TextInput : ImGuiMouseCursor_Arrow);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            ImGui::SetWindowFocus();
            complete_close(&cv->comp);
            cv->blink_t = timer_now();
            const u32 off = hit_test_canvas(cv, buf, m, o.word_wrap, pane_pos, io.MousePos);
            if (o.show_gutter && io.MousePos.x < pane_pos.x + m.gutter_w) {
                const u32 ln = text_buf_line_of(buf, off);
                text_buf_select_line(buf, ln);
                if (o.vim_enabled && o.vim && o.vim->mode == VIM_NORMAL) {
                    o.vim->mode = VIM_VISUAL_LINE;
                    o.vim->visual_anchor = text_buf_line_start(buf, ln);
                }
            } else {
                const int clicks = io.MouseClickedCount[0];
                if (clicks >= 3) {
                    const u32 ln = text_buf_line_of(buf, off);
                    text_buf_select_line(buf, ln);
                    if (o.vim_enabled && o.vim && o.vim->mode != VIM_INSERT) {
                        o.vim->mode = VIM_VISUAL_LINE;
                        o.vim->visual_anchor = text_buf_line_start(buf, ln);
                    }
                } else if (clicks == 2) {
                    text_buf_select_word(buf, off);
                    if (o.vim_enabled && o.vim && o.vim->mode != VIM_INSERT && buf->anchor != buf->cursor) {
                        o.vim->mode = VIM_VISUAL;
                        o.vim->visual_anchor = buf->anchor;
                    }
                } else {
                    if (o.vim_enabled && o.vim && o.vim->mode != VIM_INSERT && o.vim->mode != VIM_NORMAL && !io.KeyShift) {
                        o.vim->mode = VIM_NORMAL;
                        o.vim->cmd_len = 0;
                        o.vim->cmd_buf[0] = 0;
                    }
                    if (o.vim_enabled && o.vim && io.KeyShift && o.vim->mode == VIM_NORMAL) {
                        o.vim->mode = VIM_VISUAL;
                        o.vim->visual_anchor = buf->cursor;
                    }
                    text_buf_set_cursor(buf, off, io.KeyShift);
                }
            }
            cv->dragging_sel = true;
        }
    }

    if (cv->dragging_sel) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (io.MousePos.y < pane_pos.y) {
                const f32 d = (pane_pos.y - io.MousePos.y) * 0.25f + 2.0f;
                cv->scroll_y = ImClamp(cv->scroll_y - d, 0.0f, max_scroll_y);
                out->scroll_changed = true;
                host_wake_in(hooks, 1.0 / 60.0);
            } else if (io.MousePos.y > pane_pos.y + pane_h) {
                const f32 d = (io.MousePos.y - (pane_pos.y + pane_h)) * 0.25f + 2.0f;
                cv->scroll_y = ImClamp(cv->scroll_y + d, 0.0f, max_scroll_y);
                out->scroll_changed = true;
                host_wake_in(hooks, 1.0 / 60.0);
            }
            if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f ||
                io.MousePos.y < pane_pos.y || io.MousePos.y > pane_pos.y + pane_h) {
                const u32 off = hit_test_canvas(cv, buf, m, o.word_wrap, pane_pos, io.MousePos);
                if (off != buf->cursor) {
                    if (o.vim_enabled && o.vim && o.vim->mode == VIM_NORMAL) {
                        o.vim->mode = VIM_VISUAL;
                        o.vim->visual_anchor = buf->anchor;
                    }
                    text_buf_set_cursor(buf, off, true);
                    cv->blink_t = timer_now();
                }
            }
        } else {
            cv->dragging_sel = false;
        }
    }

    // ---- Context menu ----
    if (o.show_context_menu && ImGui::BeginPopupContextWindow("##ce_ctx", ImGuiPopupFlags_MouseButtonRight)) {
        const bool has_any_sel = (buf->anchor != buf->cursor) ||
                                 (o.vim_enabled && o.vim && (o.vim->mode == VIM_VISUAL || o.vim->mode == VIM_VISUAL_LINE));
        if (!o.read_only && ImGui::MenuItem("Cut", "Ctrl+X")) {
            do_cut(cv, buf, hooks); cv->scroll_to_cursor = true; cv->focus_request = true;
        }
        if (ImGui::MenuItem("Copy", "Ctrl+C", false, has_any_sel || !o.vim_enabled)) {
            do_copy(cv, buf, o, hooks); cv->focus_request = true;
        }
        if (!o.read_only && ImGui::MenuItem("Paste", "Ctrl+V")) {
            do_paste(cv, buf, hooks); cv->scroll_to_cursor = true; cv->focus_request = true;
        }
        if (ImGui::MenuItem("Select All", "Ctrl+A")) {
            text_buf_select_all(buf);
            if (o.vim_enabled && o.vim && o.vim->mode == VIM_NORMAL) {
                o.vim->mode = VIM_VISUAL;
                o.vim->visual_anchor = 0;
            }
            cv->focus_request = true;
        }
        if (!o.read_only) {
            ImGui::Separator();
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, buf->undo_pos > 0)) {
                text_buf_undo(buf); cv->scroll_to_cursor = true; cv->focus_request = true;
            }
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, buf->undo_pos < buf->undo.count)) {
                text_buf_redo(buf); cv->scroll_to_cursor = true; cv->focus_request = true;
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Find", "Ctrl+F")) out->context_menu_find = true;
        if (ImGui::MenuItem("Go to Line...", "Ctrl+G")) out->context_menu_goto = true;
        ImGui::EndPopup();
    }

    // ---- Incremental syntax cache update ----
    first_vr = (u32)(cv->scroll_y > 0.0f ? floorf(cv->scroll_y / m.line_h) : 0.0f);
    last_vr = first_vr + vis_rows;
    if (last_vr > total_vrows) last_vr = total_vrows;

    u32 vis_ln_first = 0, vis_ln_last = lc;
    if (first_vr < last_vr) {
        u32 d0 = 0, d1 = 0; bool df = false;
        vrow_info(cv, buf, o.word_wrap, first_vr, &vis_ln_first, &d0, &d1, &df);
        vrow_info(cv, buf, o.word_wrap, last_vr - 1u, &vis_ln_last, &d0, &d1, &df);
        ++vis_ln_last;
        if (vis_ln_last > lc) vis_ln_last = lc;
    }

    if (cv->seen_load_gen != buf->load_gen) {
        hl_cache_reset(&cv->hl);
        cv->seen_load_gen = buf->load_gen;
        cv->seen_edit_gen = buf->edit_gen;
    } else if (cv->seen_edit_gen != buf->edit_gen) {
        if (buf->edit_gen == cv->seen_edit_gen + 1ull) {
            hl_cache_invalidate(&cv->hl, buf->last_edit_line, buf->last_edit_del_lines, buf->last_edit_ins_lines);
        } else {
            hl_cache_reset(&cv->hl);
        }
        cv->seen_edit_gen = buf->edit_gen;
    }
    hl_cache_prepare(&cv->hl, buf->hl_lang, text_buf_cstr(buf), buf->text.count,
                     buf->lines.data, lc, buf->edit_gen, vis_ln_first, vis_ln_last);

    // ---- Rendering ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* text = text_buf_cstr(buf);
    const u32 text_len = buf->text.count;
    const u32 cur_line = text_buf_line_of(buf, buf->cursor);
    const f32 text_x0 = pane_pos.x + m.gutter_w + m.text_pad_l;
    const f32 text_y_off = floorf((m.line_h - m.font_sz) * 0.5f);

    if (o.show_gutter) {
        dl->AddRectFilled(pane_pos, ImVec2(pane_pos.x + m.gutter_w, pane_pos.y + pane_h), th.gutter_bg);
        dl->AddLine(ImVec2(pane_pos.x + m.gutter_w, pane_pos.y), ImVec2(pane_pos.x + m.gutter_w, pane_pos.y + pane_h),
                    th.gutter_border);
    }

    u32 sel_a = 0, sel_b = 0;
    const bool has_sel = compute_sel_range(buf, o, &sel_a, &sel_b);
    const bool is_vis_line = o.vim_enabled && o.vim && o.vim->mode == VIM_VISUAL_LINE;
    u32 vis_la = 0, vis_lb = 0;
    if (is_vis_line) {
        vis_la = text_buf_line_of(buf, o.vim->visual_anchor);
        vis_lb = cur_line;
        if (vis_la > vis_lb) { const u32 tmp = vis_la; vis_la = vis_lb; vis_lb = tmp; }
    }

    u32 br_a = 0, br_b = 0;
    bool has_bracket = false;
    if (text_buf_find_matching_bracket(buf, buf->cursor, &br_b)) {
        if (buf->cursor < text_len && is_bracket_char(text[buf->cursor])) {
            br_a = buf->cursor;
            has_bracket = true;
        } else if (buf->cursor > 0 && is_bracket_char(text[buf->cursor - 1u])) {
            br_a = buf->cursor - 1u;
            has_bracket = true;
        }
    }

    u32 first_match_idx = 0;
    if (o.show_search_matches && o.search && o.search->matches.count > 0 && first_vr < total_vrows) {
        u32 dln = 0, vis_start_off = 0, dend = 0; bool df = false;
        vrow_info(cv, buf, o.word_wrap, first_vr, &dln, &vis_start_off, &dend, &df);
        u32 lo = 0, hi = o.search->matches.count;
        while (lo < hi) {
            const u32 mid = (lo + hi) / 2u;
            if (o.search->matches.data[mid].start + o.search->matches.data[mid].len <= vis_start_off) lo = mid + 1u;
            else hi = mid;
        }
        first_match_idx = lo;
    }

    const f32 clip_x0 = pane_pos.x + m.gutter_w + (o.show_gutter ? 1.0f : 0.0f);
    const f32 clip_x1 = pane_pos.x + pane_w;
    dl->PushClipRect(ImVec2(clip_x0, pane_pos.y), ImVec2(clip_x1, pane_pos.y + pane_h), true);

    for (u32 vr = first_vr; vr < last_vr; ++vr) {
        u32 ln = 0, r_start = 0, r_end = 0;
        bool is_first = false;
        vrow_info(cv, buf, o.word_wrap, vr, &ln, &r_start, &r_end, &is_first);
        const f32 ry = floorf(pane_pos.y + m.text_pad_t + (f32)vr * m.line_h - cv->scroll_y);

        if (ln == cur_line && th.active_line_bg) {
            dl->AddRectFilled(ImVec2(clip_x0, ry), ImVec2(clip_x1, ry + m.line_h), th.active_line_bg);
        }

        if (has_sel) {
            if (is_vis_line) {
                if (ln >= vis_la && ln <= vis_lb) {
                    dl->AddRectFilled(ImVec2(clip_x0, ry), ImVec2(clip_x1, ry + m.line_h), th.sel_bg);
                }
            } else if (sel_b > r_start && sel_a <= r_end) {
                const u32 sa = sel_a > r_start ? sel_a : r_start;
                const u32 sb = sel_b < r_end ? sel_b : r_end;
                const f32 xa = text_x0 - cv->scroll_x + measure_row_x(m, text, r_start, sa);
                f32 xb = text_x0 - cv->scroll_x + measure_row_x(m, text, r_start, sb);
                if (sel_b > r_end && r_end == text_buf_line_end(buf, ln)) xb += m.space_w * 0.65f;
                if (xb > xa) dl->AddRectFilled(ImVec2(xa, ry), ImVec2(xb, ry + m.line_h), th.sel_bg);
            }
        }

        if (o.show_search_matches && o.search && o.search->matches.count > 0) {
            for (u32 mi = first_match_idx; mi < o.search->matches.count; ++mi) {
                const TextMatch& tm = o.search->matches.data[mi];
                if (tm.start >= r_end) break;
                if (tm.start + tm.len <= r_start) { first_match_idx = mi + 1u; continue; }
                const u32 ma = tm.start > r_start ? tm.start : r_start;
                const u32 mb = (tm.start + tm.len) < r_end ? (tm.start + tm.len) : r_end;
                const f32 xa = text_x0 - cv->scroll_x + measure_row_x(m, text, r_start, ma);
                const f32 xb = text_x0 - cv->scroll_x + measure_row_x(m, text, r_start, mb);
                const bool is_cur = ((i32)mi == o.search->current);
                dl->AddRectFilled(ImVec2(xa, ry + 1.0f), ImVec2(xb, ry + m.line_h - 1.0f),
                                  is_cur ? th.cur_match_bg : th.match_bg, 2.0f);
                if (is_cur) dl->AddRect(ImVec2(xa, ry + 1.0f), ImVec2(xb, ry + m.line_h - 1.0f), th.cur_match_border, 2.0f);
            }
        }

        if (has_bracket) {
            const u32 brs[2] = { br_a, br_b };
            for (int bi = 0; bi < 2; ++bi) {
                const u32 bo = brs[bi];
                if (bo >= r_start && bo < r_end) {
                    const f32 rel_x = measure_row_x(m, text, r_start, bo);
                    const f32 xa = text_x0 - cv->scroll_x + rel_x;
                    u32 next_bo = bo + 1u;
                    const f32 adv = char_advance(m.baked, m.space_w, m.tab_w, text, r_end, bo, rel_x, &next_bo);
                    dl->AddRectFilled(ImVec2(xa, ry + 1.0f), ImVec2(xa + adv, ry + m.line_h - 1.0f), th.bracket_bg, 2.0f);
                    dl->AddRect(ImVec2(xa, ry + 1.0f), ImVec2(xa + adv, ry + m.line_h - 1.0f), th.bracket_border, 2.0f);
                }
            }
        }

        // Syntax-highlighted text slices from incremental HlCache
        u32 sp = (ln >= cv->hl.vis_first && ln < cv->hl.vis_last &&
                  (ln - cv->hl.vis_first) < cv->hl.vis_line_first.count)
                     ? cv->hl.vis_line_first.data[ln - cv->hl.vis_first]
                     : cv->hl.vis_spans.count;
        while (sp < cv->hl.vis_spans.count && cv->hl.vis_spans.data[sp].start + cv->hl.vis_spans.data[sp].len <= r_start) ++sp;

        f32 rx = 0.0f;
        u32 i = r_start;
        while (i < r_end) {
            if (text_x0 - cv->scroll_x + rx > clip_x1) break;
            while (sp < cv->hl.vis_spans.count && cv->hl.vis_spans.data[sp].start + cv->hl.vis_spans.data[sp].len <= i) ++sp;

            u8 cls = HL_TEXT;
            u32 seg_end = r_end;
            if (sp < cv->hl.vis_spans.count) {
                const HlSpan& hsp = cv->hl.vis_spans.data[sp];
                if (hsp.start <= i) {
                    cls = hsp.cls;
                    if (hsp.start + hsp.len < seg_end) seg_end = hsp.start + hsp.len;
                } else if (hsp.start < seg_end) {
                    seg_end = hsp.start;
                }
            }

            if (text[i] == '\t') {
                u32 next_i = i + 1u;
                rx += char_advance(m.baked, m.space_w, m.tab_w, text, r_end, i, rx, &next_i);
                i = next_i;
                continue;
            }

            u32 j = i;
            while (j < seg_end && text[j] != '\t') ++j;
            if (j == i) j = i + 1u;

            const f32 draw_x = text_x0 - cv->scroll_x + rx;
            const f32 seg_w = measure_row_x(m, text, i, j);
            if (draw_x + seg_w >= clip_x0) {
                const ImU32 col = th.syntax[cls < HL_CLASS_COUNT ? cls : 0];
                dl->AddText(m.font, m.font_sz, ImVec2(draw_x, ry + text_y_off), col, text + i, text + j);
            }
            rx += seg_w;
            i = j;
        }
    }

    // Diagnostic squiggles (on logical lines)
    bool show_marks_tip = false;
    u32 hover_mark_line = UINT32_MAX;
    if (buf->marks.count > 0) {
        if (canvas_hovered && io.MousePos.y >= pane_pos.y + m.text_pad_t) {
            const f32 rel_y = (io.MousePos.y - (pane_pos.y + m.text_pad_t)) + cv->scroll_y;
            const u32 vr = (u32)floorf(rel_y / m.line_h);
            if (vr < total_vrows) {
                u32 d0 = 0, d1 = 0; bool df = false;
                vrow_info(cv, buf, o.word_wrap, vr, &hover_mark_line, &d0, &d1, &df);
            }
        }
        for (u32 i = 0; i < buf->marks.count; ++i) {
            const TextMark& mk = buf->marks.data[i];
            if (mk.line < vis_ln_first || mk.line >= vis_ln_last) continue;
            u32 ma = 0, mb = 0;
            mark_span(buf, mk, &ma, &mb);
            const u32 vr = vrow_of_offset(cv, buf, o.word_wrap, ma);
            if (vr < first_vr || vr >= last_vr) continue;
            u32 dln = 0, rs = 0, re = 0; bool df = false;
            vrow_info(cv, buf, o.word_wrap, vr, &dln, &rs, &re, &df);
            if (ma < rs) ma = rs;
            if (mb > re) mb = re;
            const f32 x0 = text_x0 - cv->scroll_x + measure_row_x(m, text, rs, ma);
            const f32 x1 = ImMax(text_x0 - cv->scroll_x + measure_row_x(m, text, rs, mb), x0 + m.space_w);
            const f32 y = floorf(pane_pos.y + m.text_pad_t + (f32)vr * m.line_h - cv->scroll_y) + m.line_h - 2.0f;
            const ImU32 mcol = (mk.sev == TEXT_MARK_ERROR) ? th.mark_error : th.mark_warn;
            draw_squiggle(dl, x0, x1, y, mcol, ImMax(1.5f, floorf(m.space_w * 0.2f)));
            if (mk.line == hover_mark_line &&
                ((o.show_gutter && io.MousePos.x < pane_pos.x + m.gutter_w) ||
                 (io.MousePos.x >= x0 && io.MousePos.x < x1))) {
                show_marks_tip = true;
            }
        }
    }

    // Cursor & IME
    ImVec2 caret_pos(text_x0, pane_pos.y + m.text_pad_t);
    f32 word_x_off = 0.0f;
    {
        const u32 cur_vr = vrow_of_offset(cv, buf, o.word_wrap, buf->cursor);
        u32 cln = 0, crs = 0, cre = 0; bool cfirst = false;
        vrow_info(cv, buf, o.word_wrap, cur_vr, &cln, &crs, &cre, &cfirst);
        const u32 clamp_cur = buf->cursor < crs ? crs : (buf->cursor > cre ? cre : buf->cursor);
        const f32 rel_cx = measure_row_x(m, text, crs, clamp_cur);
        const f32 cx = floorf(text_x0 - cv->scroll_x + rel_cx);
        const f32 cy = floorf(pane_pos.y + m.text_pad_t + (f32)cur_vr * m.line_h - cv->scroll_y);
        caret_pos = ImVec2(cx, cy);
        if (cv->comp.open && cv->comp.word_start >= crs && cv->comp.word_start <= clamp_cur) {
            word_x_off = rel_cx - measure_row_x(m, text, crs, cv->comp.word_start);
        }

        if (cur_vr >= first_vr && cur_vr < last_vr) {
            const bool block_cursor = o.vim_enabled && o.vim &&
                                      (o.vim->mode == VIM_NORMAL || o.vim->mode == VIM_VISUAL || o.vim->mode == VIM_VISUAL_LINE);
            if (canvas_focused) {
                bool show_cur = true;
                if (o.blink_cursor) {
                    const f64 elapsed = timer_now() - cv->blink_t;
                    const f64 phase = fmod(elapsed >= 0.0 ? elapsed : 0.0, 1.0);
                    show_cur = phase < 0.58;
                    const f64 next_flip = show_cur ? (0.58 - phase) : (1.0 - phase);
                    host_wake_in(hooks, next_flip + 0.01);
                }
                if (show_cur) {
                    if (block_cursor) {
                        f32 cw = m.space_w;
                        u32 next_ch = clamp_cur;
                        bool has_glyph = false;
                        if (clamp_cur < cre && text[clamp_cur] != '\t') {
                            cw = char_advance(m.baked, m.space_w, m.tab_w, text, cre, clamp_cur, rel_cx, &next_ch);
                            if (cw < m.space_w * 0.5f) cw = m.space_w;
                            has_glyph = (next_ch > clamp_cur);
                        }
                        dl->AddRectFilled(ImVec2(cx, cy + 1.0f), ImVec2(cx + cw, cy + m.line_h - 1.0f),
                                          with_alpha(th.cursor, 0.72f), 1.0f);
                        if (has_glyph) {
                            dl->AddText(m.font, m.font_sz, ImVec2(cx, cy + text_y_off), th.cursor_text,
                                        text + clamp_cur, text + next_ch);
                        }
                    } else {
                        dl->AddRectFilled(ImVec2(cx, cy + 1.0f), ImVec2(cx + sc_px(2.0f, scale), cy + m.line_h - 1.0f),
                                          th.cursor);
                    }
                }
            } else {
                if (block_cursor) {
                    dl->AddRect(ImVec2(cx, cy + 1.0f), ImVec2(cx + m.space_w, cy + m.line_h - 1.0f),
                                with_alpha(th.cursor, 0.45f), 1.0f);
                } else {
                    dl->AddRectFilled(ImVec2(cx, cy + 1.0f), ImVec2(cx + sc_px(1.5f, scale), cy + m.line_h - 1.0f),
                                      with_alpha(th.cursor, 0.35f));
                }
            }
        }
    }

    dl->PopClipRect();

    // ---- Gutter line numbers & diagnostic dots ----
    if (o.show_gutter) {
        dl->PushClipRect(pane_pos, ImVec2(pane_pos.x + m.gutter_w, pane_pos.y + pane_h), true);
        const f32 num_right = pane_pos.x + m.gutter_w - sc_px(10.0f, scale);
        for (u32 vr = first_vr; vr < last_vr; ++vr) {
            u32 ln = 0, r_start = 0, r_end = 0; bool is_first = false;
            vrow_info(cv, buf, o.word_wrap, vr, &ln, &r_start, &r_end, &is_first);
            if (!is_first) continue;
            const f32 ry = floorf(pane_pos.y + m.text_pad_t + (f32)vr * m.line_h - cv->scroll_y);
            char nbuf[16];
            const int n = snprintf(nbuf, sizeof(nbuf), "%u", ln + 1u);
            const f32 nw = m.font->CalcTextSizeA(m.font_sz, FLT_MAX, 0.0f, nbuf, nbuf + n).x;
            dl->AddText(m.font, m.font_sz, ImVec2(floorf(num_right - nw), ry + text_y_off),
                        ln == cur_line ? th.line_num_cur : th.line_num, nbuf, nbuf + n);
        }
        for (u32 i = 0; i < buf->marks.count; ++i) {
            const TextMark& mk = buf->marks.data[i];
            if (mk.line < vis_ln_first || mk.line >= vis_ln_last) continue;
            if (mk.sev != TEXT_MARK_ERROR && line_has_error_mark(buf, mk.line)) continue;
            const u32 vr = (o.word_wrap && mk.line < cv->line_first_vrow.count)
                               ? cv->line_first_vrow.data[mk.line]
                               : mk.line;
            const f32 r = ImMax(2.0f, floorf(m.space_w * 0.3f));
            const f32 y = floorf(pane_pos.y + m.text_pad_t + (f32)vr * m.line_h - cv->scroll_y) + m.line_h * 0.5f;
            dl->AddCircleFilled(ImVec2(pane_pos.x + m.space_w * 0.65f, y), r,
                                mk.sev == TEXT_MARK_ERROR ? th.mark_error : th.mark_warn);
        }
        dl->PopClipRect();
    }

    if (show_marks_tip && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        ImGui::BeginTooltip();
        for (u32 i = 0; i < buf->marks.count; ++i) {
            const TextMark& mk = buf->marks.data[i];
            if (mk.line != hover_mark_line) continue;
            ImGui::PushStyleColor(ImGuiCol_Text, mk.sev == TEXT_MARK_ERROR ? th.mark_error : th.mark_warn);
            ImGui::PushTextWrapPos(m.space_w * 100.0f);
            const char* msg = buf->mark_text.data ? (buf->mark_text.data + mk.msg) : "";
            ImGui::TextUnformatted(msg, msg + mk.msg_len);
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
        ImGui::EndTooltip();
    }

    // ---- Overlay scrollbars ----
    if (o.show_vscrollbar) {
        draw_overlay_vscrollbar(cv, dl, vsb_id, inner, &cv->scroll_y, max_scroll_y, pane_h,
                                canvas_hovered, th, scale, &out->scroll_changed);
    }
    if (!o.word_wrap) {
        draw_overlay_hscrollbar(cv, dl, hsb_id, inner, pane_pos.x + m.gutter_w, &cv->scroll_x,
                                max_scroll_x, m.avail_text_w, canvas_hovered, th, scale);
    }

    // ---- IME & completion popup ----
    if (canvas_focused && !o.read_only) {
        g.PlatformImeData.WantVisible = true;
        g.PlatformImeData.WantTextInput = true;
        g.PlatformImeData.InputPos = caret_pos;
        g.PlatformImeData.InputLineHeight = m.line_h;
        g.PlatformImeData.ViewportId = win->Viewport->ID;
    }
    if (canvas_focused && cv->comp.open && cv->comp.count > 0) {
        draw_completion_popup(cv, buf, id, m, caret_pos, word_x_off, win, th);
    }

    ImGui::EndChild();
    return buf->edit_gen != gen_before;
}
