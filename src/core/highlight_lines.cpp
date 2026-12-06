// Line-stateful highlighter for markup (HTML/XML), config (YAML/TOML/INI), unified diffs, and markdown.
#include "highlight_internal.h"
#include <string.h>

static bool lit(const char* t, u32 len, u32 i, const char* s) {
    const u32 n = (u32)strlen(s);
    return i + n <= len && !memcmp(t + i, s, n);
}

static u32 find_lit(const char* t, u32 len, u32 i, const char* s, bool* found) {
    const u32 n = (u32)strlen(s);
    for (; i + n <= len; ++i) {
        if (t[i] == s[0] && !memcmp(t + i, s, n)) {
            if (found) *found = true;
            return i + n;
        }
    }
    if (found) *found = false;
    return len;
}

static bool name_char(char c) {
    return ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ':' ||
           c == '.' || (u8)c >= 0x80;
}

static bool push_s(Vec<HlSpan>* out, u32 base, u32 start, u32 len, u8 cls) {
    return !out || hl_push(out, base + start, len, cls);
}

// ---- markup --------------------------------------------------------------------------------------------

bool hl_markup_line(const char* t, u32 len, HlLineState in_st, HlLineState* out_st, u32 base_off, Vec<HlSpan>* out) {
    bool ok = true;
    HlLineState st = in_st;
    u32 i = 0;

    if (st.mode == HL_MS_COMMENT) {
        bool closed = false;
        const u32 e = find_lit(t, len, 0, "-->", &closed);
        ok = push_s(out, base_off, 0, e, HL_COMMENT);
        if (!closed) { if (out_st) *out_st = st; return ok; }
        st.mode = HL_MS_NORMAL;
        i = e;
    } else if (st.mode == HL_MS_META) {
        bool closed = false;
        const u32 e = find_lit(t, len, 0, ">", &closed);
        ok = push_s(out, base_off, 0, e, HL_META);
        if (!closed) { if (out_st) *out_st = st; return ok; }
        st.mode = HL_MS_NORMAL;
        i = e;
    } else if (st.mode == HL_MS_TAG) {
        u32 k = 0;
        while (k < len && ok && t[k] != '>') {
            if (t[k] == '"' || t[k] == '\'') {
                const char q = t[k];
                u32 e = k + 1;
                while (e < len && t[e] != q) ++e;
                if (e < len) ++e;
                ok = push_s(out, base_off, k, e - k, HL_STRING);
                k = e;
            } else if (name_char(t[k])) {
                u32 e = k;
                while (e < len && name_char(t[e])) ++e;
                ok = push_s(out, base_off, k, e - k, HL_ATTR);
                k = e;
            } else if (t[k] == '/' || t[k] == '=') {
                ok = push_s(out, base_off, k, 1, t[k] == '/' ? HL_TAG : HL_PUNCT);
                ++k;
            } else {
                ++k;
            }
        }
        if (k < len) {
            ok = ok && push_s(out, base_off, k, 1, HL_TAG);
            st.mode = HL_MS_NORMAL;
            i = k + 1;
        } else {
            if (out_st) *out_st = st;
            return ok;
        }
    }

    while (i < len && ok) {
        if (lit(t, len, i, "<!--")) {
            bool closed = false;
            const u32 e = find_lit(t, len, i + 4, "-->", &closed);
            ok = push_s(out, base_off, i, e - i, HL_COMMENT);
            if (!closed) { st.mode = HL_MS_COMMENT; break; }
            i = e;
        } else if (lit(t, len, i, "<?") || lit(t, len, i, "<!")) {
            bool closed = false;
            const u32 e = find_lit(t, len, i + 2, ">", &closed);
            ok = push_s(out, base_off, i, e - i, HL_META);
            if (!closed) { st.mode = HL_MS_META; break; }
            i = e;
        } else if (t[i] == '<' && i + 1 < len && (name_char(t[i + 1]) || t[i + 1] == '/')) {
            u32 k = i + 1;
            if (t[k] == '/') ++k;
            while (k < len && name_char(t[k])) ++k;
            ok = push_s(out, base_off, i, k - i, HL_TAG);
            while (k < len && ok && t[k] != '>') {
                if (t[k] == '"' || t[k] == '\'') {
                    const char q = t[k];
                    u32 e = k + 1;
                    while (e < len && t[e] != q) ++e;
                    if (e < len) ++e;
                    ok = push_s(out, base_off, k, e - k, HL_STRING);
                    k = e;
                } else if (name_char(t[k])) {
                    u32 e = k;
                    while (e < len && name_char(t[e])) ++e;
                    ok = push_s(out, base_off, k, e - k, HL_ATTR);
                    k = e;
                } else if (t[k] == '/' || t[k] == '=') {
                    ok = push_s(out, base_off, k, 1, t[k] == '/' ? HL_TAG : HL_PUNCT);
                    ++k;
                } else {
                    ++k;
                }
            }
            if (k < len) {
                ok = ok && push_s(out, base_off, k, 1, HL_TAG);
                ++k;
            } else {
                st.mode = HL_MS_TAG;
            }
            i = k;
        } else if (t[i] == '&') {
            u32 e = i + 1;
            while (e < len && e - i < 12 && (name_char(t[e]) || t[e] == '#')) ++e;
            if (e < len && t[e] == ';') {
                ok = push_s(out, base_off, i, e + 1 - i, HL_NUMBER);
                i = e + 1;
            } else {
                ++i;
            }
        } else {
            ++i;
        }
    }
    if (out_st) *out_st = st;
    return ok;
}

