"""Small, verified edits to the downloaded framework.

Each patch is (relative path, exact old text, new text). A patch whose new
text is already present is skipped; a patch whose old text is missing stops
the setup with a clear error instead of building something half-patched.
"""
from __future__ import annotations

from pathlib import Path

PATCH_LEVEL = "spyro-patches-20"

_RT = "recomp-ui/src/common/backends/imgui/runtime_ui_imgui.cpp"

# In-game menu: route every visible string through an optional translator that
# the game sets (spyro_menu.cpp). Without a translator nothing changes.
PATCHES: list[tuple[str, "str | tuple[str, ...]", str]] = [
    (_RT, '#include <cstring>\n\nnamespace {\n',
     '#include <cstring>\n\n'
     'extern "C" {\n'
     '/* Optional translator for the in-game menu (set by the game). */\n'
     'const char *(*recomp_runtime_ui_translate)(const char *) = nullptr;\n'
     '/* Optional TTF for the in-game menu (set by the game); size in pixels. */\n'
     'const char *recomp_runtime_ui_font_path = nullptr;\n'
     'float recomp_runtime_ui_font_size = 18.0f;\n'
     '}\n'
     'static const char *TR(const char *s) {\n'
     '    return (s && recomp_runtime_ui_translate) ? recomp_runtime_ui_translate(s) : s;\n'
     '}\n\n'
     'namespace {\n'),
    (_RT, 'std::snprintf(out, out_size, "OPEN");', 'std::snprintf(out, out_size, "%s", TR("OPEN"));'),
    (_RT, 'std::snprintf(out, out_size, "%s", buf[0] ? buf : "(not set)");',
     'std::snprintf(out, out_size, "%s", buf[0] ? buf : TR("(not set)"));'),
    (_RT, '''    if (!recomp_runtime_ui_current_value(ui, item, &value)) {
        std::snprintf(out, out_size, "Unavailable");''',
     '''    if (!recomp_runtime_ui_current_value(ui, item, &value)) {
        std::snprintf(out, out_size, "%s", TR("Unavailable"));'''),
    (_RT, 'std::snprintf(out, out_size, "%s", value ? "On" : "Off");',
     'std::snprintf(out, out_size, "%s", TR(value ? "On" : "Off"));'),
    (_RT, '''            std::snprintf(out, out_size, "%s", item->choices[index]);
        else
            std::snprintf(out, out_size, "Unavailable");''',
     '''            std::snprintf(out, out_size, "%s", TR(item->choices[index]));
        else
            std::snprintf(out, out_size, "%s", TR("Unavailable"));'''),
    (_RT, 'ImGui::Selectable(ui->sections[index], selected,', 'ImGui::Selectable(TR(ui->sections[index]), selected,'),
    (_RT, 'ImGui::CalcTextSize(item->description, nullptr, false,',
     'ImGui::CalcTextSize(TR(item->description), nullptr, false,'),
    (_RT, 'label_color, item->label ? item->label : "");', 'label_color, item->label ? TR(item->label) : "");'),
    (_RT, 'u32(theme.text_muted), item->description, nullptr,', 'u32(theme.text_muted), TR(item->description), nullptr,'),
    (_RT, 'ImGui::TextUnformatted(ui->config.title ? ui->config.title : "Settings");',
     'ImGui::TextUnformatted(TR(ui->config.title ? ui->config.title : "Settings"));'),
    (_RT, 'const float subtitle_w = ImGui::CalcTextSize(ui->config.subtitle).x;',
     'const float subtitle_w = ImGui::CalcTextSize(TR(ui->config.subtitle)).x;'),
    (_RT, 'ImGui::TextDisabled("%s", ui->config.subtitle);', 'ImGui::TextDisabled("%s", TR(ui->config.subtitle));'),
    (_RT, 'const char *close_label = "Resume";', 'const char *close_label = TR("Resume");'),
    (_RT, 'std::snprintf(hint, sizeof hint, "Tap a section or setting");',
     'std::snprintf(hint, sizeof hint, "%s", TR("Tap a section or setting"));'),
    (_RT, '''            std::snprintf(hint, sizeof hint, "%s  Select    %s  Back    D-pad / Arrows  Navigate",
                ui->config.accept_label ? ui->config.accept_label : "Select",
                ui->config.back_label ? ui->config.back_label : "Back");''',
     '''            std::snprintf(hint, sizeof hint, "%s  %s    %s  %s    %s  %s",
                TR(ui->config.accept_label ? ui->config.accept_label : "Enter / Cross"), TR("Select"),
                TR(ui->config.back_label ? ui->config.back_label : "Esc / Circle"), TR("Back"),
                TR("D-pad / Arrows"), TR("Navigate"));'''),
    (_RT, 'ImGui::CalcTextSize(ui->status, nullptr, false, text_w).y;',
     'ImGui::CalcTextSize(TR(ui->status), nullptr, false, text_w).y;'),
    (_RT, 'ImGui::TextUnformatted(ui->status);', 'ImGui::TextUnformatted(TR(ui->status));'),
    (_RT, 'if (ImGui::SmallButton("< Back")) recomp_runtime_ui_leave_folder(ui);',
     'if (ImGui::SmallButton(TR("< Back"))) recomp_runtime_ui_leave_folder(ui);'),
    (_RT, 'if (ImGui::SmallButton("< Back") &&', 'if (ImGui::SmallButton(TR("< Back")) &&'),
    (_RT, '''            ImGui::PushStyleColor(ImGuiCol_Text, col(theme.accent2));
            ImGui::TextUnformatted(page_title);''',
     '''            ImGui::PushStyleColor(ImGuiCol_Text, col(theme.accent2));
            ImGui::TextUnformatted(TR(page_title));'''),
    (_RT, '''                recomp_runtime_ui_page_title(ui, page_title, sizeof(page_title));
                ImGui::TextUnformatted(page_title);''',
     '''                recomp_runtime_ui_page_title(ui, page_title, sizeof(page_title));
                ImGui::TextUnformatted(TR(page_title));'''),
    (_RT, 'ImGui::TextUnformatted(ui->toast_title);', 'ImGui::TextUnformatted(TR(ui->toast_title));'),
    (_RT, 'ImGui::TextUnformatted(ui->toast_body);', 'ImGui::TextUnformatted(TR(ui->toast_body));'),
]


_PROV = "recomp-ui/src/consoles/psx/psx_menu_provider_imgui.cpp"

# In-game menu: load the game's font instead of ImGui's built-in bitmap font.
PATCHES += [
    (_PROV, 'void draw(int w, int h) {\n',
     'extern "C" const char *recomp_runtime_ui_font_path;\n'
     'extern "C" float recomp_runtime_ui_font_size;\n\n'
     'void draw(int w, int h) {\n'),
    (_PROV,
     '        g_ctx = ImGui::CreateContext();\n'
     '        ImGui::SetCurrentContext(g_ctx);\n'
     '        ImGui::GetIO().IniFilename = nullptr;\n',
     '        g_ctx = ImGui::CreateContext();\n'
     '        ImGui::SetCurrentContext(g_ctx);\n'
     '        ImGui::GetIO().IniFilename = nullptr;\n'
     '        if (recomp_runtime_ui_font_path && recomp_runtime_ui_font_path[0]) {\n'
     '            /* Latin-1, punctuation incl. German quotes, arrows, shapes */\n'
     '            static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2010, 0x2027, 0x2190, 0x21FF,\n'
     '                                             0x25A0, 0x25FF, 0};\n'
     '            ImGui::GetIO().Fonts->AddFontFromFileTTF(recomp_runtime_ui_font_path,\n'
     '                                                     recomp_runtime_ui_font_size, nullptr, ranges);\n'
     '        }\n'),
]

# Level 3: include U+2028..U+203A (e.g. the › used for actions).
PATCHES += [
    (_PROV, '0x2010, 0x2027, 0x2190', '0x2010, 0x203A, 0x2190'),
]

