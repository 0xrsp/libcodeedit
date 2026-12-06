// Pure Vim modal keybinding engine tests: motions, operators, text objects, visual, insert undo, dot repeat, search, commands.
#include "zc/test.h"
#include "ce/vim_mode.h"
#include "ce/highlight.h"
#include <stdio.h>
#include <string.h>

namespace {

struct VimEnv {
    TextBuf b;
    VimState v;
    VimAction act;
};

void env_init(VimEnv* e, const char* text) {
    *e = {};
    text_buf_init(&e->b, 4);
    text_buf_load(&e->b, text, (u32)strlen(text));
    vim_init(&e->v);
}

void env_free(VimEnv* e) {
    vim_free(&e->v);
    text_buf_free(&e->b);
}

void env_reload(VimEnv* e, const char* text) {
    text_buf_load(&e->b, text, (u32)strlen(text));
    vim_reset(&e->v);
    e->act = {};
}

bool send_char(VimEnv* e, char ch, const char* clip = nullptr) {
    return vim_handle_input(&e->v, &e->b, VKEY_NONE, (u8)ch, false, false, false, 10, clip, &e->act);
}

void send_str(VimEnv* e, const char* s, const char* clip = nullptr) {
    for (const char* p = s; *p; ++p) send_char(e, *p, clip);
}

bool send_key(VimEnv* e, u16 key, bool ctrl = false, bool shift = false, const char* clip = nullptr) {
    return vim_handle_input(&e->v, &e->b, key, 0, ctrl, shift, false, 10, clip, &e->act);
}

bool send_ctrl(VimEnv* e, char ch, const char* clip = nullptr) {
    return vim_handle_input(&e->v, &e->b, VKEY_NONE, (u8)ch, true, false, false, 10, clip, &e->act);
}

bool text_eq(const VimEnv* e, const char* want) {
    return strcmp(text_buf_cstr(&e->b), want) == 0;
}

bool yank_eq(const VimEnv* e, const char* want) {
    const u32 wlen = (u32)strlen(want);
    return e->v.yank_reg.count == wlen && (wlen == 0 || memcmp(e->v.yank_reg.data, want, wlen) == 0);
}

} // namespace

TEST(test_vim_motions_basic, "vim: hjkl, word, line, gg/G, paragraph motions") {
    VimEnv e;
    env_init(&e, "  hello world\nfoo bar\n\nbaz qux");

    CHECK(e.b.cursor == 0);
    send_str(&e, "^");
    CHECKF(e.b.cursor == 2, "got %u", e.b.cursor);
    send_str(&e, "$");
    CHECKF(e.b.cursor == 12, "Normal '$' should sit on last char, got %u", e.b.cursor);
    send_str(&e, "0");
    CHECK(e.b.cursor == 0);

    send_str(&e, "w");
    CHECKF(e.b.cursor == 2, "got %u", e.b.cursor);
    send_str(&e, "w");
    CHECKF(e.b.cursor == 8, "got %u", e.b.cursor);
    send_str(&e, "e");
    CHECKF(e.b.cursor == 12, "got %u", e.b.cursor);
    send_str(&e, "b");
    CHECKF(e.b.cursor == 8, "got %u", e.b.cursor);
    send_str(&e, "2b");
    CHECKF(e.b.cursor == 0, "got %u", e.b.cursor);

    send_str(&e, "j");
    CHECKF(e.b.cursor == 14, "got %u", e.b.cursor);
    send_str(&e, "2l");
    CHECKF(e.b.cursor == 16, "got %u", e.b.cursor);
    send_str(&e, "h");
    CHECKF(e.b.cursor == 15, "got %u", e.b.cursor);
    send_str(&e, "j");
    CHECKF(e.b.cursor == 22, "empty line cursor got %u", e.b.cursor);
    send_str(&e, "j");
    CHECKF(e.b.cursor == 24, "desired_col across empty line got %u", e.b.cursor);

    send_str(&e, "G");
    CHECKF(e.b.cursor == 23, "got %u", e.b.cursor);
    send_str(&e, "gg");
    CHECKF(e.b.cursor == 2, "got %u", e.b.cursor);
    send_str(&e, "2G");
    CHECKF(e.b.cursor == 14, "got %u", e.b.cursor);
    send_str(&e, "4gg");
    CHECKF(e.b.cursor == 23, "got %u", e.b.cursor);

    // Paragraph motions
    send_str(&e, "{");
    CHECKF(e.b.cursor == 22, "got %u", e.b.cursor);
    send_str(&e, "{");
    CHECKF(e.b.cursor == 0, "got %u", e.b.cursor);
    send_str(&e, "}");
    CHECKF(e.b.cursor == 22, "got %u", e.b.cursor);

    // WORD motions (W / B / E)
    env_reload(&e, "foo.bar baz-qux end");
    send_str(&e, "W");
    CHECKF(e.b.cursor == 8, "W got %u", e.b.cursor);
    send_str(&e, "E");
    CHECKF(e.b.cursor == 14, "E got %u", e.b.cursor);
    send_str(&e, "B");
    CHECKF(e.b.cursor == 8, "B got %u", e.b.cursor);
    send_str(&e, "B");
    CHECKF(e.b.cursor == 0, "B got %u", e.b.cursor);

    env_free(&e);
}

