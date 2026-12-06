// Unit tests for pure UTF-8 text buffer, undo/redo, VS Code editing operations, and search/replace.
#include "zc/test.h"
#include "ce/text_edit.h"
#include "ce/highlight.h"
#include <string.h>

namespace {

bool buf_eq(const TextBuf* b, const char* want) {
    const u32 wlen = (u32)strlen(want);
    return b->text.count == wlen && strcmp(text_buf_cstr(b), want) == 0;
}

bool vec_eq(const Vec<char>* v, const char* want, u32 wlen) {
    return v->count == wlen && (wlen == 0 || memcmp(v->data, want, wlen) == 0);
}

bool load_str(TextBuf* b, const char* s) { return text_buf_load(b, s, (u32)strlen(s)); }

void type_chars(TextBuf* b, const char* s) {
    for (u32 i = 0; s[i]; ++i) {
        CHECK(text_buf_insert_text(b, s + i, 1u, TEXT_COAL_INSERT));
    }
}

} // namespace

TEST(test_text_edit_bom_crlf, "text_edit: BOM, CRLF/CR normalization, serialize roundtrip") {
    TextBuf zero = {};
    CHECK(strcmp(text_buf_cstr(&zero), "") == 0);

    TextBuf b;
    text_buf_init(&b);
    CHECK(buf_eq(&b, ""));
    CHECK(text_buf_line_count(&b) == 1u);
    CHECK(!text_buf_dirty(&b));

    const char raw[] = "\xEF\xBB\xBFhello\r\nworld\r\n";
    const u32 raw_len = (u32)(sizeof(raw) - 1u);
    CHECK(text_buf_load(&b, raw, raw_len));
    CHECK(b.has_bom);
    CHECK(b.crlf);
    CHECK(!text_buf_dirty(&b));
    CHECK(buf_eq(&b, "hello\nworld\n"));
    CHECK(text_buf_line_count(&b) == 3u);
    CHECK(text_buf_line_start(&b, 0) == 0u && text_buf_line_end(&b, 0) == 5u);
    CHECK(text_buf_line_start(&b, 1) == 6u && text_buf_line_end(&b, 1) == 11u);
    CHECK(text_buf_line_start(&b, 2) == 12u && text_buf_line_end(&b, 2) == 12u);

    Vec<char> out = {};
    CHECK(text_buf_serialize(&b, &out));
    CHECK(vec_eq(&out, raw, raw_len));

    // Bare CR normalizes to LF without setting crlf flag.
    const char mac[] = "a\rb\rc";
    CHECK(text_buf_load(&b, mac, 5u));
    CHECK(!b.has_bom);
    CHECK(!b.crlf);
    CHECK(buf_eq(&b, "a\nb\nc"));
    CHECK(text_buf_serialize(&b, &out));
    CHECK(vec_eq(&out, "a\nb\nc", 5u));

    // Oversized load is rejected without corrupting existing buffer.
    CHECK(!text_buf_load(&b, "x", TEXT_BUF_MAX_BYTES + 1u));
    CHECK(buf_eq(&b, "a\nb\nc"));

    vec_free(&out);
    text_buf_free(&b);
}

