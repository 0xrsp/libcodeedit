// Highlighter language table, metadata queries, and incremental line-state cache (ce/highlight.h).
#include "highlight_internal.h"
#include <string.h>

static const char C_KW[] =
    "auto break case char const continue default do double else enum extern float for goto if inline int long register "
    "restrict return short signed sizeof static struct switch typedef union unsigned void volatile while alignas alignof "
    "and asm catch class co_await co_return co_yield concept consteval constexpr constinit const_cast decltype delete "
    "dynamic_cast explicit export friend mutable namespace new noexcept not operator or override final private protected "
    "public reinterpret_cast requires static_assert static_cast template this thread_local throw try typeid typename using "
    "virtual xor _Bool _Static_assert";
static const char C_TYPES[] =
    "bool size_t ssize_t int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t uintptr_t intptr_t ptrdiff_t "
    "wchar_t char8_t char16_t char32_t FILE std string string_view vector u8 u16 u32 u64 i8 i16 i32 i64 f32 f64 HANDLE "
    "DWORD BOOL HRESULT";
static const char C_CONSTS[] = "NULL true false nullptr TRUE FALSE";

static const char PY_KW[] =
    "and as assert async await break class continue def del elif else except finally for from global if import in is "
    "lambda nonlocal not or pass raise return try while with yield match case";
static const char PY_TYPES[] = "int float str bytes bool list dict set tuple object type complex frozenset bytearray";
static const char PY_CONSTS[] = "True False None self cls";

static const char JS_KW[] =
    "async await break case catch class const continue debugger default delete do else export extends finally for from "
    "function if import in instanceof let new of return static super switch this throw try typeof var void while with yield "
    "get set";
static const char TS_KW[] =
    "async await break case catch class const continue debugger default delete do else export extends finally for from "
    "function if import in instanceof let new of return static super switch this throw try typeof var void while with yield "
    "get set abstract as declare enum implements interface keyof namespace private protected public readonly type infer is "
    "satisfies";
static const char JS_TYPES[] = "string number boolean any unknown never object symbol bigint Promise Array Record Map Set";
static const char JS_CONSTS[] = "true false null undefined NaN Infinity";

static const char JSON_CONSTS[] = "true false null";

static const char SH_KW[] =
    "if then else elif fi case esac for while until do done in function select return local export readonly declare unset "
    "shift break continue";
static const char SH_TYPES[] = "echo cd printf read source alias exit set test eval exec trap pwd cat grep sed awk sudo";
static const char SH_CONSTS[] = "true false";

static const char PS_KW[] =
    "begin break catch class continue data define do dynamicparam else elseif end enum exit filter finally for foreach from "
    "function hidden if in param process return static switch throw trap try until using var while";
static const char PS_TYPES[] = "string int bool array hashtable object void pscustomobject switch datetime";

static const char RS_KW[] =
    "as async await break const continue crate dyn else enum extern fn for if impl in let loop match mod move mut pub ref "
    "return static struct super trait type unsafe use where while";
static const char RS_TYPES[] =
    "i8 i16 i32 i64 i128 isize u8 u16 u32 u64 u128 usize f32 f64 bool char str String Vec Option Result Box Rc Arc HashMap Self";
static const char RS_CONSTS[] = "true false None Some Ok Err self";

static const char GO_KW[] =
    "break case chan const continue default defer else fallthrough for func go goto if import interface map package range "
    "return select struct switch type var";
static const char GO_TYPES[] =
    "bool byte complex64 complex128 error float32 float64 int int8 int16 int32 int64 rune string uint uint8 uint16 uint32 "
    "uint64 uintptr any";
static const char GO_CONSTS[] = "true false nil iota";

static const char JAVA_KW[] =
    "abstract assert break case catch class const continue default do else enum extends final finally for goto if implements "
    "import instanceof interface native new package private protected public return static strictfp super switch "
    "synchronized this throw throws transient try volatile while var record yield sealed permits";