TEST(test_vim_find_and_bracket, "vim: f/F/t/T, ;/,, and % bracket matching") {
    VimEnv e;
    env_init(&e, "alpha(beta[0]) gamma");

    send_str(&e, "fa");
    CHECKF(e.b.cursor == 4, "got %u", e.b.cursor);
    send_str(&e, ";");
    CHECKF(e.b.cursor == 9, "got %u", e.b.cursor);
    send_str(&e, ";");
    CHECKF(e.b.cursor == 16, "got %u", e.b.cursor);
    send_str(&e, ",");
    CHECKF(e.b.cursor == 9, "got %u", e.b.cursor);

    send_str(&e, "ta");
    CHECKF(e.b.cursor == 15, "got %u", e.b.cursor);
    send_str(&e, ";");
    CHECKF(e.b.cursor == 18, "repeat t should advance past adjacent target, got %u", e.b.cursor);

    send_str(&e, "Fa");
    CHECKF(e.b.cursor == 16, "got %u", e.b.cursor);
    send_str(&e, "Ta");
    CHECKF(e.b.cursor == 10, "got %u", e.b.cursor);

    // Bracket match at '[' (10) -> ']' (12) -> '[' (10)
    send_str(&e, "%");
    CHECKF(e.b.cursor == 12, "got %u", e.b.cursor);
    send_str(&e, "%");
    CHECKF(e.b.cursor == 10, "got %u", e.b.cursor);

    // '%' from before '(' on same line jumps to ')' (13)
    send_str(&e, "0%");
    CHECKF(e.b.cursor == 13, "got %u", e.b.cursor);

    env_free(&e);
}

