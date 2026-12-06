// Line-stateful highlighter for programming languages (highlight_internal.h).
// Single linear scanner driven by HlLangDef flags and word lists; carries HlLineState across lines.
#include "highlight_internal.h"
#include <string.h>

namespace {
struct Scan {
    const HlLangDef* def;
    const char* t;
    u32 len;
    u32 base_off;
    Vec<HlSpan>* out;
    HlLineState st;
    bool ok;
    u8 after_kw;            // 1 = struct/union/enum (next ident is HL_TYPE)
};
}  // namespace

static bool has(const Scan* s, u32 f) { return (s->def->flags & f) != 0; }
static bool is_alpha(char c) { return ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c == '_' || (u8)c >= 0x80; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool starts(const Scan* s, u32 i, const char* lit) {
    const u32 n = (u32)strlen(lit);
    return i + n <= s->len && !memcmp(s->t + i, lit, n);
}

static void push(Scan* s, u32 b, u32 e, u8 cls) {
    if (s->out && !hl_push(s->out, s->base_off + b, e - b, cls)) s->ok = false;
}

static bool ident_char(const Scan* s, char c) {
    return is_alpha(c) || is_digit(c) || (c == '$' && has(s, HF_DOLLAR_IDENT)) || (c == '-' && has(s, HF_DASH_IDENT));
}

static u32 find(const Scan* s, u32 i, const char* lit, bool* found) {
    const u32 n = (u32)strlen(lit);
    for (; i + n <= s->len; ++i) {
        if (s->t[i] == lit[0] && !memcmp(s->t + i, lit, n)) {
            if (found) *found = true;
            return i + n;
        }
    }
    if (found) *found = false;
    return s->len;
}

static bool at_word_start(const Scan* s, u32 i) {
    return i == 0 || s->t[i - 1] == ' ' || s->t[i - 1] == '\t' || s->t[i - 1] == '(' ||
           s->t[i - 1] == ';' || s->t[i - 1] == '|' || s->t[i - 1] == '{';
}

static bool at_line_start(const Scan* s, u32 i) {
    while (i > 0 && (s->t[i - 1] == ' ' || s->t[i - 1] == '\t')) --i;
    return i == 0;
}

static u32 skip_spaces(const Scan* s, u32 i) {
    while (i < s->len && (s->t[i] == ' ' || s->t[i] == '\t')) ++i;
    return i;
}

static bool ends_with_backslash(const char* t, u32 len) {
    return len > 0 && t[len - 1] == '\\';
}

static void word(Scan* s, u32 b, u32 e) {
    const char* w = s->t + b;
    const u32 n = e - b;
    const bool nocase = has(s, HF_NOCASE);
    const u32 after = skip_spaces(s, e);
    const char next = after < s->len ? s->t[after] : 0;
    u8 cls = HL_TEXT;
    u8 next_after = 0;

    if (has(s, HF_JSON_KEYS)) {
        cls = hl_in_list(s->def->consts, w, n, false) ? HL_NUMBER : HL_TEXT;
    } else if (hl_in_list(s->def->keywords, w, n, nocase)) {
        cls = HL_KEYWORD;
        if (s->def->lang == HL_C &&
            ((n == 6 && !memcmp(w, "struct", 6)) || (n == 5 && !memcmp(w, "union", 5)) ||
             (n == 4 && !memcmp(w, "enum", 4)))) {
            next_after = 1;
        }
    } else if (s->after_kw == 1) {
        cls = HL_TYPE;
    } else if (hl_in_list(s->def->consts, w, n, nocase)) {
        cls = HL_NUMBER;
    } else if (hl_in_list(s->def->types, w, n, nocase)) {
        cls = HL_TYPE;
    } else if (has(s, HF_CSS)) {
        cls = s->st.depth ? (next == ':' ? HL_ATTR : HL_TEXT) : HL_TAG;
    } else if (has(s, HF_LIFETIME) && next == '!' && (after + 1 >= s->len || s->t[after + 1] != '=')) {
        cls = HL_FUNCTION;
    } else if (next == '(') {
        cls = HL_FUNCTION;
    } else if (has(s, HF_DASH_IDENT) && has(s, HF_NOCASE) && memchr(w, '-', n) && (w[0] >= 'A' && w[0] <= 'Z')) {
        cls = HL_FUNCTION;
    } else if (has(s, HF_UPPER_TYPE) && w[0] >= 'A' && w[0] <= 'Z' && n > 1) {
        bool all_caps = true;
        for (u32 k = 0; k < n; ++k)
            if (w[k] >= 'a' && w[k] <= 'z') all_caps = false;
        cls = all_caps ? HL_NUMBER : HL_TYPE;
    }
    s->after_kw = next_after;
    push(s, b, e, cls);
}

static u32 number_end(const Scan* s, u32 i) {
    u32 k = i;
    while (k < s->len) {
        const char c = s->t[k];
        if (is_digit(c) || is_alpha(c) || c == '.' || c == '\'') {
            if ((c == 'e' || c == 'E' || c == 'p' || c == 'P') && k + 1 < s->len &&
                (s->t[k + 1] == '+' || s->t[k + 1] == '-') &&
                !(k > i + 1 && (s->t[i + 1] == 'x' || s->t[i + 1] == 'X') && (c == 'e' || c == 'E'))) {
                k += 2;
            } else {
                ++k;
            }
            continue;
        }
        break;
    }
    return k;
}

static bool is_punct(char c) { return c && strchr("{}[]()<>;,.:=+-*/%&|^!~?@#\\", c) != nullptr; }

// Scans a string starting inside (if from_cont) or at opening quote; returns end offset on this line.
static u32 scan_string_line(const Scan* s, u32 start, char q, bool multi, bool escapes, bool* closed) {
    u32 k = start;
    while (k < s->len) {
        const char c = s->t[k];
        if (escapes && c == '\\' && k + 1 < s->len) { k += 2; continue; }
        if (c == q) { *closed = true; return k + 1; }
        ++k;
    }
    *closed = !multi;
    return s->len;
}

static u32 scan_cpp_raw_body(const Scan* s, u32 k, u8 dlen, u32 dhash, bool* closed) {
    while (k < s->len) {
        if (s->t[k] == ')' && k + 1 + dlen < s->len && s->t[k + 1 + dlen] == '"') {
            if (dlen == 0 || hl_fnv1a(s->t + k + 1, dlen) == dhash) {
                *closed = true;
                return k + 2 + dlen;
            }
        }
        ++k;
    }
    *closed = false;
    return s->len;
}

bool hl_code_line(const HlLangDef* def, const char* t, u32 len, HlLineState in_st, HlLineState* out_st,
                  u32 base_off, Vec<HlSpan>* out) {
    Scan sc = { def, t, len, base_off, out, in_st, true, 0 };
    Scan* s = &sc;
    u32 i = 0;

    // Resume cross-line states at start of line.
    if (s->st.mode == HL_CS_BLOCK_COMMENT) {
        bool closed = false;
        const u32 e = find(s, 0, "*/", &closed);
        push(s, 0, e, HL_COMMENT);
        if (!closed) {
            if (out_st) *out_st = s->st;
            return s->ok;
        }
        s->st.mode = HL_CS_NORMAL;
        i = e;
    } else if (s->st.mode == HL_CS_PS_COMMENT) {
        bool closed = false;
        const u32 e = find(s, 0, "#>", &closed);
        push(s, 0, e, HL_COMMENT);
        if (!closed) {
            if (out_st) *out_st = s->st;
            return s->ok;
        }
        s->st.mode = HL_CS_NORMAL;
        i = e;
    } else if (s->st.mode == HL_CS_TRIPLE_DQ || s->st.mode == HL_CS_TRIPLE_SQ) {
        const char q = s->st.mode == HL_CS_TRIPLE_DQ ? '"' : '\'';
        const char lit[4] = { q, q, q, 0 };
        bool closed = false;
        const u32 e = find(s, 0, lit, &closed);
        push(s, 0, e, HL_STRING);
        if (!closed) {
            if (out_st) *out_st = s->st;
            return s->ok;
        }
        s->st.mode = HL_CS_NORMAL;
        i = e;
    } else if (s->st.mode == HL_CS_BACKTICK || s->st.mode == HL_CS_SHELL_DQ || s->st.mode == HL_CS_SHELL_SQ) {
        const char q = s->st.mode == HL_CS_BACKTICK ? '`' : (s->st.mode == HL_CS_SHELL_DQ ? '"' : '\'');
        const bool esc = (s->st.mode != HL_CS_SHELL_SQ);
        bool closed = false;
        const u32 e = scan_string_line(s, 0, q, true, esc, &closed);
        push(s, 0, e, HL_STRING);
        if (!closed) {
            if (out_st) *out_st = s->st;
            return s->ok;
        }
        s->st.mode = HL_CS_NORMAL;
        i = e;
    } else if (s->st.mode == HL_CS_RUST_RAW) {
        char close[18] = "\"";
        const u32 hashes = s->st.aux <= 16 ? s->st.aux : 16;
        for (u32 h = 0; h < hashes; ++h) close[1 + h] = '#';
        bool closed = false;
        const u32 e = find(s, 0, close, &closed);
        push(s, 0, e, HL_STRING);
        if (!closed) {
            if (out_st) *out_st = s->st;
            return s->ok;
        }
        s->st.mode = HL_CS_NORMAL;
        s->st.aux = 0;
        i = e;
    } else if (s->st.mode == HL_CS_CPP_RAW) {
        bool closed = false;
        const u32 e = scan_cpp_raw_body(s, 0, s->st.aux, s->st.delim_hash, &closed);
        push(s, 0, e, HL_STRING);
        if (!closed) {
            if (out_st) *out_st = s->st;
            return s->ok;
        }
        s->st.mode = HL_CS_NORMAL;
        s->st.aux = 0;
        s->st.delim_hash = 0;
        i = e;
    } else if (s->st.mode == HL_CS_PREPROC_CONT) {
        s->st.mode = ends_with_backslash(t, len) ? HL_CS_PREPROC_CONT : HL_CS_NORMAL;
        // Continue scanning tokens inside the continued directive line normally.
    }

    while (i < len && s->ok) {
        const char c = t[i];
        if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }

        // Comments.
        if (has(s, HF_SLASH_COMMENT) && starts(s, i, "/*")) {
            bool closed = false;
            const u32 e = find(s, i + 2, "*/", &closed);
            push(s, i, e, HL_COMMENT);
            if (!closed) { s->st.mode = HL_CS_BLOCK_COMMENT; break; }
            i = e;
            continue;
        }
        if (has(s, HF_SLASH_COMMENT) && starts(s, i, "//")) {
            push(s, i, len, HL_COMMENT);
            break;
        }
        if (has(s, HF_PS_BLOCK) && starts(s, i, "<#")) {
            bool closed = false;
            const u32 e = find(s, i + 2, "#>", &closed);
            push(s, i, e, HL_COMMENT);
            if (!closed) { s->st.mode = HL_CS_PS_COMMENT; break; }
            i = e;
            continue;
        }
        if (has(s, HF_DASH_COMMENT) && starts(s, i, "--")) {
            push(s, i, len, HL_COMMENT);
            break;
        }
        if (c == '#' && has(s, HF_PREPROC) && at_line_start(s, i)) {
            u32 w = skip_spaces(s, i + 1);
            while (w < len && is_alpha(t[w])) ++w;
            push(s, i, w, HL_PREPROC);
            const u32 a = skip_spaces(s, w);
            if (a < len && (t[a] == '<' || t[a] == '"')) {
                const char close = t[a] == '<' ? '>' : '"';
                u32 k = a + 1;
                while (k < len && t[k] != close) ++k;
                push(s, a, k < len ? k + 1 : len, HL_STRING);
                i = k < len ? k + 1 : len;
            } else {
                i = w;
            }
            if (ends_with_backslash(t, len)) s->st.mode = HL_CS_PREPROC_CONT;
            continue;
        }
        if (c == '#' && has(s, HF_HASH_COMMENT) && (at_word_start(s, i) || !has(s, HF_DOLLAR_VAR))) {
            push(s, i, len, HL_COMMENT);
            break;
        }
        if (c == '#' && has(s, HF_HASH_COMMENT)) { ++i; continue; }
        if (c == '#' && has(s, HF_CSS)) {
            u32 e = i + 1;
            while (e < len && ident_char(s, t[e])) ++e;
            push(s, i, e, s->st.depth ? HL_NUMBER : HL_TAG);
            i = e;
            continue;
        }

        // Strings.
        if (has(s, HF_TRIPLE) && (starts(s, i, "\"\"\"") || starts(s, i, "'''"))) {
            const char q[4] = { c, c, c, 0 };
            bool closed = false;
            const u32 e = find(s, i + 3, q, &closed);
            push(s, i, e, HL_STRING);
            if (!closed) { s->st.mode = (c == '"') ? HL_CS_TRIPLE_DQ : HL_CS_TRIPLE_SQ; break; }
            i = e;
            continue;
        }
        if (has(s, HF_VERBATIM) && c == '@' && i + 1 < len && t[i + 1] == '"') {
            u32 k = i + 2;
            while (k < len && !(t[k] == '"' && !(k + 1 < len && t[k + 1] == '"'))) k += t[k] == '"' ? 2 : 1;
            const u32 e = k < len ? k + 1 : len;
            push(s, i, e, HL_STRING);
            i = e;
            continue;
        }
        if (has(s, HF_CPP_RAW) && c == 'R' && i + 1 < len && t[i + 1] == '"') {
            u32 k = i + 2;
            while (k < len && k - (i + 2) <= 16 && t[k] != '(' && t[k] != ' ' && t[k] != '\t' && t[k] != ')') ++k;
            if (k < len && t[k] == '(') {
                const u8 dlen = (u8)(k - (i + 2));
                const u32 dhash = dlen ? hl_fnv1a(t + i + 2, dlen) : 0u;
                bool closed = false;
                const u32 e = scan_cpp_raw_body(s, k + 1, dlen, dhash, &closed);
                push(s, i, e, HL_STRING);
                if (!closed) {
                    s->st.mode = HL_CS_CPP_RAW;
                    s->st.aux = dlen;
                    s->st.delim_hash = dhash;
                    break;
                }
                i = e;
                continue;
            }
        }
        if (has(s, HF_LIFETIME) && c == 'r' && i + 1 < len && (t[i + 1] == '"' || t[i + 1] == '#')) {
            u32 k = i + 1, hashes = 0;
            while (k < len && t[k] == '#' && hashes < 16) { ++k; ++hashes; }
            if (k < len && t[k] == '"') {
                char close[18] = "\"";
                for (u32 h = 0; h < hashes; ++h) close[1 + h] = '#';
                bool closed = false;
                const u32 e = find(s, k + 1, close, &closed);
                push(s, i, e, HL_STRING);
                if (!closed) {
                    s->st.mode = HL_CS_RUST_RAW;
                    s->st.aux = (u8)hashes;
                    break;
                }
                i = e;
                continue;
            }
        }
        if (c == '"' || (c == '\'' && has(s, HF_SINGLE_QUOTE)) || (c == '`' && has(s, HF_BACKTICK))) {
            const bool shell_raw = (c == '\'' && has(s, HF_DOLLAR_VAR));
            const bool multi = (c == '`') || has(s, HF_DOLLAR_VAR);
            bool closed = false;
            const u32 e = scan_string_line(s, i + 1, c, multi, !shell_raw, &closed);
            u8 cls = HL_STRING;
            if (has(s, HF_JSON_KEYS) && closed) {
                const u32 a = skip_spaces(s, e);
                if (a < len && t[a] == ':') cls = HL_ATTR;
            }
            push(s, i, e, cls);
            if (!closed && multi) {
                s->st.mode = (c == '`') ? HL_CS_BACKTICK : (c == '"' ? HL_CS_SHELL_DQ : HL_CS_SHELL_SQ);
                break;
            }
            i = e;
            continue;
        }
        if (c == '\'' && has(s, HF_LIFETIME)) {
            if (i + 2 < len && (t[i + 2] == '\'' || t[i + 1] == '\\')) {
                bool closed = false;
                const u32 e = scan_string_line(s, i + 1, '\'', false, true, &closed);
                push(s, i, e, HL_STRING);
                i = e;
            } else {
                u32 e = i + 1;
                while (e < len && ident_char(s, t[e])) ++e;
                push(s, i, e, HL_PREPROC);
                i = e;
            }
            continue;
        }

        // Variables, decorators, parameters.
        if (c == '$' && has(s, HF_DOLLAR_VAR)) {
            u32 e = i + 1;
            if (e < len && t[e] == '{') {
                while (e < len && t[e] != '}') ++e;
                if (e < len && t[e] == '}') ++e;
            } else if (e < len && (is_digit(t[e]) || strchr("?#@*!$_-", t[e]))) {
                ++e;
                while (e < len && (is_alpha(t[e]) || is_digit(t[e]) || t[e] == ':')) ++e;
            } else {
                while (e < len && (is_alpha(t[e]) || is_digit(t[e]) || t[e] == ':')) ++e;
            }
            push(s, i, e, e > i + 1 ? HL_VARIABLE : HL_PUNCT);
            i = e;
            continue;
        }
        if (c == '@' && (has(s, HF_AT_META) || has(s, HF_CSS)) && i + 1 < len && is_alpha(t[i + 1])) {
            u32 e = i + 1;
            while (e < len && (ident_char(s, t[e]) || t[e] == '.')) ++e;
            push(s, i, e, has(s, HF_CSS) ? HL_KEYWORD : HL_PREPROC);
            i = e;
            continue;
        }
        if (c == '-' && has(s, HF_DASH_PARAM) && at_word_start(s, i) && i + 1 < len && is_alpha(t[i + 1])) {
            u32 e = i + 1;
            while (e < len && (is_alpha(t[e]) || is_digit(t[e]))) ++e;
            push(s, i, e, HL_ATTR);
            i = e;
            continue;
        }

        // Numbers, words.
        if (is_digit(c) || (c == '.' && i + 1 < len && is_digit(t[i + 1]) && (i == 0 || !ident_char(s, t[i - 1])))) {
            const u32 e = number_end(s, i);
            s->after_kw = 0;
            push(s, i, e, HL_NUMBER);
            i = e;
            continue;
        }
        if (is_alpha(c) || (c == '$' && has(s, HF_DOLLAR_IDENT)) || (c == '-' && has(s, HF_CSS) && i + 1 < len && is_alpha(t[i + 1]))) {
            u32 e = i + 1;
            while (e < len && ident_char(s, t[e])) ++e;
            if (has(s, HF_STR_PREFIX) && e - i <= 2 && e < len && (t[e] == '"' || t[e] == '\'')) {
                bool prefix = true;
                for (u32 k = i; k < e; ++k)
                    if (!strchr("rRbBfFuU", t[k])) prefix = false;
                if (prefix && !has(s, HF_LIFETIME)) {
                    const bool triple = has(s, HF_TRIPLE) && e + 2 < len && t[e + 1] == t[e] && t[e + 2] == t[e];
                    if (triple) {
                        const char q[4] = { t[e], t[e], t[e], 0 };
                        bool closed = false;
                        const u32 end = find(s, e + 3, q, &closed);
                        push(s, i, end, HL_STRING);
                        if (!closed) { s->st.mode = (t[e] == '"') ? HL_CS_TRIPLE_DQ : HL_CS_TRIPLE_SQ; break; }
                        i = end;
                        continue;
                    } else {
                        bool closed = false;
                        const u32 end = scan_string_line(s, e + 1, t[e], false, true, &closed);
                        push(s, i, end, HL_STRING);
                        i = end;
                        continue;
                    }
                }
            }
            word(s, i, e);
            i = e;
            continue;
        }
        if (is_punct(c)) {
            if (has(s, HF_CSS)) {
                if (c == '{' && s->st.depth < 0xFFFFu) ++s->st.depth;
                else if (c == '}' && s->st.depth) --s->st.depth;
            }
            s->after_kw = 0;
            push(s, i, i + 1, HL_PUNCT);
            ++i;
            continue;
        }
        s->after_kw = 0;
        ++i;
    }

    if (out_st) *out_st = s->st;
    return s->ok;
}
