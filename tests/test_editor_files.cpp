// File-type classification and helpers for the built-in editor (text/editor_files.h).
#include "ce/editor_files.h"
#include "ce/highlight.h"
#include "zc/test.h"
#include <string.h>

static u32 extract(const char* s) { return editor_extract_link_line(s, s ? (u32)strlen(s) : 0); }

TEST(test_editor_is_markdown, "editor_files: markdown detection") {
    CHECK(editor_is_markdown("README.md"));
    CHECK(editor_is_markdown("docs/NOTES.MD"));
    CHECK(editor_is_markdown("C:\\proj\\spec.markdown"));
    CHECK(editor_is_markdown("a/b/c.mdown"));
    CHECK(editor_is_markdown("a.mkd"));
    CHECK(editor_is_markdown("page.mdx"));

    CHECK(!editor_is_markdown(nullptr));
    CHECK(!editor_is_markdown(""));
    CHECK(!editor_is_markdown("dir/file.md/"));
    CHECK(!editor_is_markdown("dir\\file.md\\"));
    CHECK(!editor_is_markdown("README"));
    CHECK(!editor_is_markdown("notes.txt"));
    CHECK(!editor_is_markdown("file.md.bak"));
    CHECK(!editor_is_markdown("main.cpp"));
}

TEST(test_editor_supports_file, "editor_files: supported vs external file types") {
    // Docs / text
    const char* ok[] = {
        "notes.md", "docs/GUIDE.MD", "a.markdown", "a.mdown", "a.mkd", "a.mdx",
        "readme.txt", "a.text", "app.log", "doc.rst", "doc.adoc", "doc.asciidoc",
        "plan.org", "paper.tex", "refs.bib", "info.nfo", "read.me", "read.1st",
        // Data / config
        "pkg.json", "tsconfig.jsonc", "events.jsonl", "stream.ndjson",
        "pom.xml", "style.xsl", "t.xslt", "schema.xsd", "Info.plist", "Main.xaml",
        "ci.yaml", "docker.yml", "Cargo.toml", "app.ini", "a.cfg", "nginx.conf",
        "app.config", "local.env", "build.properties", "data.csv", "data.tsv",
        ".editorconfig", ".gitignore", ".gitattributes", ".gitmodules", ".dockerignore",
        ".npmrc", ".yarnrc", "Cargo.lock", ".htaccess", "keys.reg", "driver.inf",
        // Code / scripts / web
        "a.c", "a.h", "a.cc", "a.cpp", "a.cxx", "a.hh", "a.hpp", "a.hxx", "a.inl", "a.ipp", "a.m", "a.mm",
        "lib.rs", "main.go", "go.mod", "go.sum", "App.java", "App.kt", "build.kts",
        "App.cs", "Prog.fs", "script.fsx", "App.swift", "App.scala", "main.dart", "main.zig", "main.nim",
        "init.lua", "app.rb", "index.php", "run.pl", "Mod.pm", "plot.r", "calc.jl",
        "a.ex", "a.exs", "a.erl", "Main.hs", "a.ml", "a.mli", "a.clj", "a.cljs", "a.lisp", "a.scm",
        "app.py", "stubs.pyi", "gui.pyw",
        "app.js", "a.mjs", "a.cjs", "App.jsx", "app.ts", "App.tsx", "a.mts", "a.cts",
        "App.vue", "App.svelte", "Page.astro",
        "index.html", "index.htm", "doc.xhtml", "site.css", "a.scss", "a.sass", "a.less", "icon.svg",
        "schema.sql", "api.graphql", "q.gql", "msg.proto",
        "FindFoo.cmake", "rules.mk", "a.mak", "simpbuild.sb", "libcodeedit.sb", "projects/APP.SB",
        "build.gradle", "a.groovy", "flake.nix", "main.tf", "a.hcl",
        "run.sh", "a.bash", "a.zsh", "a.fish", "build.ps1", "mod.psm1", "mod.psd1", "go.bat", "go.cmd",
        "a.awk", "a.sed", "sh.glsl", "sh.hlsl", "sh.wgsl", "sh.frag", "sh.vert",
        "boot.asm", "boot.s", "link.ld", "exports.def", "app.rc", "app.manifest",
        "App.csproj", "App.vcxproj", "App.fsproj", "App.sln", "Dir.props", "Dir.targets", "App.xcconfig",
        "fix.diff", "fix.patch", "alu.v", "alu.sv", "alu.vhd", "alu.vhdl",
        "a.makefile", "a.dockerfile",
        // Case-insensitive + nested paths
        "C:\\repo\\src\\MAIN.CPP", "/home/user/CONFIG.YAML",
        // Well-known extensionless / dotfiles
        "README", "C:\\proj\\readme", "LICENSE", "LICENCE", "COPYING", "CHANGELOG", "CHANGES",
        "HISTORY", "CONTRIBUTING", "AUTHORS", "NOTICE", "TODO",
        "Makefile", "src/GNUmakefile", "Dockerfile", "Containerfile", "Vagrantfile", "Jenkinsfile",
        "Procfile", "Gemfile", "Rakefile", "Justfile", "Brewfile", "Podfile", "Cartfile", "Pipfile",
        "BUILD", "WORKSPACE",
        "/repo/.bashrc", "/repo/.zshrc", "/repo/.profile",
        "C:\\repo\\.clang-format", "C:\\repo\\.clang-tidy", ".prettierrc", ".eslintrc", ".env",
    };
    for (const char* p : ok) CHECKF(editor_supports_file(p), "expected supported: %s", p);

    const char* bad[] = {
        nullptr, "", "/", "\\", "C:\\dir\\", "src/folder/", ".", "..", "dir/.", "dir/..",
        "doc.pdf", "img.png", "photo.jpg", "photo.jpeg", "anim.gif", "pic.webp", "icon.ico",
        "app.exe", "lib.dll", "lib.so", "arch.zip", "arch.7z", "arch.tar.gz",
        "report.docx", "sheet.xlsx", "deck.pptx", "video.mp4", "audio.mp3",
        "dump.bin", "cache.dat", "shortcut.lnk", "disk.iso",
        "unknown.xyz", "random_no_ext", "Makefile.exe", "README.pdf",
    };
    for (const char* p : bad) CHECKF(!editor_supports_file(p), "expected unsupported: %s", p ? p : "<null>");
}

