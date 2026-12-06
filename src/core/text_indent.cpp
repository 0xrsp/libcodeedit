// Pure language-aware auto-indent, electric dedent, bracket matching, and line-level commands.
#include "text_internal.h"
#include <string.h>

namespace ce_text_int {

constexpr u32 MAX_INDENT_SCAN_LINES = 256u;

enum IndentKind : u8 {
    IND_PLAIN = 0,
    IND_BRACE = 1,
    IND_COLON = 2,
    IND_SIMPBUILD = 3,
};

struct OpenTok {
    u32 off;
    u32 line;
    u32 stmt_line;
    char ch;
};

struct LineScan {
    u32 stmt_line;
    u32 ctrl_start_line;
    u32 line_unclosed;
    u32 block_comment_line;
    bool started_in_block_comment;
    bool ended_in_block_comment;
    bool in_ml_string;
    bool in_line_comment;
    bool in_string;
    bool closed_block_comment;
    bool is_preproc;
    bool has_trailing_bs;
    bool has_code;
    bool last_opener_at_end;
    char last_sig;
    char prev_sig;
    char last_unmatched_closer;
    u32 matched_opener_off;
    u32 matched_opener_stmt_line;
    bool has_matched_opener;
};

static IndentKind indent_kind_for(u8 hl_lang) {
    switch (hl_lang) {
        case HL_C:
        case HL_JS:
        case HL_TS:
        case HL_JSON:
        case HL_RUST:
        case HL_GO:
        case HL_JAVA:
        case HL_CSHARP:
        case HL_CSS:
        case HL_POWERSHELL:
            return IND_BRACE;
        case HL_PYTHON:
        case HL_YAML:
            return IND_COLON;
        case HL_SIMPBUILD:
            return IND_SIMPBUILD;
        default:
            return IND_PLAIN;
    }
}

static bool supports_unbraced_ctrl(u8 hl_lang) {
    return hl_lang == HL_C || hl_lang == HL_JS || hl_lang == HL_TS ||
           hl_lang == HL_JAVA || hl_lang == HL_CSHARP;
}

static bool has_slash_comments(u8 hl_lang) {
    return hl_lang == HL_C || hl_lang == HL_JS || hl_lang == HL_TS ||
           hl_lang == HL_JSON || hl_lang == HL_RUST || hl_lang == HL_GO ||
           hl_lang == HL_JAVA || hl_lang == HL_CSHARP || hl_lang == HL_CSS;
}

static bool has_hash_comments(u8 hl_lang) {
    return hl_lang == HL_PYTHON || hl_lang == HL_YAML || hl_lang == HL_POWERSHELL || hl_lang == HL_BASH ||
           hl_lang == HL_SIMPBUILD;
}

static u32 indent_visual_cols(const char* s, u32 len, u32 tw) {
    u32 col = 0;
    for (u32 i = 0; i < len; ++i) {
        if (s[i] == '\t') col += tw - (col % tw);
        else ++col;
    }
    return col;
}

void detect_indent_unit(const TextBuf* b, u32 ref_line, char* unit, u32 cap, u32* out_len) {
    const u32 tw = b->tab_width ? b->tab_width : 4u;
    const u32 nlines = text_buf_line_count(b);
    bool use_tabs = b->use_tabs;
    bool decided = false;

    auto check_line = [&](u32 ln) -> bool {
        const u32 ls = text_buf_line_start(b, ln);
        const u32 fn = text_buf_first_nonblank(b, ln);
        if (fn == ls) return false;
        use_tabs = (b->text.data[ls] == '\t');
        decided = true;
        return true;
    };

    if (!check_line(ref_line)) {
        const u32 max_d = 64u;
        for (u32 d = 1u; d <= max_d && !decided; ++d) {
            if (ref_line >= d && check_line(ref_line - d)) break;
            if (ref_line + d < nlines && check_line(ref_line + d)) break;
        }
    }

    if (use_tabs) {
        if (cap >= 1u) unit[0] = '\t';
        *out_len = cap >= 1u ? 1u : 0u;
    } else {
        const u32 n = tw < cap ? tw : cap;
        if (n > 0) memset(unit, ' ', n);
        *out_len = n;
    }
}

static bool append_line_indent(const TextBuf* b, u32 line, Vec<char>* out) {
    const u32 ls = text_buf_line_start(b, line);
    const u32 fn = text_buf_first_nonblank(b, line);
    if (fn <= ls) return true;
    return vec_append(out, b->text.data + ls, fn - ls);
}

static bool append_indent_unit(const TextBuf* b, u32 ref_line, Vec<char>* out) {
    char unit[64];
    u32 ulen = 0;
    detect_indent_unit(b, ref_line, unit, sizeof(unit), &ulen);
    if (ulen == 0) return true;
    return vec_append(out, unit, ulen);
}

static bool indents_equal(const TextBuf* b, u32 line, const Vec<char>* target) {
    const u32 ls = text_buf_line_start(b, line);
    const u32 fn = text_buf_first_nonblank(b, line);
    const u32 len = fn - ls;
    if (len != target->count) return false;
    return len == 0 || memcmp(b->text.data + ls, target->data, len) == 0;
}

static void scan_code_context(const TextBuf* b, u32 target_line, u32 end_off, char query_closer, LineScan* out) {
    *out = {};
    out->stmt_line = target_line;
    out->ctrl_start_line = target_line;
    const u8 lang = b->hl_lang;
    const bool slash = has_slash_comments(lang);
    const bool hash = has_hash_comments(lang);
    const bool triple = (lang == HL_PYTHON);
    const bool backtick = (lang == HL_JS || lang == HL_TS || lang == HL_GO);
    const bool preproc_lang = (lang == HL_C || lang == HL_CSHARP);
    const bool rust_life = (lang == HL_RUST);
    const bool track_brackets = (indent_kind_for(lang) == IND_BRACE || indent_kind_for(lang) == IND_COLON);

    const char* s = b->text.data ? b->text.data : "";
    const u32 nlines = text_buf_line_count(b);
    if (target_line >= nlines) return;
    if (end_off > b->text.count) end_off = b->text.count;

    u32 start_line = target_line > MAX_INDENT_SCAN_LINES ? (target_line - MAX_INDENT_SCAN_LINES) : 0u;
    u32 scan_start = text_buf_line_start(b, start_line);
    if (end_off > scan_start && end_off - scan_start > MAX_BRACKET_SCAN) {
        start_line = text_buf_line_of(b, end_off - MAX_BRACKET_SCAN);
        if (start_line < target_line) ++start_line;
        scan_start = text_buf_line_start(b, start_line);
    }

    Vec<OpenTok> stack = {};
    bool in_block_comment = false;
    u32 block_comment_line = 0;
    bool in_backtick = false;
    char in_triple = 0;

    for (u32 ln = start_line; ln <= target_line; ++ln) {
        const u32 ls = text_buf_line_start(b, ln);
        const u32 le = text_buf_line_end(b, ln);
        const u32 limit = (ln == target_line && end_off < le) ? end_off : le;

        const bool line_started_bc = in_block_comment;
        const u32 line_bc_origin = block_comment_line;
        u32 cur_stmt_line = ln;
        u32 cur_ctrl_line = ln;
        char last_sig = 0;
        char prev_sig = 0;
        bool has_trailing_bs = false;
        bool has_code = false;
        bool in_line_comment = false;
        bool ended_in_str = false;
        bool line_is_preproc = false;
        char unmatched_closer = 0;
        u32 opener_at_end_check = UINT32_MAX;

        u32 i = ls;
        while (i < limit && is_horiz_ws(s[i])) ++i;
        if (preproc_lang && !in_block_comment && !in_backtick && !in_triple && i < limit && s[i] == '#') {
            line_is_preproc = true;
        }

        while (i < limit) {
            if (in_block_comment) {
                if (s[i] == '*' && i + 1u < limit && s[i + 1u] == '/') {
                    in_block_comment = false;
                    i += 2u;
                } else {
                    ++i;
                }
                continue;
            }
            if (in_triple) {
                if (i + 2u < limit && s[i] == in_triple && s[i + 1u] == in_triple && s[i + 2u] == in_triple) {
                    in_triple = 0;
                    i += 3u;
                } else if (s[i] == '\\' && i + 1u < limit) {
                    i += 2u;
                } else {
                    ++i;
                }
                continue;
            }
            if (in_backtick) {
                if (s[i] == '\\' && i + 1u < limit) {
                    i += 2u;
                } else if (s[i] == '`') {
                    in_backtick = false;
                    i += 1u;
                    prev_sig = last_sig;
                    last_sig = '`';
                    has_code = true;
                } else {
                    ++i;
                }
                continue;
            }

            const char c = s[i];
            if (is_horiz_ws(c)) {
                ++i;
                continue;
            }
            if (slash && c == '/' && i + 1u < limit) {
                if (s[i + 1u] == '/') {
                    in_line_comment = true;
                    break;
                }
                if (s[i + 1u] == '*') {
                    in_block_comment = true;
                    block_comment_line = ln;
                    i += 2u;
                    continue;
                }
            }
            if (hash && c == '#') {
                in_line_comment = true;
                break;
            }

            if (c == '\\') {
                u32 k = i + 1u;
                while (k < limit && is_horiz_ws(s[k])) ++k;
                if (k == limit) {
                    has_trailing_bs = true;
                    break;
                }
            }

            if (triple && (c == '"' || c == '\'') && i + 2u < limit && s[i + 1u] == c && s[i + 2u] == c) {
                in_triple = c;
                i += 3u;
                prev_sig = last_sig;
                last_sig = c;
                has_code = true;
                continue;
            }

            if (c == '"') {
                ++i;
                bool closed = false;
                while (i < limit) {
                    if (s[i] == '\\' && i + 1u < limit) i += 2u;
                    else if (s[i] == '"') { ++i; closed = true; break; }
                    else ++i;
                }
                if (!closed && ln == target_line) ended_in_str = true;
                prev_sig = last_sig;
                last_sig = '"';
                has_code = true;
                continue;
            }

            if (c == '\'') {
                if (rust_life) {
                    const bool is_char = (i + 2u < limit && s[i + 1u] != '\\' && s[i + 2u] == '\'') ||
                                         (i + 3u < limit && s[i + 1u] == '\\' && s[i + 3u] == '\'');
                    if (!is_char) {
                        ++i;
                        prev_sig = last_sig;
                        last_sig = '\'';
                        has_code = true;
                        continue;
                    }
                }
                ++i;
                bool closed = false;
                while (i < limit) {
                    if (s[i] == '\\' && i + 1u < limit) i += 2u;
                    else if (s[i] == '\'') { ++i; closed = true; break; }
                    else ++i;
                }
                if (!closed && ln == target_line) ended_in_str = true;
                prev_sig = last_sig;
                last_sig = '\'';
                has_code = true;
                continue;
            }

            if (backtick && c == '`') {
                in_backtick = true;
                ++i;
                prev_sig = last_sig;
                last_sig = '`';
                has_code = true;
                continue;
            }

            if (c >= '0' && c <= '9') {
                while (i < limit && (is_ident_byte(s[i]) || s[i] == '.' || s[i] == '\'')) ++i;
                prev_sig = last_sig;
                last_sig = '0';
                has_code = true;
                continue;
            }

            if (track_brackets) {
                char partner = 0;
                bool is_open = false;
                if (bracket_info(c, &partner, &is_open)) {
                    if (is_open) {
                        OpenTok tok = { i, ln, cur_stmt_line, c };
                        vec_push(&stack, tok);
                        if (ln == target_line) opener_at_end_check = i;
                    } else {
                        for (u32 sp = stack.count; sp > 0; --sp) {
                            if (stack.data[sp - 1u].ch == partner) {
                                const OpenTok matched = stack.data[sp - 1u];
                                stack.count = sp - 1u;
                                if (matched.line < ln) {
                                    unmatched_closer = c;
                                    if (matched.stmt_line < cur_stmt_line) cur_stmt_line = matched.stmt_line;
                                    if (c != '}' && matched.stmt_line < cur_ctrl_line) cur_ctrl_line = matched.stmt_line;
                                    if (c == '}') cur_ctrl_line = ln;
                                }
                                break;
                            }
                        }
                    }
                }
            }

            prev_sig = last_sig;
            last_sig = c;
            has_code = true;
            ++i;
        }

        if (ln == target_line) {
            out->stmt_line = cur_stmt_line;
            out->ctrl_start_line = cur_ctrl_line;
            out->started_in_block_comment = line_started_bc;
            out->ended_in_block_comment = in_block_comment;
            out->in_ml_string = in_backtick || (in_triple != 0);
            out->in_line_comment = in_line_comment;
            out->in_string = ended_in_str || in_backtick || (in_triple != 0);
            out->closed_block_comment = line_started_bc && !in_block_comment;
            out->block_comment_line = line_started_bc ? line_bc_origin : block_comment_line;
            out->is_preproc = line_is_preproc;
            out->has_trailing_bs = has_trailing_bs;
            out->has_code = has_code;
            out->last_sig = last_sig;
            out->prev_sig = prev_sig;
            out->last_unmatched_closer = unmatched_closer;
            out->last_opener_at_end = (last_sig == '{' || last_sig == '(' || last_sig == '[') &&
                                      opener_at_end_check != UINT32_MAX;

            u32 unclosed = 0;
            for (u32 k = stack.count; k > 0; --k) {
                if (stack.data[k - 1u].line == target_line) ++unclosed;
                else break;
            }
            out->line_unclosed = unclosed;

            if (query_closer != 0) {
                char want_open = 0;
                bool is_open = false;
                if (bracket_info(query_closer, &want_open, &is_open) && !is_open) {
                    for (u32 sp = stack.count; sp > 0; --sp) {
                        if (stack.data[sp - 1u].ch == want_open) {
                            out->has_matched_opener = true;
                            out->matched_opener_off = stack.data[sp - 1u].off;
                            out->matched_opener_stmt_line = stack.data[sp - 1u].stmt_line;
                            break;
                        }
                    }
                }
            }
        }
    }

    vec_free(&stack);
}

bool in_comment_or_string_at(const TextBuf* b, u32 offset) {
    if (!b || b->hl_lang == HL_NONE || b->text.count == 0) return false;
    if (offset > b->text.count) offset = b->text.count;
    const u32 line = text_buf_line_of(b, offset);
    LineScan scan;
    scan_code_context(b, line, offset, 0, &scan);
    return scan.ended_in_block_comment || scan.in_line_comment || scan.in_string || scan.in_ml_string;
}

static bool skip_code_ws_comments(const char* s, u32* pos, u32 end_off, u8 lang) {
    const bool slash = has_slash_comments(lang);
    const bool hash = has_hash_comments(lang);
    u32 i = *pos;
    while (i < end_off) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n') {
            ++i;
            continue;
        }
        if (slash && c == '/' && i + 1u < end_off) {
            if (s[i + 1u] == '/') {
                while (i < end_off && s[i] != '\n') ++i;
                continue;
            }
            if (s[i + 1u] == '*') {
                i += 2u;
                while (i + 1u < end_off && !(s[i] == '*' && s[i + 1u] == '/')) ++i;
                i = (i + 1u < end_off) ? (i + 2u) : end_off;
                continue;
            }
        }
        if (hash && c == '#') {
            while (i < end_off && s[i] != '\n') ++i;
            continue;
        }
        break;
    }
    *pos = i;
    return i < end_off;
}