static const char JAVA_TYPES[] = "boolean byte char double float int long short void String Object Integer List Map";

static const char CS_KW[] =
    "abstract as base break case catch checked class const continue default delegate do else enum event explicit extern "
    "finally fixed for foreach goto if implicit in interface internal is lock namespace new operator out override params "
    "private protected public readonly ref return sealed sizeof stackalloc static struct switch this throw try typeof "
    "unchecked unsafe using virtual volatile while async await var get set init record yield when where";
static const char CS_TYPES[] =
    "bool byte char decimal double float int long object sbyte short string uint ulong ushort void dynamic nint nuint";
static const char NULL_CONSTS[] = "true false null";

static const char CSS_KW[] = "important inherit initial unset none auto";

static const char SQL_KW[] =
    "select from where and or not insert into values update set delete create table drop alter add column index view join "
    "inner left right outer full on as group by order having limit offset union all distinct case when then else end is "
    "like in between exists primary key foreign references default unique check constraint begin commit rollback "
    "transaction with returning asc desc if replace cross natural";
static const char SQL_TYPES[] =
    "int integer bigint smallint text varchar char boolean bool date time timestamp real float double numeric decimal blob "
    "serial uuid json jsonb";

static const char CFG_CONSTS[] = "true false null yes no on off";

static const char SB_KW[] =
    "project set default cstd cxxstd import require base config flags lib exe dll command public "
    "src include sysinclude defines cflags ldflags syslibs use after link-after rcdeps name pch pch-exclude "
    "in out run cwd manual";
static const char SB_TYPES[] = "console windows thin fat debug release";
static const char SB_CONSTS[] = "root build dir";