TEST(test_editor_lang_and_meta, "editor_files: language mapping, labels, comments, indent") {
    CHECK(editor_lang_for_path("main.cpp") == HL_C);
    CHECK(editor_lang_for_path("C:\\very\\deep\\directory\\structure\\exceeding\\32\\chars\\main.hpp") == HL_C);
    CHECK(editor_lang_for_path("inline.inl") == HL_C);
    CHECK(editor_lang_for_path("script.py") == HL_PYTHON);
    CHECK(editor_lang_for_path("stubs.pyi") == HL_PYTHON);
    CHECK(editor_lang_for_path("app.js") == HL_JS);
    CHECK(editor_lang_for_path("app.tsx") == HL_TS);
    CHECK(editor_lang_for_path("data.json") == HL_JSON);
    CHECK(editor_lang_for_path("tsconfig.jsonc") == HL_JSON);
    CHECK(editor_lang_for_path("events.jsonl") == HL_JSON);
    CHECK(editor_lang_for_path("stream.ndjson") == HL_JSON);
    CHECK(editor_lang_for_path("build.sh") == HL_BASH);
    CHECK(editor_lang_for_path("run.bat") == HL_BASH);
    CHECK(editor_lang_for_path("run.cmd") == HL_BASH);
    CHECK(editor_lang_for_path("src/Makefile") == HL_BASH);
    CHECK(editor_lang_for_path("GNUmakefile") == HL_BASH);
    CHECK(editor_lang_for_path("Dockerfile") == HL_BASH);
    CHECK(editor_lang_for_path("build.ps1") == HL_POWERSHELL);
    CHECK(editor_lang_for_path("lib.rs") == HL_RUST);
    CHECK(editor_lang_for_path("main.go") == HL_GO);
    CHECK(editor_lang_for_path("Main.java") == HL_JAVA);
    CHECK(editor_lang_for_path("App.cs") == HL_CSHARP);
    CHECK(editor_lang_for_path("index.html") == HL_HTML);
    CHECK(editor_lang_for_path("pom.xml") == HL_HTML);
    CHECK(editor_lang_for_path("Main.xaml") == HL_HTML);
    CHECK(editor_lang_for_path("style.xsl") == HL_HTML);
    CHECK(editor_lang_for_path("schema.xsd") == HL_HTML);
    CHECK(editor_lang_for_path("Info.plist") == HL_HTML);
    CHECK(editor_lang_for_path("logo.svg") == HL_HTML);
    CHECK(editor_lang_for_path("app.manifest") == HL_HTML);
    CHECK(editor_lang_for_path("App.csproj") == HL_HTML);
    CHECK(editor_lang_for_path("App.vcxproj") == HL_HTML);
    CHECK(editor_lang_for_path("Dir.props") == HL_HTML);
    CHECK(editor_lang_for_path("Dir.targets") == HL_HTML);
    CHECK(editor_lang_for_path("site.css") == HL_CSS);
    CHECK(editor_lang_for_path("ci.yml") == HL_YAML);
    CHECK(editor_lang_for_path("Cargo.toml") == HL_TOML);
    CHECK(editor_lang_for_path("app.ini") == HL_INI);
    CHECK(editor_lang_for_path("app.cfg") == HL_INI);
    CHECK(editor_lang_for_path("app.conf") == HL_INI);
    CHECK(editor_lang_for_path("app.properties") == HL_INI);
    CHECK(editor_lang_for_path(".editorconfig") == HL_INI);
    CHECK(editor_lang_for_path(".env") == HL_INI);
    CHECK(editor_lang_for_path("fix.diff") == HL_DIFF);
    CHECK(editor_lang_for_path("query.sql") == HL_SQL);
    CHECK(editor_lang_for_path("README.md") == HL_MARKDOWN);
    CHECK(editor_lang_for_path("notes.markdown") == HL_MARKDOWN);
    CHECK(editor_lang_for_path("page.mdx") == HL_MARKDOWN);
    CHECK(editor_lang_for_path("notes.mdown") == HL_MARKDOWN);
    CHECK(editor_lang_for_path("notes.mkd") == HL_MARKDOWN);
    CHECK(editor_lang_for_path("simpbuild.sb") == HL_SIMPBUILD);
    CHECK(editor_lang_for_path("C:\\repo\\libzcomms.sb") == HL_SIMPBUILD);
    CHECK(editor_lang_for_path("notes.txt") == HL_NONE);
    CHECK(editor_lang_for_path("README") == HL_NONE);
    CHECK(editor_lang_for_path(nullptr) == HL_NONE);

    // Friendly labels
    CHECK(!strcmp(editor_lang_label("pom.xml", HL_HTML), "XML"));
    CHECK(!strcmp(editor_lang_label("Main.xaml", HL_HTML), "XML"));
    CHECK(!strcmp(editor_lang_label("logo.svg", HL_HTML), "XML"));
    CHECK(!strcmp(editor_lang_label("App.csproj", HL_HTML), "XML"));
    CHECK(!strcmp(editor_lang_label("Dir.props", HL_HTML), "XML"));
    CHECK(!strcmp(editor_lang_label("index.html", HL_HTML), "HTML"));
    CHECK(!strcmp(editor_lang_label("README.md", HL_MARKDOWN), "Markdown"));
    CHECK(!strcmp(editor_lang_label("a.json", HL_JSON), "JSON"));
    CHECK(!strcmp(editor_lang_label("a.yaml", HL_YAML), "YAML"));
    CHECK(!strcmp(editor_lang_label("a.toml", HL_TOML), "TOML"));
    CHECK(!strcmp(editor_lang_label("a.cpp", HL_C), "C++"));
    CHECK(!strcmp(editor_lang_label("simpbuild.sb", HL_SIMPBUILD), "Simpbuild"));
    CHECK(!strcmp(editor_lang_label("notes.txt", HL_NONE), "Plain Text"));
    CHECK(!strcmp(editor_lang_label(nullptr, HL_NONE), "Plain Text"));

    // Line comments
    CHECK(!strcmp(editor_line_comment(HL_C), "// "));
    CHECK(!strcmp(editor_line_comment(HL_JS), "// "));
    CHECK(!strcmp(editor_line_comment(HL_TS), "// "));
    CHECK(!strcmp(editor_line_comment(HL_RUST), "// "));
    CHECK(!strcmp(editor_line_comment(HL_GO), "// "));
    CHECK(!strcmp(editor_line_comment(HL_JAVA), "// "));
    CHECK(!strcmp(editor_line_comment(HL_CSHARP), "// "));
    CHECK(!strcmp(editor_line_comment(HL_CSS), "// "));
    CHECK(!strcmp(editor_line_comment(HL_PYTHON), "# "));
    CHECK(!strcmp(editor_line_comment(HL_BASH), "# "));
    CHECK(!strcmp(editor_line_comment(HL_POWERSHELL), "# "));
    CHECK(!strcmp(editor_line_comment(HL_YAML), "# "));
    CHECK(!strcmp(editor_line_comment(HL_TOML), "# "));
    CHECK(!strcmp(editor_line_comment(HL_SIMPBUILD), "# "));
    CHECK(!strcmp(editor_line_comment(HL_SQL), "-- "));
    CHECK(!strcmp(editor_line_comment(HL_INI), "; "));
    CHECK(editor_line_comment(HL_JSON) == nullptr);
    CHECK(editor_line_comment(HL_HTML) == nullptr);
    CHECK(editor_line_comment(HL_MARKDOWN) == nullptr);
    CHECK(editor_line_comment(HL_DIFF) == nullptr);
    CHECK(editor_line_comment(HL_NONE) == nullptr);

    // Indent width
    CHECK(editor_indent_width(HL_NONE, true) == 2);
    CHECK(editor_indent_width(HL_MARKDOWN, false) == 2);
    CHECK(editor_indent_width(HL_JSON, false) == 2);
    CHECK(editor_indent_width(HL_YAML, false) == 2);
    CHECK(editor_indent_width(HL_HTML, false) == 2);
    CHECK(editor_indent_width(HL_CSS, false) == 2);
    CHECK(editor_indent_width(HL_JS, false) == 2);
    CHECK(editor_indent_width(HL_TS, false) == 2);
    CHECK(editor_indent_width(HL_C, false) == 4);
    CHECK(editor_indent_width(HL_PYTHON, false) == 4);
    CHECK(editor_indent_width(HL_RUST, false) == 4);
    CHECK(editor_indent_width(HL_SIMPBUILD, false) == 4);
    CHECK(editor_indent_width(HL_NONE, false) == 4);
}