TEST(test_text_edit_utf8_and_pos, "text_edit: UTF-8 stepping, positions, vertical desired_col") {
    // "a" (1) + "é" (2) + "€" (3) + "😀" (4) = 10 bytes, 4 codepoints.
    const char* u8s = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80";
    const u32 u8len = (u32)strlen(u8s);
    CHECK(u8len == 10u);

    CHECK(text_utf8_next(u8s, u8len, 0u) == 1u);
    CHECK(text_utf8_next(u8s, u8len, 1u) == 3u);
    CHECK(text_utf8_next(u8s, u8len, 3u) == 6u);
    CHECK(text_utf8_next(u8s, u8len, 6u) == 10u);
    CHECK(text_utf8_next(u8s, u8len, 10u) == 10u);

    CHECK(text_utf8_prev(u8s, u8len, 10u) == 6u);
    CHECK(text_utf8_prev(u8s, u8len, 6u) == 3u);
    CHECK(text_utf8_prev(u8s, u8len, 3u) == 1u);
    CHECK(text_utf8_prev(u8s, u8len, 1u) == 0u);
    CHECK(text_utf8_prev(u8s, u8len, 0u) == 0u);

    // Malformed UTF-8 must make progress in both directions without looping or reading OOB.
    const char bad[] = "\x80\xFF\xE2\x82" "x";
    const u32 bad_len = 5u;
    u32 p = 0;
    u32 steps = 0;
    while (p < bad_len && steps < 20u) {
        const u32 np = text_utf8_next(bad, bad_len, p);
        CHECK(np > p && np <= bad_len);
        p = np;
        ++steps;
    }
    CHECK(p == bad_len && steps == 5u);
    steps = 0;
    while (p > 0 && steps < 20u) {
        const u32 pp = text_utf8_prev(bad, bad_len, p);
        CHECK(pp < p);
        p = pp;
        ++steps;
    }
    CHECK(p == 0 && steps == 5u);

    TextBuf b;
    text_buf_init(&b);
    CHECK(load_str(&b, "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z\nhi\n0123456789"));

    u32 line = 99, col = 99;
    text_buf_pos_of(&b, 6u, &line, &col);
    CHECK(line == 0u && col == 3u);
    text_buf_pos_of(&b, 10u, &line, &col);
    CHECK(line == 0u && col == 4u);
    CHECK(text_buf_offset_of(&b, 0u, 3u) == 6u);
    CHECK(text_buf_offset_of(&b, 0u, 4u) == 10u);
    CHECK(text_buf_offset_of(&b, 0u, 99u) == 11u);

    // Vertical movement preserves desired_col across shorter middle line.
    text_buf_set_cursor(&b, 10u, false); // line 0, col 4
    text_buf_move_down(&b, false);       // line 1 ("hi"), clamped to col 2
    text_buf_pos_of(&b, b.cursor, &line, &col);
    CHECK(line == 1u && col == 2u);
    text_buf_move_down(&b, false);       // line 2 ("0123456789"), restores col 4
    text_buf_pos_of(&b, b.cursor, &line, &col);
    CHECK(line == 2u && col == 4u);

    // Word navigation & bounds.
    CHECK(load_str(&b, "say hello_world, caf\xC3\xA9!"));
    u32 wa = 0, wz = 0;
    text_word_bounds(&b, 6u, &wa, &wz);
    CHECK(wa == 4u && wz == 15u);
    text_word_bounds(&b, 19u, &wa, &wz);
    CHECK(wa == 17u && wz == 22u);
    CHECK(text_word_right(&b, 0u) == 3u);
    CHECK(text_word_right(&b, 3u) == 15u);
    CHECK(text_word_left(&b, 15u) == 4u);
    CHECK(text_word_left(&b, 4u) == 0u);

    text_buf_free(&b);
}

TEST(test_text_edit_smart_home_and_newline, "text_edit: smart home, auto-indent newline, line above/below") {
    TextBuf b;
    text_buf_init(&b);
    CHECK(load_str(&b, "    hello"));
    text_buf_set_cursor(&b, 9u, false);
    text_buf_move_home(&b, false);
    CHECK(b.cursor == 4u);
    text_buf_move_home(&b, false);
    CHECK(b.cursor == 0u);
    text_buf_move_home(&b, true);
    CHECK(b.anchor == 0u && b.cursor == 4u);

    // Auto-indent newline preserves indentation.
    text_buf_set_cursor(&b, 9u, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "    hello\n    "));
    CHECK(b.cursor == 14u);

    // Splitting inside indent only copies indent up to cursor.
    text_buf_set_cursor(&b, 2u, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "  \n    hello\n    "));
    CHECK(b.cursor == 5u);

    // Insert line below / above without splitting line.
    CHECK(load_str(&b, "\t  code();"));
    text_buf_set_cursor(&b, 5u, false);
    CHECK(text_buf_insert_line_below(&b));
    CHECK(buf_eq(&b, "\t  code();\n\t  "));
    CHECK(b.cursor == 14u);

    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "\t  code();") && b.cursor == 5u);

    CHECK(text_buf_insert_line_above(&b));
    CHECK(buf_eq(&b, "\t  \n\t  code();"));
    CHECK(b.cursor == 3u);
    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "\t  code();") && b.cursor == 5u);

    text_buf_free(&b);
}