// ---- config --------------------------------------------------------------------------------------------

static void value(const HlLangDef* def, const char* t, u32 b, u32 e, u32 base_off, Vec<HlSpan>* out, bool* ok) {
    u32 i = b;
    while (i < e && *ok) {
        const char c = t[i];
        if (c == '#' && (i == b || t[i - 1] == ' ')) {
            *ok = push_s(out, base_off, i, e - i, HL_COMMENT);
            return;
        }
        if (c == '"' || c == '\'') {
            u32 k = i + 1;
            while (k < e && t[k] != c) k += (t[k] == '\\' && c == '"' && k + 1 < e) ? 2 : 1;
            if (k < e) ++k;
            *ok = push_s(out, base_off, i, k - i, HL_STRING);
            i = k;
            continue;
        }
        if ((c >= '0' && c <= '9') || ((c == '-' || c == '+') && i + 1 < e && t[i + 1] >= '0' && t[i + 1] <= '9')) {
            u32 k = i + 1;
            while (k < e && (name_char(t[k]) || t[k] == '+')) ++k;
            *ok = push_s(out, base_off, i, k - i, HL_NUMBER);
            i = k;
            continue;
        }
        if (name_char(c)) {
            u32 k = i;
            while (k < e && name_char(t[k])) ++k;
            if (hl_in_list(def->consts, t + i, k - i, true)) *ok = push_s(out, base_off, i, k - i, HL_NUMBER);
            i = k;
            continue;
        }
        if (strchr("[]{},&*|>!", c)) *ok = push_s(out, base_off, i, 1, HL_PUNCT);
        ++i;
    }
}

