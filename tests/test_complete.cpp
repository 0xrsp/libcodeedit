// Unit tests for the pure multi-language autocomplete engine (ce/complete.h).
#include "zc/test.h"
#include "ce/complete.h"
#include "ce/highlight.h"
#include <string.h>

namespace {

static u32 test_names_cb(void*, const char* prefix, u32 prefix_len, const char** out_names,
                         const char** out_details, u32 max) {
    static const char* const SYMS[] = { "sub_140001000", "printf", "process_packet", "my_custom_sym" };
    static const char* const DETS[] = { "void(int)", "int(const char*, ...)", "bool(u8*)", nullptr };
    u32 k = 0;
    for (u32 i = 0; i < 4u && k < max; ++i) {
        if (prefix_len == 0 || strstr(SYMS[i], prefix) != nullptr ||
            (SYMS[i][0] | 0x20) == (prefix[0] | 0x20)) {
            out_names[k] = SYMS[i];
            if (out_details) out_details[k] = DETS[i];
            ++k;
        }
    }
    return k;
}

static bool has_cand(const TextComplete* c, const char* want) {
    for (u32 i = 0; i < c->count; ++i) {
        if (strcmp(complete_cand_text(c, i), want) == 0) return true;
    }
    return false;
}

}  // namespace

TEST(test_complete_c_locals_keywords_and_ranking, "complete: C locals, keywords, types, comments skip, ranking") {
    TextBuf b;
    text_buf_init(&b, 4u, HL_C);
    const char* src =
        "// my_comment_var should be ignored\n"
        "const char* str_lit = \"my_string_var\";\n"
        "int my_value_alpha = 1;\n"
        "int my_val = 2;\n"
        "my_";
    CHECK(text_buf_load(&b, src, (u32)strlen(src)));
    text_buf_set_cursor(&b, b.text.count, false);

    TextComplete comp = {};
    CompleteOpts opts = {};
    opts.names = test_names_cb;

    CHECK(complete_build(&comp, &b, &opts));
    CHECK(comp.open);
    CHECK(has_cand(&comp, "my_value_alpha"));
    CHECK(has_cand(&comp, "my_val"));
    CHECK(has_cand(&comp, "my_custom_sym"));
    CHECK(!has_cand(&comp, "my_comment_var"));
    CHECK(!has_cand(&comp, "my_string_var"));
    // Shorter exact prefix ("my_val") ranks before "my_value_alpha".
    CHECK(strcmp(complete_cand_text(&comp, 0), "my_val") == 0);

    // Accept replaces word and closes completion.
    CHECK(complete_accept(&comp, &b, 0));
    CHECK(!comp.open);
    CHECK(strstr(text_buf_cstr(&b), "\nmy_val") != nullptr);

    complete_free(&comp);
    text_buf_free(&b);
}

TEST(test_complete_python_and_acronym_and_forced, "complete: Python keywords, acronym subsequence, Ctrl+Space forced") {
    TextBuf b;
    text_buf_init(&b, 4u, HL_PYTHON);
    const char* src =
        "# py_ignored_comment\n"
        "def text_buf_replace(x):\n"
        "    tbr";
    CHECK(text_buf_load(&b, src, (u32)strlen(src)));
    text_buf_set_cursor(&b, b.text.count, false);

    TextComplete comp = {};
    CHECK(complete_build(&comp, &b, nullptr));
    CHECK(has_cand(&comp, "text_buf_replace")); // subsequence / acronym match!

    // Check Python keyword completion.
    CHECK(text_buf_load(&b, "ret", 3u));
    text_buf_set_cursor(&b, 3u, false);
    CHECK(complete_build(&comp, &b, nullptr));
    CHECK(has_cand(&comp, "return"));

    // Forced completion on 1-char or 0-char prefix.
    CHECK(text_buf_load(&b, "p", 1u));
    text_buf_set_cursor(&b, 1u, false);
    CHECK(!complete_build(&comp, &b, nullptr)); // < min_prefix (2)
    comp.forced = true;
    CompleteOpts opts = {};
    opts.names = test_names_cb;
    CHECK(complete_build(&comp, &b, &opts));
    CHECK(has_cand(&comp, "pass"));
    CHECK(has_cand(&comp, "printf"));
    // External callback details preserved.
    bool saw_det = false;
    for (u32 i = 0; i < comp.count; ++i) {
        if (strcmp(complete_cand_text(&comp, i), "printf") == 0 &&
            strcmp(complete_cand_detail(&comp, i), "int(const char*, ...)") == 0) {
            saw_det = true;
        }
    }
    CHECK(saw_det);

    complete_free(&comp);
    text_buf_free(&b);
}

TEST(test_complete_simpbuild, "complete: Simpbuild keywords, properties, modes, built-in vars, and locals") {
    TextBuf b;
    text_buf_init(&b, 4u, HL_SIMPBUILD);
    const char* src =
        "# sb_comment_token should be ignored\n"
        "set zc_cfg /guard:cf\n"
        "lib ce_core\n"
        "    cflags /W4 -Wno-unused-parameter\n"
        "    use ce_";
    CHECK(text_buf_load(&b, src, (u32)strlen(src)));
    text_buf_set_cursor(&b, b.text.count, false);

    TextComplete comp = {};
    CHECK(complete_build(&comp, &b, nullptr));
    CHECK(has_cand(&comp, "ce_core"));
    CHECK(!has_cand(&comp, "sb_comment_token"));

    // Hyphenated property keyword completion.
    CHECK(text_buf_load(&b, "lib a\n    link-", 15u));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(complete_build(&comp, &b, nullptr));
    CHECK(has_cand(&comp, "link-after"));

    // Top-level statement & mode keywords.
    CHECK(text_buf_load(&b, "req", 3u));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(complete_build(&comp, &b, nullptr));
    CHECK(has_cand(&comp, "require"));

    CHECK(text_buf_load(&b, "exe app win", 11u));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(complete_build(&comp, &b, nullptr));
    CHECK(has_cand(&comp, "windows"));

    // Built-in $(...) variables and user variables inside $(...).
    CHECK(text_buf_load(&b, "set zc_cfg /guard:cf\nlib a\n    ldflags $(zc_", 44u));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(complete_build(&comp, &b, nullptr));
    CHECK(has_cand(&comp, "zc_cfg"));

    CHECK(text_buf_load(&b, "lib a\n    include $(ro", 22u));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(complete_build(&comp, &b, nullptr));
    CHECK(has_cand(&comp, "root"));

    // Does not auto-open inside # comments.
    CHECK(text_buf_load(&b, "# req", 5u));
    text_buf_set_cursor(&b, b.text.count, false);
    CHECK(!complete_build(&comp, &b, nullptr));

    complete_free(&comp);
    text_buf_free(&b);
}
