// Pure file-type classification for the built-in pop-out text/markdown editor (text/editor_files.h). No Win32.
#include "ce/editor_files.h"
#include "ce/highlight.h"
#include "zc/str.h"
#include <string.h>

static bool is_sep(char c) { return c == '/' || c == '\\'; }
static bool is_alpha(char c) { return (c | 0x20) >= 'a' && (c | 0x20) <= 'z'; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }

// Returns the final path component, or nullptr if path is null, empty, or ends with a separator.
static const char* path_basename(const char* path) {
    if (!path || !path[0]) return nullptr;
    const char* base = path;
    for (const char* p = path; *p; ++p)
        if (is_sep(*p)) base = p + 1;
    return base[0] ? base : nullptr;
}

// Returns the text after the last '.' in basename (non-empty), or nullptr if none.
static const char* path_ext(const char* base) {
    if (!base) return nullptr;
    const char* dot = nullptr;
    for (const char* p = base; *p; ++p)
        if (*p == '.') dot = p;
    return (dot && dot[1]) ? dot + 1 : nullptr;
}

static bool in_list_ci(const char* s, const char* const* list, u32 count) {
    for (u32 i = 0; i < count; ++i)
        if (str_ieq(s, list[i])) return true;
    return false;
}

#define ARR_LEN(a) ((u32)(sizeof(a) / sizeof((a)[0])))

static const char* const MD_EXTS[] = {
    "md", "markdown", "mdown", "mkd", "mdx",
};

static const char* const XML_EXTS[] = {
    "xml", "xsl", "xslt", "xsd", "plist", "xaml", "svg",
    "manifest", "csproj", "vcxproj", "fsproj", "props", "targets",
};

static const char* const SUPPORTED_EXTS[] = {
    // Docs / text
    "md", "markdown", "mdown", "mkd", "mdx", "txt", "text", "log", "rst",
    "adoc", "asciidoc", "org", "tex", "bib", "nfo", "me", "1st",
    // Data / config
    "json", "jsonc", "jsonl", "ndjson", "xml", "xsl", "xslt", "xsd", "plist", "xaml",
    "yaml", "yml", "toml", "ini", "cfg", "conf", "config", "env", "properties",
    "csv", "tsv", "editorconfig", "gitignore", "gitattributes", "gitmodules",
    "dockerignore", "npmrc", "yarnrc", "lock", "htaccess", "reg", "inf",
    // Code / scripts / web
    "c", "h", "cc", "cpp", "cxx", "hh", "hpp", "hxx", "inl", "ipp", "m", "mm",
    "rs", "go", "mod", "sum", "java", "kt", "kts", "cs", "fs", "fsx",
    "swift", "scala", "dart", "zig", "nim", "lua", "rb", "php", "pl", "pm",
    "r", "jl", "ex", "exs", "erl", "hs", "ml", "mli", "clj", "cljs", "lisp", "scm",
    "py", "pyi", "pyw",
    "js", "mjs", "cjs", "jsx", "ts", "tsx", "mts", "cts", "vue", "svelte", "astro",
    "html", "htm", "xhtml", "css", "scss", "sass", "less", "svg",
    "sql", "graphql", "gql", "proto",
    "cmake", "mk", "mak", "sb", "gradle", "groovy", "nix", "tf", "hcl",
    "sh", "bash", "zsh", "fish", "ps1", "psm1", "psd1", "bat", "cmd", "awk", "sed",
    "glsl", "hlsl", "wgsl", "frag", "vert", "asm", "s", "ld", "def", "rc", "manifest",
    "csproj", "vcxproj", "fsproj", "sln", "props", "targets", "xcconfig",
    "diff", "patch", "v", "sv", "vhd", "vhdl", "makefile", "dockerfile",
};

static const char* const SUPPORTED_BASENAMES[] = {
    "README", "LICENSE", "LICENCE", "COPYING", "CHANGELOG", "CHANGES", "HISTORY",
    "CONTRIBUTING", "AUTHORS", "NOTICE", "TODO",
    "Makefile", "GNUmakefile", "Dockerfile", "Containerfile", "Vagrantfile",
    "Jenkinsfile", "Procfile", "Gemfile", "Rakefile", "Justfile", "Brewfile",
    "Podfile", "Cartfile", "Pipfile", "BUILD", "WORKSPACE",
    ".gitignore", ".gitattributes", ".gitmodules", ".editorconfig", ".env",
    ".bashrc", ".zshrc", ".profile", ".clang-format", ".clang-tidy",
    ".prettierrc", ".eslintrc", ".npmrc", ".dockerignore",
};

