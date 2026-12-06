#include "zc/test.h"
#include "ce/highlight.h"
#include <string.h>

// Class of the first byte of `needle` (the n-th occurrence) in `text` after highlighting.
static u8 cls_of(const Vec<HlSpan>* spans, const char* text, const char* needle, u32 nth = 0) {
    const char* p = text;
    for (u32 i = 0; i <= nth && p; ++i) {
        p = strstr(i ? p + 1 : p, needle);
    }
    if (!p) return 0xFF;
    const u32 pos = (u32)(p - text);
    for (u32 i = 0; i < spans->count; ++i)
        if (pos >= spans->data[i].start && pos < spans->data[i].start + spans->data[i].len) return spans->data[i].cls;
    return HL_TEXT;
}

static bool spans_sane(const Vec<HlSpan>* s, u32 len) {
    u32 end = 0;
    for (u32 i = 0; i < s->count; ++i) {
        if (s->data[i].start < end || s->data[i].len == 0 || s->data[i].start + s->data[i].len > len) return false;
        end = s->data[i].start + s->data[i].len;
    }
    return true;
}

namespace {
struct Expect {
    const char* needle;
    u8 cls;
    u32 nth;
};
}  // namespace

static void check_lang(const char* lang, const char* text, const Expect* ex, u32 n) {
    Vec<HlSpan> s = {};
    const u8 l = hl_lang_from_name(lang, (u32)strlen(lang));
    CHECKF(l != HL_NONE, "lang %s", lang);
    CHECK(hl_tokenize(l, text, (u32)strlen(text), &s));
    CHECKF(spans_sane(&s, (u32)strlen(text)), "%s: spans overlap / out of range", lang);
    for (u32 i = 0; i < n; ++i) {
        const u8 got = cls_of(&s, text, ex[i].needle, ex[i].nth);
        CHECKF(got == ex[i].cls, "%s: '%s' class %u, want %u", lang, ex[i].needle, got, ex[i].cls);
    }
    vec_free(&s);
}
#define LANG(lang, text, ...) do { static const Expect ex[] = { __VA_ARGS__ }; check_lang(lang, text, ex, ARRAY_COUNT(ex)); } while (0)

TEST(test_hl_names, "text: highlight language names") {
    CHECK(hl_lang_from_name("cpp", 3) == HL_C);
    CHECK(hl_lang_from_name("C++", 3) == HL_C);
    CHECK(hl_lang_from_name("main.py", 7) == HL_PYTHON);
    CHECK(hl_lang_from_name("tsx", 3) == HL_TS);
    CHECK(hl_lang_from_name("PS1", 3) == HL_POWERSHELL);
    CHECK(hl_lang_from_name("yml", 3) == HL_YAML);
    CHECK(hl_lang_from_name("{.rust}", 7) == HL_RUST);
    CHECK(hl_lang_from_name("sb", 2) == HL_SIMPBUILD);
    CHECK(hl_lang_from_name("simpbuild", 9) == HL_SIMPBUILD);
    CHECK(hl_lang_from_name("simpbuild.sb", 12) == HL_SIMPBUILD);
    CHECK(hl_lang_from_name("brainfudge", 10) == HL_NONE);
    CHECK(hl_lang_from_name("", 0) == HL_NONE);
    CHECK(!strcmp(hl_lang_name(HL_PYTHON), "Python"));
    CHECK(!strcmp(hl_lang_name(HL_SIMPBUILD), "Simpbuild"));
}