TEST(test_text_edit_indent_dedent, "text_edit: Tab stop indent and multi-line indent/dedent") {
    TextBuf b;
    text_buf_init(&b, 4u);
    CHECK(load_str(&b, "ab"));
    text_buf_set_cursor(&b, 2u, false);
    CHECK(text_buf_indent(&b, false));
    CHECK(buf_eq(&b, "ab  ")); // col 2 -> +2 spaces to col 4
    CHECK(text_buf_indent(&b, false));
    CHECK(buf_eq(&b, "ab      ")); // col 4 -> +4 spaces to col 8

    // Multi-line indent & dedent in a single undo group.
    CHECK(load_str(&b, "one\ntwo\nthree"));
    b.anchor = 0u;
    b.cursor = 7u; // covers line 0 and line 1
    CHECK(text_buf_indent(&b, false));
    CHECK(buf_eq(&b, "    one\n    two\nthree"));
    CHECK(b.anchor == 0u && b.cursor == 15u);

    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "one\ntwo\nthree"));
    CHECK(b.anchor == 0u && b.cursor == 7u);

    CHECK(text_buf_redo(&b));
    CHECK(buf_eq(&b, "    one\n    two\nthree"));
    CHECK(b.anchor == 0u && b.cursor == 15u);

    CHECK(text_buf_indent(&b, true));
    CHECK(buf_eq(&b, "one\ntwo\nthree"));
    CHECK(b.anchor == 0u && b.cursor == 7u);
    CHECK(!text_buf_indent(&b, true)); // nothing left to dedent

    // Leading tab dedent.
    CHECK(load_str(&b, "\tfoo\n  bar"));
    text_buf_select_all(&b);
    CHECK(text_buf_indent(&b, true));
    CHECK(buf_eq(&b, "foo\nbar"));

    text_buf_free(&b);
}

TEST(test_text_edit_move_and_delete_lines, "text_edit: move lines up/down and delete lines") {
    TextBuf b;
    text_buf_init(&b);
    CHECK(load_str(&b, "aa\nbbb\ncccc\ndd"));

    // Move single line up.
    text_buf_set_cursor(&b, 5u, false); // inside "bbb"
    CHECK(text_buf_move_lines(&b, -1));
    CHECK(buf_eq(&b, "bbb\naa\ncccc\ndd"));
    CHECK(b.cursor == 2u);
    CHECK(!text_buf_move_lines(&b, -1)); // already at top

    // Move multi-line selection down.
    b.anchor = 0u;
    b.cursor = 5u; // lines 0..1 ("bbb", "aa")
    CHECK(text_buf_move_lines(&b, 1));
    CHECK(buf_eq(&b, "cccc\nbbb\naa\ndd"));
    CHECK(b.anchor == 5u && b.cursor == 10u);

    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "bbb\naa\ncccc\ndd"));
    CHECK(b.anchor == 0u && b.cursor == 5u);

    // Delete lines: middle, select_line (must not delete following line), last line.
    CHECK(load_str(&b, "l0\nl1\nl2\nl3"));
    text_buf_select_line(&b, 1u);
    CHECK(text_buf_delete_lines(&b));
    CHECK(buf_eq(&b, "l0\nl2\nl3"));

    // Delete last line removes preceding newline cleanly.
    text_buf_goto_line(&b, 3u);
    CHECK(text_buf_delete_lines(&b));
    CHECK(buf_eq(&b, "l0\nl2"));

    // Delete multi-line selection.
    text_buf_select_all(&b);
    CHECK(text_buf_delete_lines(&b));
    CHECK(buf_eq(&b, ""));
    CHECK(!text_buf_delete_lines(&b));

    text_buf_free(&b);
}