static bool match_kw(const char* s, u32 pos, u32 end_off, const char* kw, u32 kw_len) {
    if (pos + kw_len > end_off) return false;
    if (memcmp(s + pos, kw, kw_len) != 0) return false;
    if (pos + kw_len < end_off && is_ident_byte(s[pos + kw_len])) return false;
    return true;
}

static bool skip_balanced_parens(const char* s, u32* pos, u32 end_off, u8 lang) {
    if (*pos >= end_off || s[*pos] != '(') return false;
    const bool slash = has_slash_comments(lang);
    u32 i = *pos + 1u;
    u32 depth = 1u;
    while (i < end_off) {
        const char c = s[i];
        if (slash && c == '/' && i + 1u < end_off) {
            if (s[i + 1u] == '/') {
                while (i < end_off && s[i] != '\n') ++i;
                continue;
            }
            if (s[i + 1u] == '*') {
                i += 2u;
                while (i + 1u < end_off && !(s[i] == '*' && s[i + 1u] == '/')) ++i;
                i = (i + 1u < end_off) ? (i + 2u) : end_off;
                continue;
            }
        }
        if (c == '"' || c == '\'') {
            const char q = c;
            ++i;
            while (i < end_off && s[i] != '\n') {
                if (s[i] == '\\' && i + 1u < end_off) i += 2u;
                else if (s[i] == q) { ++i; break; }
                else ++i;
            }
            continue;
        }
        if (c == '(') ++depth;
        else if (c == ')') {
            if (--depth == 0u) {
                *pos = i + 1u;
                return true;
            }
        }
        ++i;
    }
    return false;
}

