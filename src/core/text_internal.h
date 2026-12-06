#pragma once
// Internal helpers shared between text_buf.cpp and text_indent.cpp. Not for external callers.
#include "ce/highlight.h"
#include "ce/text_edit.h"

namespace ce_text_int {

constexpr u32 MAX_BRACKET_SCAN = 64u * 1024u;

inline bool is_horiz_ws(char c) { return c == ' ' || c == '\t'; }
inline bool is_ident_byte(char ch) {
    const u8 c = (u8)ch;
    return c == '_' || (c >= '0' && c <= '9') || ((c | 0x20u) >= 'a' && (c | 0x20u) <= 'z');
}
inline bool is_word_byte(u8 c) {
    return c >= 0x80u || c == '_' || (c >= '0' && c <= '9') || ((c | 0x20u) >= 'a' && (c | 0x20u) <= 'z');
}
inline char ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

bool ensure_nul(TextBuf* b);
bool ensure_out_nul(Vec<char>* out);
bool rebuild_lines(TextBuf* b);
bool apply_raw_replace(TextBuf* b, u32 start, u32 end, const char* ins, u32 ins_len);
bool normalize_newlines(const char* s, u32 len, Vec<char>* out);
void selected_line_range(const TextBuf* b, u32* out_first, u32* out_last);
u32 visual_col_at(const TextBuf* b, u32 offset);
u32 adjust_offset_after_edit(u32 off, u32 edit_pos, u32 del_len, u32 ins_len, bool stick_left_at_pos);
bool bracket_info(char c, char* partner, bool* is_open);
bool in_comment_or_string_at(const TextBuf* b, u32 offset);
bool try_electric_indent(TextBuf* b, char ch, bool* handled);
void detect_indent_unit(const TextBuf* b, u32 ref_line, char* unit, u32 cap, u32* out_len);

}  // namespace ce_text_int