TEST(test_text_edit_toggle_comment, "text_edit: toggle line comments preserving minimum indent") {
    TextBuf b;
    text_buf_init(&b);
    CHECK(load_str(&b, "    int a = 1;\n\n        int b = 2;"));
    text_buf_select_all(&b);

    CHECK(text_buf_toggle_comment(&b, "// "));
    CHECK(buf_eq(&b, "    // int a = 1;\n\n    //     int b = 2;"));

    // Single undo reverts all lines at once.
    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "    int a = 1;\n\n        int b = 2;"));
    CHECK(text_buf_redo(&b));
    CHECK(buf_eq(&b, "    // int a = 1;\n\n    //     int b = 2;"));

    // Toggling again uncomments cleanly.
    CHECK(text_buf_toggle_comment(&b, "// "));
    CHECK(buf_eq(&b, "    int a = 1;\n\n        int b = 2;"));

    // Works when existing comments mix with and without trailing space.
    CHECK(load_str(&b, "  // one\n  //two"));
    text_buf_select_all(&b);
    CHECK(text_buf_toggle_comment(&b, "// "));
    CHECK(buf_eq(&b, "  one\n  two"));

    text_buf_free(&b);
}

TEST(test_text_edit_undo_coalesce_dirty, "text_edit: undo coalescing, groups, redo truncation, dirty tracking") {
    TextBuf b;
    text_buf_init(&b);
    CHECK(!text_buf_dirty(&b));

    // Typing a word coalesces; space after word starts a new undo op.
    type_chars(&b, "hello world");
    CHECK(buf_eq(&b, "hello world"));
    CHECK(text_buf_dirty(&b));
    CHECK(b.undo_pos == 2u);

    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "hello"));
    CHECK(text_buf_dirty(&b));

    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, ""));
    CHECK(!text_buf_dirty(&b)); // Undone all the way back to initial state!

    CHECK(text_buf_redo(&b));
    CHECK(buf_eq(&b, "hello"));
    CHECK(text_buf_dirty(&b));

    // Mark saved here; typing more must not coalesce across saved point.
    text_buf_mark_saved(&b);
    CHECK(!text_buf_dirty(&b));
    type_chars(&b, "!");
    CHECK(buf_eq(&b, "hello!"));
    CHECK(text_buf_dirty(&b));
    CHECK(!text_buf_redo(&b)); // Redo tail (" world") was truncated!

    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "hello"));
    CHECK(!text_buf_dirty(&b)); // Back at saved state!

    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, ""));
    CHECK(text_buf_dirty(&b)); // Before saved state => dirty again!

    // Coalesced backspace and forward delete.
    CHECK(load_str(&b, "abcdef"));
    text_buf_set_cursor(&b, 6u, false);
    CHECK(text_buf_backspace(&b));
    CHECK(text_buf_backspace(&b));
    CHECK(text_buf_backspace(&b));
    CHECK(buf_eq(&b, "abc"));
    CHECK(b.undo_pos == 1u);
    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "abcdef") && b.cursor == 6u);
    CHECK(!text_buf_dirty(&b));

    text_buf_set_cursor(&b, 0u, false);
    CHECK(text_buf_delete(&b));
    CHECK(text_buf_delete(&b));
    CHECK(buf_eq(&b, "cdef"));
    CHECK(b.undo_pos == 1u);
    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "abcdef") && b.cursor == 0u);

    // Explicit nested undo group.
    text_buf_begin_group(&b);
    text_buf_begin_group(&b);
    CHECK(text_buf_replace(&b, 0u, 1u, "A", 1u));
    text_buf_end_group(&b);
    CHECK(text_buf_replace(&b, 5u, 6u, "F", 1u));
    text_buf_end_group(&b);
    CHECK(buf_eq(&b, "AbcdeF"));
    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "abcdef"));
    CHECK(text_buf_redo(&b));
    CHECK(buf_eq(&b, "AbcdeF"));

    // Undo history cap (> 1024 non-coalesced ops) compacts cleanly.
    CHECK(load_str(&b, ""));
    for (u32 i = 0; i < 1200u; ++i) {
        CHECK(text_buf_insert_text(&b, "x", 1u, TEXT_COAL_NONE));
    }
    CHECK(b.text.count == 1200u);
    CHECK(b.undo.count <= 1024u);
    CHECK(text_buf_undo(&b));
    CHECK(b.text.count == 1199u);

    text_buf_free(&b);
}