# Level 4: the game draws the whole in-game menu itself (spyro_menu.cpp, in the
# app's style) and loads its own fonts; the provider remembers whether the
# player last used a keyboard or a controller. "Return to launcher" goes: in
# Spyro Recomp Trilogy it would do exactly what "Quit game" does.
_PSXPROV = "recomp-ui/src/consoles/psx/psx_menu_provider.cpp"
PATCHES += [
    (_RT, 'float recomp_runtime_ui_font_size = 18.0f;\n}\n',
     'float recomp_runtime_ui_font_size = 18.0f;\n'
     '/* Optional: the game draws the menu itself / loads its fonts (before NewFrame). */\n'
     'void (*recomp_runtime_ui_custom_render)(RecompRuntimeUi *) = nullptr;\n'
     'void (*recomp_runtime_ui_fonts_hook)(int, int) = nullptr;\n'
     '/* 1 when the player last pressed a controller button, 0 for the keyboard. */\n'
     'int recomp_runtime_ui_last_input_pad = 0;\n'
     '}\n'),
    (_RT, 'extern "C" void recomp_runtime_ui_render_imgui(RecompRuntimeUi *ui) {\n'
          '    if (!ui || ImGui::GetCurrentContext() == nullptr) return;\n',
     'extern "C" void recomp_runtime_ui_render_imgui(RecompRuntimeUi *ui) {\n'
     '    if (!ui || ImGui::GetCurrentContext() == nullptr) return;\n'
     '    if (recomp_runtime_ui_custom_render) { recomp_runtime_ui_custom_render(ui); return; }\n'),
    (_PROV, 'extern "C" float recomp_runtime_ui_font_size;\n\nvoid draw(',
     'extern "C" float recomp_runtime_ui_font_size;\n'
     'extern "C" void (*recomp_runtime_ui_fonts_hook)(int, int);\n\n'
     'void draw('),
    (_PROV, '    ImGui::SetCurrentContext(g_ctx);\n    if (!g_gl_ready) g_gl_ready',
     '    ImGui::SetCurrentContext(g_ctx);\n'
     '    if (recomp_runtime_ui_fonts_hook) recomp_runtime_ui_fonts_hook(w, h);\n'
     '    if (!g_gl_ready) g_gl_ready'),
    (_PROV, '}  // namespace\n\nint sdl_event(const void *p) {\n',
     '}  // namespace\n\n'
     'extern "C" int recomp_runtime_ui_last_input_pad;\n\n'
     'int sdl_event(const void *p) {\n'),
    (_PROV, '    if (e.type == SDL_EVENT_KEY_DOWN) {\n        const SDL_Keycode k = e.key.key;\n',
     '    if (e.type == SDL_EVENT_KEY_DOWN) {\n        recomp_runtime_ui_last_input_pad = 0;\n'
     '        const SDL_Keycode k = e.key.key;\n'),
    (_PROV, '        const unsigned bit = 1u << e.gbutton.button;\n',
     '        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) recomp_runtime_ui_last_input_pad = 1;\n'
     '        const unsigned bit = 1u << e.gbutton.button;\n'),
    (_PSXPROV, 'RECOMP_RUNTIME_UI_STANDARD_RESUME | RECOMP_RUNTIME_UI_STANDARD_RETURN_TO_LAUNCHER |\n'
               '                   RECOMP_RUNTIME_UI_STANDARD_QUIT;',
     'RECOMP_RUNTIME_UI_STANDARD_RESUME | RECOMP_RUNTIME_UI_STANDARD_QUIT;'),
]


# Level 5: real PAL frame timing. The runtime ran PAL VBlank at exactly
# 50.00 Hz (677376 CPU cycles); a real PAL PS1 runs 314 lines of 3406 dots at
# 53.203425 MHz = 680823 CPU cycles (49.75 Hz). SPU and CD-ROM run on the CPU
# clock, so VBlank was 0.5 % fast against them. Spyro 2 streams cutscene
# speech into a two-half SPU ring and refills it on a VBlank schedule: the
# 0.5 % drift made the refills overtake playback after about a minute
# (rushed or repeated words, then silence). Host pacing follows the same
# rate. NTSC timing is unchanged.
_VT = "psxrecomp/runtime/include/psx_video_timing.h"
_MAIN = "psxrecomp/runtime/src/main.cpp"
PATCHES += [
    (_VT, '#define PSX_VBLANK_CYCLES_PAL    677376u  /* 33.8688 MHz / 50 Hz */',
     '#define PSX_VBLANK_CYCLES_PAL    680823u  /* real PAL: 314 x 3406 dots @ 53.203425 MHz = 49.75 Hz */'),
    (_MAIN, '    return psx_video_timing_is_pal() ? 50.0 : 1000.0 / PSX_FRAME_PERIOD_MS;',
     '    return psx_video_timing_is_pal() ? 33868800.0 / PSX_VBLANK_CYCLES_PAL\n'
     '                                     : 1000.0 / PSX_FRAME_PERIOD_MS;'),
    (_MAIN, '        ? 1000.0 / 50.0\n        : PSX_FRAME_PERIOD_MS;',
     '        ? 1000.0 * PSX_VBLANK_CYCLES_PAL / 33868800.0\n        : PSX_FRAME_PERIOD_MS;'),
]

# Level 6: the in-game menu's look rows (internal resolution, PGXP, CRT filter,
# scanlines, smoothing, texture filtering) still pointed at the built-in
# "setting mods" the framework retired into settings.toml, so they all showed
# "unavailable". They now read and write the player settings: internal
# resolution applies live, the others are saved and apply with the quick
# restart when the menu closes (as the framework intends for these rows).
_L6_ROWS_OLD = """        {kOvlIresPkg, "internal-resolution", "resolution", kOvlIres, 7},
        {kOvlPgxp, "pgxp", nullptr, nullptr, 2},
        {kOvlCrt, "crt-filter", nullptr, nullptr, 2},
        {nullptr, nullptr, nullptr, nullptr, 3},  /* antialiasing: runtime */
        {kOvlCrt, "crt-filter", "scanlines", kOvlOnOff, 2},
        {kOvlImage, "image-filtering", "smoothing", kOvlSmooth, 3},
        {kOvlImage, "image-filtering", "texture_filtering", kOvlTexture, 4},"""
_L6_ROWS_NEW = """        /* Spyro Trilogy: all player settings now (spyro_look_get/set). */
        {nullptr, nullptr, nullptr, kOvlIres, 7},
        {nullptr, nullptr, nullptr, nullptr, 2},
        {nullptr, nullptr, nullptr, nullptr, 2},
        {nullptr, nullptr, nullptr, nullptr, 3},  /* antialiasing: runtime */
        {nullptr, nullptr, nullptr, kOvlOnOff, 2},
        {nullptr, nullptr, nullptr, kOvlSmooth, 3},
        {nullptr, nullptr, nullptr, kOvlTexture, 4},"""
_L6_HELPERS = """std::atomic<int> g_ovl_sess_aa{-1}, g_ovl_sess_dither{-1};
/* ---- Spyro Trilogy: look rows on the player settings (settings.toml) ---- */
std::atomic<int> g_spyro_sess_ires{-1};
const int kSpyroIresScale[] = {1, 2, 3, 4, 5, 6, 8};
std::string spyro_setting(const PSXRecompV4::UserSettings& us, const char* key) {
    const auto it = us.extra_player_settings.find(key);
    return it == us.extra_player_settings.end() ? std::string() : it->second;
}
bool spyro_saved_row(int setting) {
    return setting == PSX_MENU_SESSION_PGXP || setting == PSX_MENU_SESSION_CRT_FILTER ||
           setting == PSX_MENU_SESSION_SCANLINES || setting == PSX_MENU_SESSION_SMOOTHING ||
           setting == PSX_MENU_SESSION_TEXTURE_FILTERING;
}
/* 1 = handled (value in *out), 0 = not one of ours. */
int spyro_look_get(int setting, int* out) {
    if (setting == PSX_MENU_SESSION_INTERNAL_RESOLUTION) {
        const int scale = g_video_scale > 0 ? g_video_scale : 1;
        int best = 0;
        for (int i = 1; i < 7; ++i)
            if (std::abs(kSpyroIresScale[i] - scale) < std::abs(kSpyroIresScale[best] - scale)) best = i;
        *out = best;
        return 1;
    }
    if (!spyro_saved_row(setting)) return 0;
    PSXRecompV4::UserSettings us;
    try {
        if (!g_overlay_settings_path.empty()) us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
    } catch (...) {
    }
    switch (setting) {
    case PSX_MENU_SESSION_PGXP: *out = spyro_setting(us, "video.geometry_correction") == "true"; break;
    case PSX_MENU_SESSION_CRT_FILTER: {
        const std::string v = spyro_setting(us, "video.crt_filter");
        *out = !v.empty() && v != "raw";
        break;
    }
    case PSX_MENU_SESSION_SCANLINES: *out = spyro_setting(us, "video.scanlines") == "true"; break;
    case PSX_MENU_SESSION_SMOOTHING: {
        const std::string v = spyro_setting(us, "video.antialiasing");
        *out = v == "true" ? 1 : v == "false" ? 2 : 0;
        break;
    }
    default: {
        const std::string v = spyro_setting(us, "video.texture_filtering");
        *out = v == "nearest" ? 1 : (v == "bilinear" || v == "stable") ? 2 : v == "xbr" ? 3 : 0;
    }
    }
    return 1;
}
/* -1 = not ours; else the session_set result. */
int spyro_look_set(int setting, int value) {
    if (setting == PSX_MENU_SESSION_INTERNAL_RESOLUTION) {
        if (value < 0 || value > 6) return 0;
        g_spyro_sess_ires = value;              /* applied live on the main thread */
        return 1;
    }
    if (!spyro_saved_row(setting)) return -1;
    if (psx_netplay_active() || g_overlay_settings_path.empty()) return 0;
    try {
        PSXRecompV4::UserSettings us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
        auto& x = us.extra_player_settings;
        switch (setting) {
        case PSX_MENU_SESSION_PGXP:
            x["video.geometry_correction"] = value ? "true" : "false";
            x["video.perspective_texturing"] = value ? "true" : "false";
            break;
        case PSX_MENU_SESSION_CRT_FILTER: x["video.crt_filter"] = value ? "crt" : "raw"; break;
        case PSX_MENU_SESSION_SCANLINES: x["video.scanlines"] = value ? "true" : "false"; break;
        case PSX_MENU_SESSION_SMOOTHING:
            if (value == 0) x.erase("video.antialiasing");
            else x["video.antialiasing"] = value == 1 ? "true" : "false";
            break;
        default: {
            static const char* const kTex[] = {nullptr, "nearest", "bilinear", "xbr"};
            if (value < 0 || value > 3) return 0;
            if (!kTex[value]) x.erase("video.texture_filtering");
            else x["video.texture_filtering"] = kTex[value];
        }
        }
        if (!PSXRecompV4::save_user_settings(g_overlay_settings_path, us)) return 0;
    } catch (...) {
        return 0;
    }
    return PSX_MENU_SESSION_AT_RESTART;
}
"""
_L6_GET_OLD = """int ovl_look_get(int setting, int* out) {
    if (!g_ovl_look_posted_init || !ovl_look_catalog_available(setting)) return 0;
    const int posted = g_ovl_look_posted[setting].load();
    if (posted >= 0) { *out = posted; return 1; }
"""
_L6_GET_NEW = _L6_GET_OLD + """    if (spyro_look_get(setting, out)) {
        if (setting != PSX_MENU_SESSION_INTERNAL_RESOLUTION)
            g_ovl_look_posted[setting] = *out;   /* read settings.toml once per session */
        return 1;
    }
"""
_L6_SET_OLD = """int ovl_look_set(int setting, int value) {
    if (!g_ovl_look_posted_init || !ovl_look_catalog_available(setting)) return 0;
    int rc = 1;
"""
_L6_SET_NEW = """int ovl_look_set(int setting, int value) {
    if (!g_ovl_look_posted_init || !ovl_look_catalog_available(setting)) return 0;
    {
        const int spyro_rc = spyro_look_set(setting, value);
        if (spyro_rc >= 0) {
            if (spyro_rc && setting != PSX_MENU_SESSION_INTERNAL_RESOLUTION)
                g_ovl_look_posted[setting] = value;
            return spyro_rc;
        }
    }
    int rc = 1;
"""
_L6_SVC_OLD = """void ovl_look_service(void) {
    const int aa = g_ovl_sess_aa.exchange(-1);"""
