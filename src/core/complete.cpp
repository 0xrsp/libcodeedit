// Pure multi-language autocomplete engine (ce/complete.h).
#include "ce/complete.h"
#include "ce/highlight.h"
#include "text_internal.h"
#include <string.h>

namespace {

constexpr u32 COMP_LOCAL_SCAN_LINES = 512u;     // +/- lines around cursor for local identifiers
constexpr u32 COMP_LOCAL_POOL_CAP = 256u;       // max scored local candidates before truncation

static bool is_comp_ident(u8 lang, char c) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') return true;
    return lang != HL_NONE && hl_lang_is_ident_char(lang, c) && (u8)c < 0x80u;
}

static bool is_comp_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static char to_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static bool prefix_ci(const char* s, u32 n, const char* p, u32 pn) {
    if (n < pn) return false;
    for (u32 i = 0; i < pn; ++i) {
        if (to_lower(s[i]) != to_lower(p[i])) return false;
    }
    return true;
}

static bool is_word_boundary_char(const char* s, u32 i) {
    if (i == 0) return true;
    const char prev = s[i - 1];
    const char cur = s[i];
    if (prev == '_' || prev == '-') return cur != '_' && cur != '-';
    return (prev >= 'a' && prev <= 'z') && (cur >= 'A' && cur <= 'Z');
}

// Scores `cand[0..n)` against `word[0..wn)`. Returns false if not a match.
static bool match_cand(const char* cand, u32 n, const char* word, u32 wn, bool allow_substr,
                       u8* out_tier, u32* out_score) {
    if (wn == 0) {
        *out_tier = COMP_TIER_EXACT_PREFIX;
        *out_score = n;
        return true;
    }
    if (n < wn) return false;
    if (!memcmp(cand, word, wn)) {
        *out_tier = COMP_TIER_EXACT_PREFIX;
        *out_score = n - wn;
        return true;
    }
    if (prefix_ci(cand, n, word, wn)) {
        *out_tier = COMP_TIER_CI_PREFIX;
        *out_score = n - wn;
        return true;
    }
    // Subsequence match (only when wn >= 2 to avoid noisy single-char matches across every identifier).
    if (wn >= 2u) {
        u32 wi = 0;
        u32 gaps = 0;
        u32 non_boundary = 0;
        u32 last_hit = 0;
        for (u32 i = 0; i < n && wi < wn; ++i) {
            if (to_lower(cand[i]) == to_lower(word[wi])) {
                if (wi > 0 && i > last_hit + 1u) gaps += (i - last_hit - 1u);
                if (!is_word_boundary_char(cand, i)) ++non_boundary;
                last_hit = i;
                ++wi;
            }
        }
        if (wi == wn) {
            *out_tier = COMP_TIER_SUBSEQ;
            *out_score = non_boundary * 16u + gaps * 2u + n;
            return true;
        }
    }
    if (allow_substr) {
        // Case-insensitive substring fallback (used for host-supplied symbol matches).
        for (u32 i = 0; i + wn <= n; ++i) {
            if (prefix_ci(cand + i, n - i, word, wn)) {
                *out_tier = COMP_TIER_SUBSTR;
                *out_score = i * 4u + n;
                return true;
            }
        }
    }
    return false;
}

static bool in_word_list(const char* list, const char* w, u32 n, bool nocase) {
    if (!list || !list[0] || !n) return false;
    for (const char* p = list; *p;) {
        const char* e = p;
        while (*e && *e != ' ') ++e;
        if ((u32)(e - p) == n) {
            bool eq = true;
            for (u32 k = 0; k < n; ++k) {
                const char a = nocase ? to_lower(p[k]) : p[k];
                const char b = nocase ? to_lower(w[k]) : w[k];
                if (a != b) { eq = false; break; }
            }
            if (eq) return true;
        }
        p = *e ? e + 1 : e;
    }
    return false;
}