TEST(test_vim_operators_and_text_objects, "vim: dd, dw, cw, ciw, di\", yi(, yy+p/P, >>, <<, x/r/J/~") {
    VimEnv e;
    env_init(&e, "one\ntwo\nthree\nfour");

    // yy + p + P + 2dd + Gdd
    send_str(&e, "yy");
    CHECK(e.act.kind == VIM_ACT_CLIP_YANK);
    CHECK(e.v.yank_linewise);
    CHECK(yank_eq(&e, "one\n"));

    send_str(&e, "p");
    CHECKF(text_eq(&e, "one\none\ntwo\nthree\nfour"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "P");
    CHECKF(text_eq(&e, "one\none\none\ntwo\nthree\nfour"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "2dd");
    CHECKF(text_eq(&e, "one\ntwo\nthree\nfour"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "Gdd");
    CHECKF(text_eq(&e, "one\ntwo\nthree"), "got '%s'", text_buf_cstr(&e.b));

    // dw, D, cw (including single-char word)
    env_reload(&e, "hello world foo");
    send_str(&e, "dw");
    CHECKF(text_eq(&e, "world foo"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "D");
    CHECKF(text_eq(&e, ""), "got '%s'", text_buf_cstr(&e.b));

    env_reload(&e, "a b c");
    send_str(&e, "cwXX");
    send_key(&e, VKEY_ESC);
    CHECKF(text_eq(&e, "XX b c"), "got '%s'", text_buf_cstr(&e.b));

    // ciw, daw, di", da", yi(, da{
    env_reload(&e, "foo bar baz");
    send_str(&e, "wci");
    CHECK(strcmp(e.v.pending_display, "ci") == 0);
    send_str(&e, "wQUX");
    send_key(&e, VKEY_ESC);
    CHECKF(text_eq(&e, "foo QUX baz"), "got '%s'", text_buf_cstr(&e.b));

    send_str(&e, "daw");
    CHECKF(text_eq(&e, "foo baz"), "got '%s'", text_buf_cstr(&e.b));

    env_reload(&e, "say \"hello world\" ok");
    send_str(&e, "di\"");
    CHECKF(text_eq(&e, "say \"\" ok"), "got '%s'", text_buf_cstr(&e.b));
    CHECK(yank_eq(&e, "hello world"));

    env_reload(&e, "say \"hello\" ok");
    send_str(&e, "da\"");
    CHECKF(text_eq(&e, "say  ok"), "got '%s'", text_buf_cstr(&e.b));

    env_reload(&e, "fn(a + b) end");
    send_str(&e, "yi(");
    CHECK(e.act.kind == VIM_ACT_CLIP_YANK);
    CHECK(!e.v.yank_linewise);
    CHECK(yank_eq(&e, "a + b"));

    env_reload(&e, "a { x; y; } b");
    send_str(&e, "f;da{");
    CHECKF(text_eq(&e, "a  b"), "got '%s'", text_buf_cstr(&e.b));

    // >> and <<
    env_reload(&e, "one\ntwo\nthree");
    send_str(&e, "2>>");
    CHECKF(text_eq(&e, "    one\n    two\nthree"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "2<<");
    CHECKF(text_eq(&e, "one\ntwo\nthree"), "got '%s'", text_buf_cstr(&e.b));

    // x, X, r, ~, J
    env_reload(&e, "abcde");
    send_str(&e, "llx");
    CHECKF(text_eq(&e, "abde"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "X");
    CHECKF(text_eq(&e, "ade"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "rZ~");
    CHECKF(text_eq(&e, "aze"), "got '%s'", text_buf_cstr(&e.b));

    env_reload(&e, "hello\n  world");
    send_str(&e, "J");
    CHECKF(text_eq(&e, "hello world"), "got '%s'", text_buf_cstr(&e.b));

    // Clipboard fallback when yank_reg is empty
    VimEnv e2;
    env_init(&e2, "ab");
    send_char(&e2, 'p', "XY");
    CHECKF(text_eq(&e2, "aXYb"), "got '%s'", text_buf_cstr(&e2.b));
    env_free(&e2);

    env_free(&e);
}

TEST(test_vim_visual_modes, "vim: Visual and Visual-Line selections and operators") {
    VimEnv e;
    env_init(&e, "hello world");

    send_str(&e, "wve");
    CHECK(e.v.mode == VIM_VISUAL);
    CHECK(e.b.anchor == 6 && e.b.cursor == 10);

    // 'o' swaps anchor and cursor
    send_str(&e, "o");
    CHECK(e.b.anchor == 10 && e.b.cursor == 6);

    send_str(&e, "d");
    CHECK(e.v.mode == VIM_NORMAL);
    CHECK(e.b.anchor == e.b.cursor);
    CHECKF(text_eq(&e, "hello "), "got '%s'", text_buf_cstr(&e.b));

    // Visual text object viw + y + p
    env_reload(&e, "alpha beta");
    send_str(&e, "viwy");
    CHECK(e.v.mode == VIM_NORMAL);
    CHECK(yank_eq(&e, "alpha"));
    send_str(&e, "wviwp");
    CHECKF(text_eq(&e, "alpha alpha"), "got '%s'", text_buf_cstr(&e.b));

    // Visual-Line V + > + d
    env_reload(&e, "one\ntwo\nthree");
    send_str(&e, "Vj>");
    CHECK(e.v.mode == VIM_NORMAL);
    CHECKF(text_eq(&e, "    one\n    two\nthree"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "Vjd");
    CHECK(e.v.mode == VIM_NORMAL);
    CHECK(e.v.yank_linewise);
    CHECKF(text_eq(&e, "three"), "got '%s'", text_buf_cstr(&e.b));

    env_free(&e);
}

TEST(test_vim_insert_undo_redo, "vim: Insert session single-undo, u and Ctrl+R, o/O/Ctrl+U") {
    VimEnv e;
    env_init(&e, "hello");

    send_str(&e, "A world");
    CHECK(e.v.mode == VIM_INSERT);
    send_key(&e, VKEY_ENTER);
    send_str(&e, "second");
    send_key(&e, VKEY_ESC);
    CHECK(e.v.mode == VIM_NORMAL);
    CHECKF(text_eq(&e, "hello world\nsecond"), "got '%s'", text_buf_cstr(&e.b));

    // Single 'u' must undo the entire Insert session
    send_str(&e, "u");
    CHECKF(text_eq(&e, "hello"), "single undo got '%s'", text_buf_cstr(&e.b));

    // Ctrl+R redoes the entire Insert session
    send_ctrl(&e, 'r');
    CHECKF(text_eq(&e, "hello world\nsecond"), "redo got '%s'", text_buf_cstr(&e.b));

    // 'o' + Ctrl+U + typing + Esc undone in one step
    env_reload(&e, "  foo");
    send_str(&e, "oextra");
    send_ctrl(&e, 'u');
    send_str(&e, "ok");
    send_key(&e, VKEY_ESC);
    CHECKF(text_eq(&e, "  foo\nok"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "u");
    CHECKF(text_eq(&e, "  foo"), "got '%s'", text_buf_cstr(&e.b));

    // 'O' preserves indent and undoes in one step
    send_str(&e, "Otop");
    send_key(&e, VKEY_ESC);
    CHECKF(text_eq(&e, "  top\n  foo"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "u");
    CHECKF(text_eq(&e, "  foo"), "got '%s'", text_buf_cstr(&e.b));

    env_free(&e);
}

TEST(test_vim_dot_repeat, "vim: dot (.) repeat for edits, insert sessions, and count override") {
    VimEnv e;
    env_init(&e, "one two three four five");

    send_str(&e, "dw");
    CHECKF(text_eq(&e, "two three four five"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, ".");
    CHECKF(text_eq(&e, "three four five"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "2.");
    CHECKF(text_eq(&e, "five"), "got '%s'", text_buf_cstr(&e.b));

    // ciw...<Esc> repeated with '.'
    env_reload(&e, "aaa bbb ccc");
    send_str(&e, "ciwX");
    send_key(&e, VKEY_ESC);
    CHECKF(text_eq(&e, "X bbb ccc"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "w.");
    CHECKF(text_eq(&e, "X X ccc"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "w.");
    CHECKF(text_eq(&e, "X X X"), "got '%s'", text_buf_cstr(&e.b));
    send_str(&e, "u");
    CHECKF(text_eq(&e, "X X ccc"), "undo after dot got '%s'", text_buf_cstr(&e.b));

    // '>>' and 'o...<Esc>' repeated with '.'
    env_reload(&e, "a\nb");
    send_str(&e, ">>j.");
    CHECKF(text_eq(&e, "    a\n    b"), "got '%s'", text_buf_cstr(&e.b));

    env_reload(&e, "top");
    send_str(&e, "oline");
    send_key(&e, VKEY_ESC);
    send_str(&e, ".");
    CHECKF(text_eq(&e, "top\nline\nline"), "got '%s'", text_buf_cstr(&e.b));

    env_free(&e);
}

TEST(test_vim_search, "vim: /, ?, n, N wrap-around, * and # word search") {
    VimEnv e;
    env_init(&e, "cat dog cat bird cat");

    send_str(&e, "/cat");
    CHECK(e.v.mode == VIM_SEARCH);
    send_key(&e, VKEY_ENTER);
    CHECK(e.v.mode == VIM_NORMAL);
    CHECKF(e.b.cursor == 8, "got %u", e.b.cursor);

    send_str(&e, "n");
    CHECKF(e.b.cursor == 17, "got %u", e.b.cursor);
    send_str(&e, "n");
    CHECKF(e.b.cursor == 0, "wrap forward got %u", e.b.cursor);
    CHECK(e.v.status_msg[0] != '\0');

    send_str(&e, "N");
    CHECKF(e.b.cursor == 17, "wrap backward got %u", e.b.cursor);

    send_str(&e, "?dog");
    send_key(&e, VKEY_ENTER);
    CHECKF(e.b.cursor == 4, "got %u", e.b.cursor);

    send_str(&e, "/nope");
    send_key(&e, VKEY_ENTER);
    CHECK(e.b.cursor == 4);
    CHECK(strstr(e.v.status_msg, "Pattern not found") != nullptr);

    // '*' and '#' whole-word search
    env_reload(&e, "foo foobar foo bar");
    send_str(&e, "*");
    CHECKF(e.b.cursor == 11, "'*' should skip 'foobar' and jump to 11, got %u", e.b.cursor);
    send_str(&e, "#");
    CHECKF(e.b.cursor == 0, "'#' got %u", e.b.cursor);

    env_free(&e);
}

TEST(test_vim_commands, "vim: :w, :q, :q!, :wq, :x, :42, :set wrap/nowrap, :noh") {
    VimEnv e;
    Vec<char> lines = {};
    for (u32 i = 1; i <= 50; ++i) {
        char buf[32];
        const int n = snprintf(buf, sizeof(buf), "line %u%s", i, i < 50 ? "\n" : "");
        if (n > 0) vec_append(&lines, buf, (u32)n);
    }
    vec_push(&lines, '\0');
    env_init(&e, lines.data);
    vec_free(&lines);

    send_str(&e, ":w");
    CHECK(e.v.mode == VIM_COMMAND);
    send_key(&e, VKEY_ENTER);
    CHECK(e.v.mode == VIM_NORMAL);
    CHECK(e.act.kind == VIM_ACT_SAVE);

    send_str(&e, ":q");
    send_key(&e, VKEY_ENTER);
    CHECK(e.act.kind == VIM_ACT_CLOSE);

    send_str(&e, ":q!");
    send_key(&e, VKEY_ENTER);
    CHECK(e.act.kind == VIM_ACT_FORCE_CLOSE);

    send_str(&e, ":wq");
    send_key(&e, VKEY_ENTER);
    CHECK(e.act.kind == VIM_ACT_SAVE_CLOSE);

    send_str(&e, ":x");
    send_key(&e, VKEY_ENTER);
    CHECK(e.act.kind == VIM_ACT_SAVE_CLOSE);

    send_str(&e, ":set wrap");
    send_key(&e, VKEY_ENTER);
    CHECK(e.act.kind == VIM_ACT_SET_WRAP && e.act.flag);

    send_str(&e, ":set nowrap");
    send_key(&e, VKEY_ENTER);
    CHECK(e.act.kind == VIM_ACT_SET_WRAP && !e.act.flag);

    send_str(&e, ":42");
    send_key(&e, VKEY_ENTER);
    CHECKF(text_buf_line_of(&e.b, e.b.cursor) == 41, "got line %u", text_buf_line_of(&e.b, e.b.cursor));

    send_str(&e, ":unknowncmd");
    send_key(&e, VKEY_ENTER);
    CHECK(e.act.kind == VIM_ACT_NONE);
    CHECK(strstr(e.v.status_msg, "Not an editor command") != nullptr);

    send_str(&e, ":noh");
    send_key(&e, VKEY_ENTER);
    CHECK(e.v.status_msg[0] == '\0');

    env_free(&e);
}

TEST(test_vim_pending_and_empty_buf, "vim: pending_display, mode names, empty buffer safety") {
    VimEnv e;
    env_init(&e, "");

    CHECK(strcmp(vim_mode_name(VIM_NORMAL), "NORMAL") == 0);
    CHECK(strcmp(vim_mode_name(VIM_INSERT), "INSERT") == 0);
    CHECK(strcmp(vim_mode_name(VIM_VISUAL), "VISUAL") == 0);
    CHECK(strcmp(vim_mode_name(VIM_VISUAL_LINE), "V-LINE") == 0);

    // Pending display formatting
    send_str(&e, "2d");
    CHECKF(strcmp(e.v.pending_display, "2d") == 0, "got '%s'", e.v.pending_display);
    send_key(&e, VKEY_ESC);
    CHECK(e.v.pending_display[0] == '\0');

    send_str(&e, "g");
    CHECK(strcmp(e.v.pending_display, "g") == 0);
    send_key(&e, VKEY_ESC);
    CHECK(e.v.pending_display[0] == '\0');

    // Operations on empty buffer must not crash
    send_str(&e, "hjklwbe0^$ggG{}%pPxXddDyyJ~>><<");
    send_ctrl(&e, 'd');
    send_ctrl(&e, 'u');
    CHECK(text_eq(&e, ""));
    CHECK(e.b.cursor == 0);
    // Pasting the yanked empty line and undoing restores empty buffer
    send_str(&e, "pu");
    CHECK(text_eq(&e, ""));
    send_ctrl(&e, 'r');
    CHECK(text_eq(&e, "\n"));
    send_str(&e, "u");
    CHECK(text_eq(&e, ""));
    CHECK(e.b.cursor == 0);

    env_free(&e);
}

TEST(test_vim_c_auto_indent, "vim: C auto-indent on Insert Enter, o, O, and electric '}'") {
    VimEnv e;
    env_init(&e, "void f() {\n}");
    e.b.hl_lang = HL_C;

    // 'o' after '{' indents +4; typing body, Enter, and '}' dedents to 0.
    send_str(&e, "oif (x) {");
    send_key(&e, VKEY_ENTER);
    send_str(&e, "a();");
    send_key(&e, VKEY_ENTER);
    send_str(&e, "}");
    send_key(&e, VKEY_ESC);
    CHECKF(text_eq(&e, "void f() {\n    if (x) {\n        a();\n    }\n}"), "got '%s'", text_buf_cstr(&e.b));

    // Single 'u' undoes entire Insert session.
    send_str(&e, "u");
    CHECKF(text_eq(&e, "void f() {\n}"), "got '%s'", text_buf_cstr(&e.b));

    // 'O' on '}' opens an indented line above '}'.
    send_str(&e, "jOreturn;");
    send_key(&e, VKEY_ESC);
    CHECKF(text_eq(&e, "void f() {\n    return;\n}"), "got '%s'", text_buf_cstr(&e.b));

    env_free(&e);
}