_L6_SVC_NEW = """void ovl_look_service(void) {
    {
        const int ires = g_spyro_sess_ires.exchange(-1);
        if (ires >= 0 && ires < 7) {
            PsxHostVideoSettings next;
            psx_video_current(&next);
            next.internal_resolution = PSX_IR_SCALE(kSpyroIresScale[ires]);
            (void)psx_video_apply_live(&next);   /* applies now and saves settings.toml */
        }
    }
    const int aa = g_ovl_sess_aa.exchange(-1);"""
PATCHES += [
    (_MAIN, _L6_ROWS_OLD, _L6_ROWS_NEW),
    (_MAIN, "std::atomic<int> g_ovl_sess_aa{-1}, g_ovl_sess_dither{-1};\n", _L6_HELPERS),
    (_MAIN, _L6_GET_OLD, _L6_GET_NEW),
    (_MAIN, _L6_SET_OLD, _L6_SET_NEW),
    (_MAIN, _L6_SVC_OLD, _L6_SVC_NEW),
]

# Level 8: "Hide black borders". The NTSC Spyro games draw only the middle
# rows of their 240-line picture; g_psx_display_crop_rows (set by the game's
# spyro_crop.c) drops that many rows at the top and bottom of the displayed
# 15-bit picture, which the 4:3 presentation then stretches to full height.
# The in-game menu row is session id 101, answered by spyro_menu.cpp.
_GPU = "psxrecomp/runtime/src/gpu.c"
PATCHES += [
    (_GPU, '''void gpu_get_display_info(GpuDisplayInfo* out) {
    out->display_x = display_area_x;''',
     '''/* Spyro Recomp Trilogy: rows hidden at the top and bottom of the picture. */
int g_psx_display_crop_rows = 0;

void gpu_get_display_info(GpuDisplayInfo* out) {
    out->display_x = display_area_x;'''),
    (_GPU, '''    out->width  = w;
    out->height = h;
    out->screen_height = screen_h;''',
     '''    if (!out->depth24 && g_psx_display_crop_rows > 0) {
        uint32_t c = (uint32_t)g_psx_display_crop_rows * (vres ? 2u : 1u);
        if (h > 4u * c) {               /* Spyro Recomp Trilogy: hide black borders */
            out->display_y += c;
            h -= 2u * c;
            screen_h = h;
        }
    }
    out->width  = w;
    out->height = h;
    out->screen_height = screen_h;'''),
    (_PSXPROV, '''    {"display.dithering", "Display", "Dithering",''',
     '''    {"display.crop_borders", "Display", "Hide black borders",
     "Hides the thin black bars at the top and bottom and fills 4:3, like a CRT did.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"display.dithering", "Display", "Dithering",'''),
    (_PSXPROV, '''        {"display.dithering", PSX_MENU_SESSION_DITHERING},''',
     '''        {"display.crop_borders", 101},  /* answered by the game (Spyro Recomp Trilogy) */
        {"display.dithering", PSX_MENU_SESSION_DITHERING},'''),
]

# Level 9 (marker level 10, a test build used 9): (a) the game may paint the save-state menu (F7 / Select+R1) itself,
# so it matches the app (spyro_savestate_ui.cpp); the runtime keeps input,
# slots and saving. (b) A hidden save-state slot for the settings restart, so
# it never overwrites a player's slot.
_SSM_H = "psxrecomp/runtime/include/psx_savestate_menu.h"
_SSM_C = "psxrecomp/runtime/src/psx_savestate_menu.c"
_SS_H = "psxrecomp/runtime/include/savestate.h"
_SS_C = "psxrecomp/runtime/src/savestate.c"
PATCHES += [
    (_SSM_H, '''int  psx_savestate_menu_overlay_image(const uint32_t **pixels, int *w, int *h);''',
     '''int  psx_savestate_menu_overlay_image(const uint32_t **pixels, int *w, int *h);
/* Spyro Recomp Trilogy: a game may paint the menu itself. Called every frame
 * while the menu is open (dirty = slots, selection or message changed);
 * returns opaque ARGB pixels and their size, or NULL for the built-in picture. */
typedef const uint32_t *(*PsxSavestateMenuPainter)(int dirty, int selected_slot,
                                                   const char *unavailable, int *w, int *h);
void psx_savestate_menu_set_painter(PsxSavestateMenuPainter painter);'''),
    (_SSM_C, '''void psx_savestate_menu_set_state(int open, int selected_slot)
{''',
     '''static PsxSavestateMenuPainter s_painter;

void psx_savestate_menu_set_painter(PsxSavestateMenuPainter painter)
{
    s_painter = painter;
    s_dirty = 1;
}

void psx_savestate_menu_set_state(int open, int selected_slot)
{'''),
    (_SSM_C, '''    if (s_dirty)
        rasterize_panel();
    if (pixels) *pixels = s_panel;''',
     '''    if (s_painter) {
        int pw = 0, ph = 0;
        const uint32_t *painted = s_painter(s_dirty, s_selected, s_unavailable, &pw, &ph);
        if (painted && pw > 0 && ph > 0) {
            s_dirty = 0;
            if (pixels) *pixels = painted;
            if (w) *w = pw;
            if (h) *h = ph;
            return 1;
        }
    }
    if (s_dirty)
        rasterize_panel();
    if (pixels) *pixels = s_panel;'''),
    (_SS_H, '''#define SAVESTATE_QUICK_SLOT SAVESTATE_SLOTS''',
     '''#define SAVESTATE_QUICK_SLOT SAVESTATE_SLOTS
/* Spyro Recomp Trilogy: hidden slot for the settings restart (never listed). */
#define SAVESTATE_RESUME_SLOT (SAVESTATE_QUICK_SLOT + 1)'''),
    (_SS_C, '''    if (!s_configured || !s_content_scope_valid) return 0;
    if (slot < 0 || slot > SAVESTATE_QUICK_SLOT) return 0;''',
     '''    if (!s_configured || !s_content_scope_valid) return 0;
    if (slot < 0 || slot > SAVESTATE_RESUME_SLOT) return 0;'''),
    (_SS_C, '''    if (slot < 0 || slot > SAVESTATE_QUICK_SLOT) return 0;
    s_save_failed = 0;''',
     '''    if (slot < 0 || slot > SAVESTATE_RESUME_SLOT) return 0;
    s_save_failed = 0;'''),
    (_SS_C, '''    if (slot < 0 || slot > SAVESTATE_QUICK_SLOT) return 0;
    if (!psx_hle_scheduler_enabled()) {''',
     '''    if (slot < 0 || slot > SAVESTATE_RESUME_SLOT) return 0;
    if (!psx_hle_scheduler_enabled()) {'''),
    ("recomp-ui/src/consoles/psx/psx_menu_provider_imgui.cpp", '''        const unsigned before = g_pad_held;
        g_pad_held = down ? (g_pad_held | bit) : (g_pad_held & ~bit);''',
     '''        /* Spyro Recomp Trilogy: a host pause loop (save-state menu, rewind)
         * swallows button-up events; forget buttons that are no longer held,
         * so Select does not stay "held" and L3 alone opens the menu. */
        if (SDL_Gamepad *held_pad = SDL_GetGamepadFromID(e.gbutton.which))
            for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT && b < 32; ++b)
                if ((g_pad_held & (1u << b)) && !SDL_GetGamepadButton(held_pad, (SDL_GamepadButton)b))
                    g_pad_held &= ~(1u << b);
        const unsigned before = g_pad_held;
        g_pad_held = down ? (g_pad_held | bit) : (g_pad_held & ~bit);'''),
    (_MAIN, '''            if (!end || *end != '\\0' || parsed < 0 || parsed >= SAVESTATE_SLOTS) {''',
     '''            if (!end || *end != '\\0' || parsed < 0 ||
                (parsed >= SAVESTATE_SLOTS && parsed != SAVESTATE_RESUME_SLOT)) {'''),
]