static u32 word_start_at(const TextBuf* b, u32 off) {
    const char* s = text_buf_cstr(b);
    if (off > b->text.count) off = b->text.count;
    while (off > 0 && is_comp_ident(b->hl_lang, s[off - 1u])) --off;
    return off;
}

static bool valid_cand_str(const char* s, u32 n) {
    if (!s || n == 0 || n > 255u || (s[0] >= '0' && s[0] <= '9')) return false;
    for (u32 i = 0; i < n; ++i) {
        const u8 c = (u8)s[i];
        if (c < 32u || c == 127u) return false;
    }
    return true;
}

static u64 cand_sort_key(const CompleteCand& c) {
    // 8-bit tier | 8-bit kind | 32-bit score (clamped) | 16-bit len
    const u64 s = c.score > 0xFFFFFFFFu ? 0xFFFFFFFFull : (u64)c.score;
    return ((u64)c.tier << 56) | ((u64)c.kind << 48) | (s << 16) | (u64)c.len;
}

static bool try_add_cand(TextComplete* c, const char* s, u32 n, const char* detail, u32 detail_len,
                         u8 kind, const char* word, u32 wn, bool allow_substr) {
    if (!valid_cand_str(s, n)) return false;
    if (n == wn && !memcmp(s, word, n)) return false; // already typed verbatim

    u8 tier = 0;
    u32 score = 0;
    if (!match_cand(s, n, word, wn, allow_substr, &tier, &score)) return false;

    for (u32 i = 0; i < c->count; ++i) {
        if (c->cands[i].len == n && !memcmp(c->text.data + c->cands[i].text, s, n)) {
            if (tier < c->cands[i].tier || (tier == c->cands[i].tier && score < c->cands[i].score)) {
                c->cands[i].tier = tier;
                c->cands[i].score = score;
            }
            return true;
        }
    }

    auto write_cand_at = [&](u32 slot) -> bool {
        const u32 off = c->text.count;
        if (!vec_append(&c->text, s, n) || !vec_push(&c->text, '\0')) return false;
        u32 doff = 0;
        if (detail && detail_len > 0) {
            doff = c->text.count;
            if (!vec_append(&c->text, detail, detail_len) || !vec_push(&c->text, '\0')) return false;
        }
        c->cands[slot] = { off, (u16)n, doff, (u16)(detail_len > 0xFFFFu ? 0xFFFFu : detail_len), kind, tier, score };
        return true;
    };

    if (c->count < COMPLETE_MAX_CANDS) {
        return write_cand_at(c->count++);
    }

    // Replace the worst candidate if this one ranks strictly better.
    u32 worst_i = 0;
    u64 worst_k = cand_sort_key(c->cands[0]);
    for (u32 i = 1u; i < c->count; ++i) {
        const u64 k = cand_sort_key(c->cands[i]);
        if (k > worst_k) {
            worst_k = k;
            worst_i = i;
        }
    }
    const u64 new_k = ((u64)tier << 56) | ((u64)kind << 48) | ((u64)score << 16) | (u64)n;
    if (new_k < worst_k) {
        return write_cand_at(worst_i);
    }
    return false;
}

static void add_word_list(TextComplete* c, const char* list, u8 kind, const char* word, u32 wn) {
    if (!list || !list[0]) return;
    for (const char* p = list; *p;) {
        const char* e = p;
        while (*e && *e != ' ') ++e;
        try_add_cand(c, p, (u32)(e - p), nullptr, 0, kind, word, wn, false);
        p = *e ? e + 1 : e;
    }
}

static void sort_cands(TextComplete* c) {
    for (u32 i = 1u; i < c->count; ++i) {
        const CompleteCand cur = c->cands[i];
        const u64 rk = cand_sort_key(cur);
        u32 j = i;
        while (j > 0) {
            const CompleteCand& prev = c->cands[j - 1u];
            const u64 pk = cand_sort_key(prev);
            if (pk < rk || (pk == rk && strcmp(c->text.data + prev.text, c->text.data + cur.text) <= 0)) break;
            c->cands[j] = c->cands[j - 1u];
            --j;
        }
        c->cands[j] = cur;
    }
}