static bool is_unbraced_ctrl_header(const TextBuf* b, u32 ctrl_start_line, u32 end_off) {
    if (!b->text.data || ctrl_start_line > text_buf_line_of(b, end_off)) return false;
    const char* s = b->text.data;
    const u8 lang = b->hl_lang;
    u32 pos = text_buf_line_start(b, ctrl_start_line);
    if (!skip_code_ws_comments(s, &pos, end_off, lang)) return false;

    if (s[pos] == '}') {
        ++pos;
        if (!skip_code_ws_comments(s, &pos, end_off, lang)) return false;
        if (!match_kw(s, pos, end_off, "else", 4u)) return false;
    }

    if (match_kw(s, pos, end_off, "else", 4u)) {
        pos += 4u;
        if (!skip_code_ws_comments(s, &pos, end_off, lang)) return true;
        if (!match_kw(s, pos, end_off, "if", 2u)) return false;
        pos += 2u;
        if (!skip_code_ws_comments(s, &pos, end_off, lang)) return false;
        if (!skip_balanced_parens(s, &pos, end_off, lang)) return false;
        return !skip_code_ws_comments(s, &pos, end_off, lang);
    }

    if (match_kw(s, pos, end_off, "do", 2u)) {
        pos += 2u;
        return !skip_code_ws_comments(s, &pos, end_off, lang);
    }

    if (match_kw(s, pos, end_off, "if", 2u)) pos += 2u;
    else if (match_kw(s, pos, end_off, "for", 3u)) pos += 3u;
    else if (match_kw(s, pos, end_off, "while", 5u)) pos += 5u;
    else return false;

    if (!skip_code_ws_comments(s, &pos, end_off, lang)) return false;
    if (!skip_balanced_parens(s, &pos, end_off, lang)) return false;
    return !skip_code_ws_comments(s, &pos, end_off, lang);
}

enum LabelKind : u8 {
    LABEL_NONE = 0,
    LABEL_SWITCH = 1,
    LABEL_ACCESS = 2,
};

static LabelKind classify_label_prefix(const char* s, u32 start, u32 end_off, u8 lang, bool expect_trailing_colon) {
    u32 pos = start;
    if (!skip_code_ws_comments(s, &pos, end_off, lang)) return LABEL_NONE;

    LabelKind kind = LABEL_NONE;
    if (match_kw(s, pos, end_off, "case", 4u)) {
        pos += 4u;
        if (pos >= end_off || (!is_horiz_ws(s[pos]) && s[pos] != '(')) return LABEL_NONE;
        kind = LABEL_SWITCH;
    } else if (match_kw(s, pos, end_off, "default", 7u)) {
        pos += 7u;
        kind = LABEL_SWITCH;
    } else if (lang == HL_C &&
               (match_kw(s, pos, end_off, "public", 6u) ||
                match_kw(s, pos, end_off, "private", 7u) ||
                match_kw(s, pos, end_off, "protected", 9u))) {
        while (pos < end_off && is_ident_byte(s[pos])) ++pos;
        kind = LABEL_ACCESS;
    } else {
        return LABEL_NONE;
    }

    u32 paren_depth = 0;
    bool saw_final_colon = false;
    while (pos < end_off) {
        if (!skip_code_ws_comments(s, &pos, end_off, lang)) break;
        const char c = s[pos];
        if (c == '"' || c == '\'') {
            const char q = c;
            ++pos;
            while (pos < end_off && s[pos] != '\n') {
                if (s[pos] == '\\' && pos + 1u < end_off) pos += 2u;
                else if (s[pos] == q) { ++pos; break; }
                else ++pos;
            }
            continue;
        }
        if (c == '(') { ++paren_depth; ++pos; continue; }
        if (c == ')') { if (paren_depth > 0) --paren_depth; ++pos; continue; }
        if (c == ';' || c == '{' || c == '}' || (c == '?' && paren_depth == 0)) return LABEL_NONE;
        if (c == ':') {
            if (pos + 1u < end_off && s[pos + 1u] == ':') {
                pos += 2u;
                continue;
            }
            if (!expect_trailing_colon) return LABEL_NONE;
            ++pos;
            if (skip_code_ws_comments(s, &pos, end_off, lang)) return LABEL_NONE;
            saw_final_colon = true;
            break;
        }
        ++pos;
    }
    if (expect_trailing_colon && !saw_final_colon) return LABEL_NONE;
    return kind;
}