# Level 11: the game may paint the rewind strip (F8 / Select+R3) itself, at
# the window's pixel size (spyro_savestate_ui.cpp). The renderers then show it
# 1:1 at the bottom instead of stretching a 640x176 picture.
_RW_H = "psxrecomp/runtime/include/psx_rewind.h"
_RW_C = "psxrecomp/runtime/src/psx_rewind.c"
PATCHES += [
    (_RW_H, '''float psx_rewind_slide(void);''',
     '''float psx_rewind_slide(void);
/* Spyro Recomp Trilogy: a game may paint the rewind strip itself. Called every
 * frame while it shows (dirty = selection or snapshots changed); returns opaque
 * ARGB pixels at window pixel size, or NULL for the built-in strip. */
typedef const uint32_t *(*PsxRewindPainter)(int dirty, int selected, int count, int *w, int *h);
void psx_rewind_set_painter(PsxRewindPainter painter);
/* 1 while the strip comes from the painter (shown 1:1, not stretched). */
int psx_rewind_overlay_native(void);
/* Snapshot i (0 = oldest): its 128x96 thumbnail and its frame number. */
const uint32_t *psx_rewind_thumb(int i);
uint32_t psx_rewind_tick(int i);'''),
    (_RW_C, '''float psx_rewind_slide(void) { return 0.f; }''',
     '''float psx_rewind_slide(void) { return 0.f; }
void psx_rewind_set_painter(PsxRewindPainter painter) { (void)painter; }
int psx_rewind_overlay_native(void) { return 0; }
const uint32_t *psx_rewind_thumb(int i) { (void)i; return NULL; }
uint32_t psx_rewind_tick(int i) { (void)i; return 0; }'''),
    (_RW_C, '''static void rasterize_panel(void)
{
    uint32_t *d = s_panel;''',
     '''static PsxRewindPainter s_rw_painter;
static int s_rw_native;

void psx_rewind_set_painter(PsxRewindPainter painter)
{
    s_rw_painter = painter;
    s_panel_dirty = 1;
}

int psx_rewind_overlay_native(void) { return s_rw_native; }

const uint32_t *psx_rewind_thumb(int i)
{
    return (i >= 0 && (uint32_t)i < s_count) ? s_thumbs[i].px : NULL;
}

uint32_t psx_rewind_tick(int i)
{
    return (i >= 0 && (uint32_t)i < s_count) ? s_ticks[i] : 0;
}

static void rasterize_panel(void)
{
    uint32_t *d = s_panel;'''),
    (_RW_C, '''    if (s_panel_dirty)
        rasterize_panel();
    if (pixels) *pixels = s_panel;
    if (w) *w = RW_PANEL_W;''',
     '''    if (s_rw_painter) {
        int pw = 0, ph = 0;
        const uint32_t *painted = s_rw_painter(s_panel_dirty, s_sel, (int)s_count, &pw, &ph);
        if (painted && pw > 0 && ph > 0) {
            s_panel_dirty = 0;
            s_rw_native = 1;
            if (pixels) *pixels = painted;
            if (w) *w = pw;
            if (h) *h = ph;
            return 1;
        }
    }
    s_rw_native = 0;
    if (s_panel_dirty)
        rasterize_panel();
    if (pixels) *pixels = s_panel;
    if (w) *w = RW_PANEL_W;'''),
    ("psxrecomp/runtime/src/gpu_gl_renderer.c", '''                if (dh < 8) dh = oh;''',
     '''                if (dh < 8) dh = oh;
                if (psx_rewind_overlay_native()) {  /* Spyro Recomp Trilogy */
                    dw = ow < ww ? ow : ww;
                    dh = oh;
                }'''),
    ("psxrecomp/runtime/src/host_osd.c", '''            if (dh < 8) dh = h;''',
     '''            if (dh < 8) dh = h;
            if (psx_rewind_overlay_native() && w > 0)  /* Spyro Recomp Trilogy */
                dh = (h * lw) / w;'''),
]

# Level 12: a settings restart starts a new process with the old environment.
# Keep what the player switched with hotkeys (F = frame-rate display,
# F6 = scanlines) by updating the variables the runtime reads at start, and
# let a scanline change in the in-game menu win over an earlier F6.
_SETENV = '''#ifdef _WIN32
    _putenv_s(SPYRO_ENV_NAME, SPYRO_ENV_VALUE);
#else
    setenv(SPYRO_ENV_NAME, SPYRO_ENV_VALUE, 1);
#endif'''
def _setenv(indent: str, name: str, value: str) -> str:
    body = _SETENV.replace("SPYRO_ENV_NAME", name).replace("SPYRO_ENV_VALUE", value)
    return "\n".join((l if l.startswith("#") else indent + l.strip()) for l in body.splitlines())

PATCHES += [
    (_MAIN, '''    const int enabled = fps_telemetry_enabled() ? 0 : 1;
    s_fps_telemetry_enabled = enabled;''',
     '''    const int enabled = fps_telemetry_enabled() ? 0 : 1;
    s_fps_telemetry_enabled = enabled;
    /* Spyro Recomp Trilogy: a settings restart keeps the display as left. */
''' + _setenv("    ", '"PSX_FPS_TELEMETRY"', 'enabled ? "1" : "0"')),
    (_MAIN, '''                psx_video_set_scanlines(g_video_scanlines ? 0 : 1,
                                        g_video_scanline_strength);
                char msg[48];''',
     '''                psx_video_set_scanlines(g_video_scanlines ? 0 : 1,
                                        g_video_scanline_strength);
                /* Spyro Recomp Trilogy: a settings restart keeps F6's choice. */
''' + _setenv("                ", '"PSX_SCANLINES"', 'g_video_scanlines ? "1" : "0"') + '''
                char msg[48];'''),
    (_MAIN, '''        case PSX_MENU_SESSION_SCANLINES: x["video.scanlines"] = value ? "true" : "false"; break;''',
     '''        case PSX_MENU_SESSION_SCANLINES:
            x["video.scanlines"] = value ? "true" : "false";
            /* Spyro Recomp Trilogy: the menu's choice wins over an earlier F6. */
''' + _setenv("            ", '"PSX_SCANLINES"', 'value ? "1" : "0"') + '''
            break;'''),
]

# Level 13: what the player switches with hotkeys is kept like a setting, so
# the app shows it too: F (frame-rate display) goes to the file the app names
# in PSX_SPYRO_FPS_FILE, F6 (scanlines) and Numpad +/- (volume) go to
# settings.toml, as the in-game menu already does.
PATCHES += [
    (_MAIN, '''static void fps_telemetry_toggle(void) {''',
     '''/* Spyro Recomp Trilogy: hotkey changes are kept like the app's settings. */
static void spyro_keep_player_setting(const char *key, const char *value);
static void spyro_keep_volume(int percent);
static void spyro_keep_fps_display(int on) {
    const char *path = std::getenv("PSX_SPYRO_FPS_FILE");
    if (!path || !*path) return;
    if (FILE *f = std::fopen(path, "wb")) {
        std::fputs(on ? "1\\n" : "0\\n", f);
        std::fclose(f);
    }
}

static void fps_telemetry_toggle(void) {'''),
    (_MAIN, '''    /* Spyro Recomp Trilogy: a settings restart keeps the display as left. */''',
     '''    spyro_keep_fps_display(enabled);
    /* Spyro Recomp Trilogy: a settings restart keeps the display as left. */'''),
    (_MAIN, '''                /* Spyro Recomp Trilogy: a settings restart keeps F6's choice. */''',
     '''                spyro_keep_player_setting("video.scanlines", g_video_scanlines ? "true" : "false");
                /* Spyro Recomp Trilogy: a settings restart keeps F6's choice. */'''),
    (_MAIN, '''                host_volume_adjust(+5);''',
     '''                spyro_keep_volume(host_volume_adjust(+5));'''),
    (_MAIN, '''                host_volume_adjust(-5);''',
     '''                spyro_keep_volume(host_volume_adjust(-5));'''),
    (_MAIN, '''static std::filesystem::path g_overlay_settings_path;  /* settings.toml */''',
     '''static std::filesystem::path g_overlay_settings_path;  /* settings.toml */

/* Spyro Recomp Trilogy: write one hotkey change into settings.toml. */
static void spyro_keep_player_setting(const char *key, const char *value) {
    if (g_overlay_settings_path.empty() || psx_netplay_active()) return;
    try {
        PSXRecompV4::UserSettings us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
        us.extra_player_settings[key] = value;
        (void)PSXRecompV4::save_user_settings(g_overlay_settings_path, us);
    } catch (...) {
    }
}

static void spyro_keep_volume(int percent) {
    if (g_overlay_settings_path.empty() || psx_netplay_active()) return;
    try {
        PSXRecompV4::UserSettings us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
        us.volume = percent;
        us.has_volume = true;
        (void)PSXRecompV4::save_user_settings(g_overlay_settings_path, us);
    } catch (...) {
    }
}'''),
]

# Level 14: real NTSC frame timing, the same fix as level 5 for PAL. The
# runtime ran NTSC VBlank at exactly 60.00 Hz (564480 CPU cycles); a real
# NTSC PS1 runs 263 lines of 3413 dots at 53.693175 MHz = 566204 CPU cycles
# (59.82 Hz). VBlank was 0.3 % fast against SPU and CD-ROM, so Spyro 2's
# cutscene speech drifted out of its ring later than on PAL (about when Ripto
# starts talking in the opening). Host pacing follows the same rate.
PATCHES += [
    (_VT, '#define PSX_VBLANK_CYCLES_NTSC   564480u  /* 33.8688 MHz / 60 Hz */',
     '#define PSX_VBLANK_CYCLES_NTSC   566204u  /* real NTSC: 263 x 3413 dots @ 53.693175 MHz = 59.82 Hz */'),
    (_MAIN, 'static constexpr double PSX_FRAME_PERIOD_MS = 1000.0 / 59.94;',
     'static constexpr double PSX_FRAME_PERIOD_MS = 1000.0 * 566204.0 / 33868800.0;  /* real NTSC, 59.82 Hz */'),
]