TEST(test_editor_looks_binary, "editor_files: binary sniffing") {
    CHECK(!editor_looks_binary(nullptr, 0));
    CHECK(!editor_looks_binary("", 0));
    const char* txt = "Hello, world!\r\n\tIndented line.\x1B[31mred\x1B[0m\f\v\n";
    CHECK(!editor_looks_binary(txt, (u32)strlen(txt)));

    // UTF-8 BOM + multibyte UTF-8 text is not binary.
    const char utf8_bom[] = "\xEF\xBB\xBF# Title \xE2\x80\x94 \xF0\x9F\x9A\x80\n";
    CHECK(!editor_looks_binary(utf8_bom, (u32)(sizeof(utf8_bom) - 1)));
    const char bom_only[] = "\xEF\xBB\xBF";
    CHECK(!editor_looks_binary(bom_only, 3));

    // NUL byte -> binary.
    const char with_nul[] = { 'a', 'b', '\0', 'c' };
    CHECK(editor_looks_binary(with_nul, (u32)sizeof(with_nul)));

    // Control char threshold (> 15%).
    char buf[100];
    memset(buf, 'a', sizeof(buf));
    memset(buf, 0x01, 15);
    CHECK(!editor_looks_binary(buf, (u32)sizeof(buf)));
    buf[15] = 0x02;
    CHECK(editor_looks_binary(buf, (u32)sizeof(buf)));

    // Only first 8192 bytes inspected.
    static char big[9000];
    memset(big, 'x', sizeof(big));
    big[8500] = '\0';
    CHECK(!editor_looks_binary(big, (u32)sizeof(big)));
    big[8191] = '\0';
    CHECK(editor_looks_binary(big, (u32)sizeof(big)));
}