bool editor_is_markdown(const char* path) {
    const char* ext = path_ext(path_basename(path));
    return ext && in_list_ci(ext, MD_EXTS, ARR_LEN(MD_EXTS));
}

bool editor_supports_file(const char* path) {
    const char* base = path_basename(path);
    if (!base) return false;
    if (in_list_ci(base, SUPPORTED_BASENAMES, ARR_LEN(SUPPORTED_BASENAMES))) return true;
    const char* ext = path_ext(base);
    return ext && in_list_ci(ext, SUPPORTED_EXTS, ARR_LEN(SUPPORTED_EXTS));
}

u8 editor_lang_for_path(const char* path) {
    const char* base = path_basename(path);
    if (!base) return HL_NONE;
    static const char* const BASH_BASENAMES[] = {
        "Makefile", "GNUmakefile", "Dockerfile", "Containerfile",
        ".bashrc", ".zshrc", ".profile",
    };
    if (in_list_ci(base, BASH_BASENAMES, ARR_LEN(BASH_BASENAMES))) return HL_BASH;

    const char* ext = path_ext(base);
    if (!ext) return HL_NONE;

    if (in_list_ci(ext, XML_EXTS, ARR_LEN(XML_EXTS))) return HL_HTML;
    if (in_list_ci(ext, MD_EXTS, ARR_LEN(MD_EXTS))) return HL_MARKDOWN;

    const u8 hl = hl_lang_from_name(ext, (u32)strlen(ext));
    if (hl != HL_NONE) return hl;

    static const char* const BASH_EXTS[] = { "bat", "cmd", "mk", "mak", "makefile", "dockerfile" };
    if (in_list_ci(ext, BASH_EXTS, ARR_LEN(BASH_EXTS))) return HL_BASH;
    static const char* const C_EXTS[] = { "inl", "ipp", "m", "mm" };
    if (in_list_ci(ext, C_EXTS, ARR_LEN(C_EXTS))) return HL_C;
    if (str_ieq(ext, "pyi")) return HL_PYTHON;
    if (str_ieq(ext, "fsx")) return HL_CSHARP;
    if (str_ieq(ext, "astro")) return HL_HTML;
    return HL_NONE;
}

const char* editor_lang_label(const char* path, u8 hl_lang) {
    if (path && hl_lang == HL_HTML) {
        const char* ext = path_ext(path_basename(path));
        if (ext && in_list_ci(ext, XML_EXTS, ARR_LEN(XML_EXTS))) return "XML";
    }
    if (hl_lang == HL_NONE) return "Plain Text";
    const char* name = hl_lang_name(hl_lang);
    return (name && name[0]) ? name : "Plain Text";
}

const char* editor_line_comment(u8 hl_lang) { return hl_lang_line_comment(hl_lang); }

u32 editor_indent_width(u8 hl_lang, bool is_md) {
    if (is_md) return 2;
    switch (hl_lang) {
        case HL_MARKDOWN:
        case HL_JSON:
        case HL_YAML:
        case HL_HTML:
        case HL_CSS:
        case HL_JS:
        case HL_TS:
            return 2;
        default:
            return 4;
    }
}

bool editor_looks_binary(const char* data, u32 len) {
    if (!data || !len) return false;
    const u32 n = len < 8192u ? len : 8192u;
    u32 start = 0;
    if (n >= 3 && (u8)data[0] == 0xEF && (u8)data[1] == 0xBB && (u8)data[2] == 0xBF) start = 3;
    if (start >= n) return false;
    u32 ctrl = 0;
    for (u32 i = start; i < n; ++i) {
        const u8 b = (u8)data[i];
        if (b == 0) return true;
        if (b < 0x20 && b != '\t' && b != '\n' && b != '\r' && b != '\f' && b != '\v' && b != 0x1B) ++ctrl;
    }
    const u32 inspected = n - start;
    return ctrl * 100u > inspected * 15u;
}

// Parses a positive 1-based u32 from s[0..n); sets *end_idx to the first non-digit index. Returns 0 on empty/zero/overflow.
static u32 parse_pos_u32(const char* s, u32 n, u32* end_idx) {
    u64 v = 0;
    u32 i = 0;
    while (i < n && is_digit(s[i])) {
        v = v * 10u + (u64)(s[i] - '0');
        if (v > 0xFFFFFFFFull) {
            if (end_idx) *end_idx = i;
            return 0;
        }
        ++i;
    }
    if (end_idx) *end_idx = i;
    return i ? (u32)v : 0;
}