static const HlLangDef LANGS[] = {
    { HL_C, HM_CODE, HF_SLASH_COMMENT | HF_PREPROC | HF_SINGLE_QUOTE | HF_UPPER_TYPE | HF_CPP_RAW, "C++",
      "c cpp c++ cc cxx h hpp hh hxx objc objective-c cuda", C_KW, C_TYPES, C_CONSTS, "// " },
    { HL_PYTHON, HM_CODE, HF_HASH_COMMENT | HF_TRIPLE | HF_SINGLE_QUOTE | HF_AT_META | HF_UPPER_TYPE | HF_STR_PREFIX,
      "Python", "python py py3 python3 pyw gyp", PY_KW, PY_TYPES, PY_CONSTS, "# " },
    { HL_JS, HM_CODE, HF_SLASH_COMMENT | HF_SINGLE_QUOTE | HF_BACKTICK | HF_DOLLAR_IDENT | HF_AT_META | HF_UPPER_TYPE,
      "JavaScript", "js javascript jsx mjs cjs node", JS_KW, JS_TYPES, JS_CONSTS, "// " },
    { HL_TS, HM_CODE, HF_SLASH_COMMENT | HF_SINGLE_QUOTE | HF_BACKTICK | HF_DOLLAR_IDENT | HF_AT_META | HF_UPPER_TYPE,
      "TypeScript", "ts typescript tsx mts cts", TS_KW, JS_TYPES, JS_CONSTS, "// " },
    { HL_JSON, HM_CODE, HF_SLASH_COMMENT | HF_JSON_KEYS, "JSON", "json jsonc json5 jsonl ndjson geojson", "", "",
      JSON_CONSTS, nullptr },
    { HL_BASH, HM_CODE, HF_HASH_COMMENT | HF_SINGLE_QUOTE | HF_DOLLAR_VAR | HF_DASH_IDENT, "Bash",
      "bash sh shell zsh console shellsession ksh fish", SH_KW, SH_TYPES, SH_CONSTS, "# " },
    { HL_POWERSHELL, HM_CODE,
      HF_HASH_COMMENT | HF_PS_BLOCK | HF_SINGLE_QUOTE | HF_DOLLAR_VAR | HF_DASH_IDENT | HF_DASH_PARAM | HF_NOCASE,
      "PowerShell", "powershell ps ps1 psm1 psd1 pwsh posh", PS_KW, PS_TYPES, "", "# " },
    { HL_RUST, HM_CODE, HF_SLASH_COMMENT | HF_LIFETIME | HF_UPPER_TYPE | HF_STR_PREFIX, "Rust", "rust rs", RS_KW, RS_TYPES,
      RS_CONSTS, "// " },
    { HL_GO, HM_CODE, HF_SLASH_COMMENT | HF_SINGLE_QUOTE | HF_BACKTICK, "Go", "go golang", GO_KW, GO_TYPES, GO_CONSTS,
      "// " },
    { HL_JAVA, HM_CODE, HF_SLASH_COMMENT | HF_SINGLE_QUOTE | HF_DOLLAR_IDENT | HF_AT_META | HF_UPPER_TYPE, "Java",
      "java kotlin kt kts scala groovy", JAVA_KW, JAVA_TYPES, NULL_CONSTS, "// " },
    { HL_CSHARP, HM_CODE, HF_SLASH_COMMENT | HF_SINGLE_QUOTE | HF_VERBATIM | HF_UPPER_TYPE | HF_PREPROC, "C#",
      "cs csharp c# fs fsharp", CS_KW, CS_TYPES, NULL_CONSTS, "// " },
    { HL_HTML, HM_MARKUP, 0, "HTML", "html htm xhtml xml svg xaml plist vue svelte rss atom", "", "", "", nullptr },
    { HL_CSS, HM_CODE, HF_SLASH_COMMENT | HF_SINGLE_QUOTE | HF_DASH_IDENT | HF_CSS, "CSS", "css scss sass less", CSS_KW, "",
      "", "// " },
    { HL_YAML, HM_CONFIG, HF_HASH_COMMENT, "YAML", "yaml yml", "", "", CFG_CONSTS, "# " },
    { HL_TOML, HM_CONFIG, HF_HASH_COMMENT, "TOML", "toml", "", "", CFG_CONSTS, "# " },
    { HL_INI, HM_CONFIG, HF_HASH_COMMENT, "INI", "ini cfg conf properties editorconfig gitconfig env dotenv", "", "",
      CFG_CONSTS, "; " },
    { HL_DIFF, HM_DIFF, 0, "Diff", "diff patch udiff", "", "", "", nullptr },
    { HL_SQL, HM_CODE, HF_DASH_COMMENT | HF_SLASH_COMMENT | HF_SINGLE_QUOTE | HF_NOCASE, "SQL",
      "sql sqlite mysql postgres postgresql psql plsql tsql", SQL_KW, SQL_TYPES, NULL_CONSTS, "-- " },
    { HL_MARKDOWN, HM_MARKDOWN, 0, "Markdown", "markdown md mdx", "", "", "", nullptr },
    { HL_SIMPBUILD, HM_SIMPBUILD, HF_HASH_COMMENT | HF_SINGLE_QUOTE | HF_DASH_IDENT, "Simpbuild", "sb simpbuild",
      SB_KW, SB_TYPES, SB_CONSTS, "# " },
};

const HlLangDef* hl_lang_def(u8 lang) {
    for (const HlLangDef& d : LANGS)
        if (d.lang == lang) return &d;
    return nullptr;
}

static char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

u32 hl_fnv1a(const char* s, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; ++i) h = (h ^ (u8)s[i]) * 16777619u;
    return h;
}

bool hl_in_list(const char* list, const char* w, u32 n, bool nocase) {
    if (!n || !list) return false;
    for (const char* p = list; *p;) {
        const char* e = p;
        while (*e && *e != ' ') ++e;
        if ((u32)(e - p) == n) {
            u32 k = 0;
            if (nocase)
                while (k < n && ascii_lower(p[k]) == ascii_lower(w[k])) ++k;
            else
                while (k < n && p[k] == w[k]) ++k;
            if (k == n) return true;
        }
        p = *e ? e + 1 : e;
    }
    return false;
}