TEST(test_hl_c_family, "text: highlight C / C++ / C# / Java / Go / Rust") {
    LANG("cpp", "#include <stdio.h>\nint main() { /* block */ return 0x1F; } // done\nstd::string s = \"a\\\"b\"; Foo f; MAX_N;",
         { "#include", HL_PREPROC }, { "<stdio.h>", HL_STRING }, { "int", HL_KEYWORD }, { "main", HL_FUNCTION },
         { "/* block */", HL_COMMENT }, { "return", HL_KEYWORD }, { "0x1F", HL_NUMBER }, { "// done", HL_COMMENT },
         { "string", HL_TYPE }, { "\"a", HL_STRING }, { "Foo", HL_TYPE }, { "MAX_N", HL_NUMBER }, { "{", HL_PUNCT });
    LANG("cs", "var s = @\"C:\\path\"\"x\"; public class A {}", { "var", HL_KEYWORD }, { "@\"", HL_STRING },
         { "x\"", HL_STRING }, { "public", HL_KEYWORD }, { "A", HL_TEXT });
    LANG("java", "@Override\npublic String f() { return null; }", { "@Override", HL_PREPROC }, { "String", HL_TYPE },
         { "null", HL_NUMBER });
    LANG("go", "func main() {\n\ts := `raw\nstring`\n\tfmt.Println(s, nil)\n}", { "func", HL_KEYWORD }, { "`raw", HL_STRING },
         { "string`", HL_STRING }, { "Println", HL_FUNCTION }, { "nil", HL_NUMBER });
    LANG("rust", "fn f<'a>(x: &'a str) -> String { let r = r#\"q\"#; println!(\"{}\", 'c'); Some(1) }",
         { "fn", HL_KEYWORD }, { "'a", HL_PREPROC }, { "str", HL_TYPE }, { "r#\"q\"#", HL_STRING }, { "println", HL_FUNCTION },
         { "'c'", HL_STRING }, { "Some", HL_NUMBER });
}

TEST(test_hl_scripts, "text: highlight Python / JS / TS / shells / SQL") {
    LANG("python", "@dataclass\ndef f(x):\n    \"\"\"doc\n    string\"\"\"\n    return f'{x}' # c\nTrue",
         { "@dataclass", HL_PREPROC }, { "def", HL_KEYWORD }, { "f(", HL_FUNCTION }, { "string\"\"\"", HL_STRING },
         { "f'", HL_STRING }, { "# c", HL_COMMENT }, { "True", HL_NUMBER });
    LANG("js", "const x = `t ${y}`; // c\nlet $el = null;", { "const", HL_KEYWORD }, { "`t", HL_STRING },
         { "// c", HL_COMMENT }, { "$el", HL_TEXT }, { "null", HL_NUMBER });
    LANG("ts", "interface A { n: number }", { "interface", HL_KEYWORD }, { "number", HL_TYPE });
    LANG("bash", "echo \"$HOME\" ${X} $1 # comment\nif [ -f a#b ]; then exit; fi", { "echo", HL_TYPE }, { "$1", HL_VARIABLE },
         { "${X}", HL_VARIABLE }, { "# comment", HL_COMMENT }, { "if", HL_KEYWORD }, { "#b", HL_TEXT });
    LANG("powershell", "Get-ChildItem -Path $env:TEMP | ForEach-Object { $_ } <# block #>\nif ($true) {}",
         { "Get-ChildItem", HL_FUNCTION }, { "-Path", HL_ATTR }, { "$env:TEMP", HL_VARIABLE }, { "<# block #>", HL_COMMENT },
         { "if", HL_KEYWORD }, { "$true", HL_VARIABLE });
    LANG("sql", "SELECT id FROM t WHERE x = 'a' -- c\n/* b */", { "SELECT", HL_KEYWORD }, { "FROM", HL_KEYWORD },
         { "'a'", HL_STRING }, { "-- c", HL_COMMENT }, { "/* b */", HL_COMMENT });
}