# Level 15: the in-game menu offers the same settings as the app, in the same
# sections and order and with the same choices, and every change is saved to
# the same file the app reads (settings.toml, mods/state.toml or the frame-rate
# file). New rows: Show frame rate (session 102) and Rewind (103); the CRT
# filter, resolution, texture, scaling and dithering rows get the app's
# choices; antialiasing and dithering are kept (they were session-only), and
# so is the volume. Renderer and thread rows (not app settings) are left out,
# and rows the game does not offer (widescreen, black borders) are hidden.
_L15_LOOK_OLD = """/* ---- Spyro Trilogy: look rows on the player settings (settings.toml) ---- */
std::atomic<int> g_spyro_sess_ires{-1};
const int kSpyroIresScale[] = {1, 2, 3, 4, 5, 6, 8};
std::string spyro_setting(const PSXRecompV4::UserSettings& us, const char* key) {
    const auto it = us.extra_player_settings.find(key);
    return it == us.extra_player_settings.end() ? std::string() : it->second;
}
bool spyro_saved_row(int setting) {
    return setting == PSX_MENU_SESSION_PGXP || setting == PSX_MENU_SESSION_CRT_FILTER ||
           setting == PSX_MENU_SESSION_SCANLINES || setting == PSX_MENU_SESSION_SMOOTHING ||
           setting == PSX_MENU_SESSION_TEXTURE_FILTERING;
}
/* 1 = handled (value in *out), 0 = not one of ours. */
int spyro_look_get(int setting, int* out) {
    if (setting == PSX_MENU_SESSION_INTERNAL_RESOLUTION) {
        const int scale = g_video_scale > 0 ? g_video_scale : 1;
        int best = 0;
        for (int i = 1; i < 7; ++i)
            if (std::abs(kSpyroIresScale[i] - scale) < std::abs(kSpyroIresScale[best] - scale)) best = i;
        *out = best;
        return 1;
    }
    if (!spyro_saved_row(setting)) return 0;
    PSXRecompV4::UserSettings us;
    try {
        if (!g_overlay_settings_path.empty()) us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
    } catch (...) {
    }
    switch (setting) {
    case PSX_MENU_SESSION_PGXP: *out = spyro_setting(us, "video.geometry_correction") == "true"; break;
    case PSX_MENU_SESSION_CRT_FILTER: {
        const std::string v = spyro_setting(us, "video.crt_filter");
        *out = !v.empty() && v != "raw";
        break;
    }
    case PSX_MENU_SESSION_SCANLINES: *out = spyro_setting(us, "video.scanlines") == "true"; break;
    case PSX_MENU_SESSION_SMOOTHING: {
        const std::string v = spyro_setting(us, "video.antialiasing");
        *out = v == "true" ? 1 : v == "false" ? 2 : 0;
        break;
    }
    default: {
        const std::string v = spyro_setting(us, "video.texture_filtering");
        *out = v == "nearest" ? 1 : (v == "bilinear" || v == "stable") ? 2 : v == "xbr" ? 3 : 0;
    }
    }
    return 1;
}
/* -1 = not ours; else the session_set result. */
int spyro_look_set(int setting, int value) {
    if (setting == PSX_MENU_SESSION_INTERNAL_RESOLUTION) {
        if (value < 0 || value > 6) return 0;
        g_spyro_sess_ires = value;              /* applied live on the main thread */
        return 1;
    }
    if (!spyro_saved_row(setting)) return -1;
    if (psx_netplay_active() || g_overlay_settings_path.empty()) return 0;
    try {
        PSXRecompV4::UserSettings us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
        auto& x = us.extra_player_settings;
        switch (setting) {
        case PSX_MENU_SESSION_PGXP:
            x["video.geometry_correction"] = value ? "true" : "false";
            x["video.perspective_texturing"] = value ? "true" : "false";
            break;
        case PSX_MENU_SESSION_CRT_FILTER: x["video.crt_filter"] = value ? "crt" : "raw"; break;
        case PSX_MENU_SESSION_SCANLINES:
            x["video.scanlines"] = value ? "true" : "false";
            /* Spyro Recomp Trilogy: the menu's choice wins over an earlier F6. */
#ifdef _WIN32
            _putenv_s("PSX_SCANLINES", value ? "1" : "0");
#else
            setenv("PSX_SCANLINES", value ? "1" : "0", 1);
#endif
            break;
        case PSX_MENU_SESSION_SMOOTHING:
            if (value == 0) x.erase("video.antialiasing");
            else x["video.antialiasing"] = value == 1 ? "true" : "false";
            break;
        default: {
            static const char* const kTex[] = {nullptr, "nearest", "bilinear", "xbr"};
            if (value < 0 || value > 3) return 0;
            if (!kTex[value]) x.erase("video.texture_filtering");
            else x["video.texture_filtering"] = kTex[value];
        }
        }
        if (!PSXRecompV4::save_user_settings(g_overlay_settings_path, us)) return 0;
    } catch (...) {
        return 0;
    }
    return PSX_MENU_SESSION_AT_RESTART;
}
"""
_L15_LOOK_NEW = """/* ---- Spyro Trilogy: look rows on the player settings (settings.toml) ---- */
/* Level 15: every row offers the app's choices in the app's order and keeps
 * the same settings.toml key, so the app and the in-game menu always agree. */
std::atomic<int> g_spyro_sess_ires{-1};
const char* const kSpyroIres[] = {"1x", "2x", "3x", "4x", "6x", "8x", "9x", "display", "auto"};
constexpr int kSpyroIresCount = 9;
const char* const kSpyroCrt[] = {"raw", "crt", "composite", "trinitron"};
const char* const kSpyroTex[] = {"nearest", "stable", "bilinear", "xbr"};
const char* const kSpyroAa[] = {"off", "fxaa", "fxaa_hq"};
const char* const kSpyroDither[] = {"on", "fine", "off"};
const int kSpyroDitherRuntime[] = {1, 2, 0};   /* g_video_dithering: 0 off, 1 console, 2 fine */
std::string spyro_setting(const PSXRecompV4::UserSettings& us, const char* key) {
    const auto it = us.extra_player_settings.find(key);
    return it == us.extra_player_settings.end() ? std::string() : it->second;
}
int spyro_index(const std::string& v, const char* const* ids, int n, int fallback) {
    for (int i = 0; i < n; ++i)
        if (v == ids[i]) return i;
    return fallback;
}
bool spyro_saved_row(int setting) {
    return setting == PSX_MENU_SESSION_PGXP || setting == PSX_MENU_SESSION_CRT_FILTER ||
           setting == PSX_MENU_SESSION_SCANLINES || setting == PSX_MENU_SESSION_SMOOTHING ||
           setting == PSX_MENU_SESSION_TEXTURE_FILTERING || setting == PSX_MENU_SESSION_ANTIALIASING ||
           setting == PSX_MENU_SESSION_DITHERING;
}
/* The resolution the session runs at, as one of the app's choices. */
int spyro_ires_now(void) {
    if (g_video_dynres || psx_ir_is_auto(g_video_internal_res)) return 8;
    const char* id = psx_ir_id_for(g_video_internal_res);
    if (!id) return 0;
    const int i = spyro_index(id, kSpyroIres, kSpyroIresCount, -1);
    if (i >= 0) return i;
    if (!std::strcmp(id, "5x")) return 3;    /* an older choice: the nearest one */
    if (!std::strcmp(id, "7x")) return 4;
    return 6;
}
/* 1 = handled (value in *out), 0 = not one of ours. */
int spyro_look_get(int setting, int* out) {
    if (setting == PSX_MENU_SESSION_INTERNAL_RESOLUTION) {
        const int posted = g_spyro_sess_ires.load();
        *out = posted >= 0 ? posted : spyro_ires_now();
        return 1;
    }
    if (!spyro_saved_row(setting)) return 0;
    PSXRecompV4::UserSettings us;
    try {
        if (!g_overlay_settings_path.empty()) us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
    } catch (...) {
    }
    switch (setting) {
    case PSX_MENU_SESSION_PGXP: *out = spyro_setting(us, "video.geometry_correction") == "true"; break;
    case PSX_MENU_SESSION_CRT_FILTER: *out = spyro_index(spyro_setting(us, "video.crt_filter"), kSpyroCrt, 4, 0); break;
    case PSX_MENU_SESSION_SCANLINES: *out = spyro_setting(us, "video.scanlines") == "true"; break;
    case PSX_MENU_SESSION_SMOOTHING:             /* unset: the runtime scales smoothly */
        *out = spyro_setting(us, "video.antialiasing") == "false" ? 0 : 1;
        break;
    case PSX_MENU_SESSION_ANTIALIASING:
        *out = spyro_index(spyro_setting(us, "video.antialiasing_mode"), kSpyroAa, 3,
                           g_video_post_aa >= 0 && g_video_post_aa <= 2 ? g_video_post_aa : 0);
        break;
    case PSX_MENU_SESSION_DITHERING:
        *out = spyro_index(spyro_setting(us, "video.dithering"), kSpyroDither, 3,
                           g_video_dithering == 0 ? 2 : g_video_dithering == 2 ? 1 : 0);
        break;
    default: *out = spyro_index(spyro_setting(us, "video.texture_filtering"), kSpyroTex, 4, 0);
    }
    return 1;
}
/* -1 = not ours; else the session_set result. */
int spyro_look_set(int setting, int value) {
    if (setting == PSX_MENU_SESSION_INTERNAL_RESOLUTION) {
        if (value < 0 || value >= kSpyroIresCount) return 0;
        g_spyro_sess_ires = value;              /* applied live on the main thread */
        return 1;
    }
    if (!spyro_saved_row(setting)) return -1;
    if (psx_netplay_active() || g_overlay_settings_path.empty()) return 0;
    int rc = PSX_MENU_SESSION_AT_RESTART;
    try {
        PSXRecompV4::UserSettings us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
        auto& x = us.extra_player_settings;
        switch (setting) {
        case PSX_MENU_SESSION_PGXP:
            x["video.geometry_correction"] = value ? "true" : "false";
            x["video.perspective_texturing"] = value ? "true" : "false";
            break;
        case PSX_MENU_SESSION_CRT_FILTER:
            if (value < 0 || value > 3) return 0;
            x["video.crt_filter"] = kSpyroCrt[value];
            break;
        case PSX_MENU_SESSION_SCANLINES:
            x["video.scanlines"] = value ? "true" : "false";
            /* Spyro Recomp Trilogy: the menu's choice wins over an earlier F6. */
#ifdef _WIN32
            _putenv_s("PSX_SCANLINES", value ? "1" : "0");
#else
            setenv("PSX_SCANLINES", value ? "1" : "0", 1);
#endif
            break;
        case PSX_MENU_SESSION_SMOOTHING: x["video.antialiasing"] = value ? "true" : "false"; break;
        case PSX_MENU_SESSION_ANTIALIASING:      /* live, and kept */
            if (value < 0 || value > 2) return 0;
            x["video.antialiasing_mode"] = kSpyroAa[value];
            g_ovl_sess_aa = value;
            rc = 1;
            break;
        case PSX_MENU_SESSION_DITHERING:         /* live, and kept */
            if (value < 0 || value > 2) return 0;
            x["video.dithering"] = kSpyroDither[value];
            g_ovl_sess_dither = kSpyroDitherRuntime[value];
            rc = 1;
            break;
        default:
            if (value < 0 || value > 3) return 0;
            x["video.texture_filtering"] = kSpyroTex[value];
        }
        if (!PSXRecompV4::save_user_settings(g_overlay_settings_path, us)) return 0;
    } catch (...) {
        return 0;
    }
    return rc;
}
/* Main thread: a resolution picked in the menu applies now and is saved the
 * way the app saves it (one id, no separate dynamic-resolution key). */
void spyro_ires_service(void) {
    const int ires = g_spyro_sess_ires.exchange(-1);
    if (ires < 0 || ires >= kSpyroIresCount) return;
    PsxHostVideoSettings next;
    psx_video_current(&next);
    int value = PSX_IR_SCALE(1);
    for (int i = 0; i < PSX_IR_PRESET_COUNT; ++i)
        if (!std::strcmp(k_psx_ir_presets[i].id, kSpyroIres[ires])) value = k_psx_ir_presets[i].value;
    next.internal_resolution = value;
    (void)psx_video_apply_live(&next);
    if (g_overlay_settings_path.empty() || psx_netplay_active()) return;
    try {
        PSXRecompV4::UserSettings us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
        us.extra_player_settings["video.internal_resolution"] = kSpyroIres[ires];
        us.extra_player_settings.erase("video.dynamic_resolution");
        (void)PSXRecompV4::save_user_settings(g_overlay_settings_path, us);
    } catch (...) {
    }
}
/* Spyro Recomp Trilogy: the frame-rate display (102) and rewind (103) rows. */
constexpr int kSpyroSessionFps = 102;
constexpr int kSpyroSessionRewind = 103;
std::atomic<int> g_spyro_sess_fps{-1}, g_spyro_sess_rewind{-1};
void spyro_fps_service(void) {
    const int fps = g_spyro_sess_fps.exchange(-1);
    if (fps >= 0 && (fps != 0) != (fps_telemetry_enabled() != 0)) fps_telemetry_toggle();
}
int spyro_rewind_saved(void) {
    const int posted = g_spyro_sess_rewind.load();
    if (posted >= 0) return posted;
    PSXRecompV4::UserSettings us;
    try {
        if (!g_overlay_settings_path.empty()) us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
    } catch (...) {
    }
    const int on = spyro_setting(us, "video.rewind") == "true" ? 1 : 0;
    g_spyro_sess_rewind = on;     /* read settings.toml once per session */
    return on;
}
int spyro_rewind_set(int value) {
    if (psx_netplay_active() || g_overlay_settings_path.empty()) return 0;
    try {
        PSXRecompV4::UserSettings us = PSXRecompV4::load_user_settings(g_overlay_settings_path);
        us.extra_player_settings["video.rewind"] = value ? "true" : "false";
        if (!PSXRecompV4::save_user_settings(g_overlay_settings_path, us)) return 0;
    } catch (...) {
        return 0;
    }
    g_spyro_sess_rewind = value ? 1 : 0;
    return (value != 0) == (g_rewind_enabled != 0) ? 1 : PSX_MENU_SESSION_AT_RESTART;
}
"""
_L15_PROV_ROWS_OLD = """const char *const kIresChoices[] = {"1x (Native)", "2x", "3x", "4x", "5x", "6x", "8x"};
const char *const kAaChoices[] = {"Off", "FXAA", "FXAA (high quality)"};
const char *const kSmoothChoices[] = {"Game default", "Smooth", "Sharp"};
const char *const kTextureChoices[] = {"Game default", "Nearest", "Bilinear", "xBR"};
const char *const kDitherChoices[] = {"Off (true colour)", "Console", "Fine"};
enum { REINSERT, CONTROLLER_PORT, LOOK_FIRST };
const RecompRuntimeUiItem g_session_rows[] = {
    {"media.reinsert", "Disc", "Reinsert current disc", "Open and close the lid with the same disc.",
     RECOMP_RUNTIME_UI_ACTION, 0, 0, 0, nullptr, 0, nullptr},
    {"input.controller_port", "Input", "Controller 1 port",
     "Move controller 1 to console port 2 or back, as if the plug were moved. Some games ask for it.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 1, 1, kPortChoices, 2, nullptr},
    // Look rows: only when the runtime has them (PSX_MENU_HOST_HAS_LOOK_ROWS).
    {"system.restart_game", "System", "Restart game",
     "Reset the console: the game starts again from its boot screen. Unsaved progress is lost.",
     RECOMP_RUNTIME_UI_ACTION, 0, 0, 0, nullptr, 0, nullptr},
    {"graphics.internal_resolution", "Graphics", "Internal resolution",
     "Render the 3D picture at a higher scale. Higher is sharper and uses more GPU.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 6, 1, kIresChoices, 7, nullptr},
    {"graphics.pgxp", "Graphics", "PGXP precision",
     "Steadier 3D: polygons stop wobbling and textures stop warping. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"graphics.widescreen", "Graphics", "Widescreen (16:9)",
     "Shows more of the world at the sides. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"graphics.antialiasing", "Graphics", "Antialiasing",
     "Smooth jagged edges of the finished picture.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, kAaChoices, 3, nullptr},
    {"graphics.crt_filter", "Graphics", "CRT filter",
     "A period TV look (colour and scanlines). Applies with a quick restart.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"display.scanlines", "Display", "Scanlines",
     "Dark gaps between display lines, like a CRT. Uses the CRT filter.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"display.smoothing", "Display", "Smoothing",
     "How the picture is scaled to the window: Smooth blends pixels, Sharp keeps hard edges.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, kSmoothChoices, 3, nullptr},
    {"display.texture_filtering", "Display", "Texture filtering",
     "Nearest is the console's look; Bilinear softens; xBR rounds pixel-art edges.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, kTextureChoices, 4, nullptr},
    {"display.crop_borders", "Display", "Hide black borders",
     "Hides the thin black bars at the top and bottom and fills 4:3, like a CRT did.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"display.dithering", "Display", "Dithering",
     "The console's dither pattern. Off shows true colour; Fine dithers at the internal resolution.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, kDitherChoices, 3, nullptr},
};
"""
_L15_PROV_ROWS_NEW = """/* Spyro Recomp Trilogy (level 15): the same settings, sections, order and
 * choices as the app's game settings (backend/settings.py). */
const char *const kIresChoices[] = {"Original (1×)", "2×", "3× (≈ 720p)", "4× (≈ 1080p)", "6× (≈ 1440p)",
                                    "8×", "9× (≈ 4K)", "Match monitor", "Automatic (dynamic)"};
const char *const kAaChoices[] = {"Off", "FXAA", "FXAA (high quality)"};
const char *const kSmoothChoices[] = {"Sharp (original pixels)", "Smooth"};
const char *const kTextureChoices[] = {"Original (sharp, pixelated)", "Smooth (3D world only)",
                                       "Smooth (everything)", "xBR (upscaled)"};
const char *const kDitherChoices[] = {"Original (like the console)", "Fine", "Off (true colour)"};
const char *const kCrtChoices[] = {"Off (clean picture)", "CRT TV", "Composite cable", "Trinitron"};
enum { REINSERT, CONTROLLER_PORT, LOOK_FIRST };
const RecompRuntimeUiItem g_session_rows[] = {
    {"media.reinsert", "Disc", "Reinsert current disc", "Open and close the lid with the same disc.",
     RECOMP_RUNTIME_UI_ACTION, 0, 0, 0, nullptr, 0, nullptr},
    {"input.controller_port", "Input", "Controller 1 port",
     "Move controller 1 to console port 2 or back, as if the plug were moved. Some games ask for it.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 1, 1, kPortChoices, 2, nullptr},
    // Look rows: only when the runtime has them (PSX_MENU_HOST_HAS_LOOK_ROWS).
    {"system.restart_game", "System", "Restart game",
     "Reset the console: the game starts again from its boot screen. Unsaved progress is lost.",
     RECOMP_RUNTIME_UI_ACTION, 0, 0, 0, nullptr, 0, nullptr},
    {"display.show_fps", "Display", "Show frame rate",
     "Shows the frame rate in the corner. F in the game switches it too.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"graphics.internal_resolution", "Graphics", "Internal resolution",
     "How sharply the 3D world is rendered. Higher is sharper and needs more GPU power.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 8, 1, kIresChoices, 9, nullptr},
    {"graphics.widescreen", "Graphics", "Widescreen (16:9)",
     "Shows more of the world at the sides. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"display.crop_borders", "Graphics", "Hide black borders",
     "Hides the thin black bars at the top and bottom and fills 4:3, like a CRT did.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"display.texture_filtering", "Graphics", "Textures",
     "\\"Smooth (3D world only)\\" smooths the landscape but keeps text and menus sharp. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, kTextureChoices, 4, nullptr},
    {"display.smoothing", "Graphics", "Picture scaling",
     "How the picture is scaled to your screen. Sharp keeps the original hard pixel edges. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 1, 1, kSmoothChoices, 2, nullptr},
    {"graphics.antialiasing", "Graphics", "Antialiasing",
     "Smooths jagged edges.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, kAaChoices, 3, nullptr},
    {"display.dithering", "Graphics", "Dithering",
     "The console's fine dot pattern that smooths colour gradients. Off shows true colour.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, kDitherChoices, 3, nullptr},
    {"graphics.pgxp", "Graphics", "Wobble fix (PGXP, experimental)",
     "Experimental: in the Spyro games it only steadies some polygon edges. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"graphics.crt_filter", "Retro", "Retro screen",
     "Simulates how the game looked on a TV back then. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, kCrtChoices, 4, nullptr},
    {"display.scanlines", "Retro", "Scanlines",
     "Dark lines like on old TVs. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"assist.rewind", "Assists", "Rewind",
     "F8 or Select + R3 shows the last 12 seconds; pick a moment and load it. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
};
"""
_L15_PROV_ROWS_OLD_FRESH = """const char *const kIresChoices[] = {"1x (Native)", "2x", "3x", "4x", "5x", "6x", "8x"};
const char *const kAaChoices[] = {"Off", "FXAA", "FXAA (high quality)"};
const char *const kSmoothChoices[] = {"Game default", "Smooth", "Sharp"};
const char *const kTextureChoices[] = {"Game default", "Nearest", "Bilinear", "xBR"};
const char *const kDitherChoices[] = {"Off (true colour)", "Console", "Fine"};
enum { REINSERT, CONTROLLER_PORT, LOOK_FIRST };
const RecompRuntimeUiItem g_session_rows[] = {
    {"media.reinsert", "Disc", "Reinsert current disc", "Open and close the lid with the same disc.",
     RECOMP_RUNTIME_UI_ACTION, 0, 0, 0, nullptr, 0, nullptr},
    {"input.controller_port", "Input", "Controller 1 port",
     "Move controller 1 to console port 2 or back, as if the plug were moved. Some games ask for it.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 1, 1, kPortChoices, 2, nullptr},
    // Look rows: only when the runtime has them (PSX_MENU_HOST_HAS_LOOK_ROWS).
    {"system.restart_game", "System", "Restart game",
     "Reset the console: the game starts again from its boot screen. Unsaved progress is lost.",
     RECOMP_RUNTIME_UI_ACTION, 0, 0, 0, nullptr, 0, nullptr},
    {"graphics.internal_resolution", "Graphics", "Internal resolution",
     "Render the 3D picture at a higher scale. Higher is sharper and uses more GPU.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 6, 1, kIresChoices, 7, nullptr},
    {"graphics.pgxp", "Graphics", "PGXP precision",
     "Steadier 3D: polygons stop wobbling and textures stop warping. Applies with a quick restart.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"graphics.antialiasing", "Graphics", "Antialiasing",
     "Smooth jagged edges of the finished picture.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, kAaChoices, 3, nullptr},
    {"graphics.crt_filter", "Graphics", "CRT filter",
     "A period TV look (colour and scanlines). Applies with a quick restart.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"display.scanlines", "Display", "Scanlines",
     "Dark gaps between display lines, like a CRT. Uses the CRT filter.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"display.smoothing", "Display", "Smoothing",
     "How the picture is scaled to the window: Smooth blends pixels, Sharp keeps hard edges.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, kSmoothChoices, 3, nullptr},
    {"display.texture_filtering", "Display", "Texture filtering",
     "Nearest is the console's look; Bilinear softens; xBR rounds pixel-art edges.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, kTextureChoices, 4, nullptr},
    {"display.crop_borders", "Display", "Hide black borders",
     "Hides the thin black bars at the top and bottom and fills 4:3, like a CRT did.",
     RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, nullptr, 0, nullptr},
    {"display.dithering", "Display", "Dithering",
     "The console's dither pattern. Off shows true colour; Fine dithers at the internal resolution.",
     RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, kDitherChoices, 3, nullptr},
};
"""
_L15_PROV_LOOK_OLD_FRESH = """    static const struct { const char *key; int setting; } kLook[] = {
        {"system.restart_game", PSX_MENU_SESSION_RESTART_GAME},
        {"graphics.internal_resolution", PSX_MENU_SESSION_INTERNAL_RESOLUTION},
        {"graphics.pgxp", PSX_MENU_SESSION_PGXP},
        {"graphics.antialiasing", PSX_MENU_SESSION_ANTIALIASING},
        {"graphics.crt_filter", PSX_MENU_SESSION_CRT_FILTER},
        {"display.scanlines", PSX_MENU_SESSION_SCANLINES},
        {"display.smoothing", PSX_MENU_SESSION_SMOOTHING},
        {"display.texture_filtering", PSX_MENU_SESSION_TEXTURE_FILTERING},
        {"display.crop_borders", 101},  /* answered by the game (Spyro Recomp Trilogy) */
        {"display.dithering", PSX_MENU_SESSION_DITHERING},
    };
"""
_L15_PROV_LOOK_OLD = """    static const struct { const char *key; int setting; } kLook[] = {
        {"system.restart_game", PSX_MENU_SESSION_RESTART_GAME},
        {"graphics.internal_resolution", PSX_MENU_SESSION_INTERNAL_RESOLUTION},
        {"graphics.pgxp", PSX_MENU_SESSION_PGXP},
        {"graphics.widescreen", 100},  /* answered by the game (Spyro Recomp Trilogy) */
        {"graphics.antialiasing", PSX_MENU_SESSION_ANTIALIASING},
        {"graphics.crt_filter", PSX_MENU_SESSION_CRT_FILTER},
        {"display.scanlines", PSX_MENU_SESSION_SCANLINES},
        {"display.smoothing", PSX_MENU_SESSION_SMOOTHING},
        {"display.texture_filtering", PSX_MENU_SESSION_TEXTURE_FILTERING},
        {"display.crop_borders", 101},  /* answered by the game (Spyro Recomp Trilogy) */
        {"display.dithering", PSX_MENU_SESSION_DITHERING},
    };
"""
_L15_PROV_LOOK_NEW = """    static const struct { const char *key; int setting; } kLook[] = {
        {"system.restart_game", PSX_MENU_SESSION_RESTART_GAME},
        {"display.show_fps", 102},     /* Spyro Recomp Trilogy: frame-rate display */
        {"graphics.internal_resolution", PSX_MENU_SESSION_INTERNAL_RESOLUTION},
        {"graphics.pgxp", PSX_MENU_SESSION_PGXP},
        {"graphics.widescreen", 100},  /* answered by the game (Spyro Recomp Trilogy) */
        {"graphics.antialiasing", PSX_MENU_SESSION_ANTIALIASING},
        {"graphics.crt_filter", PSX_MENU_SESSION_CRT_FILTER},
        {"display.scanlines", PSX_MENU_SESSION_SCANLINES},
        {"display.smoothing", PSX_MENU_SESSION_SMOOTHING},
        {"display.texture_filtering", PSX_MENU_SESSION_TEXTURE_FILTERING},
        {"display.crop_borders", 101},  /* answered by the game (Spyro Recomp Trilogy) */
        {"display.dithering", PSX_MENU_SESSION_DITHERING},
        {"assist.rewind", 103},        /* Spyro Recomp Trilogy: rewind */
    };
"""
PATCHES += [
    (_MAIN, _L15_LOOK_OLD, _L15_LOOK_NEW),
    (_MAIN, """    {
        const int ires = g_spyro_sess_ires.exchange(-1);
        if (ires >= 0 && ires < 7) {
            PsxHostVideoSettings next;
            psx_video_current(&next);
            next.internal_resolution = PSX_IR_SCALE(kSpyroIresScale[ires]);
            (void)psx_video_apply_live(&next);   /* applies now and saves settings.toml */
        }
    }
""",
     """    spyro_ires_service();
    spyro_fps_service();
"""),
    (_MAIN, """    case PSX_MENU_SESSION_DITHERING: return 1;
    }
    return 0;
}
int mh_session_get(int setting, int* out) {
    if (!out) return 0;
""",
     """    case PSX_MENU_SESSION_DITHERING: return 1;
    case kSpyroSessionFps: return 1;
    case kSpyroSessionRewind: return !psx_netplay_active();
    }
    return 0;
}
int mh_session_get(int setting, int* out) {
    if (!out) return 0;
    if (setting == kSpyroSessionFps) {
        const int posted = g_spyro_sess_fps.load();
        *out = posted >= 0 ? posted : (fps_telemetry_enabled() ? 1 : 0);
        return 1;
    }
    if (setting == kSpyroSessionRewind) { *out = spyro_rewind_saved(); return 1; }
"""),
    (_MAIN, """int mh_session_set(int setting, int value) {
    if (!mh_session_enabled(setting)) return 0;
""",
     """int mh_session_set(int setting, int value) {
    if (!mh_session_enabled(setting)) return 0;
    if (setting == kSpyroSessionFps) { g_spyro_sess_fps = value ? 1 : 0; return 1; }
    if (setting == kSpyroSessionRewind) return spyro_rewind_set(value);
"""),
    (_MAIN, """    if (volume >= 0) host_volume_set(volume);
""",
     """    if (volume >= 0) {
        host_volume_set(volume);
        spyro_keep_volume(volume);   /* Spyro Recomp Trilogy: kept like the app setting */
    }
"""),
    # Two starting points: as downloaded, or with the widescreen row an earlier
    # test build of the widescreen work added.
    (_PSXPROV, (_L15_PROV_ROWS_OLD_FRESH, _L15_PROV_ROWS_OLD), _L15_PROV_ROWS_NEW),
    (_PSXPROV, (_L15_PROV_LOOK_OLD_FRESH, _L15_PROV_LOOK_OLD), _L15_PROV_LOOK_NEW),
    (_PSXPROV, 'const char* const kVsync[] = {"Off", "On", "Adaptive", "VRR"};\nconst int kVsyncValues[] = {0, 1, -1, 2};',
     'const char* const kVsync[] = {"On", "Adaptive", "Off (lowest latency)", "VRR"};  /* the app\'s order */\n'
     'const int kVsyncValues[] = {1, -1, 0, 2};'),
    (_PSXPROV, '    {"graphics.vsync", "Graphics", "VSync", "Driver synchronization and variable-refresh presentation.",',
     '    {"graphics.vsync", "Display", "VSync", "Prevents tearing. \\"Off\\" responds slightly faster but may tear.",'),
    (_PSXPROV, '    for (size_t i = 0; i < base; ++i) g_items[n++] = g_extra[i];',
     '    for (size_t i = VSYNC; i < base; ++i) g_items[n++] = g_extra[i];  /* no renderer/thread rows */'),
    (_PSXPROV, '        for (size_t i = LOOK_FIRST; i < kSessionRowCount; ++i) g_items[n++] = g_session_rows[i];',
     '''        for (size_t i = LOOK_FIRST; i < kSessionRowCount; ++i) {
            /* rows the game answers (100+) only where the game offers them */
            const int s = session_of(&g_session_rows[i]);
            if (s >= 100 && host->session_enabled && !host->session_enabled(s)) continue;
            g_items[n++] = g_session_rows[i];
        }'''),
]