static bool find_prev_code_line(const TextBuf* b, u32 from_line, u32* out_line) {
    u32 checked = 0;
    u32 ln = from_line;
    while (ln > 0 && checked < 64u) {
        --ln;
        ++checked;
        const u32 le = text_buf_line_end(b, ln);
        const u32 fn = text_buf_first_nonblank(b, ln);
        if (fn == le) continue;
        LineScan sc;
        scan_code_context(b, ln, le, 0, &sc);
        if (sc.is_preproc || !sc.has_code) continue;
        *out_line = ln;
        return true;
    }
    return false;
}

static bool compute_smart_indent_after(const TextBuf* b, u32 target_line, u32 end_off, Vec<char>* out_ins) {
    const IndentKind kind = indent_kind_for(b->hl_lang);
    const u32 ls = text_buf_line_start(b, target_line);
    const u32 fn = text_buf_first_nonblank(b, target_line);
    const u32 tw = b->tab_width ? b->tab_width : 4u;

    if (kind == IND_PLAIN || end_off <= fn) {
        const u32 indent_end = fn < end_off ? fn : end_off;
        if (indent_end > ls) return vec_append(out_ins, b->text.data + ls, indent_end - ls);
        return true;
    }

    if (kind == IND_SIMPBUILD) {
        if (!append_line_indent(b, target_line, out_ins)) return false;
        if (fn == ls && end_off > ls) {
            const char* s = b->text.data;
            u32 tok_end = ls;
            while (tok_end < end_off && !is_horiz_ws(s[tok_end]) && s[tok_end] != '#') ++tok_end;
            const u32 tok_len = tok_end - ls;
            const bool is_block =
                (tok_len == 6u && !memcmp(s + ls, "config", 6u)) ||
                (tok_len == 5u && !memcmp(s + ls, "flags", 5u)) ||
                (tok_len == 3u && !memcmp(s + ls, "lib", 3u)) ||
                (tok_len == 3u && !memcmp(s + ls, "exe", 3u)) ||
                (tok_len == 3u && !memcmp(s + ls, "dll", 3u)) ||
                (tok_len == 7u && !memcmp(s + ls, "command", 7u));
            if (is_block) {
                u32 arg = tok_end;
                while (arg < end_off && is_horiz_ws(s[arg])) ++arg;
                if (arg < end_off && s[arg] != '#') {
                    return append_indent_unit(b, target_line, out_ins);
                }
            }
        }
        return true;
    }

    LineScan scan;
    scan_code_context(b, target_line, end_off, 0, &scan);

    if (scan.ended_in_block_comment) {
        if (fn < end_off) {
            const char* p = b->text.data + fn;
            const u32 rem = end_off - fn;
            if (rem >= 2u && p[0] == '/' && p[1] == '*') {
                if (!append_line_indent(b, target_line, out_ins)) return false;
                return vec_append(out_ins, " * ", 3u);
            }
            if (p[0] == '*') {
                if (!append_line_indent(b, target_line, out_ins)) return false;
                return vec_append(out_ins, "* ", 2u);
            }
        }
        return append_line_indent(b, target_line, out_ins);
    }

    if (scan.closed_block_comment && !scan.has_code && fn < end_off && b->text.data[fn] == '*') {
        return append_line_indent(b, scan.block_comment_line, out_ins);
    }

    if (kind == IND_COLON) {
        if (!append_line_indent(b, scan.stmt_line, out_ins)) return false;
        if (scan.line_unclosed > 0 || scan.last_sig == ':') {
            return append_indent_unit(b, scan.stmt_line, out_ins);
        }
        return true;
    }

    if (scan.line_unclosed > 0 || scan.last_opener_at_end) {
        if (!append_line_indent(b, scan.stmt_line, out_ins)) return false;
        return append_indent_unit(b, scan.stmt_line, out_ins);
    }

    if (scan.last_sig == ':' && scan.prev_sig != ':' && !scan.is_preproc) {
        const u32 stmt_ls = text_buf_line_start(b, scan.stmt_line);
        if (classify_label_prefix(b->text.data, stmt_ls, end_off, b->hl_lang, true) != LABEL_NONE) {
            if (!append_line_indent(b, scan.stmt_line, out_ins)) return false;
            return append_indent_unit(b, scan.stmt_line, out_ins);
        }
    }

    if (supports_unbraced_ctrl(b->hl_lang) && !scan.is_preproc &&
        is_unbraced_ctrl_header(b, scan.ctrl_start_line, end_off)) {
        if (!append_line_indent(b, scan.stmt_line, out_ins)) return false;
        return append_indent_unit(b, scan.stmt_line, out_ins);
    }

    if (scan.has_trailing_bs) {
        if (!append_line_indent(b, scan.stmt_line, out_ins)) return false;
        bool prev_had_bs = false;
        if (scan.stmt_line > 0) {
            LineScan pscan;
            scan_code_context(b, scan.stmt_line - 1u, text_buf_line_end(b, scan.stmt_line - 1u), 0, &pscan);
            prev_had_bs = pscan.has_trailing_bs;
        }
        if (!prev_had_bs) return append_indent_unit(b, scan.stmt_line, out_ins);
        return true;
    }

    if (scan.stmt_line > 0) {
        u32 p = scan.stmt_line - 1u;
        LineScan pscan;
        scan_code_context(b, p, text_buf_line_end(b, p), 0, &pscan);
        if (pscan.has_trailing_bs) {
            while (p > 0) {
                LineScan prev2;
                scan_code_context(b, p - 1u, text_buf_line_end(b, p - 1u), 0, &prev2);
                if (!prev2.has_trailing_bs) break;
                --p;
            }
            return append_line_indent(b, p, out_ins);
        }
    }

    if (supports_unbraced_ctrl(b->hl_lang) && !scan.is_preproc &&
        (scan.last_sig == ';' || scan.last_sig == '}')) {
        u32 cur_ref = scan.stmt_line;
        u32 cur_cols = indent_visual_cols(b->text.data + text_buf_line_start(b, cur_ref),
                                          text_buf_first_nonblank(b, cur_ref) - text_buf_line_start(b, cur_ref), tw);
        u32 dedent_to = UINT32_MAX;
        for (u32 step = 0; step < 32u; ++step) {
            u32 prev_ln = 0;
            if (!find_prev_code_line(b, cur_ref, &prev_ln)) break;
            const u32 prev_le = text_buf_line_end(b, prev_ln);
            LineScan pscan;
            scan_code_context(b, prev_ln, prev_le, 0, &pscan);
            if (pscan.is_preproc) break;
            const u32 p_ls = text_buf_line_start(b, pscan.stmt_line);
            const u32 p_fn = text_buf_first_nonblank(b, pscan.stmt_line);
            const u32 p_cols = indent_visual_cols(b->text.data + p_ls, p_fn - p_ls, tw);
            if (p_cols < cur_cols && is_unbraced_ctrl_header(b, pscan.ctrl_start_line, prev_le)) {
                dedent_to = pscan.stmt_line;
                cur_ref = pscan.stmt_line;
                cur_cols = p_cols;
            } else {
                break;
            }
        }
        if (dedent_to != UINT32_MAX) {
            return append_line_indent(b, dedent_to, out_ins);
        }
    }

    return append_line_indent(b, scan.stmt_line, out_ins);
}