u8 hl_lang_from_name(const char* name, u32 len) {
    char buf[32];
    if (!name || !len || len >= sizeof(buf)) return HL_NONE;
    u32 b = 0;
    for (u32 i = 0; i < len; ++i)
        if (name[i] == '.') b = i + 1;
    u32 n = 0;
    for (u32 i = b; i < len; ++i) {
        const char c = ascii_lower(name[i]);
        if (c == '{' || c == '}' || c == ' ') continue;
        buf[n++] = c;
    }
    if (!n) return HL_NONE;
    for (const HlLangDef& d : LANGS)
        if (hl_in_list(d.aliases, buf, n, false)) return d.lang;
    return HL_NONE;
}

const char* hl_lang_name(u8 lang) {
    const HlLangDef* d = hl_lang_def(lang);
    return d ? d->display : "";
}

const char* hl_lang_keywords(u8 lang) {
    const HlLangDef* d = hl_lang_def(lang);
    return (d && d->keywords) ? d->keywords : "";
}

const char* hl_lang_types(u8 lang) {
    const HlLangDef* d = hl_lang_def(lang);
    return (d && d->types) ? d->types : "";
}

const char* hl_lang_consts(u8 lang) {
    const HlLangDef* d = hl_lang_def(lang);
    return (d && d->consts) ? d->consts : "";
}

const char* hl_lang_line_comment(u8 lang) {
    const HlLangDef* d = hl_lang_def(lang);
    return d ? d->line_comment : nullptr;
}

bool hl_lang_nocase(u8 lang) {
    const HlLangDef* d = hl_lang_def(lang);
    return d ? (d->flags & HF_NOCASE) != 0 : false;
}