# Level 16: the resolution choices without "≈" (the menu font has no such
# glyph; the app drops it too).
PATCHES += [
    (_PSXPROV, '''const char *const kIresChoices[] = {"Original (1×)", "2×", "3× (≈ 720p)", "4× (≈ 1080p)", "6× (≈ 1440p)",
                                    "8×", "9× (≈ 4K)", "Match monitor", "Automatic (dynamic)"};''',
     '''const char *const kIresChoices[] = {"Original (1×)", "2×", "3× (720p)", "4× (1080p)", "6× (1440p)",
                                    "8×", "9× (4K)", "Match monitor", "Automatic (dynamic)"};'''),
]


# Level 17: loading a save state waits for a second press (issue #11). Loading
# replaces the current progress at once, and on the keyboard Enter loads while
# Shift+Enter saves, so a slip cost players their progress. The first Load on a
# used slot arms it (the painter shows "Press again to load"); the second, at
# least 150 ms later, loads. Moving to another slot or closing disarms it.
PATCHES += [
    (_SSM_H, 'void psx_savestate_menu_set_painter(PsxSavestateMenuPainter painter);',
     '''void psx_savestate_menu_set_painter(PsxSavestateMenuPainter painter);
/* Spyro Recomp Trilogy: the slot whose Load waits for a second press (-1: none). */
void psx_savestate_menu_set_confirm_load(int slot);
int  psx_savestate_menu_confirm_load(void);'''),
    (_SSM_C, '''void psx_savestate_menu_set_painter(PsxSavestateMenuPainter painter)
{
    s_painter = painter;
    s_dirty = 1;
}''',
     '''void psx_savestate_menu_set_painter(PsxSavestateMenuPainter painter)
{
    s_painter = painter;
    s_dirty = 1;
}

static int s_confirm_load = -1;

void psx_savestate_menu_set_confirm_load(int slot)
{
    if (s_confirm_load != slot)
        s_dirty = 1;
    s_confirm_load = slot;
}

int psx_savestate_menu_confirm_load(void)
{
    return s_confirm_load;
}'''),
    (_MAIN, '''    psx_savestate_menu_set_unavailable(unavailable);
    psx_savestate_menu_set_state(savestate_menu_open, savestate_menu_slot);
}''',
     '''    psx_savestate_menu_set_unavailable(unavailable);
    if (!savestate_menu_open || savestate_menu_slot != psx_savestate_menu_confirm_load())
        psx_savestate_menu_set_confirm_load(-1);  /* another slot or closed: disarm */
    psx_savestate_menu_set_state(savestate_menu_open, savestate_menu_slot);
}'''),
    (_MAIN, '''static void savestate_menu_submit(int save) {
    if (savestate_submit_slot(savestate_menu_slot, save) && savestate_menu_open) {''',
     '''static void savestate_menu_submit(int save) {
    /* Spyro Recomp Trilogy: loading replaces the current progress, so the
     * first press on a used slot only arms it and a second press loads. The
     * 150 ms keep one keypress read twice (event and keyboard-as-pad) from
     * arming and confirming at once. */
    static uint32_t armed_at;
    int unavailable = 0;
    psx_savestate_menu_get_state(nullptr, nullptr, &unavailable);
    if (!save && !unavailable && savestate_slot_exists(savestate_menu_slot)) {
        const uint32_t now = (uint32_t)SDL_GetTicks();
        if (psx_savestate_menu_confirm_load() != savestate_menu_slot) {
            psx_savestate_menu_set_confirm_load(savestate_menu_slot);
            armed_at = now;
            return;
        }
        if (now - armed_at < 150)
            return;
    }
    psx_savestate_menu_set_confirm_load(-1);
    if (savestate_submit_slot(savestate_menu_slot, save) && savestate_menu_open) {'''),
]