bool try_electric_indent(TextBuf* b, char ch, bool* handled) {
    *handled = false;
    const IndentKind kind = indent_kind_for(b->hl_lang);
    if (kind == IND_PLAIN || kind == IND_SIMPBUILD) return false;

    const u32 line = text_buf_line_of(b, b->cursor);
    const u32 ls = text_buf_line_start(b, line);
    const u32 fn = text_buf_first_nonblank(b, line);

    if (ch == '}' || ch == ')' || ch == ']') {
        if (b->cursor > fn) return false;
        LineScan scan;
        scan_code_context(b, line, b->cursor, ch, &scan);
        if (scan.ended_in_block_comment || scan.in_ml_string || !scan.has_matched_opener) return false;

        Vec<char> ins = {};
        bool ok = append_line_indent(b, scan.matched_opener_stmt_line, &ins);
        if (ok && !indents_equal(b, line, &ins)) {
            ok = vec_push(&ins, ch);
            if (ok) {
                *handled = true;
                ok = text_buf_replace(b, ls, b->cursor, ins.data, ins.count, TEXT_COAL_NONE);
            }
            vec_free(&ins);
            return ok;
        }
        vec_free(&ins);
        return false;
    }

    if (ch == '{' && supports_unbraced_ctrl(b->hl_lang)) {
        if (b->cursor > fn || b->cursor == ls) return false;
        LineScan cur_scan;
        scan_code_context(b, line, b->cursor, 0, &cur_scan);
        if (cur_scan.ended_in_block_comment || cur_scan.in_ml_string) return false;

        u32 prev_ln = 0;
        if (!find_prev_code_line(b, line, &prev_ln)) return false;
        const u32 prev_le = text_buf_line_end(b, prev_ln);
        LineScan pscan;
        scan_code_context(b, prev_ln, prev_le, 0, &pscan);
        if (pscan.is_preproc || !is_unbraced_ctrl_header(b, pscan.ctrl_start_line, prev_le)) return false;

        const u32 tw = b->tab_width ? b->tab_width : 4u;
        const u32 p_ls = text_buf_line_start(b, pscan.stmt_line);
        const u32 p_fn = text_buf_first_nonblank(b, pscan.stmt_line);
        const u32 p_cols = indent_visual_cols(b->text.data + p_ls, p_fn - p_ls, tw);
        const u32 cur_cols = indent_visual_cols(b->text.data + ls, b->cursor - ls, tw);
        if (p_cols >= cur_cols) return false;

        Vec<char> ins = {};
        bool ok = append_line_indent(b, pscan.stmt_line, &ins) && vec_push(&ins, '{');
        if (ok) {
            *handled = true;
            ok = text_buf_replace(b, ls, b->cursor, ins.data, ins.count, TEXT_COAL_NONE);
        }
        vec_free(&ins);
        return ok;
    }

    if (ch == ':' && kind == IND_BRACE) {
        if (b->cursor <= fn) return false;
        LineScan scan;
        scan_code_context(b, line, b->cursor, '}', &scan);
        if (scan.ended_in_block_comment || scan.in_ml_string || scan.in_line_comment || !scan.has_matched_opener) {
            return false;
        }
        const LabelKind lk = classify_label_prefix(b->text.data, fn, b->cursor, b->hl_lang, false);
        if (lk == LABEL_NONE) return false;

        const u32 opener_ln = text_buf_line_of(b, scan.matched_opener_off);
        const char* s = b->text.data;
        u32 depth = 0;
        u32 sib_line = UINT32_MAX;
        bool in_bc = false;
        const bool slash = has_slash_comments(b->hl_lang);

        for (u32 ln = opener_ln; ln < line && sib_line == UINT32_MAX; ++ln) {
            const u32 lstart = (ln == opener_ln) ? (scan.matched_opener_off + 1u) : text_buf_line_start(b, ln);
            const u32 lend = text_buf_line_end(b, ln);
            if (!in_bc && ln > opener_ln && depth == 0u) {
                const u32 lfn = text_buf_first_nonblank(b, ln);
                if (lfn < lend && classify_label_prefix(s, lfn, lend, b->hl_lang, true) == lk) {
                    sib_line = ln;
                    break;
                }
            }
            for (u32 i = lstart; i < lend;) {
                if (in_bc) {
                    if (s[i] == '*' && i + 1u < lend && s[i + 1u] == '/') { in_bc = false; i += 2u; }
                    else ++i;
                    continue;
                }
                if (slash && s[i] == '/' && i + 1u < lend) {
                    if (s[i + 1u] == '/') break;
                    if (s[i + 1u] == '*') { in_bc = true; i += 2u; continue; }
                }
                if (s[i] == '"' || s[i] == '\'') {
                    const char q = s[i++];
                    while (i < lend) {
                        if (s[i] == '\\' && i + 1u < lend) i += 2u;
                        else if (s[i] == q) { ++i; break; }
                        else ++i;
                    }
                    continue;
                }
                if (s[i] == '{') ++depth;
                else if (s[i] == '}' && depth > 0) --depth;
                ++i;
            }
        }

        if (sib_line == UINT32_MAX) return false;
        Vec<char> ins = {};
        bool ok = append_line_indent(b, sib_line, &ins);
        if (ok && !indents_equal(b, line, &ins)) {
            ok = vec_append(&ins, s + fn, b->cursor - fn) && vec_push(&ins, ':');
            if (ok) {
                *handled = true;
                ok = text_buf_replace(b, ls, b->cursor, ins.data, ins.count, TEXT_COAL_NONE);
            }
            vec_free(&ins);
            return ok;
        }
        vec_free(&ins);
        return false;
    }

    return false;
}

}  // namespace ce_text_int

using namespace ce_text_int;

