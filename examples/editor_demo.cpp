// ce_ui smoke app: hosts CodeCanvas in a zc/app.h window with syntax highlighting, autocomplete,
// auto-pairs, and diagnostic marks. Supports --shot <png> [--after <ms>] --exit-after <ms>.
#include "ce/code_canvas.h"
#include "ce/editor_files.h"
#include "zc/app.h"
#include "zc/colors.h"
#include "zc/fonts.h"
#include "imgui.h"
#include <windows.h>
#include <string.h>

namespace {
struct DemoState {
    ImFont* ui;
    ImFont* mono;
    f32 zoom = 1.0f;
    bool dark = true;
    bool word_wrap = false;
    bool vim_enabled = false;
    TextBuf buf;
    VimState vim;
    CodeCanvas canvas;
    WinPlacement placement;
};
}  // namespace

static DemoState s_demo;

static const char* DEMO_SRC =
    "// libcodeedit smoke demo (C++)\n"
    "#include <stdio.h>\n"
    "#include <stdint.h>\n\n"
    "struct Vec2 {\n"
    "    float x, y;\n"
    "};\n\n"
    "static float dot_product(struct Vec2 a, struct Vec2 b) {\n"
    "    return a.x * b.x + a.y * b.y;\n"
    "}\n\n"
    "int main(void) {\n"
    "    struct Vec2 v1 = { 3.0f, 4.0f };\n"
    "    const char* raw = R\"tag(hello (world))tag\";\n"
    "    if (dot_product(v1, v1) > 0.0f) {\n"
    "        printf(\"%s\\n\", raw);\n"
    "    }\n"
    "    return 0;\n"
    "}\n";

static u32 demo_names(void*, const char* prefix, u32 prefix_len, const char** out_names, const char** out_details,
                      u32 max) {
    static const char* const SYMS[] = { "printf", "snprintf", "dot_product", "strlen", "memcpy" };
    static const char* const DETS[] = { "(const char*, ...)", "(char*, size_t, ...)", "(Vec2, Vec2)", "(const char*)",
                                        "(void*, const void*, size_t)" };
    u32 k = 0;
    for (u32 i = 0; i < (u32)(sizeof(SYMS) / sizeof(SYMS[0])) && k < max; ++i) {
        if (prefix_len == 0 || _strnicmp(SYMS[i], prefix, prefix_len) == 0) {
            out_names[k] = SYMS[i];
            if (out_details) out_details[k] = DETS[i];
            ++k;
        }
    }
    return k;
}

static bool init(void* user) {
    DemoState* d = (DemoState*)user;
    d->ui = add_file_font(L"segoeui.ttf", false);
    if (d->ui) {
        u32 n = 0;
        const wchar_t* const* fb = default_fallback_fonts(&n);
        add_fallback_fonts(fb, n);
    }
    d->mono = add_mono_font();
    if (!d->ui) d->ui = ImGui::GetIO().Fonts->AddFontDefault();
    if (!d->mono) d->mono = d->ui;
    ImGui::GetIO().FontDefault = d->ui;

    text_buf_init(&d->buf, 4, HL_C);
    text_buf_load(&d->buf, DEMO_SRC, (u32)strlen(DEMO_SRC));
    const char* warn_msg = "Example warning mark on line 14";
    text_buf_add_mark(&d->buf, 13, 17, TEXT_MARK_WARNING, warn_msg, (u32)strlen(warn_msg));
    vim_init(&d->vim);
    code_canvas_init(&d->canvas);
    d->canvas.focus_request = true;
    return true;
}

static void colors(void* user, ZcAppColors* c) {
    const DemoState* d = (const DemoState*)user;
    c->dark = d->dark;
    rgb3(d->dark ? 0x18191E : 0xF3F3F3, c->bg);
    rgb3(d->dark ? 0xE6E6E6 : 0x1F1F1F, c->text);
}

static void style(void* user, f32 dpi_scale) {
    const DemoState* d = (const DemoState*)user;
    const f32 scale = dpi_scale * d->zoom;
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    if (d->dark) ImGui::StyleColorsDark(&s);
    else ImGui::StyleColorsLight(&s);
    s.WindowRounding = 6;
    s.FrameRounding = 4;
    s.ScaleAllSizes(scale);
    s.FontScaleDpi = scale;
    s.FontSizeBase = snap_font_size(15.0f, scale);
}

static void zoom(void* user, i32 steps) {
    DemoState* d = (DemoState*)user;
    d->zoom = steps > 0 ? (d->zoom < 2.0f ? d->zoom + 0.1f : d->zoom) : (d->zoom > 0.6f ? d->zoom - 0.1f : d->zoom);
    zc_app_restyle();
}

static void wake_cb(void*, f64 sec) { zc_app_wake_in(sec); }

static void draw(void* user) {
    DemoState* d = (DemoState*)user;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##ce_demo", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

    if (ImGui::Checkbox("Dark", &d->dark)) zc_app_restyle();
    ImGui::SameLine();
    ImGui::Checkbox("Wrap", &d->word_wrap);
    ImGui::SameLine();
    ImGui::Checkbox("Vim", &d->vim_enabled);
    ImGui::SameLine();
    u32 ln = 0, col = 0;
    text_buf_pos_of(&d->buf, d->buf.cursor, &ln, &col);
    ImGui::TextDisabled("  Ln %u, Col %u  |  %s", ln + 1u, col + 1u, hl_lang_name(d->buf.hl_lang));

    CodeCanvasTheme th;
    code_canvas_default_theme(&th, d->dark);
    th.mono = d->mono;
    th.font_size = ImGui::GetFontSize();
    th.ui_scale = zc_app_dpi_scale() * d->zoom;
    th.border = true;

    CodeCanvasOpts opts;
    opts.word_wrap = d->word_wrap;
    opts.vim_enabled = d->vim_enabled;
    opts.vim = &d->vim;

    CodeCanvasHooks hooks;
    hooks.wake_in = wake_cb;
    hooks.names = demo_names;

    code_canvas_draw(&d->canvas, &d->buf, "##editor", -FLT_MIN, -FLT_MIN, &th, &opts, &hooks);
    ImGui::End();
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    ZcAppDesc desc;
    desc.class_name = L"ce-example-editor";
    desc.title = L"libcodeedit Demo";
    desc.width = 900;
    desc.height = 620;
    desc.min_width = 400;
    desc.min_height = 280;
    desc.dev_args = true;
    desc.placement = &s_demo.placement;
    desc.user = &s_demo;
    desc.init = init;
    desc.colors = colors;
    desc.style = style;
    desc.draw = draw;
    desc.on_zoom = zoom;
    const int rc = zc_app_run(&desc);
    code_canvas_free(&s_demo.canvas);
    vim_free(&s_demo.vim);
    text_buf_free(&s_demo.buf);
    return rc;
}