# Level 18: the game may silence the runtime's top-left toasts (Spyro 2 shows
# setting changes in its own menu instead of a note per change).
PATCHES += [
    ("psxrecomp/runtime/src/host_osd.c", """void host_osd_push(const char *msg, int duration_ms) {
#if !HOST_OSD_VISUAL""", """/* Set by the game (Spyro Recomp Trilogy) to drop top-left toasts. */
int g_host_osd_toasts_muted = 0;

void host_osd_push(const char *msg, int duration_ms) {
    if (g_host_osd_toasts_muted) return;
#if !HOST_OSD_VISUAL"""),
]

# Level 19: the frame-rate display shows just the number (frames presented per
# second), not "Game 60 FPS  1.00x".
PATCHES += [
    ("psxrecomp/runtime/src/main.cpp", """                if (display_fps > 0.0) {
                    snprintf(osd, sizeof(osd),
                             "Game %.0f FPS  %.2fx | Display %.0f FPS",
                             fps, speed, display_fps);
                } else {
                    snprintf(osd, sizeof(osd), "Game %.0f FPS  %.2fx",
                             fps, speed);
                }""", """                snprintf(osd, sizeof(osd), "%.0f", display_fps > 0.0 ? display_fps : fps);"""),
]

# Level 20: no key toggles the frame-rate display (F did); only the Show FPS
# setting does. A [KeyMap] DisplayPerf line in config.ini still binds one.
PATCHES += [
    ("psxrecomp/runtime/src/host_keymap.c", """    if (want_default(HOST_KEYMAP_DISPLAY_PERF))
        add_bind(HOST_KEYMAP_DISPLAY_PERF, (int)SDLK_f, (int)SDL_SCANCODE_F, 0);
""", """    /* Spyro Recomp Trilogy: DisplayPerf has no default key (Show FPS setting). */
"""),
]