TEST(test_text_edit_brackets, "text_edit: matching brackets forward/backward and nested") {
    TextBuf b;
    text_buf_init(&b);
    CHECK(load_str(&b, "fn(a[0], {b(1)})"));

    u32 m = 0;
    CHECK(text_buf_find_matching_bracket(&b, 2u, &m) && m == 15u);  // '(' -> ')'
    CHECK(text_buf_find_matching_bracket(&b, 16u, &m) && m == 2u);  // EOF checks offset - 1 (')') -> '('
    CHECK(text_buf_find_matching_bracket(&b, 4u, &m) && m == 6u);   // '[' -> ']'
    CHECK(text_buf_find_matching_bracket(&b, 6u, &m) && m == 4u);   // ']' -> '['
    CHECK(text_buf_find_matching_bracket(&b, 9u, &m) && m == 14u);  // '{' -> '}'
    CHECK(text_buf_find_matching_bracket(&b, 14u, &m) && m == 9u);  // '}' -> '{'
    CHECK(text_buf_find_matching_bracket(&b, 11u, &m) && m == 13u); // inner '(' -> ')'
    CHECK(!text_buf_find_matching_bracket(&b, 0u, &m));             // 'f' not a bracket

    CHECK(load_str(&b, "((unmatched)"));
    CHECK(!text_buf_find_matching_bracket(&b, 0u, &m));
    CHECK(text_buf_find_matching_bracket(&b, 1u, &m) && m == 11u);

    text_buf_free(&b);
}

TEST(test_text_edit_clipboard, "text_edit: copy/cut/paste with VS Code whole-line semantics") {
    TextBuf b;
    text_buf_init(&b);
    CHECK(load_str(&b, "first\nsecond\nthird"));

    Vec<char> clip = {};
    bool whole = false;

    // Copy with no selection => whole current line with trailing '\n'.
    text_buf_set_cursor(&b, 8u, false); // inside "second"
    CHECK(text_buf_copy_text(&b, &clip, &whole));
    CHECK(whole);
    CHECK(vec_eq(&clip, "second\n", 7u));

    // Paste whole-line above current line (line 0) keeping cursor on line 0 (now line 1).
    text_buf_set_cursor(&b, 2u, false); // "fi|rst"
    CHECK(text_buf_paste_text(&b, clip.data, clip.count, true));
    CHECK(buf_eq(&b, "second\nfirst\nsecond\nthird"));
    CHECK(b.cursor == 9u); // "second\nfi|rst..."

    // Cut with no selection => copies whole line and deletes it.
    text_buf_set_cursor(&b, 0u, false);
    CHECK(text_buf_cut_text(&b, &clip, &whole));
    CHECK(whole);
    CHECK(vec_eq(&clip, "second\n", 7u));
    CHECK(buf_eq(&b, "first\nsecond\nthird"));

    // Selection copy/cut/paste (with CRLF normalization on paste).
    b.anchor = 0u;
    b.cursor = 5u;
    CHECK(text_buf_copy_text(&b, &clip, &whole));
    CHECK(!whole);
    CHECK(vec_eq(&clip, "first", 5u));
    CHECK(text_buf_paste_text(&b, "ONE\r\nTWO", 8u, false));
    CHECK(buf_eq(&b, "ONE\nTWO\nsecond\nthird"));

    vec_free(&clip);
    text_buf_free(&b);
}