bool text_buf_find_matching_bracket(const TextBuf* b, u32 offset, u32* out_match) {
    if (!b->text.data || b->text.count == 0) return false;
    u32 pos = UINT32_MAX;
    char partner = 0;
    bool is_open = false;

    if (offset < b->text.count && bracket_info(b->text.data[offset], &partner, &is_open)) {
        pos = offset;
    } else if (offset > 0 && offset - 1u < b->text.count &&
               bracket_info(b->text.data[offset - 1u], &partner, &is_open)) {
        pos = offset - 1u;
    } else {
        return false;
    }

    const char ch = b->text.data[pos];
    const bool code_aware = (indent_kind_for(b->hl_lang) != IND_PLAIN) && !in_comment_or_string_at(b, pos);

    // Code-aware backward match uses scan_code_context (skips strings & comments).
    if (code_aware && !is_open) {
        const u32 line = text_buf_line_of(b, pos);
        LineScan scan;
        scan_code_context(b, line, pos, ch, &scan);
        if (scan.has_matched_opener) {
            if (out_match) *out_match = scan.matched_opener_off;
            return true;
        }
        return false;
    }

    // Code-aware forward match skips strings & comments.
    if (code_aware && is_open) {
        const char* s = b->text.data;
        const u32 limit = (b->text.count - (pos + 1u) > MAX_BRACKET_SCAN) ? (pos + 1u + MAX_BRACKET_SCAN) : b->text.count;
        const bool slash = has_slash_comments(b->hl_lang);
        const bool hash = has_hash_comments(b->hl_lang);
        const bool backtick = (b->hl_lang == HL_JS || b->hl_lang == HL_TS || b->hl_lang == HL_GO);
        const bool triple = (b->hl_lang == HL_PYTHON);
        u32 depth = 1u;
        for (u32 i = pos + 1u; i < limit;) {
            const char c = s[i];
            if (slash && c == '/' && i + 1u < limit) {
                if (s[i + 1u] == '/') { while (i < limit && s[i] != '\n') ++i; continue; }
                if (s[i + 1u] == '*') {
                    i += 2u;
                    while (i + 1u < limit && !(s[i] == '*' && s[i + 1u] == '/')) ++i;
                    i = (i + 1u < limit) ? (i + 2u) : limit;
                    continue;
                }
            }
            if (hash && c == '#') { while (i < limit && s[i] != '\n') ++i; continue; }
            if (triple && (c == '"' || c == '\'') && i + 2u < limit && s[i + 1u] == c && s[i + 2u] == c) {
                const char q = c;
                i += 3u;
                while (i + 2u < limit && !(s[i] == q && s[i + 1u] == q && s[i + 2u] == q)) {
                    i += (s[i] == '\\' && i + 1u < limit) ? 2u : 1u;
                }
                i = (i + 2u < limit) ? (i + 3u) : limit;
                continue;
            }
            if (c == '"' || c == '\'' || (backtick && c == '`')) {
                if (c == '\'' && b->hl_lang == HL_RUST) {
                    const bool is_char = (i + 2u < limit && s[i + 1u] != '\\' && s[i + 2u] == '\'') ||
                                         (i + 3u < limit && s[i + 1u] == '\\' && s[i + 3u] == '\'');
                    if (!is_char) { ++i; continue; }
                }
                const char q = c;
                ++i;
                while (i < limit && (c == '`' || s[i] != '\n')) {
                    if (s[i] == '\\' && i + 1u < limit) i += 2u;
                    else if (s[i] == q) { ++i; break; }
                    else ++i;
                }
                continue;
            }
            if (c == ch) ++depth;
            else if (c == partner && --depth == 0) {
                if (out_match) *out_match = i;
                return true;
            }
            ++i;
        }
        return false;
    }

    // Raw fallback (plain text, or cursor inside comment/string).
    u32 depth = 1u;
    if (is_open) {
        const u32 limit = (b->text.count - (pos + 1u) > MAX_BRACKET_SCAN) ? (pos + 1u + MAX_BRACKET_SCAN) : b->text.count;
        for (u32 i = pos + 1u; i < limit; ++i) {
            const char c = b->text.data[i];
            if (c == ch) ++depth;
            else if (c == partner && --depth == 0) {
                if (out_match) *out_match = i;
                return true;
            }
        }
    } else {
        const u32 min_pos = (pos > MAX_BRACKET_SCAN) ? (pos - MAX_BRACKET_SCAN) : 0u;
        for (u32 i = pos; i > min_pos;) {
            --i;
            const char c = b->text.data[i];
            if (c == ch) ++depth;
            else if (c == partner && --depth == 0) {
                if (out_match) *out_match = i;
                return true;
            }
        }
    }
    return false;
}

bool text_buf_insert_newline(TextBuf* b) {
    u32 a = 0, z = 0;
    text_buf_sel_range(b, &a, &z);
    const u32 line = text_buf_line_of(b, a);
    const u32 ls = text_buf_line_start(b, line);
    const u32 le = text_buf_line_end(b, line);

    if (indent_kind_for(b->hl_lang) != IND_PLAIN && text_buf_line_of(b, z) == line) {
        u32 left = a;
        while (left > ls && is_horiz_ws(b->text.data[left - 1u])) --left;
        u32 right = z;
        while (right < le && is_horiz_ws(b->text.data[right])) ++right;
        char partner = 0;
        bool is_open = false;
        if (left > ls && right < le &&
            bracket_info(b->text.data[left - 1u], &partner, &is_open) &&
            is_open && b->text.data[right] == partner) {
            LineScan scan;
            scan_code_context(b, line, left, 0, &scan);
            if (!scan.ended_in_block_comment && !scan.in_ml_string && !scan.in_line_comment &&
                scan.last_opener_at_end) {
                Vec<char> base = {};
                Vec<char> ins = {};
                bool ok = append_line_indent(b, scan.stmt_line, &base);
                char unit[64];
                u32 ulen = 0;
                detect_indent_unit(b, scan.stmt_line, unit, sizeof(unit), &ulen);
                if (ok && vec_push(&ins, '\n') &&
                    (base.count == 0 || vec_append(&ins, base.data, base.count)) &&
                    (ulen == 0 || vec_append(&ins, unit, ulen))) {
                    const u32 mid_cur = left + ins.count;
                    if (vec_push(&ins, '\n') &&
                        (base.count == 0 || vec_append(&ins, base.data, base.count))) {
                        text_buf_begin_group(b);
                        ok = text_buf_replace(b, left, right, ins.data, ins.count, TEXT_COAL_NONE);
                        if (ok) {
                            b->cursor = mid_cur;
                            b->anchor = mid_cur;
                            b->desired_col = UINT32_MAX;
                        }
                        text_buf_end_group(b);
                        vec_free(&base);
                        vec_free(&ins);
                        return ok;
                    }
                }
                vec_free(&base);
                vec_free(&ins);
            }
        }
    }

    Vec<char> ins = {};
    if (!vec_push(&ins, '\n') || !compute_smart_indent_after(b, line, a, &ins)) {
        vec_free(&ins);
        return false;
    }
    const bool ok = text_buf_replace(b, a, z, ins.data, ins.count, TEXT_COAL_NONE);
    vec_free(&ins);
    return ok;
}