// Parses a fragment after '#': "L42", "L42-L55", "L42-55", "L42C3", "L42C3-L55C9", or "42".
static u32 parse_fragment_line(const char* frag, u32 len) {
    if (!len) return 0;
    if (frag[0] == 'L' || frag[0] == 'l') {
        u32 pos = 0;
        const u32 line = parse_pos_u32(frag + 1, len - 1, &pos);
        if (!line) return 0;
        pos += 1;
        if (pos == len) return line;
        // Optional column ("C3")
        if (frag[pos] == 'C' || frag[pos] == 'c') {
            ++pos;
            const u32 col_start = pos;
            while (pos < len && is_digit(frag[pos])) ++pos;
            if (pos == col_start) return 0;
            if (pos == len) return line;
        }
        // Optional range ("-L55", "-55", "-L55C9")
        if (frag[pos] == '-') {
            ++pos;
            if (pos < len && (frag[pos] == 'L' || frag[pos] == 'l')) ++pos;
            const u32 r_start = pos;
            while (pos < len && is_digit(frag[pos])) ++pos;
            if (pos == r_start) return 0;
            if (pos < len && (frag[pos] == 'C' || frag[pos] == 'c')) {
                ++pos;
                const u32 c_start = pos;
                while (pos < len && is_digit(frag[pos])) ++pos;
                if (pos == c_start) return 0;
            }
            if (pos == len) return line;
        }
        return 0;
    }
    u32 end = 0;
    const u32 line = parse_pos_u32(frag, len, &end);
    return (line && end == len) ? line : 0;
}

// True when path[pos] is a valid ':' before a line suffix (not a drive letter like "C:" or empty filename like "dir/:42").
static bool valid_line_colon(const char* path, u32 pos) {
    if (pos == 0) return false;
    if (pos == 1 && is_alpha(path[0])) return false;        // Windows drive letter "C:"
    if (is_sep(path[pos - 1])) return false;                // empty filename "dir/:42"
    return true;
}

u32 editor_extract_link_line(const char* url, u32 len) {
    if (!url || !len) return 0;

    // 1. Check '#...' fragment first.
    u32 hash = len;
    for (u32 i = 0; i < len; ++i) {
        if (url[i] == '#') {
            hash = i;
            break;
        }
    }
    if (hash < len) {
        const u32 fline = parse_fragment_line(url + hash + 1, len - hash - 1);
        if (fline) return fline;
    }

    // 2. Check trailing ':line' or ':line:col' on the path before '#' or '?'.
    u32 plen = hash;
    for (u32 i = 0; i < plen; ++i) {
        if (url[i] == '?') {
            plen = i;
            break;
        }
    }
    if (!plen) return 0;

    // Reject network URLs (http://, https://, etc.) so ports are never mistaken for line numbers; allow file://.
    u32 start = 0;
    for (u32 i = 0; i + 2 < plen; ++i) {
        if (url[i] == ':' && url[i + 1] == '/' && url[i + 2] == '/') {
            if (i == 4 && !_strnicmp(url, "file", 4)) {
                start = i + 3;
                break;
            }
            return 0;
        }
        if (is_sep(url[i])) break;
    }
    if (start + 3 <= plen && url[start] == '/' && is_alpha(url[start + 1]) && url[start + 2] == ':') ++start;

    const char* path = url + start;
    const u32 n = plen - start;
    if (n < 3) return 0;

    // Last numeric segment after ':'.
    u32 d2 = n;
    while (d2 > 0 && is_digit(path[d2 - 1])) --d2;
    if (d2 == n || d2 == 0 || path[d2 - 1] != ':') return 0;
    const u32 c2 = d2 - 1;

    // Optional preceding ':line' when the last segment is ':col' ("foo.cpp:42:7").
    u32 d1 = c2;
    while (d1 > 0 && is_digit(path[d1 - 1])) --d1;
    if (d1 < c2 && d1 > 0 && path[d1 - 1] == ':' && valid_line_colon(path, d1 - 1)) {
        u32 end = 0;
        const u32 line = parse_pos_u32(path + d1, c2 - d1, &end);
        return (line && end == c2 - d1) ? line : 0;
    }

    if (!valid_line_colon(path, c2)) return 0;
    u32 end = 0;
    const u32 line = parse_pos_u32(path + d2, n - d2, &end);
    return (line && end == n - d2) ? line : 0;
}