TEST(test_text_edit_search_replace, "text_edit: search case/whole-word, step wrap, replace one & all") {
    TextBuf b;
    text_buf_init(&b);
    CHECK(load_str(&b, "foo Foo foobar FOO foo"));

    TextSearch s = {};
    // Case-insensitive substring: matches all 5 ("foo", "Foo", "foo" in "foobar", "FOO", "foo").
    text_search_run(&s, &b, "foo", false, false);
    CHECK(s.matches.count == 5u);

    // Case-insensitive whole-word: excludes "foobar" -> 4 matches.
    text_search_run(&s, &b, "foo", false, true);
    CHECK(s.matches.count == 4u);

    // Case-sensitive whole-word: only lowercase "foo" at 0 and 19 -> 2 matches.
    text_search_run(&s, &b, "foo", true, true);
    CHECK(s.matches.count == 2u);
    CHECK(s.matches.data[0].start == 0u && s.matches.data[1].start == 19u);

    // Step forward with wrap-around, then backward with wrap-around.
    text_buf_set_cursor(&b, 0u, false);
    CHECK(text_search_step(&s, &b, true));
    CHECK(b.anchor == 0u && b.cursor == 3u && s.current == 0);
    CHECK(text_search_step(&s, &b, true));
    CHECK(b.anchor == 19u && b.cursor == 22u && s.current == 1);
    CHECK(text_search_step(&s, &b, true)); // wraps to 0
    CHECK(b.anchor == 0u && b.cursor == 3u && s.current == 0);
    CHECK(text_search_step(&s, &b, false)); // wraps back to 1
    CHECK(b.anchor == 19u && b.cursor == 22u && s.current == 1);

    // Replace one (even when replacement contains the query!).
    CHECK(load_str(&b, "foo bar foo"));
    text_search_run(&s, &b, "foo", true, false);
    CHECK(text_search_step(&s, &b, true));
    CHECK(text_search_replace_one(&s, &b, "foobar", 6u));
    CHECK(buf_eq(&b, "foobar bar foo"));
    // Should advance to the second "foo", not re-select inside "foobar".
    CHECK(b.anchor == 11u && b.cursor == 14u);

    // Replace all in a single undo group.
    CHECK(load_str(&b, "cat Cat scatter CAT"));
    text_search_run(&s, &b, "cat", false, true);
    CHECK(s.matches.count == 3u);
    const u32 n = text_search_replace_all(&s, &b, "dog", 3u);
    CHECK(n == 3u);
    CHECK(buf_eq(&b, "dog dog scatter dog"));
    CHECK(s.matches.count == 0u);

    // Single undo reverts all 3 replacements.
    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "cat Cat scatter CAT"));
    CHECK(text_buf_redo(&b));
    CHECK(buf_eq(&b, "dog dog scatter dog"));

    text_search_free(&s);
    text_buf_free(&b);
}

