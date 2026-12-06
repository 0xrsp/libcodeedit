#pragma once
// Pure multi-language autocomplete engine operating on TextBuf + HlLang (no Win32, no ImGui).
// Combines buffer-local identifiers (outside comments/strings), language keywords/types/constants from
// ce/highlight.h, and an optional host symbol callback with prefix + acronym/subsequence ranking.
#include "ce/text_edit.h"

constexpr u32 COMPLETE_MAX_CANDS = 64u;

enum CompleteCandKind : u8 {
    COMP_LOCAL = 0,
    COMP_KEYWORD = 1,
    COMP_TYPE = 2,
    COMP_CONST = 3,
    COMP_SYMBOL = 4,
};

enum CompleteMatchTier : u8 {
    COMP_TIER_EXACT_PREFIX = 0,
    COMP_TIER_CI_PREFIX = 1,
    COMP_TIER_SUBSEQ = 2,
    COMP_TIER_SUBSTR = 3,
};

struct CompleteCand {
    u32 text;               // offset into TextComplete.text (NUL-terminated)
    u16 len;
    u32 detail;             // optional detail offset into TextComplete.text (0 when detail_len == 0)
    u16 detail_len;
    u8 kind;                // CompleteCandKind
    u8 tier;                // CompleteMatchTier
    u32 score;              // lower = better within (tier, kind)
};

// Host symbol provider: writes up to `max` matching names (and optional details; `out_details` may be ignored)
// for prefix[0..prefix_len). Returned pointers must stay valid until complete_build returns.
typedef u32 (*CompleteNamesFn)(void* user, const char* prefix, u32 prefix_len, const char** out_names,
                               const char** out_details, u32 max);

struct CompleteOpts {
    CompleteNamesFn names = nullptr;
    void* user = nullptr;
    u32 min_prefix = 2u;            // minimum typed chars to auto-open (Ctrl+Space forced opens at 0+)
    bool allow_in_comments = false; // default: do not auto-open inside comments/strings unless forced
};

struct TextComplete {
    bool open;
    bool forced;            // Ctrl+Space: allows 0/1-char prefix and inside comments
    bool scroll;            // UI hint: bring `sel` into view
    u32 word_start;         // byte offset of word being completed
    u64 buf_gen;            // TextBuf.edit_gen when built
    i32 sel;                // selected candidate index
    u32 count;
    CompleteCand cands[COMPLETE_MAX_CANDS];
    Vec<char> text;
};

void complete_free(TextComplete* c);
void complete_close(TextComplete* c);

// Rebuilds candidate list for `b` at `b->cursor`. Sets c->open = (c->count > 0). Returns true when open.
bool complete_build(TextComplete* c, const TextBuf* b, const CompleteOpts* opts = nullptr);

// Updates `c` after typing or cursor edits if already open; closes when cursor leaves the word.
void complete_refresh(TextComplete* c, const TextBuf* b, bool typed_ident, const CompleteOpts* opts = nullptr);

// Replaces the word at `c->word_start`..end-of-ident with candidate `index` and closes completion.
bool complete_accept(TextComplete* c, TextBuf* b, u32 index);

// Moves selection by `delta` (`page_rows` clamps page jumps; ±1 wraps around).
void complete_move(TextComplete* c, i32 delta, u32 page_rows);

inline const char* complete_cand_text(const TextComplete* c, u32 index) {
    return (c && index < c->count && c->text.data) ? (c->text.data + c->cands[index].text) : "";
}
inline const char* complete_cand_detail(const TextComplete* c, u32 index) {
    return (c && index < c->count && c->cands[index].detail_len > 0 && c->text.data)
               ? (c->text.data + c->cands[index].detail)
               : "";
}
const char* complete_kind_label(u8 kind);