static void harvest_locals(TextComplete* c, const TextBuf* b, u32 ws, const char* word, u32 wn) {
    const u32 nlines = text_buf_line_count(b);
    const u32 cur_line = text_buf_line_of(b, ws);
    const u32 l0 = cur_line > COMP_LOCAL_SCAN_LINES ? (cur_line - COMP_LOCAL_SCAN_LINES) : 0u;
    const u32 l1 = (cur_line + COMP_LOCAL_SCAN_LINES < nlines) ? (cur_line + COMP_LOCAL_SCAN_LINES) : (nlines - 1u);

    const u8 lang = b->hl_lang;
    const bool nocase = hl_lang_nocase(lang);
    const char* kw = hl_lang_keywords(lang);
    const char* ty = hl_lang_types(lang);
    const char* co = hl_lang_consts(lang);
    const char* text = text_buf_cstr(b);

    Vec<HlSpan> spans = {};
    HlLineState st = {};
    u32 seen_locals = 0;

    for (u32 ln = l0; ln <= l1 && seen_locals < COMP_LOCAL_POOL_CAP; ++ln) {
        const u32 ls = text_buf_line_start(b, ln);
        const u32 le = text_buf_line_end(b, ln);
        if (le <= ls) {
            if (lang != HL_NONE) {
                HlLineState next = {};
                hl_lex_line(lang, "", 0, st, &next, ls, nullptr);
                st = next;
            }
            continue;
        }

        if (lang != HL_NONE) {
            spans.count = 0;
            HlLineState next = {};
            hl_lex_line(lang, text + ls, le - ls, st, &next, 0, &spans);
            st = next;

            // Scan identifier tokens outside comment/string/preproc spans.
            u32 sp = 0;
            for (u32 i = ls; i < le;) {
                const u32 rel = i - ls;
                while (sp < spans.count && spans.data[sp].start + spans.data[sp].len <= rel) ++sp;
                if (sp < spans.count && spans.data[sp].start <= rel) {
                    const u8 cls = spans.data[sp].cls;
                    if (cls == HL_COMMENT || cls == HL_STRING || cls == HL_PREPROC) {
                        i = ls + spans.data[sp].start + spans.data[sp].len;
                        continue;
                    }
                }
                if (is_comp_start(text[i])) {
                    const u32 a = i++;
                    while (i < le && is_comp_ident(lang, text[i])) ++i;
                    const u32 len = i - a;
                    if (a != ws && len >= 2u &&
                        !in_word_list(kw, text + a, len, nocase) &&
                        !in_word_list(ty, text + a, len, nocase) &&
                        !in_word_list(co, text + a, len, nocase)) {
                        if (try_add_cand(c, text + a, len, nullptr, 0, COMP_LOCAL, word, wn, false)) {
                            ++seen_locals;
                        }
                    }
                    continue;
                }
                ++i;
            }
        } else {
            for (u32 i = ls; i < le;) {
                if (is_comp_start(text[i])) {
                    const u32 a = i++;
                    while (i < le && is_comp_ident(HL_NONE, text[i])) ++i;
                    const u32 len = i - a;
                    if (a != ws && len >= 2u) {
                        if (try_add_cand(c, text + a, len, nullptr, 0, COMP_LOCAL, word, wn, false)) {
                            ++seen_locals;
                        }
                    }
                    continue;
                }
                ++i;
            }
        }
    }

    vec_free(&spans);
}

}  // namespace

void complete_free(TextComplete* c) {
    if (!c) return;
    vec_free(&c->text);
    *c = {};
}

void complete_close(TextComplete* c) {
    if (!c) return;
    c->open = false;
    c->forced = false;
}