bool hl_config_line(const HlLangDef* def, const char* t, u32 len, u32 base_off, Vec<HlSpan>* out) {
    bool ok = true;
    u32 b = 0;
    while (b < len && (t[b] == ' ' || t[b] == '\t')) ++b;
    if (b < len) {
        const char c = t[b];
        if (c == '#' || (c == ';' && def->lang == HL_INI)) {
            ok = push_s(out, base_off, b, len - b, HL_COMMENT);
        } else if (def->lang == HL_YAML && (lit(t, len, b, "---") || lit(t, len, b, "..."))) {
            ok = push_s(out, base_off, b, len - b, HL_META);
        } else if (c == '[' && def->lang != HL_YAML) {
            u32 k = b;
            while (k < len && t[k] != ']') ++k;
            ok = push_s(out, base_off, b, (k < len ? k + 1 : len) - b, HL_HEADING);
        } else {
            u32 k = b;
            if (def->lang == HL_YAML && c == '-' && b + 1 < len && t[b + 1] == ' ') {
                ok = push_s(out, base_off, b, 1, HL_PUNCT);
                k = b + 2;
                while (k < len && t[k] == ' ') ++k;
            }
            const char sep = def->lang == HL_YAML ? ':' : '=';
            u32 s = k;
            if (s < len && (t[s] == '"' || t[s] == '\'')) {
                const char q = t[s++];
                while (s < len && t[s] != q) ++s;
                if (s < len) ++s;
            } else {
                while (s < len && t[s] != sep && t[s] != '#' && !(def->lang != HL_YAML && t[s] == ':')) ++s;
                if (def->lang == HL_INI && s < len && t[s] == ':') s = len;
            }
            u32 ke = s;
            while (ke > k && t[ke - 1] == ' ') --ke;
            u32 sp = s;
            while (sp < len && t[sp] == ' ') ++sp;
            if (sp < len && t[sp] == sep && ke > k && (sep != ':' || sp + 1 == len || t[sp + 1] == ' ')) {
                ok = ok && push_s(out, base_off, k, ke - k, HL_ATTR) && push_s(out, base_off, sp, 1, HL_PUNCT);
                value(def, t, sp + 1, len, base_off, out, &ok);
            } else {
                value(def, t, k, len, base_off, out, &ok);
            }
        }
    }
    return ok;
}

// ---- diff ----------------------------------------------------------------------------------------------

bool hl_diff_line(const char* t, u32 len, u32 base_off, Vec<HlSpan>* out) {
    u8 cls = HL_TEXT;
    if (lit(t, len, 0, "+++") || lit(t, len, 0, "---") || lit(t, len, 0, "diff ") || lit(t, len, 0, "index ")) cls = HL_META;
    else if (lit(t, len, 0, "@@")) cls = HL_HEADING;
    else if (len > 0 && t[0] == '+') cls = HL_ADDED;
    else if (len > 0 && t[0] == '-') cls = HL_REMOVED;
    else if (len > 0 && t[0] == '\\') cls = HL_COMMENT;
    return push_s(out, base_off, 0, len, cls);
}

// ---- markdown source -----------------------------------------------------------------------------------

bool hl_markdown_line(const char* t, u32 len, HlLineState in_st, HlLineState* out_st, u32 base_off, Vec<HlSpan>* out) {
    bool ok = true;
    HlLineState st = in_st;
    u32 b = 0;
    while (b < len && t[b] == ' ') ++b;
    if (lit(t, len, b, "```") || lit(t, len, b, "~~~")) {
        st.mode = (st.mode == HL_MD_FENCE) ? HL_MD_NORMAL : HL_MD_FENCE;
        ok = push_s(out, base_off, b, len - b, HL_META);
    } else if (st.mode == HL_MD_FENCE) {
        ok = push_s(out, base_off, 0, len, HL_STRING);
    } else if (b < len && t[b] == '#') {
        ok = push_s(out, base_off, b, len - b, HL_HEADING);
    } else if (b < len && t[b] == '>') {
        ok = push_s(out, base_off, b, len - b, HL_COMMENT);
    } else {
        u32 k = b;
        if (b + 1 < len && (t[b] == '-' || t[b] == '*' || t[b] == '+') && t[b + 1] == ' ') {
            ok = push_s(out, base_off, b, 1, HL_PUNCT);
            k = b + 2;
        }
        u32 bracket_end = 0;
        while (k < len && ok) {
            const char c = t[k];
            if (c == '`') {
                u32 q = k + 1;
                while (q < len && t[q] != '`') ++q;
                if (q < len) ++q;
                ok = push_s(out, base_off, k, q - k, HL_STRING);
                k = q;
            } else if ((c == '*' || c == '_') && k + 1 < len && t[k + 1] == c) {
                const char d[3] = { c, c, 0 };
                u32 q = k + 2;
                while (q + 1 < len && !(t[q] == d[0] && t[q + 1] == d[1])) ++q;
                q = q + 1 < len ? q + 2 : len;
                ok = push_s(out, base_off, k, q - k, HL_KEYWORD);
                k = q;
            } else if (c == '[') {
                u32 q = k + 1;
                if (q < bracket_end) q = bracket_end;
                while (q < len && t[q] != ']') ++q;
                bracket_end = q;
                if (q + 1 < len && t[q + 1] == '(') {
                    while (q < len && t[q] != ')') ++q;
                    if (q < len) ++q;
                    ok = push_s(out, base_off, k, q - k, HL_ATTR);
                    k = q;
                } else {
                    ++k;
                }
            } else {
                ++k;
            }
        }
    }
    if (out_st) *out_st = st;
    return ok;
}