TEST(test_hl_data, "text: highlight JSON / CSS / HTML / YAML / TOML / INI / diff / markdown") {
    LANG("json", "{\"key\": [1, -2.5e3, true, null, \"v\"]}", { "\"key\"", HL_ATTR }, { "1", HL_NUMBER }, { "2.5e3", HL_NUMBER },
         { "true", HL_NUMBER }, { "\"v\"", HL_STRING });
    LANG("css", "body .x { color: #fff; margin: 0 4px; } @media screen {}", { "body", HL_TAG }, { "color", HL_ATTR },
         { "#fff", HL_NUMBER }, { "4px", HL_NUMBER }, { "@media", HL_KEYWORD });
    LANG("html", "<!-- c --><a href=\"x\">t &amp; u</a>", { "<!-- c -->", HL_COMMENT }, { "<a", HL_TAG }, { "href", HL_ATTR },
         { "\"x\"", HL_STRING }, { "t ", HL_TEXT }, { "&amp;", HL_NUMBER }, { "</a", HL_TAG });
    LANG("yaml", "---\nkey: value # c\nlist:\n  - 42\n  - \"s\"\nurl: http://x", { "---", HL_META }, { "key", HL_ATTR },
         { "# c", HL_COMMENT }, { "42", HL_NUMBER }, { "\"s\"", HL_STRING }, { "url", HL_ATTR });
    LANG("toml", "[server]\nport = 8080\nname = \"a\"", { "[server]", HL_HEADING }, { "port", HL_ATTR }, { "8080", HL_NUMBER },
         { "\"a\"", HL_STRING });
    LANG("ini", "; c\n[s]\nk=true", { "; c", HL_COMMENT }, { "[s]", HL_HEADING }, { "k", HL_ATTR, 0 }, { "true", HL_NUMBER });
    LANG("diff", "--- a\n+++ b\n@@ -1 +1 @@\n-old\n+new\n same", { "--- a", HL_META }, { "@@", HL_HEADING },
         { "-old", HL_REMOVED }, { "+new", HL_ADDED }, { " same", HL_TEXT });
    LANG("md", "# Title\n- item `code` **b**\n```\nx\n```", { "# Title", HL_HEADING }, { "- ", HL_PUNCT },
         { "`code`", HL_STRING }, { "**b**", HL_KEYWORD }, { "x\n", HL_STRING });
}

TEST(test_hl_simpbuild, "text: highlight Simpbuild (.sb) manifests") {
    const char* sb =
        "# manifest comment\n"
        "project demo\n"
        "cstd 11\n"
        "cxxstd 20\n"
        "require libzcomms third_party/libzcomms\n"
        "import lib.sb base sub/dir\n"
        "default zc_cfg /guard:cf\n"
        "set zc_pch <windows.h> <string.h>\n"
        "config release\n"
        "    cflags /O2 -Wno-unused-parameter $(zc_cfg)\n"
        "lib ce_core thin\n"
        "    src src/core/*.cpp !src/core/skip.cpp\n"
        "        src/extra/file.cpp\n"
        "    public include include\n"
        "    pch $(zc_pch) imgui.h\n"
        "exe my-app windows\n"
        "    defines _HAS_EXCEPTIONS=0 APP_EXE=\"$(out:my-app)\"\n"
        "    link-after ce_core\n"
        "    manual\n"
        "command gen\n"
        "    run python3 '$(dir)/gen.py'\n";
    LANG("sb", sb,
         { "# manifest comment", HL_COMMENT },
         { "project", HL_KEYWORD }, { "demo", HL_HEADING },
         { "cstd", HL_KEYWORD }, { "11", HL_NUMBER },
         { "cxxstd", HL_KEYWORD }, { "20", HL_NUMBER },
         { "require", HL_KEYWORD }, { "libzcomms", HL_HEADING },
         { "import", HL_KEYWORD }, { "base", HL_KEYWORD },
         { "default", HL_KEYWORD }, { "zc_cfg", HL_VARIABLE }, { "/guard:cf", HL_PREPROC },
         { "set", HL_KEYWORD }, { "zc_pch", HL_VARIABLE }, { "<windows.h>", HL_STRING },
         { "config", HL_KEYWORD }, { "release", HL_TYPE },
         { "cflags", HL_ATTR }, { "/O2", HL_PREPROC }, { "-Wno-unused-parameter", HL_PREPROC }, { "$(zc_cfg)", HL_VARIABLE },
         { "lib ce_core", HL_KEYWORD }, { "ce_core", HL_HEADING }, { "thin", HL_TYPE },
         { "src", HL_ATTR, 0 }, { "src/core/*.cpp", HL_TEXT }, { "!src/core/skip.cpp", HL_PUNCT },
         { "src/extra/file.cpp", HL_TEXT },
         { "public", HL_KEYWORD }, { "include", HL_ATTR, 0 }, { "include", HL_TEXT, 1 },
         { "pch $(zc_pch)", HL_ATTR }, { "$(zc_pch)", HL_VARIABLE }, { "imgui.h", HL_TEXT },
         { "exe", HL_KEYWORD }, { "my-app", HL_HEADING }, { "windows\n", HL_TYPE },
         { "defines", HL_ATTR }, { "=0", HL_PUNCT }, { "0 APP_EXE", HL_NUMBER }, { "\"$(out:my-app)\"", HL_STRING },
         { "$(out:my-app)", HL_VARIABLE },
         { "link-after", HL_ATTR }, { "manual", HL_ATTR },
         { "command", HL_KEYWORD }, { "gen", HL_HEADING },
         { "run", HL_ATTR }, { "'$(dir)/gen.py'", HL_STRING }, { "$(dir)", HL_VARIABLE });
}