bool complete_build(TextComplete* c, const TextBuf* b, const CompleteOpts* opts) {
    if (!c || !b) return false;
    const u32 min_prefix = opts ? opts->min_prefix : 2u;
    const bool allow_in_comments = opts ? opts->allow_in_comments : false;

    const u32 ws = word_start_at(b, b->cursor);
    const u32 wn = b->cursor - ws;
    const char* word = text_buf_cstr(b) + ws;

    if ((wn > 0 && word[0] >= '0' && word[0] <= '9') || (!c->forced && wn < min_prefix) || wn > 200u) {
        complete_close(c);
        return false;
    }
    if (!c->forced && !allow_in_comments && ce_text_int::in_comment_or_string_at(b, b->cursor)) {
        complete_close(c);
        return false;
    }

    c->word_start = ws;
    c->buf_gen = b->edit_gen;
    c->count = 0;
    c->text.count = 0;

    char w[256];
    if (wn > 0) memcpy(w, word, wn);
    w[wn] = '\0';

    harvest_locals(c, b, ws, w, wn);
    add_word_list(c, hl_lang_keywords(b->hl_lang), COMP_KEYWORD, w, wn);
    add_word_list(c, hl_lang_types(b->hl_lang), COMP_TYPE, w, wn);
    add_word_list(c, hl_lang_consts(b->hl_lang), COMP_CONST, w, wn);

    if (opts && opts->names && (wn > 0 || c->forced)) {
        const char* names[COMPLETE_MAX_CANDS] = {};
        const char* details[COMPLETE_MAX_CANDS] = {};
        const u32 got = opts->names(opts->user, w, wn, names, details, COMPLETE_MAX_CANDS);
        for (u32 i = 0; i < got && i < COMPLETE_MAX_CANDS; ++i) {
            if (!names[i]) continue;
            const u32 nlen = (u32)strlen(names[i]);
            const u32 dlen = details[i] ? (u32)strlen(details[i]) : 0u;
            try_add_cand(c, names[i], nlen, details[i], dlen, COMP_SYMBOL, w, wn, true);
        }
    }

    sort_cands(c);
    c->open = c->count > 0;
    c->sel = 0;
    c->scroll = true;
    return c->open;
}

void complete_refresh(TextComplete* c, const TextBuf* b, bool typed_ident, const CompleteOpts* opts) {
    if (!c || !b) return;
    if (typed_ident && !c->open) {
        complete_build(c, b, opts);
        return;
    }
    if (c->open && (b->edit_gen != c->buf_gen || word_start_at(b, b->cursor) != c->word_start)) {
        const u32 ws = word_start_at(b, b->cursor);
        if (ws != c->word_start || (b->cursor == c->word_start && !c->forced)) {
            complete_close(c);
        } else {
            complete_build(c, b, opts);
        }
    }
}

bool complete_accept(TextComplete* c, TextBuf* b, u32 index) {
    if (!c || !b || index >= c->count) return false;
    const char* s = complete_cand_text(c, index);
    const u32 slen = c->cands[index].len;
    const u32 ws = c->word_start;
    u32 end = b->cursor;
    const char* buf = text_buf_cstr(b);
    while (end < b->text.count && is_comp_ident(b->hl_lang, buf[end])) ++end;
    complete_close(c);
    return text_buf_replace(b, ws, end, s, slen, TEXT_COAL_NONE);
}

void complete_move(TextComplete* c, i32 delta, u32 page_rows) {
    if (!c || !c->open || c->count == 0 || delta == 0) return;
    const i32 n = (i32)c->count;
    i32 s = c->sel + delta;
    if (delta == 1 || delta == -1) {
        s = (s % n + n) % n;
    } else {
        (void)page_rows;
        if (s < 0) s = 0;
        if (s >= n) s = n - 1;
    }
    c->sel = s;
    c->scroll = true;
}

const char* complete_kind_label(u8 kind) {
    switch (kind) {
        case COMP_LOCAL: return "word";
        case COMP_KEYWORD: return "keyword";
        case COMP_TYPE: return "type";
        case COMP_CONST: return "const";
        default: return "symbol";
    }
}