TEST(test_editor_extract_link_line, "editor_files: extract line numbers from links") {
    CHECK(extract("foo.md#L42") == 42);
    CHECK(extract("foo.md#l42") == 42);
    CHECK(extract("foo.md#L42-L55") == 42);
    CHECK(extract("foo.md#L42-55") == 42);
    CHECK(extract("foo.md#L42C3") == 42);
    CHECK(extract("foo.md#L42C3-L55C9") == 42);
    CHECK(extract("foo.md#42") == 42);
    CHECK(extract("foo.cpp:42") == 42);
    CHECK(extract("foo.cpp:42:7") == 42);
    CHECK(extract("C:/src/foo.cpp:42") == 42);
    CHECK(extract("C:\\src\\foo.cpp:42:7") == 42);
    CHECK(extract("file:///C:/src/foo.cpp:42") == 42);
    CHECK(extract("file:///C:/src/foo.cpp#L42") == 42);
    CHECK(extract("Makefile:10") == 10);
    CHECK(extract("foo.md?raw=1#L12") == 12);
    CHECK(extract("foo.cpp:42?a=1") == 42);
    CHECK(extract("foo.md#L4294967295") == 4294967295u);

    // Must not misparse drive letters, http ports, headings, zero, or overflows.
    CHECK(editor_extract_link_line(nullptr, 0) == 0);
    CHECK(extract("") == 0);
    CHECK(extract("foo.md") == 0);
    CHECK(extract("foo.md#heading") == 0);
    CHECK(extract("foo.md#42-things") == 0);
    CHECK(extract("foo.md#L0") == 0);
    CHECK(extract("foo.md#0") == 0);
    CHECK(extract("foo.md#L") == 0);
    CHECK(extract("foo.md#L42abc") == 0);
    CHECK(extract("foo.md#L4294967296") == 0);
    CHECK(extract("foo.md#L99999999999999999999") == 0);
    CHECK(extract("C:") == 0);
    CHECK(extract("C:42") == 0);
    CHECK(extract("/C:42") == 0);
    CHECK(extract("file:///C:42") == 0);
    CHECK(extract("http://localhost:8080") == 0);
    CHECK(extract("https://example.com:8443/path") == 0);
    CHECK(extract("http://127.0.0.1:3000/foo.cpp:12") == 0);
    CHECK(extract(":42") == 0);
    CHECK(extract("dir/:42") == 0);
    CHECK(extract("foo.cpp:") == 0);
    CHECK(extract("foo.cpp:0") == 0);
    CHECK(extract("foo.cpp:0:7") == 0);
    CHECK(extract("foo.cpp:99999999999999999999") == 0);
    CHECK(extract("foo.cpp:99999999999999999999:7") == 0);
}