def apply(root: Path) -> None:
    """Apply all patches under the framework root (idempotent).

    A patch counts as applied when its new text is present, or when a later
    patch rewrote part of it (its old text lies inside this patch's new text)
    or replaced it as a whole (this patch's new text lies inside its old
    text), and that later patch is applied.
    """
    marker = root / f".{PATCH_LEVEL}"
    if marker.exists():
        return
    by_file: dict[str, list[tuple[tuple[str, ...], str]]] = {}
    for rel, old, new in PATCHES:
        # old may list alternatives: the first one that fits is replaced.
        by_file.setdefault(rel, []).append((old if isinstance(old, tuple) else (old,), new))
    for rel, edits in by_file.items():
        path = root / rel
        text = path.read_text(encoding="utf-8")

        def applied(i: int) -> bool:
            if edits[i][1] in text:
                return True
            # A later patch rewrote part of it, or replaced it as a whole.
            return any(any(o in edits[i][1] or edits[i][1] in o for o in edits[j][0]) and applied(j)
                       for j in range(i + 1, len(edits)))

        for i, (olds, new) in enumerate(edits):
            if applied(i):
                continue
            fits = [o for o in olds if text.count(o) == 1]
            if not fits:
                raise RuntimeError(f"Framework patch does not fit {rel}: {olds[0][:60]!r}")
            text = text.replace(fits[0], new)
        path.write_text(text, encoding="utf-8", newline="\n")
    marker.write_text(PATCH_LEVEL)