bool text_buf_indent(TextBuf* b, bool dedent) {
    const u32 tw = b->tab_width ? b->tab_width : 4u;
    u32 a = 0, z = 0;
    const bool has_sel = text_buf_sel_range(b, &a, &z);
    const u32 la = text_buf_line_of(b, a);
    const u32 lz = text_buf_line_of(b, z);

    const bool whole_single_line =
        has_sel && la == lz && a == text_buf_line_start(b, la) && z == text_buf_line_end(b, la);
    if (!dedent && (!has_sel || (la == lz && !whole_single_line))) {
        if (b->use_tabs) {
            return text_buf_replace(b, a, z, "\t", 1u, TEXT_COAL_NONE);
        }
        const u32 vcol = visual_col_at(b, a);
        const u32 nspaces = tw - (vcol % tw);
        char stack_spaces[64];
        if (nspaces <= sizeof(stack_spaces)) {
            memset(stack_spaces, ' ', nspaces);
            return text_buf_replace(b, a, z, stack_spaces, nspaces, TEXT_COAL_NONE);
        }
        Vec<char> tmp = {};
        if (!vec_reserve(&tmp, nspaces)) return false;
        memset(tmp.data, ' ', nspaces);
        tmp.count = nspaces;
        const bool ok = text_buf_replace(b, a, z, tmp.data, tmp.count, TEXT_COAL_NONE);
        vec_free(&tmp);
        return ok;
    }

    u32 l0 = 0, l1 = 0;
    selected_line_range(b, &l0, &l1);

    u32 anc = b->anchor;
    u32 cur = b->cursor;
    const bool anc_is_start = has_sel && anc < cur;
    const bool cur_is_start = has_sel && cur < anc;

    char stack_spaces[64];
    Vec<char> dyn_spaces = {};
    const char* indent_str = nullptr;
    u32 indent_len = 0;
    if (!dedent) {
        if (b->use_tabs) {
            indent_str = "\t";
            indent_len = 1u;
        } else if (tw <= sizeof(stack_spaces)) {
            memset(stack_spaces, ' ', tw);
            indent_str = stack_spaces;
            indent_len = tw;
        } else {
            if (!vec_reserve(&dyn_spaces, tw)) return false;
            memset(dyn_spaces.data, ' ', tw);
            dyn_spaces.count = tw;
            indent_str = dyn_spaces.data;
            indent_len = tw;
        }
    }

    bool changed = false;
    text_buf_begin_group(b);
    for (u32 idx = l1 + 1u; idx > l0; --idx) {
        const u32 l = idx - 1u;
        const u32 ls = text_buf_line_start(b, l);
        const u32 le = text_buf_line_end(b, l);
        if (!dedent) {
            if (!text_buf_replace(b, ls, ls, indent_str, indent_len, TEXT_COAL_NONE)) break;
            anc = adjust_offset_after_edit(anc, ls, 0u, indent_len, anc_is_start);
            cur = adjust_offset_after_edit(cur, ls, 0u, indent_len, cur_is_start);
            changed = true;
        } else {
            u32 rem = 0;
            if (ls < le && b->text.data[ls] == '\t') {
                rem = 1u;
            } else {
                while (ls + rem < le && rem < tw && b->text.data[ls + rem] == ' ') ++rem;
            }
            if (rem > 0) {
                if (!text_buf_replace(b, ls, ls + rem, nullptr, 0u, TEXT_COAL_NONE)) break;
                anc = adjust_offset_after_edit(anc, ls, rem, 0u, false);
                cur = adjust_offset_after_edit(cur, ls, rem, 0u, false);
                changed = true;
            }
        }
    }
    if (changed) {
        b->anchor = anc;
        b->cursor = cur;
        b->desired_col = UINT32_MAX;
    }
    text_buf_end_group(b);
    vec_free(&dyn_spaces);
    return changed;
}

bool text_buf_move_lines(TextBuf* b, i32 dir) {
    if (dir == 0) return false;
    u32 l0 = 0, l1 = 0;
    selected_line_range(b, &l0, &l1);
    const u32 nlines = text_buf_line_count(b);

    u32 range_start = 0, range_end = 0;
    u32 part_a_start = 0, part_a_len = 0;
    u32 part_b_start = 0, part_b_len = 0;
    i64 cursor_shift = 0;

    if (dir < 0) {
        if (l0 == 0) return false;
        range_start = text_buf_line_start(b, l0 - 1u);
        range_end = text_buf_line_end(b, l1);
        part_a_start = range_start;
        part_a_len = text_buf_line_end(b, l0 - 1u) - part_a_start;
        part_b_start = text_buf_line_start(b, l0);
        part_b_len = range_end - part_b_start;
        cursor_shift = -((i64)part_a_len + 1);
    } else {
        if (l1 + 1u >= nlines) return false;
        range_start = text_buf_line_start(b, l0);
        range_end = text_buf_line_end(b, l1 + 1u);
        part_a_start = range_start;
        part_a_len = text_buf_line_end(b, l1) - part_a_start;
        part_b_start = text_buf_line_start(b, l1 + 1u);
        part_b_len = range_end - part_b_start;
        cursor_shift = (i64)part_b_len + 1;
    }

    const u32 total_len = range_end - range_start;
    Vec<char> swapped = {};
    if (!vec_reserve(&swapped, total_len)) return false;
    if (part_b_len > 0) memcpy(swapped.data, b->text.data + part_b_start, part_b_len);
    swapped.data[part_b_len] = '\n';
    if (part_a_len > 0) memcpy(swapped.data + part_b_len + 1u, b->text.data + part_a_start, part_a_len);
    swapped.count = total_len;

    const u32 orig_anc = b->anchor;
    const u32 orig_cur = b->cursor;

    text_buf_begin_group(b);
    const bool ok = text_buf_replace(b, range_start, range_end, swapped.data, swapped.count, TEXT_COAL_NONE);
    if (ok) {
        const i64 new_anc = (i64)orig_anc + cursor_shift;
        const i64 new_cur = (i64)orig_cur + cursor_shift;
        b->anchor = (new_anc < 0) ? 0u : ((u64)new_anc > b->text.count ? b->text.count : (u32)new_anc);
        b->cursor = (new_cur < 0) ? 0u : ((u64)new_cur > b->text.count ? b->text.count : (u32)new_cur);
        b->desired_col = UINT32_MAX;
    }
    text_buf_end_group(b);
    vec_free(&swapped);
    return ok;
}