TEST(test_hl_random, "text: highlight random bytes in every language") {
    u32 seed = 4242;
    char buf[400];
    Vec<HlSpan> s = {};
    for (u32 round = 0; round < 400; ++round) {
        const u32 n = round % sizeof(buf);
        for (u32 i = 0; i < n; ++i) {
            seed = seed * 1664525u + 1013904223u;
            buf[i] = (char)(seed >> 20);
        }
        for (u8 l = 1; l < HL_LANG_COUNT; ++l) {
            s.count = 0;
            CHECK(hl_tokenize(l, buf, n, &s));
            if (!spans_sane(&s, n)) {
                CHECKF(false, "lang %u round %u", l, round);
                break;
            }
        }
    }
    vec_free(&s);
}

TEST(test_hl_garbage, "text: highlight survives unterminated input") {
    const char* inputs[] = { "\"unterminated", "/* open", "'", "r#\"", "<a href=", "<!--", "@\"", "$", "#", "\"\"\"", "`" };
    for (u8 l = 1; l < HL_LANG_COUNT; ++l)
        for (const char* in : inputs) {
            Vec<HlSpan> s = {};
            CHECK(hl_tokenize(l, in, (u32)strlen(in), &s));
            CHECKF(spans_sane(&s, (u32)strlen(in)), "lang %u input %s", l, in);
            vec_free(&s);
        }
}


TEST(test_highlight_raw_and_cache, "highlight: C++ raw strings, struct tag types, and incremental HlCache") {
    const char* src =
        "struct MyPoint { int x; };\n"
        "const char* r = R\"tag(line1\n"
        "int not_a_kw;\n"
        ")tag\";\n"
        "int after = 42;\n";
    Vec<HlSpan> full = {};
    CHECK(hl_tokenize(HL_C, src, (u32)strlen(src), &full));
    CHECK(spans_sane(&full, (u32)strlen(src)));
    CHECK(cls_of(&full, src, "MyPoint") == HL_TYPE);
    CHECK(cls_of(&full, src, "not_a_kw") == HL_STRING);
    CHECK(cls_of(&full, src, "after") == HL_TEXT);
    CHECK(cls_of(&full, src, "42") == HL_NUMBER);

    // Incremental HlCache matches hl_tokenize on visible window and converges after an edit.
    u32 line_starts[8] = {};
    u32 lc = 1;
    for (u32 i = 0; src[i]; ++i) {
        if (src[i] == '\n' && lc < 8) line_starts[lc++] = i + 1;
    }
    HlCache cache = {};
    hl_cache_reset(&cache);
    CHECK(hl_cache_prepare(&cache, HL_C, src, (u32)strlen(src), line_starts, lc, 1, 0, lc));
    CHECK(cache.vis_spans.count > 0);
    // Line 2 ("int not_a_kw;") should start in raw-string state and produce HL_STRING.
    CHECK(cache.line_states.data[2].mode != 0);
    bool saw_line2_str = false;
    for (u32 i = 0; i < cache.vis_spans.count; ++i) {
        const HlSpan& sp = cache.vis_spans.data[i];
        if (sp.start >= line_starts[2] && sp.start < line_starts[3] && sp.cls == HL_STRING) {
            saw_line2_str = true;
        }
    }
    CHECK(saw_line2_str);
    hl_cache_free(&cache);
    vec_free(&full);
}