bool hl_lang_is_ident_char(u8 lang, char c) {
    if (((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || (c >= '0' && c <= '9') || c == '_' || (u8)c >= 0x80) return true;
    const HlLangDef* d = hl_lang_def(lang);
    if (!d) return false;
    if (c == '$' && (d->flags & HF_DOLLAR_IDENT)) return true;
    if (c == '-' && (d->flags & HF_DASH_IDENT)) return true;
    return false;
}

bool hl_push(Vec<HlSpan>* out, u32 start, u32 len, u8 cls) {
    if (!out || !len || cls == HL_TEXT) return true;
    if (out->count) {
        HlSpan* l = &out->data[out->count - 1];
        if (l->cls == cls && l->start + l->len == start) {
            l->len += len;
            return true;
        }
    }
    return vec_push(out, HlSpan{ start, len, cls });
}

bool hl_lex_line(u8 lang, const char* line, u32 line_len, HlLineState in_state, HlLineState* out_state,
                 u32 base_offset, Vec<HlSpan>* out) {
    const HlLangDef* d = hl_lang_def(lang);
    if (!d || (!line && line_len > 0)) {
        if (out_state) *out_state = {};
        return true;
    }
    HlLineState next = {};
    bool ok = true;
    switch (d->mode) {
        case HM_MARKUP:
            ok = hl_markup_line(line, line_len, in_state, &next, base_offset, out);
            break;
        case HM_CONFIG:
            ok = hl_config_line(d, line, line_len, base_offset, out);
            break;
        case HM_DIFF:
            ok = hl_diff_line(line, line_len, base_offset, out);
            break;
        case HM_MARKDOWN:
            ok = hl_markdown_line(line, line_len, in_state, &next, base_offset, out);
            break;
        case HM_SIMPBUILD:
            ok = hl_simpbuild_line(line, line_len, base_offset, out);
            break;
        default:
            ok = hl_code_line(d, line, line_len, in_state, &next, base_offset, out);
            break;
    }
    if (out_state) *out_state = next;
    return ok;
}

bool hl_tokenize(u8 lang, const char* text, u32 len, Vec<HlSpan>* out) {
    const HlLangDef* d = hl_lang_def(lang);
    if (!d || !text || !len) return true;
    HlLineState st = {};
    u32 i = 0;
    while (i < len) {
        const char* nl = (const char*)memchr(text + i, '\n', len - i);
        const u32 e = nl ? (u32)(nl - text) : len;
        u32 le = e;
        if (le > i && text[le - 1] == '\r') --le;
        HlLineState next = {};
        if (!hl_lex_line(lang, text + i, le - i, st, &next, i, out)) return false;
        st = next;
        i = nl ? (e + 1) : len;
    }
    return true;
}

// ---- Incremental HlCache -----------------------------------------------------------------------------------

void hl_cache_free(HlCache* c) {
    if (!c) return;
    vec_free(&c->line_states);
    vec_free(&c->vis_spans);
    vec_free(&c->vis_line_first);
    *c = {};
    c->dirty_from = UINT32_MAX;
}

void hl_cache_reset(HlCache* c) {
    if (!c) return;
    c->line_states.count = 0;
    c->vis_spans.count = 0;
    c->vis_line_first.count = 0;
    c->states_valid = 0;
    c->dirty_from = 0;
    c->vis_first = 0;
    c->vis_last = 0;
    c->vis_gen = 0xFFFFFFFFFFFFFFFFull;
    c->edit_gen = 0xFFFFFFFFFFFFFFFFull;
}

void hl_cache_invalidate(HlCache* c, u32 from_line, u32 removed_lines, u32 added_lines) {
    if (!c) return;
    if (c->states_valid > 0 && from_line < c->states_valid) {
        const u32 old_n = c->states_valid;
        if (from_line + 1u + removed_lines <= old_n) {
            const u32 tail = old_n - (from_line + 1u + removed_lines);
            const u32 new_n = from_line + 1u + added_lines + tail;
            if (vec_reserve(&c->line_states, new_n)) {
                if (tail > 0 && added_lines != removed_lines) {
                    memmove(c->line_states.data + from_line + 1u + added_lines,
                            c->line_states.data + from_line + 1u + removed_lines,
                            (size_t)tail * sizeof(HlLineState));
                }
                for (u32 k = 0; k < added_lines; ++k) {
                    c->line_states.data[from_line + 1u + k] = {};
                }
                c->line_states.count = new_n;
                c->states_valid = new_n;
            } else {
                c->states_valid = from_line + 1u;
            }
        } else {
            c->states_valid = from_line + 1u;
            c->line_states.count = c->states_valid;
        }
    }
    if (from_line < c->dirty_from) c->dirty_from = from_line;
    c->vis_gen = 0xFFFFFFFFFFFFFFFFull;
}

static u32 line_end_for(const char* text, u32 text_len, const u32* line_starts, u32 line_count, u32 ln) {
    if (ln + 1u < line_count) {
        u32 e = line_starts[ln + 1u];
        if (e > line_starts[ln] && text[e - 1u] == '\n') --e;
        if (e > line_starts[ln] && text[e - 1u] == '\r') --e;
        return e;
    }
    u32 e = text_len;
    if (e > line_starts[ln] && text[e - 1u] == '\n') --e;
    if (e > line_starts[ln] && text[e - 1u] == '\r') --e;
    return e;
}

bool hl_cache_prepare(HlCache* c, u8 lang, const char* text, u32 text_len, const u32* line_starts,
                      u32 line_count, u64 edit_gen, u32 vis_first, u32 vis_last) {
    if (!c) return false;
    if (line_count == 0 || !line_starts) {
        c->vis_spans.count = 0;
        c->vis_line_first.count = 0;
        return true;
    }
    if (vis_first >= line_count) vis_first = line_count - 1u;
    if (vis_last > line_count) vis_last = line_count;
    if (vis_last < vis_first) vis_last = vis_first;

    if (c->lang != lang) {
        hl_cache_reset(c);
        c->lang = lang;
    }
    if (lang == HL_NONE || text_len == 0) {
        c->vis_spans.count = 0;
        c->vis_line_first.count = 0;
        c->edit_gen = edit_gen;
        c->vis_gen = edit_gen;
        c->vis_first = vis_first;
        c->vis_last = vis_last;
        c->dirty_from = UINT32_MAX;
        return true;
    }

    // If buffer was completely reloaded without per-edit invalidation, reset state cache.
    if (c->edit_gen != edit_gen && c->dirty_from == UINT32_MAX) {
        c->states_valid = 0;
        c->dirty_from = 0;
    }

    if (!vec_reserve(&c->line_states, line_count)) return false;
    if (c->states_valid == 0) {
        c->line_states.data[0] = {};
        c->states_valid = 1u;
        c->dirty_from = 0u;
    }

    // 1. Propagate dirty states until convergence (capped at vis_last for tail beyond viewport).
    if (c->dirty_from < c->states_valid && c->dirty_from < line_count) {
        u32 ln = c->dirty_from;
        while (ln + 1u < line_count) {
            const u32 ls = line_starts[ln];
            const u32 le = line_end_for(text, text_len, line_starts, line_count, ln);
            HlLineState out_st = {};
            if (!hl_lex_line(lang, text + ls, le - ls, c->line_states.data[ln], &out_st, ls, nullptr)) return false;
            if (ln + 1u < c->states_valid && hl_state_eq(c->line_states.data[ln + 1u], out_st)) {
                break; // converged!
            }
            c->line_states.data[ln + 1u] = out_st;
            if (ln + 1u >= c->states_valid) c->states_valid = ln + 2u;
            ++ln;
            if (ln >= vis_last && ln + 1u >= c->states_valid) {
                // Lazy tail: stop extending new states past vis_last until scrolled there.
                c->dirty_from = ln;
                goto states_ready;
            }
        }
        c->dirty_from = UINT32_MAX;
    }

    // 2. Lazily extend states up to vis_last if user scrolled down into unlexed lines.
    if (c->states_valid < vis_last) {
        u32 ln = c->states_valid - 1u;
        while (ln + 1u < vis_last && ln + 1u < line_count) {
            const u32 ls = line_starts[ln];
            const u32 le = line_end_for(text, text_len, line_starts, line_count, ln);
            HlLineState out_st = {};
            if (!hl_lex_line(lang, text + ls, le - ls, c->line_states.data[ln], &out_st, ls, nullptr)) return false;
            c->line_states.data[ln + 1u] = out_st;
            c->states_valid = ln + 2u;
            ++ln;
        }
    }

states_ready:
    c->line_states.count = c->states_valid;
    c->edit_gen = edit_gen;

    if (c->vis_gen == edit_gen && c->vis_first == vis_first && c->vis_last == vis_last) {
        return true;
    }

    // 3. Tokenize only [vis_first, vis_last).
    c->vis_spans.count = 0;
    c->vis_line_first.count = 0;
    const u32 vis_n = vis_last - vis_first;
    if (!vec_reserve(&c->vis_line_first, vis_n)) return false;
    for (u32 ln = vis_first; ln < vis_last; ++ln) {
        c->vis_line_first.data[ln - vis_first] = c->vis_spans.count;
        const u32 ls = line_starts[ln];
        const u32 le = line_end_for(text, text_len, line_starts, line_count, ln);
        const HlLineState in_st = (ln < c->states_valid) ? c->line_states.data[ln] : HlLineState{};
        if (!hl_lex_line(lang, text + ls, le - ls, in_st, nullptr, ls, &c->vis_spans)) return false;
    }
    c->vis_line_first.count = vis_n;
    c->vis_first = vis_first;
    c->vis_last = vis_last;
    c->vis_gen = edit_gen;
    return true;
}