// ---- simpbuild (.sb) -----------------------------------------------------------------------------------

static const char SB_PROPS[] =
    "src include sysinclude defines cflags ldflags syslibs use after link-after rcdeps name pch pch-exclude "
    "in out run cwd manual";

static bool sb_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static bool sb_tok_eq(const char* t, u32 b, u32 e, const char* lit_s) {
    const u32 n = (u32)strlen(lit_s);
    return (e - b) == n && !memcmp(t + b, lit_s, n);
}

static bool sb_is_number(const char* t, u32 b, u32 e) {
    if (b >= e) return false;
    if (e - b > 2 && t[b] == '0' && (t[b + 1] == 'x' || t[b + 1] == 'X')) {
        for (u32 i = b + 2; i < e; ++i) {
            const char c = t[i];
            const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            if (!hex) return false;
        }
        return true;
    }
    for (u32 i = b; i < e; ++i)
        if (t[i] < '0' || t[i] > '9') return false;
    return true;
}

static bool sb_is_flag(const char* t, u32 b, u32 e) {
    if (e - b < 2) return false;
    if (t[b] != '/' && t[b] != '-') return false;
    const char c1 = t[b + 1];
    if (!(((c1 | 0x20) >= 'a' && (c1 | 0x20) <= 'z') || c1 == '-')) return false;
    for (u32 i = b + 1; i < e; ++i) {
        if (t[i] == '/' || t[i] == '"') return false;
        if (t[i] == '$' && i + 1 < e && t[i + 1] == '(') return false;
    }
    return true;
}

static u32 sb_tok_end(const char* t, u32 len, u32 i) {
    while (i < len && !sb_space(t[i]) && t[i] != '#') ++i;
    return i;
}

static u32 sb_skip_ws(const char* t, u32 len, u32 i) {
    while (i < len && sb_space(t[i])) ++i;
    return i;
}

static void sb_push_quoted_with_vars(const char* t, u32 start, u32 end, u32 base_off, Vec<HlSpan>* out, bool* ok) {
    u32 seg = start;
    u32 k = start;
    while (k < end && *ok) {
        if (t[k] == '$' && k + 1 < end && t[k + 1] == '(') {
            u32 close = k + 2;
            while (close < end && t[close] != ')') ++close;
            if (close < end) {
                if (k > seg) *ok = push_s(out, base_off, seg, k - seg, HL_STRING);
                if (*ok) *ok = push_s(out, base_off, k, close + 1 - k, HL_VARIABLE);
                k = close + 1;
                seg = k;
                continue;
            }
        }
        ++k;
    }
    if (*ok && end > seg) *ok = push_s(out, base_off, seg, end - seg, HL_STRING);
}