bool text_buf_delete_lines(TextBuf* b) {
    u32 l0 = 0, l1 = 0;
    selected_line_range(b, &l0, &l1);
    const u32 nlines = text_buf_line_count(b);

    u32 del_start = text_buf_line_start(b, l0);
    const u32 del_end = text_buf_line_end_incl_nl(b, l1);
    if (l1 == nlines - 1u && l0 > 0) {
        --del_start;
    }
    if (del_start == del_end) return false;

    u32 orig_line = 0, orig_col = 0;
    text_buf_pos_of(b, b->cursor, &orig_line, &orig_col);

    text_buf_begin_group(b);
    const bool ok = text_buf_replace(b, del_start, del_end, nullptr, 0u, TEXT_COAL_NONE);
    if (ok) {
        const u32 new_nlines = text_buf_line_count(b);
        const u32 target_line = l0 < new_nlines ? l0 : (new_nlines - 1u);
        const u32 target_off = text_buf_offset_of(b, target_line, orig_col);
        b->cursor = target_off;
        b->anchor = target_off;
        b->desired_col = UINT32_MAX;
    }
    text_buf_end_group(b);
    return ok;
}

bool text_buf_insert_line_below(TextBuf* b) {
    const u32 line = text_buf_line_of(b, b->cursor);
    const u32 le = text_buf_line_end(b, line);

    Vec<char> ins = {};
    if (!vec_push(&ins, '\n') || !compute_smart_indent_after(b, line, le, &ins)) {
        vec_free(&ins);
        return false;
    }
    const bool ok = text_buf_replace(b, le, le, ins.data, ins.count, TEXT_COAL_NONE);
    vec_free(&ins);
    return ok;
}

bool text_buf_insert_line_above(TextBuf* b) {
    const u32 line = text_buf_line_of(b, b->cursor);
    const u32 ls = text_buf_line_start(b, line);
    const u32 fn = text_buf_first_nonblank(b, line);

    Vec<char> ins = {};
    if (indent_kind_for(b->hl_lang) != IND_PLAIN && line > 0) {
        const u32 prev = line - 1u;
        const u32 prev_fn = text_buf_first_nonblank(b, prev);
        const u32 prev_le = text_buf_line_end(b, prev);
        if (prev_fn == prev_le) {
            const u32 prev_ls = text_buf_line_start(b, prev);
            const u32 tw = b->tab_width ? b->tab_width : 4u;
            const u32 cur_cols = indent_visual_cols(b->text.data + ls, fn - ls, tw);
            const u32 prev_cols = indent_visual_cols(b->text.data + prev_ls, prev_fn - prev_ls, tw);
            if (!append_line_indent(b, prev_cols > cur_cols ? prev : line, &ins)) {
                vec_free(&ins);
                return false;
            }
        } else {
            if (!compute_smart_indent_after(b, prev, prev_le, &ins)) { vec_free(&ins); return false; }
            const u32 tw = b->tab_width ? b->tab_width : 4u;
            const u32 cur_cols = indent_visual_cols(b->text.data + ls, fn - ls, tw);
            const u32 comp_cols = indent_visual_cols(ins.data ? ins.data : "", ins.count, tw);
            if (cur_cols > comp_cols) {
                ins.count = 0;
                if (!append_line_indent(b, line, &ins)) { vec_free(&ins); return false; }
            }
        }
    } else {
        if (!append_line_indent(b, line, &ins)) { vec_free(&ins); return false; }
    }

    const u32 indent_len = ins.count;
    if (!vec_push(&ins, '\n')) {
        vec_free(&ins);
        return false;
    }

    text_buf_begin_group(b);
    const bool ok = text_buf_replace(b, ls, ls, ins.data, ins.count, TEXT_COAL_NONE);
    if (ok) {
        b->cursor = ls + indent_len;
        b->anchor = b->cursor;
        b->desired_col = UINT32_MAX;
    }
    text_buf_end_group(b);
    vec_free(&ins);
    return ok;
}

bool text_buf_toggle_comment(TextBuf* b, const char* prefix) {
    if (!prefix || !prefix[0]) return false;
    const u32 plen = (u32)strlen(prefix);
    u32 trimmed_len = plen;
    while (trimmed_len > 0 && prefix[trimmed_len - 1u] == ' ') --trimmed_len;
    if (trimmed_len == 0) return false;

    u32 l0 = 0, l1 = 0;
    selected_line_range(b, &l0, &l1);

    u32 non_empty = 0;
    bool all_commented = true;
    u32 min_indent = UINT32_MAX;

    for (u32 l = l0; l <= l1; ++l) {
        const u32 ls = text_buf_line_start(b, l);
        const u32 le = text_buf_line_end(b, l);
        const u32 fn = text_buf_first_nonblank(b, l);
        if (fn == le) continue;
        ++non_empty;
        const u32 indent = fn - ls;
        if (indent < min_indent) min_indent = indent;
        if (le - fn < trimmed_len || memcmp(b->text.data + fn, prefix, trimmed_len) != 0) {
            all_commented = false;
        }
    }

    u32 anc = b->anchor;
    u32 cur = b->cursor;
    const bool has_sel = (anc != cur);
    const bool anc_is_start = has_sel && anc < cur;
    const bool cur_is_start = has_sel && cur < anc;

    if (non_empty == 0) {
        if (l0 != l1) return false;
        const u32 ls = text_buf_line_start(b, l0);
        text_buf_begin_group(b);
        const bool ok = text_buf_replace(b, ls, ls, prefix, plen, TEXT_COAL_NONE);
        if (ok) {
            anc = adjust_offset_after_edit(anc, ls, 0u, plen, anc_is_start);
            cur = adjust_offset_after_edit(cur, ls, 0u, plen, cur_is_start);
            b->anchor = anc;
            b->cursor = cur;
            b->desired_col = UINT32_MAX;
        }
        text_buf_end_group(b);
        return ok;
    }

    bool changed = false;
    text_buf_begin_group(b);
    for (u32 idx = l1 + 1u; idx > l0; --idx) {
        const u32 l = idx - 1u;
        const u32 ls = text_buf_line_start(b, l);
        const u32 le = text_buf_line_end(b, l);
        const u32 fn = text_buf_first_nonblank(b, l);
        if (fn == le) continue;
        if (all_commented) {
            u32 rem = trimmed_len;
            if (fn + rem < le && b->text.data[fn + rem] == ' ') ++rem;
            if (!text_buf_replace(b, fn, fn + rem, nullptr, 0u, TEXT_COAL_NONE)) break;
            anc = adjust_offset_after_edit(anc, fn, rem, 0u, false);
            cur = adjust_offset_after_edit(cur, fn, rem, 0u, false);
            changed = true;
        } else {
            const u32 ins_pos = ls + min_indent;
            if (!text_buf_replace(b, ins_pos, ins_pos, prefix, plen, TEXT_COAL_NONE)) break;
            anc = adjust_offset_after_edit(anc, ins_pos, 0u, plen, anc_is_start);
            cur = adjust_offset_after_edit(cur, ins_pos, 0u, plen, cur_is_start);
            changed = true;
        }
    }
    if (changed) {
        b->anchor = anc;
        b->cursor = cur;
        b->desired_col = UINT32_MAX;
    }
    text_buf_end_group(b);
    return changed;
}