TEST(test_text_edit_c_auto_indent, "text_edit: C/C++ Enter auto-indent, pair split, unbraced control, switch, electric chars") {
    TextBuf b;
    text_buf_init(&b, 4u, HL_C);

    // 1. Typing a full C function with nested braces and electric '}'.
    type_chars(&b, "int foo(int x) {");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "int foo(int x) {\n    "));
    type_chars(&b, "if (x > 0) {");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "int foo(int x) {\n    if (x > 0) {\n        "));
    type_chars(&b, "return 1;");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "int foo(int x) {\n    if (x > 0) {\n        return 1;\n        "));
    type_chars(&b, "}");
    CHECK(buf_eq(&b, "int foo(int x) {\n    if (x > 0) {\n        return 1;\n    }"));
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "return 0;");
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "}");
    CHECK(buf_eq(&b, "int foo(int x) {\n    if (x > 0) {\n        return 1;\n    }\n    return 0;\n}"));

    // Single undo on electric '}' reverts both '}' and dedent together.
    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "int foo(int x) {\n    if (x > 0) {\n        return 1;\n    }\n    return 0;\n    "));
    CHECK(text_buf_redo(&b));
    CHECK(buf_eq(&b, "int foo(int x) {\n    if (x > 0) {\n        return 1;\n    }\n    return 0;\n}"));

    // 2. Splitting '{|}', '{ | }', '(|)', '[|]'.
    CHECK(load_str(&b, "void f() {}"));
    text_buf_set_cursor(&b, 10u, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "void f() {\n    \n}"));
    CHECK(b.cursor == 15u);
    CHECK(text_buf_undo(&b));
    CHECK(buf_eq(&b, "void f() {}") && b.cursor == 10u);
    CHECK(text_buf_redo(&b));
    CHECK(buf_eq(&b, "void f() {\n    \n}") && b.cursor == 15u);

    CHECK(load_str(&b, "    if (a) {   }"));
    text_buf_set_cursor(&b, 13u, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "    if (a) {\n        \n    }"));
    CHECK(b.cursor == 21u);

    CHECK(load_str(&b, "int arr[] = []"));
    text_buf_set_cursor(&b, 13u, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "int arr[] = [\n    \n]"));
    CHECK(b.cursor == 18u);

    // 3. Unbraced C control headers + single-statement body dedent + Allman '{'.
    CHECK(load_str(&b, ""));
    type_chars(&b, "if (a)");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "if (a)\n    "));
    type_chars(&b, "return 1;");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "if (a)\n    return 1;\n"));
    type_chars(&b, "else");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "if (a)\n    return 1;\nelse\n    "));
    type_chars(&b, "return 2;");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "if (a)\n    return 1;\nelse\n    return 2;\n"));

    // Nested unbraced headers dedent back to outermost enclosing unbraced header.
    CHECK(load_str(&b, ""));
    type_chars(&b, "if (a)");
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "for (int i = 0; i < n; ++i)");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "if (a)\n    for (int i = 0; i < n; ++i)\n        "));
    type_chars(&b, "sum += i;");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "if (a)\n    for (int i = 0; i < n; ++i)\n        sum += i;\n"));

    // Inside braced 'if (a) {', unbraced 'if (b)' dedents only to 'if (b)' (indent 4), not 0.
    CHECK(load_str(&b, "if (a) {\n    if (b)"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "c();");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "if (a) {\n    if (b)\n        c();\n    "));

    // Allman style: typing '{' on indented line after unbraced 'if (x)' aligns '{' with 'if (x)'.
    CHECK(load_str(&b, ""));
    type_chars(&b, "if (x)");
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "{");
    CHECK(buf_eq(&b, "if (x)\n{"));
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "if (x)\n{\n    "));

    // '} else' unbraced + '} while (0)' NOT treated as unbraced loop header.
    CHECK(load_str(&b, "if (a) {\n    x();\n} else"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "y();");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "if (a) {\n    x();\n} else\n    y();\n"));

    CHECK(load_str(&b, "do {\n    x();\n} while (0);"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "do {\n    x();\n} while (0);\n"));

    // 4. Multi-line function signature & calls.
    CHECK(load_str(&b, ""));
    type_chars(&b, "void long_fn(");
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "int a,");
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "int b) {");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "void long_fn(\n    int a,\n    int b) {\n    "));
    type_chars(&b, "return;");
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "}");
    CHECK(buf_eq(&b, "void long_fn(\n    int a,\n    int b) {\n    return;\n}"));

    CHECK(load_str(&b, "foo(\n    a,\n    b);"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "foo(\n    a,\n    b);\n"));

    // 5. switch / case / default and electric ':'.
    CHECK(load_str(&b, "switch (x) {\n    case 1:"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "switch (x) {\n    case 1:\n        "));
    type_chars(&b, "break;");
    CHECK(text_buf_insert_newline(&b));
    type_chars(&b, "case 2:");
    CHECK(buf_eq(&b, "switch (x) {\n    case 1:\n        break;\n    case 2:"));

    // 6. Block comments, strings, line comments, C++14 digit separators, preprocessor macros.
    CHECK(load_str(&b, "/*\n * hello"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "/*\n * hello\n * "));
    type_chars(&b, "*/");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "/*\n * hello\n * */\n"));

    CHECK(load_str(&b, "const char* s = \"{\"; // {"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "const char* s = \"{\"; // {\n"));

    CHECK(load_str(&b, "int n = 1'000'000; if (a) {"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "int n = 1'000'000; if (a) {\n    "));

    CHECK(load_str(&b, "#define M() \\"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "#define M() \\\n    "));
    type_chars(&b, "do_it()");
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "#define M() \\\n    do_it()\n"));

    // 7. Tab-indented C file preserves tabs; Ctrl+Enter / Ctrl+Shift+Enter respect C indent.
    CHECK(load_str(&b, "void f() {\n\ta();\n}"));
    text_buf_set_cursor(&b, 12u, false); // on "\ta();"
    CHECK(text_buf_insert_line_below(&b));
    CHECK(buf_eq(&b, "void f() {\n\ta();\n\t\n}"));
    text_buf_set_cursor(&b, b.text.count - 1u, false); // on "}"
    CHECK(text_buf_insert_line_above(&b));
    CHECK(buf_eq(&b, "void f() {\n\ta();\n\t\n\t\n}"));

    // 8. Python & YAML colon auto-indent.
    text_buf_init(&b, 4u, HL_PYTHON);
    CHECK(load_str(&b, "def foo(x):"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "def foo(x):\n    "));

    text_buf_init(&b, 2u, HL_YAML);
    CHECK(load_str(&b, "services:"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "services:\n  "));

    // 9. Simpbuild (.sb) block-header auto-indent.
    text_buf_free(&b);
    text_buf_init(&b, 4u, HL_SIMPBUILD);
    CHECK(load_str(&b, "lib ce_core"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "lib ce_core\n    "));

    CHECK(load_str(&b, "exe app windows # gui"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "exe app windows # gui\n    "));

    CHECK(load_str(&b, "lib ce_core\n    src a.cpp"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "lib ce_core\n    src a.cpp\n    "));

    CHECK(load_str(&b, "project libcodeedit"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "project libcodeedit\n"));

    CHECK(load_str(&b, "# lib commented"));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(text_buf_insert_newline(&b));
    CHECK(buf_eq(&b, "# lib commented\n"));

    text_buf_free(&b);
}