static void sb_scan_values(const char* t, u32 len, u32 start, bool is_import, u32 base_off, Vec<HlSpan>* out,
                           bool* ok) {
    u32 i = start;
    while (i < len && *ok) {
        i = sb_skip_ws(t, len, i);
        if (i >= len) break;
        const char c = t[i];
        if (c == '#') {
            *ok = push_s(out, base_off, i, len - i, HL_COMMENT);
            return;
        }
        if (c == '"' || c == '\'') {
            u32 k = i + 1;
            while (k < len && t[k] != c) {
                if (c == '"' && t[k] == '\\' && k + 1 < len && (t[k + 1] == '"' || t[k + 1] == '\\')) k += 2;
                else ++k;
            }
            if (k < len) ++k;
            sb_push_quoted_with_vars(t, i, k, base_off, out, ok);
            i = k;
            continue;
        }
        const u32 ts = i;
        const u32 te = sb_tok_end(t, len, ts);
        i = te;

        if (is_import && sb_tok_eq(t, ts, te, "base")) {
            *ok = push_s(out, base_off, ts, te - ts, HL_KEYWORD);
            continue;
        }
        if (te - ts >= 3 && t[ts] == '<' && t[te - 1] == '>') {
            bool has_var = false;
            for (u32 k = ts + 1; k + 1 < te; ++k)
                if (t[k] == '$' && t[k + 1] == '(') { has_var = true; break; }
            if (!has_var) {
                *ok = push_s(out, base_off, ts, te - ts, HL_STRING);
                continue;
            }
        }
        if (sb_is_number(t, ts, te)) {
            *ok = push_s(out, base_off, ts, te - ts, HL_NUMBER);
            continue;
        }
        if (sb_is_flag(t, ts, te)) {
            *ok = push_s(out, base_off, ts, te - ts, HL_PREPROC);
            continue;
        }

        // Composite token: !exclude, $(var), $$, embedded "...", or NAME=VALUE.
        u32 k = ts;
        if (k < te && t[k] == '!') {
            *ok = push_s(out, base_off, k, 1, HL_PUNCT);
            ++k;
        }
        while (k < te && *ok) {
            if (t[k] == '$' && k + 1 < te) {
                if (t[k + 1] == '$') {
                    *ok = push_s(out, base_off, k, 2, HL_PUNCT);
                    k += 2;
                    continue;
                }
                if (t[k + 1] == '(') {
                    u32 close = k + 2;
                    while (close < te && t[close] != ')') ++close;
                    if (close < te) {
                        *ok = push_s(out, base_off, k, close + 1 - k, HL_VARIABLE);
                        k = close + 1;
                        continue;
                    }
                }
            } else if (t[k] == '"') {
                u32 q = k + 1;
                while (q < te && t[q] != '"') {
                    if (t[q] == '\\' && q + 1 < te && (t[q + 1] == '"' || t[q + 1] == '\\')) q += 2;
                    else ++q;
                }
                if (q < te) ++q;
                sb_push_quoted_with_vars(t, k, q, base_off, out, ok);
                k = q;
                continue;
            } else if (t[k] == '=') {
                *ok = push_s(out, base_off, k, 1, HL_PUNCT);
                ++k;
                if (*ok && k < te && sb_is_number(t, k, te)) {
                    *ok = push_s(out, base_off, k, te - k, HL_NUMBER);
                    break;
                }
                continue;
            }
            ++k;
        }
    }
}

