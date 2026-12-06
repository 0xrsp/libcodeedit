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