TEST(test_text_edit_autopairs_marks_tabs, "text_edit: auto-close pairs, comment-aware brackets, tab policy, marks") {
    // 1. Auto-close pairs, selection wrapping, step-over, pair-backspace, comment/string guard.
    TextBuf b;
    text_buf_init(&b, 4u, HL_C);
    b.auto_close_pairs = true;
    CHECK(load_str(&b, ""));
    CHECK(text_buf_type_char(&b, "(", 1u));
    CHECK(buf_eq(&b, "()") && b.cursor == 1u);
    CHECK(text_buf_type_char(&b, "\"", 1u));
    CHECK(buf_eq(&b, "(\"\")") && b.cursor == 2u);
    // Step over closing quote and paren.
    CHECK(text_buf_type_char(&b, "\"", 1u));
    CHECK(b.cursor == 3u);
    CHECK(text_buf_type_char(&b, ")", 1u));
    CHECK(b.cursor == 4u);
    CHECK(buf_eq(&b, "(\"\")"));

    // Selection wrap.
    CHECK(load_str(&b, "hello"));
    text_buf_select_all(&b);
    CHECK(text_buf_type_char(&b, "{", 1u));
    CHECK(buf_eq(&b, "{hello}"));
    CHECK(b.anchor == 1u && b.cursor == 6u);

    // Pair backspace.
    CHECK(load_str(&b, ""));
    CHECK(text_buf_type_char(&b, "[", 1u));
    CHECK(buf_eq(&b, "[]") && b.cursor == 1u);
    CHECK(text_buf_backspace(&b));
    CHECK(buf_eq(&b, "") && b.cursor == 0u);

    // Do not auto-close inside line comments.
    CHECK(load_str(&b, "// "));
    text_buf_set_cursor(&b, 3u, false);
    CHECK(text_buf_type_char(&b, "(", 1u));
    CHECK(buf_eq(&b, "// ("));

    b.hl_lang = HL_SIMPBUILD;
    CHECK(load_str(&b, "# "));
    text_buf_set_cursor(&b, 2u, false);
    CHECK(text_buf_type_char(&b, "(", 1u));
    CHECK(buf_eq(&b, "# ("));
    b.hl_lang = HL_C;

    // 2. Comment/string-aware bracket matching.
    CHECK(load_str(&b, "if (a) { const char* s = \"}\"; return 1; }"));
    u32 match = 0;
    CHECK(text_buf_find_matching_bracket(&b, 7u, &match));
    CHECK(match == b.text.count - 1u); // skips the '}' inside string literal!

    // 3. use_tabs auto-detected on load and honored by text_buf_indent.
    CHECK(load_str(&b, "void f() {\n\tint x = 0;\n}"));
    CHECK(b.use_tabs);
    text_buf_set_cursor(&b, 11u, false);
    CHECK(text_buf_indent(&b, false));
    CHECK(buf_eq(&b, "void f() {\n\t\tint x = 0;\n}"));

    // 4. Diagnostic marks shift across line edits.
    CHECK(load_str(&b, "line0\nline1\nline2\nline3"));
    CHECK(text_buf_add_mark(&b, 2u, 1u, TEXT_MARK_ERROR, "bad", 3u));
    text_buf_set_cursor(&b, 0u, false);
    CHECK(text_buf_replace(&b, 0u, 0u, "new\n", 4u));
    CHECK(b.marks.count == 1u && b.marks.data[0].line == 3u);
    CHECK(text_buf_replace(&b, 0u, 4u, nullptr, 0u));
    CHECK(b.marks.data[0].line == 2u);

    text_buf_free(&b);
}