bool hl_simpbuild_line(const char* t, u32 len, u32 base_off, Vec<HlSpan>* out) {
    bool ok = true;
    const u32 b = sb_skip_ws(t, len, 0);
    if (b >= len) return true;
    if (t[b] == '#') return push_s(out, base_off, b, len - b, HL_COMMENT);
    if (t[b] == '"' || t[b] == '\'') {
        sb_scan_values(t, len, b, false, base_off, out, &ok);
        return ok;
    }

    const u32 e1 = sb_tok_end(t, len, b);
    if (b == 0) {
        const bool is_set = sb_tok_eq(t, 0, e1, "set") || sb_tok_eq(t, 0, e1, "default");
        const bool is_std = sb_tok_eq(t, 0, e1, "cstd") || sb_tok_eq(t, 0, e1, "cxxstd");
        const bool is_import = sb_tok_eq(t, 0, e1, "import");
        const bool is_config = sb_tok_eq(t, 0, e1, "config");
        const bool is_exe = sb_tok_eq(t, 0, e1, "exe");
        const bool is_lib = sb_tok_eq(t, 0, e1, "lib");
        const bool is_named = is_config || is_exe || is_lib ||
                              sb_tok_eq(t, 0, e1, "project") || sb_tok_eq(t, 0, e1, "require") ||
                              sb_tok_eq(t, 0, e1, "flags") || sb_tok_eq(t, 0, e1, "dll") ||
                              sb_tok_eq(t, 0, e1, "command");
        if (is_set || is_std || is_import || is_named) {
            ok = push_s(out, base_off, 0, e1, HL_KEYWORD);
            u32 pos = sb_skip_ws(t, len, e1);
            if (ok && pos < len && t[pos] != '#' && t[pos] != '"' && t[pos] != '\'') {
                if (is_set) {
                    const u32 e2 = sb_tok_end(t, len, pos);
                    ok = push_s(out, base_off, pos, e2 - pos, HL_VARIABLE);
                    pos = e2;
                } else if (is_named) {
                    const u32 e2 = sb_tok_end(t, len, pos);
                    const u8 name_cls = (is_config && (sb_tok_eq(t, pos, e2, "debug") ||
                                                       sb_tok_eq(t, pos, e2, "release")))
                                            ? HL_TYPE
                                            : HL_HEADING;
                    ok = push_s(out, base_off, pos, e2 - pos, name_cls);
                    pos = sb_skip_ws(t, len, e2);
                    if (ok && (is_exe || is_lib) && pos < len && t[pos] != '#' && t[pos] != '"' && t[pos] != '\'') {
                        const u32 e3 = sb_tok_end(t, len, pos);
                        const bool is_mod = is_exe ? (sb_tok_eq(t, pos, e3, "console") || sb_tok_eq(t, pos, e3, "windows"))
                                                   : (sb_tok_eq(t, pos, e3, "thin") || sb_tok_eq(t, pos, e3, "fat"));
                        if (is_mod) {
                            ok = push_s(out, base_off, pos, e3 - pos, HL_TYPE);
                            pos = e3;
                        }
                    }
                }
            }
            sb_scan_values(t, len, pos, is_import, base_off, out, &ok);
            return ok;
        }
        sb_scan_values(t, len, 0, false, base_off, out, &ok);
        return ok;
    }

    // Indented line: optional `public`, property keyword, or continuation value line.
    if (sb_tok_eq(t, b, e1, "public")) {
        ok = push_s(out, base_off, b, e1 - b, HL_KEYWORD);
        u32 pos = sb_skip_ws(t, len, e1);
        if (ok && pos < len && t[pos] != '#' && t[pos] != '"' && t[pos] != '\'') {
            const u32 e2 = sb_tok_end(t, len, pos);
            if (hl_in_list(SB_PROPS, t + pos, e2 - pos, false)) {
                ok = push_s(out, base_off, pos, e2 - pos, HL_ATTR);
                pos = e2;
            }
        }
        sb_scan_values(t, len, pos, false, base_off, out, &ok);
        return ok;
    }
    if (hl_in_list(SB_PROPS, t + b, e1 - b, false)) {
        ok = push_s(out, base_off, b, e1 - b, HL_ATTR);
        sb_scan_values(t, len, e1, false, base_off, out, &ok);
        return ok;
    }
    sb_scan_values(t, len, b, false, base_off, out, &ok);
    return ok;
}
