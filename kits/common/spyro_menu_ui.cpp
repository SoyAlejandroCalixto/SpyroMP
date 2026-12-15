/* spyro_menu_ui.cpp -- the in-game menu, drawn in Spyro Recomp Trilogy's style.
 *
 * recomp-ui keeps the menu's model (sections, rows, values, navigation,
 * saving); this file only draws it, with Dear ImGui, to match the Spyro
 * Trilogy app: twilight panel, the game's gem, Fredoka headings, Atkinson
 * Hyperlegible text, toggles and sliders, controller or keyboard hints.
 *
 * Needs the Spyro framework patch (level 4) that adds
 * recomp_runtime_ui_custom_render / _fonts_hook / _last_input_pad.
 * SPYRO_GAME (1, 2 or 3) is set by the game's CMakeLists.txt.
 */
#if defined(RECOMP_LAUNCHER) && defined(__has_include)
#if __has_include("recomp_runtime_ui_internal.h") && __has_include("imgui.h") && \
    __has_include("imgui_impl_opengl3.h")
#define SPYRO_HAS_UI 1
#endif
#endif

#if defined(SPYRO_HAS_UI)
#include "recomp_runtime_ui_internal.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <cfloat>
#include <initializer_list>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifndef SPYRO_GAME
#define SPYRO_GAME 1
#endif

extern "C" {
extern void (*recomp_runtime_ui_custom_render)(RecompRuntimeUi *);
extern void (*recomp_runtime_ui_fonts_hook)(int, int);
extern int recomp_runtime_ui_last_input_pad;
extern const char *(*recomp_runtime_ui_translate)(const char *);
}

/* Pages the game draws rows for itself (spyro2-ntsc: spyro_controls.cpp,
 * spyro_mp_page.cpp), each shown as one more section of the pixel-font menu.
 * A page registers with spyro_menu_add_page() from a static constructor; its
 * event handler gets menu input first (main thread) and returns 1 when it
 * took the event. */
struct PsxMenuHost;
struct SpyroMenuExtraPage {
    const char *section;                      /* section name in the list */
    int (*row_count)(void);
    /* label and value of row i; returns 1 when the row is selected */
    int (*row)(int i, char *label, size_t label_cap, char *value, size_t value_cap);
    const char *(*note)(void);                /* description line, or NULL */
};
typedef int (*SpyroMenuPageEvent)(const void *sdl_event, const PsxMenuHost *host);
extern "C" int (*spyro_menu_event_hook)(const void *sdl_event, const PsxMenuHost *host);

extern "C" void spyro_menu_request_open(void);   /* spyro_menu.cpp */
extern "C" void spyro_menu_request_close(void);
extern "C" RecompRuntimeUi *spyro_menu_model;

namespace {
constexpr int kMaxPages = 4;
const SpyroMenuExtraPage *g_pages[kMaxPages];
SpyroMenuPageEvent g_page_events[kMaxPages];
bool g_page_direct[kMaxPages];   /* opened on its own, not listed in Settings */
int g_page_count;
/* The direct page the menu was opened on (spyro_menu_open_page), or NULL for
 * the Settings list. Set and cleared on the main thread. */
const SpyroMenuExtraPage *g_direct_open;

int page_dispatch(const void *ev, const PsxMenuHost *host) {
    for (int i = 0; i < g_page_count; ++i)
        if (g_page_events[i] && g_page_events[i](ev, host)) return 1;
    return 0;
}
}  // namespace

extern "C" void spyro_menu_add_page(const SpyroMenuExtraPage *page, SpyroMenuPageEvent event) {
    if (g_page_count >= kMaxPages) return;
    g_pages[g_page_count] = page;
    g_page_events[g_page_count] = event;
    ++g_page_count;
    spyro_menu_event_hook = page_dispatch;
}

/* A page that is not in the Settings list: it opens on its own (from the
 * title screen) with spyro_menu_open_page, and leaving it closes the menu. */
extern "C" void spyro_menu_add_direct_page(const SpyroMenuExtraPage *page, SpyroMenuPageEvent event) {
    if (g_page_count >= kMaxPages) return;
    g_page_direct[g_page_count] = true;
    spyro_menu_add_page(page, event);
}

/* Open the menu on the direct page named section, or on the Settings list
 * when section is NULL. Main thread. */
extern "C" void spyro_menu_closed(void);
extern "C" void (*spyro_menu_closed_hook)(void);   /* spyro_menu.cpp */
extern "C" void spyro_menu_open_page(const char *section) {
    spyro_menu_closed_hook = spyro_menu_closed;
    g_direct_open = nullptr;
    for (int i = 0; section && i < g_page_count; ++i)
        if (g_page_direct[i] && std::strcmp(g_pages[i]->section, section) == 0) g_direct_open = g_pages[i];
    spyro_menu_request_open();
}

/* Leave a direct page: the menu closes. Main thread. */
extern "C" void spyro_menu_close_page(void) {
    g_direct_open = nullptr;
    spyro_menu_request_close();
}

/* spyro_menu.cpp: the menu was closed (any way). */
extern "C" void spyro_menu_closed(void) { g_direct_open = nullptr; }

/* Whether page is the one on screen: its direct page, or its section. */
extern "C" int spyro_menu_page_is_open(const SpyroMenuExtraPage *page) {
    RecompRuntimeUi *ui = spyro_menu_model;
    if (!ui || !ui->open) return 0;
    if (g_direct_open) return g_direct_open == page;
    return ui->in_section && ui->section_index < ui->section_count &&
           std::strcmp(ui->sections[ui->section_index], page->section) == 0;
}
/* The menu model, for the extra page's input (set while the menu draws). */
extern "C" RecompRuntimeUi *spyro_menu_model;
extern "C" RecompRuntimeUi *spyro_menu_model = nullptr;

namespace {

/* ------------------------------------------------------------------ look */
ImU32 rgb(unsigned hex, float a = 1.0f) {
    return IM_COL32((hex >> 16) & 255, (hex >> 8) & 255, hex & 255,
                    (int)std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
}
ImU32 white(float a) { return IM_COL32(255, 255, 255, (int)std::lround(a * 255.0f)); }

/* The nearest point to q inside the rectangle a..b with corners rounded by r. */
ImVec2 inside_rounded(ImVec2 q, ImVec2 a, ImVec2 b, float r) {
    float x = std::clamp(q.x, a.x, b.x), y = std::clamp(q.y, a.y, b.y);
    const float cx = std::clamp(x, a.x + r, b.x - r), cy = std::clamp(y, a.y + r, b.y - r);
    const float dx = x - cx, dy = y - cy, d = std::sqrt(dx * dx + dy * dy);
    if (d > r) { x = cx + dx * r / d; y = cy + dy * r / d; }
    return ImVec2(x, y);
}

constexpr unsigned kDusk = 0x24174A, kText = 0xF4EFFF, kMist = 0xB9AEE0,
                   kInk = 0x1A0F33, kEmber = 0xFF8A4C, kDanger = 0xFF6B7A,
                   kEmerald = 0x33C9A0, kPadA = 0x6BE38A, kPadB = 0xFF7F8F,
                   kCross = 0x8FB2FF, kGold = 0xF5B82E;

struct World { const char *title; unsigned g1, g2, g3; };
#if SPYRO_GAME == 2
constexpr World kWorld = {"Spyro 2: Gateway to Glimmer", 0xB8FFE8, 0x33C9A0, 0x137A68};
#elif SPYRO_GAME == 3
constexpr World kWorld = {"Spyro: Year of the Dragon", 0xEADCFF, 0xB086FF, 0x5D38B0};
#else
constexpr World kWorld = {"Spyro the Dragon", 0xFFE3A3, 0xF5B82E, 0xC26A14};
#endif

const char *TR(const char *s) {
    return (s && recomp_runtime_ui_translate) ? recomp_runtime_ui_translate(s) : (s ? s : "");
}

/* ----------------------------------------------------------------- fonts */
std::string g_font_dir;  // ".../assets/spyro"
struct Fonts {
    ImFont *body = nullptr, *bold = nullptr, *small = nullptr;
    ImFont *title = nullptr, *head = nullptr, *key = nullptr;
    float scale = 0.0f;       // layout scale
    float scale_key = 0.0f;   // what the fonts were built for (layout or pixel scale)
} F;

bool file_exists(const std::string &p) {
    if (FILE *f = std::fopen(p.c_str(), "rb")) { std::fclose(f); return true; }
    return false;
}

/* A game may ship SpyroMenu-Pixel.ttf (Spyro 2: its own menu font, a pixel
 * font). Every text then uses it on the game's pixel grid: glyphs are
 * rasterized at the font's native size (one font pixel per atlas texel),
 * trimmed to their ink, and scaled up so one font pixel covers one game
 * pixel (of a 240-line picture fitted 4:3 in the window), sampled nearest. */
constexpr float kPixelNative = 31.0f;    // ImGui size whose raster is the font's own grid
constexpr float kPixelSpacing = -3.0f;   // the font sets letters wider apart than the game
constexpr float kPixelFallbackPx = 13.0f;  // regular menu font, capitals about as tall
bool g_pixel = false;                    // fonts are the pixel font
bool g_pixel_tex_set = false;            // its atlas texture is filtered nearest

/* Cuts the empty band above the capitals (the font's line box is much taller
 * than its letters), then scales every metric by k. */
void pixel_font_fit(ImFont *f, float k) {
    const ImFontGlyph *cap = f->FindGlyphNoFallback((ImWchar)'H');
    const ImFontGlyph *low = f->FindGlyphNoFallback((ImWchar)'p');
    if (!cap || !low) return;
    const float top = std::floor(cap->Y0) - 1.0f, bottom = std::ceil(low->Y1) + 1.0f;
    for (ImFontGlyph &g : f->Glyphs) {
        g.X0 *= k; g.X1 *= k; g.AdvanceX *= k;
        g.Y0 = (g.Y0 - top) * k; g.Y1 = (g.Y1 - top) * k;
    }
    for (float &a : f->IndexAdvanceX) a *= k;
    f->FallbackAdvanceX *= k;
    f->Ascent = (f->Ascent - top) * k;
    f->FontSize = (bottom - top) * k;
    f->Descent = f->Ascent - f->FontSize;
}

/* Characters the pixel font lacks (a fallback would show "?"), drawn here in
 * its style: 2-pixel strokes, capitals 8 pixels tall, a slight slant. `top`
 * counts rows above the baseline; `adv` is the advance (already as tight as
 * the font's own letters with kPixelSpacing). The rarer ones come from the
 * regular menu font, merged in. */
struct DrawnGlyph { ImWchar c; int top, adv; const char *rows[11]; };
const DrawnGlyph kDrawn[] = {
    {',', 2, 4, {".##", ".##", "##."}},
    {';', 6, 4, {"..##", "..##", "....", "..##", "..##", ".##."}},
    {'(', 9, 5, {"...##", "..##.", ".##..", ".##..", "##...", "##...", "##...", "##...", ".##..", "..##."}},
    {')', 9, 5, {".##..", "..##.", "...##", "...##", "...##", "...##", "..##.", "..##.", ".##..", "##..."}},
    {'[', 9, 5, {"..####", "..##..", ".##...", ".##...", ".##...", ".##...", "##....", "##....", "##....", "####.."}},
    {']', 9, 5, {"..####", "....##", "...##.", "...##.", "...##.", "...##.", "..##..", "..##..", "..##..", "####.."}},
    {'|', 9, 3, {".##", ".##", ".##", ".##", ".##", "##.", "##.", "##.", "##.", "##.", "##."}},
    {'_', -1, 7, {"#######", "#######"}},
    {'#', 7, 8, {"..##.##", ".##.##.", "#######", ".##.##.", "#######", ".##.##.", "##.##.."}},
    {'&', 8, 8, {".####..", "##..##.", "##.##..", ".###...", "##.##.#", "##..##.", "##..###", ".####.#"}},
    {0x2018, 8, 3, {"##.", "###", ".##"}},          // ‘
    {0x2019, 8, 3, {".##", "###", "##."}},          // ’
    {0x201C, 8, 6, {"##.##.", "######", ".##.##"}}, // “
    {0x201D, 8, 6, {".##.##", "######", "##.##."}}, // ”
    {0x2039, 6, 4, {"..##", ".##.", "##..", ".##.", "..##"}},              // ‹
    {0x203A, 6, 4, {"##..", ".##.", "..##", ".##.", "##.."}},              // ›
    {0x00AB, 6, 7, {"..##.##", ".##.##.", "##.##..", ".##.##.", "..##.##"}},  // «
    {0x00BB, 6, 7, {"##.##..", ".##.##.", "..##.##", ".##.##.", "##.##.."}},  // »
    {0x00B0, 8, 4, {"###", "#.#", "###"}},          // °
    {0x2013, 5, 7, {".######", "######."}},         // –
    {0x2014, 5, 11, {".##########", "##########."}},  // —
    {'X', 8, 9, {".##....##", ".##...##.", "..##.##..", "...###...", "..###....", ".##.##...", "##...##..", "##....##."}},
};

/* Letters with accents the pixel font leaves blank (or lacks): its own base
 * letter with the accent drawn above (cedilla: below). */
enum Accent { GRAVE, ACUTE, CIRC, DIAER, TILDE, RING, CEDIL };
const char *const kAccentRows[][3] = {
    {"##..", ".##.", nullptr},   // grave
    {"..##", ".##.", nullptr},   // acute
    {".##.", "##.##", nullptr},  // circumflex
    {"##.##", nullptr, nullptr}, // diaeresis
    {".##.#", "#.##.", nullptr}, // tilde
    {".##.", "#..#", ".##."},    // ring
    {".##", "##.", nullptr},     // cedilla (below)
};
struct ComposedGlyph { ImWchar c, base; Accent accent; };
const ComposedGlyph kComposed[] = {
    {0xC0, 'A', GRAVE}, {0xC2, 'A', CIRC}, {0xC3, 'A', TILDE}, {0xC5, 'A', RING}, {0xC7, 'C', CEDIL},
    {0xC8, 'E', GRAVE}, {0xC9, 'E', ACUTE}, {0xCA, 'E', CIRC}, {0xCB, 'E', DIAER},
    {0xCC, 'I', GRAVE}, {0xCD, 'I', ACUTE}, {0xCE, 'I', CIRC}, {0xCF, 'I', DIAER}, {0xD1, 'N', TILDE},
    {0xD2, 'O', GRAVE}, {0xD3, 'O', ACUTE}, {0xD4, 'O', CIRC}, {0xD5, 'O', TILDE},
    {0xD9, 'U', GRAVE}, {0xDA, 'U', ACUTE}, {0xDB, 'U', CIRC}, {0xDD, 'Y', ACUTE},
    {0xE3, 'a', TILDE}, {0xE5, 'a', RING}, {0xE7, 'c', CEDIL}, {0xEB, 'e', DIAER},
    {0xEC, 'i', GRAVE}, {0xEE, 'i', CIRC}, {0xEF, 'i', DIAER}, {0xF5, 'o', TILDE},
    {0xFB, 'u', CIRC}, {0xFD, 'y', ACUTE}, {0xFF, 'y', DIAER},
};
constexpr int kComposedW = 16, kComposedH = 20;  // atlas room; the glyph uses less

/* Codepoints for the merged fallback: the menu's ranges minus the drawn ones
 * (whatever the pixel font has itself is kept: merging never overwrites). */
const ImWchar *pixel_fallback_ranges() {
    static ImVector<ImWchar> out;
    if (!out.empty()) return out.Data;
    static const ImWchar spans[][2] = {{0x0020, 0x00FF}, {0x2010, 0x203A}, {0x2190, 0x21FF}, {0x25A0, 0x25FF}};
    for (const auto &sp : spans)
        for (unsigned c = sp[0]; c <= sp[1]; ++c) {
            bool drawn = false;
            for (const DrawnGlyph &g : kDrawn) drawn = drawn || g.c == c;
            for (const ComposedGlyph &g : kComposed) drawn = drawn || g.c == c;
            if (drawn) continue;
            out.push_back((ImWchar)c);
            out.push_back((ImWchar)c);
        }
    out.push_back(0);
    return out.Data;
}

/* A composed letter: the base glyph's pixels copied from the atlas (the dot
 * of i left out), the accent above it with one empty row between. */
void paint_composed(const ImFontAtlasCustomRect *r, const ComposedGlyph &cg, unsigned char *px, int tw, int th) {
    ImFont *font = r->Font;
    const ImFontGlyph *base = font->FindGlyphNoFallback(cg.base);
    ImFontGlyph *g = const_cast<ImFontGlyph *>(font->FindGlyphNoFallback(cg.c));
    if (!base || !g || g == base) return;
    auto at = [&](int x, int y) { return px + ((size_t)y * tw + x) * 4; };
    for (int y = 0; y < r->Height; ++y)
        for (int x = 0; x < r->Width; ++x) { unsigned char *q = at(r->X + x, r->Y + y); q[0] = q[1] = q[2] = 255; q[3] = 0; }
    const int bx = (int)std::lround(base->U0 * tw), by = (int)std::lround(base->V0 * th);
    const int bw = (int)std::lround((base->U1 - base->U0) * tw), bh = (int)std::lround((base->V1 - base->V0) * th);
    int skip = 0;  // the dot of i: rows down to the first empty row
    if (cg.base == 'i') {
        for (int y = 0; y < bh; ++y) {
            bool empty = true;
            for (int x = 0; x < bw; ++x) empty = empty && at(bx + x, by + y)[3] < 128;
            if (empty) { skip = y + 1; break; }
        }
    }
    const char *const *acc = kAccentRows[cg.accent];
    int arows = 0, aw = 0;
    while (arows < 3 && acc[arows]) aw = std::max(aw, (int)std::strlen(acc[arows++]));
    const bool below = cg.accent == CEDIL;
    const int top_pad = below ? 0 : arows + 1;
    const int h = top_pad + (bh - skip) + (below ? arows : 0);
    const int w = std::max(bw, aw);
    if (w > r->Width || h > r->Height) return;
    for (int y = skip; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            unsigned char *q = at(r->X + x, r->Y + top_pad + y - skip);
            q[3] = at(bx + x, by + y)[3];
        }
    const int ax = (bw - aw) / 2 + (below ? 0 : 1);  // the font leans right at the top
    const int ay = below ? top_pad + (bh - skip) : 0;
    for (int y = 0; y < arows; ++y)
        for (int x = 0; x < (int)std::strlen(acc[y]); ++x)
            if (acc[y][x] == '#' && ax + x >= 0 && ax + x < r->Width) at(r->X + ax + x, r->Y + ay + y)[3] = 255;
    g->X0 = base->X0;
    g->X1 = base->X0 + (float)w;
    g->Y0 = base->Y0 + (float)skip - (float)top_pad;
    g->Y1 = g->Y0 + (float)h;
    g->U0 = (float)r->X / (float)tw;
    g->V0 = (float)r->Y / (float)th;
    g->U1 = (float)(r->X + w) / (float)tw;
    g->V1 = (float)(r->Y + h) / (float)th;
    g->AdvanceX = base->AdvanceX;
    if ((int)cg.c < font->IndexAdvanceX.Size) font->IndexAdvanceX[(int)cg.c] = base->AdvanceX;
    g->Visible = 1;
}

/* After the atlas is built: paint the drawn glyphs into their rectangles and
 * put them on the font's baseline (the bottom of 'H'). */
void pixel_paint_drawn(ImFontAtlas *atlas, const ImVector<int> &rects) {
    unsigned char *px = nullptr;
    int tw = 0, th = 0;
    atlas->GetTexDataAsRGBA32(&px, &tw, &th);
    if (!px) return;
    for (int id : rects) {
        const ImFontAtlasCustomRect *r = atlas->GetCustomRectByIndex(id);
        if (!r || !r->IsPacked() || !r->Font) continue;
        const ComposedGlyph *cg = nullptr;
        for (const ComposedGlyph &g : kComposed) if (g.c == r->GlyphID) cg = &g;
        if (cg) { paint_composed(r, *cg, px, tw, th); continue; }
        const DrawnGlyph *d = nullptr;
        for (const DrawnGlyph &g : kDrawn) if (g.c == r->GlyphID) d = &g;
        if (!d) continue;
        for (int y = 0; y < r->Height; ++y)
            for (int x = 0; x < r->Width; ++x) {
                unsigned char *q = px + ((size_t)(r->Y + y) * tw + (r->X + x)) * 4;
                const char *row = d->rows[y];
                const unsigned char a = row && x < (int)std::strlen(row) && row[x] == '#' ? 255 : 0;
                q[0] = q[1] = q[2] = 255;
                q[3] = a;
            }
        const ImFontGlyph *cap = r->Font->FindGlyphNoFallback((ImWchar)'H');
        ImFontGlyph *g = const_cast<ImFontGlyph *>(r->Font->FindGlyphNoFallback(r->GlyphID));
        if (cap && g) {
            /* the whole glyph from the rectangle: the lookup may hold the
             * font's own blank glyph for this character */
            g->X0 = 0.0f;
            g->X1 = (float)r->Width;
            g->Y0 = cap->Y1 - (float)d->top;
            g->Y1 = g->Y0 + (float)r->Height;
            g->U0 = (float)r->X / (float)tw;
            g->V0 = (float)r->Y / (float)th;
            g->U1 = (float)(r->X + r->Width) / (float)tw;
            g->V1 = (float)(r->Y + r->Height) / (float)th;
            g->AdvanceX = (float)d->adv;
            if ((int)d->c < r->Font->IndexAdvanceX.Size) r->Font->IndexAdvanceX[(int)d->c] = (float)d->adv;
            g->Visible = 1;
        }
    }
}

void fonts_hook(int w, int h) {
    const float s = std::clamp(std::min(w, h) / 720.0f, 1.0f, 3.0f);
    const std::string pixel = g_font_dir + "/SpyroMenu-Pixel.ttf";
    const bool use_pixel = file_exists(pixel);
    /* one game pixel, in window pixels */
    const float game_px = std::min((float)h, (float)w * 0.75f) / 240.0f;
    /* menu text on a half-pixel grid (like the PS1's 480-line modes): at the
     * game's own pixel the font is too big for a settings list; the title
     * font keeps the game's pixel */
    const float unit = game_px * 0.5f;
    const float key = use_pixel ? unit : s;
    if (F.body && std::fabs(key - F.scale_key) < 0.01f) return;
    ImGuiIO &io = ImGui::GetIO();
    if (F.body && io.BackendRendererUserData) ImGui_ImplOpenGL3_DestroyFontsTexture();
    io.Fonts->Clear();
    g_pixel = use_pixel;
    g_pixel_tex_set = false;
    /* Latin-1, punctuation (German quotes, ‹ ›), arrows, geometric shapes */
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2010, 0x203A, 0x2190, 0x21FF,
                                     0x25A0, 0x25FF, 0};
    ImVector<int> drawn_rects;
    auto add = [&](const char *file, float px) -> ImFont * {
        const std::string p = use_pixel ? pixel : g_font_dir + "/" + file;
        ImFontConfig cfg;
        cfg.OversampleH = use_pixel ? 1 : 2;
        cfg.OversampleV = 1;
        cfg.PixelSnapH = use_pixel;
        cfg.GlyphExtraAdvanceX = use_pixel ? kPixelSpacing : 0.0f;
        const float size = use_pixel ? kPixelNative : std::round(px * s);
        ImFont *f = file_exists(p) ? io.Fonts->AddFontFromFileTTF(p.c_str(), size, &cfg, ranges)
                                   : nullptr;
        if (f && use_pixel) {
            const std::string fb = g_font_dir + "/SpyroMenu-Regular.ttf";
            if (file_exists(fb)) {
                ImFontConfig m;
                m.MergeMode = true;
                m.OversampleH = m.OversampleV = 1;
                m.PixelSnapH = true;
                io.Fonts->AddFontFromFileTTF(fb.c_str(), kPixelFallbackPx, &m, pixel_fallback_ranges());
            }
            for (const DrawnGlyph &g : kDrawn) {
                int rows = 0, wide = 0;
                while (rows < 11 && g.rows[rows]) wide = std::max(wide, (int)std::strlen(g.rows[rows++]));
                drawn_rects.push_back(io.Fonts->AddCustomRectFontGlyph(f, g.c, wide, rows, (float)g.adv));
            }
            for (const ComposedGlyph &g : kComposed)
                drawn_rects.push_back(io.Fonts->AddCustomRectFontGlyph(f, g.c, kComposedW, kComposedH, 0.0f));
        }
        if (!f) {
            ImFontConfig d;
            d.SizePixels = std::round(px * s);
            f = io.Fonts->AddFontDefault(&d);
        }
        return f;
    };
    F.body = add("SpyroMenu-Regular.ttf", 16.0f);   // first font = ImGui default
    F.bold = add("SpyroMenu-Bold.ttf", 16.0f);
    F.small = add("SpyroMenu-Regular.ttf", 13.5f);
    F.title = add("SpyroMenu-Display.ttf", 24.0f);
    F.head = add("SpyroMenu-Display.ttf", 16.5f);
    F.key = add("SpyroMenu-Display.ttf", 13.0f);
    if (use_pixel && io.Fonts->Build()) {
        pixel_paint_drawn(io.Fonts, drawn_rects);
        for (ImFont *f : {F.body, F.bold, F.small, F.head, F.key}) pixel_font_fit(f, unit);
        pixel_font_fit(F.title, unit * 2.0f);
    }
    F.scale = s;
    F.scale_key = key;
}

/* The pixel font's atlas, once the backend has made it: nearest, no smoothing. */
void pixel_font_texture() {
    if (!g_pixel || g_pixel_tex_set) return;
    const ImTextureID id = ImGui::GetIO().Fonts->TexID;
    if (!id) return;
    using GetIntegerv = void (*)(unsigned, int *);
    using BindTexture = void (*)(unsigned, unsigned);
    using TexParameteri = void (*)(unsigned, unsigned, int);
    static auto get = reinterpret_cast<GetIntegerv>(SDL_GL_GetProcAddress("glGetIntegerv"));
    static auto bind = reinterpret_cast<BindTexture>(SDL_GL_GetProcAddress("glBindTexture"));
    static auto param = reinterpret_cast<TexParameteri>(SDL_GL_GetProcAddress("glTexParameteri"));
    if (!get || !bind || !param) return;
    constexpr unsigned kTex2D = 0x0DE1, kBinding = 0x8069, kMin = 0x2801, kMag = 0x2800;
    constexpr int kNearest = 0x2600;
    int prev = 0;
    get(kBinding, &prev);
    bind(kTex2D, (unsigned)(intptr_t)id);
    param(kTex2D, kMin, kNearest);
    param(kTex2D, kMag, kNearest);
    bind(kTex2D, (unsigned)prev);
    g_pixel_tex_set = true;
}

/* -------------------------------------------------------------- drawing */
ImVec2 text_size(ImFont *f, const char *t, float wrap = 0.0f) {
    return f->CalcTextSizeA(f->FontSize, FLT_MAX, wrap, t);
}
void text(ImDrawList *dl, ImFont *f, ImVec2 p, ImU32 c, const char *t, float wrap = 0.0f) {
    dl->AddText(f, f->FontSize, p, c, t, nullptr, wrap);
}

/* The app's gem (index.html), scaled into a w x h box. */
void gem(ImDrawList *dl, ImVec2 o, float w, float h, const World &wd, float a = 1.0f) {
    auto P = [&](float x, float y) { return ImVec2(o.x + (x - 5.0f) / 190.0f * w, o.y + (y - 40.0f) / 132.0f * h); };
    auto poly = [&](std::initializer_list<ImVec2> pts, ImU32 c) {
        ImVec2 v[4]; int n = 0;
        for (const ImVec2 &p : pts) v[n++] = p;
        dl->AddConvexPolyFilled(v, n, c);
    };
    const unsigned g3dark = ((((wd.g3 >> 16) & 255) * 7 / 10) << 16) |
                            ((((wd.g3 >> 8) & 255) * 7 / 10) << 8) | ((wd.g3 & 255) * 7 / 10);
    poly({P(40, 40), P(80, 40), P(60, 75), P(5, 75)}, rgb(wd.g2, a));
    poly({P(80, 40), P(120, 40), P(140, 75), P(60, 75)}, rgb(wd.g1, a));
    poly({P(120, 40), P(160, 40), P(195, 75), P(140, 75)}, rgb(wd.g2, a));
    poly({P(5, 75), P(60, 75), P(100, 172)}, rgb(wd.g3, a));
    poly({P(60, 75), P(140, 75), P(100, 172)}, rgb(wd.g2, a));
    poly({P(140, 75), P(195, 75), P(100, 172)}, rgb(g3dark, a));
    poly({P(88, 46), P(104, 46), P(96, 60)}, white(0.75f * a));
}

void chevron(ImDrawList *dl, ImVec2 c, float sz, bool right, ImU32 col, float th) {
    const float d = right ? 1.0f : -1.0f;
    ImVec2 pts[3] = {ImVec2(c.x - d * sz * 0.35f, c.y - sz * 0.6f), ImVec2(c.x + d * sz * 0.35f, c.y),
                     ImVec2(c.x - d * sz * 0.35f, c.y + sz * 0.6f)};
    dl->AddPolyline(pts, 3, col, 0, th);
}

void toggle(ImDrawList *dl, ImVec2 p, float s, bool on, float a) {
    const float w = 50 * s, h = 28 * s, r = h * 0.5f;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), on ? rgb(kWorld.g2, a) : white(0.15f * a), r);
    const float kx = on ? p.x + w - r : p.x + r;
    dl->AddCircleFilled(ImVec2(kx, p.y + r), 11 * s, white(a), 24);
}

/* A keyboard key chip; returns its width. */
float key_chip(ImDrawList *dl, ImVec2 p, float s, const char *label, float h) {
    const ImVec2 ts = text_size(F.key, label);
    const float w = std::max(h, ts.x + 14 * s);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), white(0.10f), 6 * s);
    /* vertically on the capital height (ink of "H"), like the round chips */
    float ty = p.y + (h - ts.y) * 0.5f;
    if (const ImFontGlyph *g = F.key->FindGlyph((ImWchar)'H')) ty = p.y + h * 0.5f - (g->Y0 + g->Y1) * 0.5f;
    text(dl, F.key, ImVec2(p.x + (w - ts.x) * 0.5f, ty), rgb(kText), label);
    return w;
}

/* An arrow key chip (fonts may lack arrow glyphs, so it is drawn). */
float arrow_chip(ImDrawList *dl, ImVec2 p, float s, int dir, float h) {
    dl->AddRectFilled(p, ImVec2(p.x + h, p.y + h), white(0.10f), 6 * s);
    const ImVec2 c(p.x + h * 0.5f, p.y + h * 0.5f);
    const float k = h * 0.22f;
    ImVec2 a, b, d;
    switch (dir) {
    case 0: a = {c.x, c.y - k}; b = {c.x + k, c.y + k * 0.7f}; d = {c.x - k, c.y + k * 0.7f}; break;  // up
    case 1: a = {c.x, c.y + k}; b = {c.x - k, c.y - k * 0.7f}; d = {c.x + k, c.y - k * 0.7f}; break;  // down
    case 2: a = {c.x - k, c.y}; b = {c.x + k * 0.7f, c.y - k}; d = {c.x + k * 0.7f, c.y + k}; break;  // left
    default: a = {c.x + k, c.y}; b = {c.x - k * 0.7f, c.y + k}; d = {c.x - k * 0.7f, c.y - k}; break; // right
    }
    dl->AddTriangleFilled(a, b, d, rgb(kText));
    return h;
}

/* Round controller button: a letter (A/B) or a PlayStation symbol. */
enum Pad { PAD_A, PAD_B, PAD_CROSS, PAD_CIRCLE };
float pad_chip(ImDrawList *dl, ImVec2 p, float s, Pad b, float h) {
    const ImVec2 c(p.x + h * 0.5f, p.y + h * 0.5f);
    const float r = h * 0.5f;
    dl->AddCircleFilled(c, r, white(0.10f), 24);
    if (b == PAD_A || b == PAD_B) {
        const char *t = b == PAD_A ? "A" : "B";
        /* centred on the letter's ink: the line box adds the font's descent
         * below it, which left the letter visibly low in the circle */
        ImVec2 o(c.x - text_size(F.key, t).x * 0.5f, c.y - F.key->FontSize * 0.5f);
        if (const ImFontGlyph *g = F.key->FindGlyph((ImWchar)t[0]))
            o = ImVec2(c.x - (g->X0 + g->X1) * 0.5f, c.y - (g->Y0 + g->Y1) * 0.5f);
        text(dl, F.key, o, rgb(b == PAD_A ? kPadA : kPadB), t);
    } else if (b == PAD_CROSS) {
        const float k = r * 0.42f;
        dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), rgb(kCross), 2.0f * s);
        dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), rgb(kCross), 2.0f * s);
    } else {
        dl->AddCircle(c, r * 0.45f, rgb(kPadB), 20, 2.0f * s);
    }
    return h;
}

/* D-pad with the vertical or horizontal arms lit. */
float dpad(ImDrawList *dl, ImVec2 p, float s, bool vertical, float h) {
    const float t = h / 3.0f;
    const ImU32 dim = white(0.18f), lit = rgb(kGold);
    dl->AddRectFilled(ImVec2(p.x + t, p.y), ImVec2(p.x + 2 * t, p.y + h), vertical ? lit : dim, 2 * s);
    dl->AddRectFilled(ImVec2(p.x, p.y + t), ImVec2(p.x + h, p.y + 2 * t), vertical ? dim : lit, 2 * s);
    dl->AddRectFilled(ImVec2(p.x + t, p.y + t), ImVec2(p.x + 2 * t, p.y + 2 * t), white(0.25f));
    return h;
}

float pill(ImDrawList *dl, ImVec2 p, float s, const char *label, unsigned color, bool right_aligned) {
    const ImVec2 ts = text_size(F.key, label);
    const float h = ts.y + 10 * s, w = ts.x + 22 * s;
    if (right_aligned) p.x -= w;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), rgb(color, 0.18f), h * 0.5f);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), rgb(color, 0.55f), h * 0.5f, 0, 1.0f);
    text(dl, F.key, ImVec2(p.x + 11 * s, p.y + 5 * s), rgb(color), label);
    return w;
}

/* ---------------------------------------------------------------- model */
bool is_danger(const RecompRuntimeUiItem *it) {
    if (!it || !it->key) return false;
    return std::strstr(it->key, "quit") || std::strstr(it->key, "reset") || std::strstr(it->key, "restart");
}

bool paused(RecompRuntimeUi *ui) {
    for (size_t i = 0; i < ui->config.item_count; ++i) {
        const RecompRuntimeUiItem *it = &ui->config.items[i];
        if (it->key && std::strcmp(it->key, RECOMP_RUNTIME_UI_KEY_PAUSE_IN_MENU) == 0) {
            int v = 0;
            return recomp_runtime_ui_current_value(ui, it, &v) && v;
        }
    }
    return false;
}

/* Game first (resume / restart / quit), then the picture, sound and input. */
/* Rows the pixel-font menu (Spyro 2) leaves out: the whole "System" section
 * (resume, pause in menu, quit, restart), the controller port (the game uses
 * one pad), the wobble fix, the border choice (always on, spyro_crop.c) and
 * the assists. They are moved to a section nobody can open; sections left
 * empty are dropped from the list. */
bool pruned_row(const RecompRuntimeUiItem &it) {
    static const char *const kKeys[] = {"input.controller_port", "graphics.pgxp", "display.crop_borders"};
    static const char *const kSections[] = {"System", "Assists"};
    for (const char *k : kKeys) if (it.key && std::strcmp(it.key, k) == 0) return true;
    for (const char *sct : kSections) if (it.section && std::strcmp(it.section, sct) == 0) return true;
    return false;
}

void prune_model(RecompRuntimeUi *ui) {
    static RecompRuntimeUi *done = nullptr;
    if (done == ui || !g_pixel || !ui->owned_items || ui->config.items != ui->owned_items) return;
    done = ui;
    static const char kHidden[] = "\x01hidden";
    for (size_t i = 0; i < ui->config.item_count; ++i)
        if (pruned_row(ui->owned_items[i])) ui->owned_items[i].section = kHidden;
    size_t n = 0;
    for (size_t i = 0; i < ui->section_count; ++i) {
        if (recomp_runtime_ui_section_item_count(ui, i) == 0) { std::free((void *)ui->sections[i]); continue; }
        ui->sections[n++] = ui->sections[i];
    }
    /* the game's own pages, at the end (the array holds one slot per item) */
    for (int pg = 0; pg < g_page_count && n < ui->config.item_count; ++pg) {
        if (g_page_direct[pg]) continue;
        const char *name = g_pages[pg]->section;
        char *copy = (char *)std::malloc(std::strlen(name) + 1);
        if (copy) { std::strcpy(copy, name); ui->sections[n++] = copy; }
    }
    ui->section_count = n;
    ui->section_index = 0;
    ui->in_section = 0;
}

/* The game page whose section is open, or NULL. */
const SpyroMenuExtraPage *extra_page_open(const RecompRuntimeUi *ui) {
    if (g_direct_open) return g_direct_open;
    if (!ui->in_section || ui->section_index >= ui->section_count) return nullptr;
    for (int i = 0; i < g_page_count; ++i)
        if (std::strcmp(ui->sections[ui->section_index], g_pages[i]->section) == 0) return g_pages[i];
    return nullptr;
}

void order_sections(RecompRuntimeUi *ui) {
    static bool done = false;
    if (done || ui->in_section) return;
    done = true;
    static const char *const kOrder[] = {"System", "Display", "Graphics", "Retro", "Audio", "Assists",
                                         "Input", "Disc"};
    const char **out = ui->sections;
    size_t n = 0;
    const size_t count = ui->section_count;
    const char *tmp[32];
    if (count > 32) return;
    bool used[32] = {};
    for (const char *want : kOrder)
        for (size_t i = 0; i < count; ++i)
            if (!used[i] && std::strcmp(ui->sections[i], want) == 0) { tmp[n++] = ui->sections[i]; used[i] = true; }
    for (size_t i = 0; i < count; ++i) if (!used[i]) tmp[n++] = ui->sections[i];
    for (size_t i = 0; i < count; ++i) out[i] = tmp[i];
    ui->section_index = 0;
}

struct Value {
    enum Kind { TEXT, TOGGLE, SLIDER, STEPPER, ACTION } kind = TEXT;
    std::string text;
    bool on = false;
    float frac = 0.0f;
};

Value value_of(RecompRuntimeUi *ui, const RecompRuntimeUiItem *it) {
    Value v;
    if (it->type == RECOMP_RUNTIME_UI_ACTION) { v.kind = Value::ACTION; return v; }
    if (it->type == RECOMP_RUNTIME_UI_TEXT) {
        char buf[128];
        recomp_runtime_ui_current_text(ui, it, buf, sizeof buf);
        v.text = buf[0] ? buf : TR("(not set)");
        return v;
    }
    int x = 0;
    if (!recomp_runtime_ui_current_value(ui, it, &x)) { v.text = TR("Unavailable"); return v; }
    if (it->type == RECOMP_RUNTIME_UI_BOOL) { v.kind = Value::TOGGLE; v.on = x != 0; return v; }
    if (it->type == RECOMP_RUNTIME_UI_CHOICE && it->choices) {
        size_t idx = it->choice_count;
        if (it->choice_values) {
            for (size_t i = 0; i < it->choice_count; ++i) if (it->choice_values[i] == x) { idx = i; break; }
        } else if (x >= it->minimum && (size_t)(x - it->minimum) < it->choice_count) {
            idx = (size_t)(x - it->minimum);
        }
        v.kind = Value::STEPPER;
        v.text = idx < it->choice_count ? TR(it->choices[idx]) : TR("Unavailable");
        return v;
    }
    char buf[32];
    if (it->key && std::strcmp(it->key, RECOMP_RUNTIME_UI_KEY_GYRO_SENSITIVITY) == 0)
        std::snprintf(buf, sizeof buf, "%.2fx", x / 100.0f);
    else
        std::snprintf(buf, sizeof buf, "%d", x);
    v.text = buf;
    const int range = it->maximum - it->minimum;
    if (range >= 10 && range <= 1000) {
        v.kind = Value::SLIDER;
        v.frac = std::clamp((float)(x - it->minimum) / (float)range, 0.0f, 1.0f);
    } else {
        v.kind = Value::STEPPER;
    }
    return v;
}

/* Width the value needs on the right of a row. */
float value_width(const Value &v, float s, bool selected) {
    switch (v.kind) {
    case Value::TOGGLE: return 50 * s;
    case Value::SLIDER: return 150 * s + 12 * s + std::max(text_size(F.bold, v.text.c_str()).x, 34 * s);
    case Value::STEPPER: return text_size(F.bold, v.text.c_str()).x + (selected ? 44 * s : 0);
    case Value::ACTION: return 14 * s;
    default: return text_size(F.body, v.text.c_str()).x;
    }
}

void draw_value(ImDrawList *dl, const Value &v, ImVec2 right_mid, float s, bool selected,
                bool danger, float a) {
    const float w = value_width(v, s, selected);
    float x = right_mid.x - w;
    const float y = right_mid.y;
    switch (v.kind) {
    case Value::TOGGLE:
        toggle(dl, ImVec2(x, y - 14 * s), s, v.on, a);
        break;
    case Value::SLIDER: {
        const float bw = 150 * s, bh = 6 * s;
        const ImVec2 b0(x, y - bh * 0.5f), b1(x + bw, y + bh * 0.5f);
        dl->AddRectFilled(b0, b1, white(0.15f * a), bh);
        dl->AddRectFilled(b0, ImVec2(x + bw * v.frac, b1.y), rgb(kWorld.g2, a), bh);
        dl->AddCircleFilled(ImVec2(x + bw * v.frac, y), 8 * s, white(a), 20);
        const ImVec2 ts = text_size(F.bold, v.text.c_str());
        text(dl, F.bold, ImVec2(right_mid.x - ts.x, y - ts.y * 0.5f), rgb(kText, a), v.text.c_str());
        break;
    }
    case Value::STEPPER: {
        const ImVec2 ts = text_size(F.bold, v.text.c_str());
        if (selected) {
            chevron(dl, ImVec2(x + 6 * s, y), 9 * s, false, rgb(kWorld.g2, a), 2.0f * s);
            chevron(dl, ImVec2(right_mid.x - 6 * s, y), 9 * s, true, rgb(kWorld.g2, a), 2.0f * s);
            x += 22 * s;
        }
        text(dl, F.bold, ImVec2(x, y - ts.y * 0.5f), rgb(selected ? kText : kMist, a), v.text.c_str());
        break;
    }
    case Value::ACTION:
        chevron(dl, ImVec2(right_mid.x - 6 * s, y), 10 * s, true,
                danger ? rgb(kDanger, a) : rgb(selected ? kWorld.g2 : kMist, a), 2.2f * s);
        break;
    default: {
        const ImVec2 ts = text_size(F.body, v.text.c_str());
        text(dl, F.body, ImVec2(x, y - ts.y * 0.5f), rgb(kMist, a), v.text.c_str());
    }
    }
}

/* -------------------------------------------------------------- the menu */
std::string page_title(RecompRuntimeUi *ui) {
    char raw[256];
    recomp_runtime_ui_page_title(ui, raw, sizeof raw);
    std::string out, part;
    for (const char *c = raw;; ++c) {
        if (*c == '/' || !*c) {
            if (!out.empty()) out += "  ›  ";
            out += TR(part.c_str());
            part.clear();
            if (!*c) break;
        } else {
            part += *c;
        }
    }
    return out;
}

void draw_hints(ImDrawList *dl, ImVec2 p, float s, bool in_section) {
    const bool pad = recomp_runtime_ui_last_input_pad != 0;
    const float h = 24 * s, gap = 5 * s, group = 22 * s;
    auto label = [&](const char *t) {
        const ImVec2 ts = text_size(F.small, TR(t));
        p.x += 8 * s;
        text(dl, F.small, ImVec2(p.x, p.y + (h - ts.y) * 0.5f), rgb(kMist), TR(t));
        p.x += ts.x + group;
    };
    // Accept
    if (pad) { p.x += pad_chip(dl, p, s, PAD_A, h) + gap; p.x += pad_chip(dl, p, s, PAD_CROSS, h); }
    else p.x += key_chip(dl, p, s, "Enter", h);
    label(in_section ? "Select" : "Open");
    if (in_section) {  // Change
        if (pad) p.x += dpad(dl, p, s, false, h);
        else { p.x += arrow_chip(dl, p, s, 2, h) + gap; p.x += arrow_chip(dl, p, s, 3, h); }
        label("Change");
    }
    // Navigate
    if (pad) p.x += dpad(dl, p, s, true, h);
    else { p.x += arrow_chip(dl, p, s, 0, h) + gap; p.x += arrow_chip(dl, p, s, 1, h); }
    label("Navigate");
    // Back / close
    if (pad) { p.x += pad_chip(dl, p, s, PAD_B, h) + gap; p.x += pad_chip(dl, p, s, PAD_CIRCLE, h); }
    else p.x += key_chip(dl, p, s, "Esc", h);
    label(in_section ? "Back" : "Resume game");
}

/* Selection changes scroll the row into view once (it must not fight scrolling). */
struct Reveal { size_t section = (size_t)-1, row = (size_t)-1; int in = -1; char page[192] = {}; } g_reveal;

void draw_rows(RecompRuntimeUi *ui, float s, float width) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const bool changed = g_reveal.section != ui->section_index || g_reveal.row != ui->row_index ||
                         g_reveal.in != ui->in_section || std::strcmp(g_reveal.page, ui->page) != 0;
    g_reveal.section = ui->section_index; g_reveal.row = ui->row_index; g_reveal.in = ui->in_section;
    std::snprintf(g_reveal.page, sizeof g_reveal.page, "%s", ui->page);

    const float padx = 16 * s, pady = 13 * s;
    /* Rows of the highlighted section, also while the player is still choosing
     * a section (then nothing in it is selected). */
    size_t count;
    if (ui->in_section) count = recomp_runtime_ui_page_entry_count(ui);
    else count = recomp_runtime_ui_section_item_count(ui, ui->section_index);
    for (size_t i = 0; i < count; ++i) {
        char folder[96] = "";
        const RecompRuntimeUiItem *it = ui->in_section
            ? recomp_runtime_ui_page_entry(ui, i, folder, sizeof folder)
            : recomp_runtime_ui_section_item(ui, ui->section_index, i);
        if (!it && !folder[0]) continue;
        const bool selected = ui->in_section && i == ui->row_index;
        const bool enabled = !it || recomp_runtime_ui_item_enabled(ui, it);
        const float a = enabled ? 1.0f : 0.42f;
        const bool danger = is_danger(it);
        const char *label = it ? TR(it->label) : TR(folder);
        /* "Press again to ..." replaces the row's description while it is up */
        const bool confirming = selected && it && it->type == RECOMP_RUNTIME_UI_ACTION && ui->status_frames &&
                                (ui->confirm_item == it || std::strncmp(ui->status, "Press again", 11) == 0);
        const char *desc = confirming ? TR(ui->status)
                         : it && it->description && it->description[0] ? TR(it->description) : nullptr;

        Value v;
        if (it) v = value_of(ui, it); else v.kind = Value::ACTION;
        const float vw = value_width(v, s, selected);
        const float label_w = std::max(10.0f, width - 2 * padx - vw - 16 * s);
        const ImVec2 ls = text_size(F.bold, label, label_w);
        const float desc_h = desc ? text_size(F.small, desc, width - 2 * padx).y + 4 * s : 0.0f;
        const float row_h = pady * 2 + std::max(ls.y, 28 * s) + desc_h;

        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const ImVec2 p1(p0.x + width, p0.y + row_h);
        ImGui::Dummy(ImVec2(width, row_h));
        if (selected && changed) {
            const float top = ImGui::GetWindowPos().y, bottom = top + ImGui::GetWindowHeight();
            if (p0.y < top) ImGui::SetScrollHereY(0.0f);
            else if (p1.y > bottom) ImGui::SetScrollHereY(1.0f);
        }
        if (i > 0 && !selected && !(ui->in_section && i == ui->row_index + 1))
            dl->AddLine(ImVec2(p0.x + padx, p0.y), ImVec2(p1.x - padx, p0.y), white(0.07f));
        if (selected) {
            dl->AddRectFilled(p0, p1, white(0.08f), 12 * s);
            dl->AddRectFilled(ImVec2(p0.x, p0.y + 10 * s), ImVec2(p0.x + 4 * s, p1.y - 10 * s),
                              rgb(danger ? kDanger : kWorld.g2), 2 * s);
        }
        const float line_mid = p0.y + pady + std::max(ls.y, 28 * s) * 0.5f;
        text(dl, F.bold, ImVec2(p0.x + padx, line_mid - ls.y * 0.5f),
             rgb(danger && selected ? 0xFFB3BB : kText, a), label, label_w);
        if (desc)
            text(dl, F.small, ImVec2(p0.x + padx, line_mid + std::max(ls.y, 28 * s) * 0.5f + 4 * s),
                 rgb(confirming ? kEmber : kMist, a), desc, width - 2 * padx);
        draw_value(dl, v, ImVec2(p1.x - padx, line_mid), s, selected, danger || confirming, a);
    }
    ImGui::Dummy(ImVec2(width, 8 * s));
    /* soft edges where the list scrolls under the page title / the footer */
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    const float fade = 22 * s;
    const ImU32 solid = rgb(kDusk, std::clamp(ui->opacity, 0.0f, 1.0f)), clear = rgb(kDusk, 0.0f);
    if (ImGui::GetScrollY() > 0.5f)
        dl->AddRectFilledMultiColor(wp, ImVec2(wp.x + ws.x, wp.y + fade), solid, solid, clear, clear);
    if (ImGui::GetScrollY() < ImGui::GetScrollMaxY() - 0.5f)
        dl->AddRectFilledMultiColor(ImVec2(wp.x, wp.y + ws.y - fade), ImVec2(wp.x + ws.x, wp.y + ws.y),
                                    clear, clear, solid, solid);
}

void draw_toast(RecompRuntimeUi *ui) {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const float s = F.scale > 0 ? F.scale : 1.0f;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const char *title = ui->toast_title[0] ? TR(ui->toast_title) : nullptr;
    const char *body = ui->toast_body[0] ? TR(ui->toast_body) : nullptr;
    const float maxw = std::min(display.x - 40 * s, 520 * s);
    const ImVec2 ts = title ? text_size(F.bold, title, maxw) : ImVec2(0, 0);
    const ImVec2 bs = body ? text_size(F.small, body, maxw) : ImVec2(0, 0);
    const float w = std::max(ts.x, bs.x) + 36 * s;
    const float h = ts.y + bs.y + (title && body ? 6 * s : 0) + 24 * s;
    const ImVec2 p0(display.x * 0.5f - w * 0.5f, 20 * s), p1(p0.x + w, p0.y + h);
    dl->AddRectFilled(p0, p1, rgb(kDusk, 0.96f * ui->opacity), 14 * s);
    dl->AddRect(p0, p1, rgb(kWorld.g2, 0.7f), 14 * s, 0, 1.5f * s);
    float y = p0.y + 12 * s;
    if (title) { text(dl, F.bold, ImVec2(p0.x + 18 * s, y), rgb(kWorld.g1), title, maxw); y += ts.y + 6 * s; }
    if (body) text(dl, F.small, ImVec2(p0.x + 18 * s, y), rgb(kText), body, maxw);
}

/* --------------------------------------------- the pixel-font list menu */
/* With the pixel font (Spyro 2) the menu is drawn like the game's own menus:
 * centred words on the darkened game, cream text, the selection lit yellow
 * with the game's blink, laid out on the game's 240-line picture. The model
 * (sections, pages, rows, navigation) is the same as the panel menu's. */
constexpr unsigned kListText = 0xFFE7CE, kListLit = 0xFFFF31, kListDim = 0x9C8C84,
                   kListShadow = 0x28142C, kListValue = 0xC8F0FF;

struct ListView {
    ImDrawList *dl;
    ImVec2 o;      // window position of game pixel (0, 0)
    float u;       // window pixels per game pixel
    float x(float gx) const { return o.x + std::round(gx) * u; }
    float y(float gy) const { return o.y + std::round(gy) * u; }
    float gw(float px) const { return px / u; }   // window width in game pixels
};

/* One font pixel of shadow below and right, like the game's words. */
void list_text(const ListView &v, ImFont *f, float gx, float gy, unsigned col, const char *t,
               float a = 1.0f, float wrap_g = 0.0f) {
    const float px = f == F.title ? v.u : v.u * 0.5f;
    const float wrap = wrap_g > 0 ? wrap_g * v.u : 0.0f;
    const ImVec2 at(v.x(gx), v.y(gy));
    text(v.dl, f, ImVec2(at.x + px, at.y + px), rgb(kListShadow, a), t, wrap);
    text(v.dl, f, at, rgb(col, a), t, wrap);
}
float list_w(const ListView &v, ImFont *f, const char *t) { return v.gw(text_size(f, t).x); }
float list_h(const ListView &v, ImFont *f) { return v.gw(f->FontSize); }
void list_center(const ListView &v, ImFont *f, float gy, unsigned col, const char *t, float a = 1.0f) {
    list_text(v, f, 160.0f - list_w(v, f, t) * 0.5f, gy, col, t, a);
}

bool list_blink_lit() { return std::fmod(ImGui::GetTime() * 60.0, 16.0) < 11.0; }

/* The value column of a row, right-aligned at gx_right. */
void list_value(const ListView &v, RecompRuntimeUi *ui, const RecompRuntimeUiItem *it, float gx_right,
                float gy, bool selected, float a) {
    const Value val = value_of(ui, it);
    const unsigned col = selected ? kListText : kListValue;
    std::string t;
    switch (val.kind) {
    case Value::TOGGLE: t = val.on ? TR("On") : TR("Off"); break;
    case Value::ACTION: return;
    default: t = val.text;
    }
    if (val.kind == Value::SLIDER) {
        /* a bar of whole game pixels left of the number */
        const float bw = 40.0f, bx = gx_right - 22.0f - bw, by = gy + list_h(v, F.body) * 0.5f - 1.0f;
        v.dl->AddRectFilled(ImVec2(v.x(bx), v.y(by)), ImVec2(v.x(bx + bw), v.y(by + 2)), rgb(kListShadow, a));
        v.dl->AddRectFilled(ImVec2(v.x(bx), v.y(by)), ImVec2(v.x(bx + std::round(bw * val.frac)), v.y(by + 2)),
                            rgb(selected ? kListLit : kListValue, a));
    }
    if (selected && (val.kind == Value::STEPPER || val.kind == Value::TOGGLE)) t = "< " + t + " >";
    list_text(v, F.body, gx_right - list_w(v, F.body, t.c_str()), gy, col, t.c_str(), a);
}

/* The text field of a TEXT row being edited (an ImGui input in the pixel font). */
void list_edit(const ListView &v, RecompRuntimeUi *ui, const RecompRuntimeUiItem *it, float gx0, float gx1,
               float gy) {
    ImGui::SetCursorScreenPos(ImVec2(v.x(gx0), v.y(gy - 1)));
    ImGui::SetNextItemWidth((gx1 - gx0) * v.u);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(v.u, v.u * 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, rgb(kListShadow, 0.9f));
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kListLit));
    if (!ImGui::IsAnyItemActive()) ImGui::SetKeyboardFocusHere();
    const bool submitted = ImGui::InputText("##edit", ui->edit_buffer, sizeof(ui->edit_buffer),
                                            ImGuiInputTextFlags_EnterReturnsTrue |
                                                ImGuiInputTextFlags_AutoSelectAll);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    if (submitted) {
        recomp_runtime_ui_commit_text(ui, it, ui->edit_buffer);
        ui->editing_text = 0;
    } else if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ui->editing_text = 0;
    }
}

/* Controls along the bottom: drawn PlayStation shapes or key names. */
void list_hints(const ListView &v, bool in_section, float gy) {
    const bool pad = recomp_runtime_ui_last_input_pad != 0;
    struct Hint { int shape; const char *key, *label; };
    const Hint hints[] = {{0, "Enter", in_section ? "Select" : "Open"},
                          {1, "Esc", in_section ? "Back" : "Resume game"}};
    float total = 0;
    for (const Hint &h : hints)
        total += (pad ? 9.0f : list_w(v, F.body, h.key) + 4.0f) + list_w(v, F.body, TR(h.label)) + 14.0f;
    float gx = 160.0f - (total - 14.0f) * 0.5f;
    const float mid = gy + list_h(v, F.body) * 0.5f;
    for (const Hint &h : hints) {
        if (pad) {
            const ImVec2 c(v.x(gx + 3.5f), v.y(mid) );
            const float r = 3.0f * v.u;
            if (h.shape == 0) {
                v.dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), rgb(kCross), v.u);
                v.dl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y - r), rgb(kCross), v.u);
            } else {
                v.dl->AddCircle(c, r, rgb(kPadB), 16, v.u);
            }
            gx += 9.0f;
        } else {
            list_text(v, F.body, gx, gy, kListLit, h.key);
            gx += list_w(v, F.body, h.key) + 4.0f;
        }
        list_text(v, F.body, gx, gy, kListText, TR(h.label));
        gx += list_w(v, F.body, TR(h.label)) + 14.0f;
    }
}

struct ListScroll { size_t first = 0; int in = -1; char page[192] = {}; } g_list_scroll;

void render_list(RecompRuntimeUi *ui) {
    ImGuiIO &io = ImGui::GetIO();
    const ImVec2 display = io.DisplaySize;
    /* the game's 4:3 picture, 240 game pixels tall */
    float gw = display.x, gh = display.y;
    if (gw * 3.0f > gh * 4.0f) gw = gh * 4.0f / 3.0f; else gh = gw * 3.0f / 4.0f;
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), display,
        IM_COL32(0, 0, 0, (int)std::lround(255.0f * std::clamp(0.6f + ui->dim, 0.0f, 0.85f))));

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushFont(F.body);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                   ImGuiWindowFlags_NoScrollWithMouse |
                                   (ui->editing_text ? 0 : ImGuiWindowFlags_NoNavInputs);
    if (ImGui::Begin("##spyro-list", nullptr, flags)) {
        ListView v{ImGui::GetWindowDrawList(),
                   ImVec2((display.x - gw) * 0.5f, (display.y - gh) * 0.5f), gh / 240.0f};
        const bool lit = list_blink_lit();
        const float row_top = 52.0f, row_bottom = 192.0f;

        if (!ui->in_section && !g_direct_open) {
            list_center(v, F.title, 18.0f, kListText, TR("Settings"));
            const float step = list_h(v, F.title) + 3.0f;
            for (size_t i = 0; i < ui->section_count; ++i) {
                const bool sel = i == ui->section_index;
                list_center(v, F.title, row_top + (float)i * step, sel && lit ? kListLit : kListText,
                            TR(ui->sections[i]));
            }
        } else if (const SpyroMenuExtraPage *open_page = extra_page_open(ui)) {
            const SpyroMenuExtraPage &pg = *open_page;
            list_center(v, F.title, 18.0f, kListText, TR(pg.section));
            const int count = pg.row_count();
            const float step = list_h(v, F.body) + 3.0f;
            const int visible = std::max(1, (int)((row_bottom - row_top) / step));
            char label[96], value[96];
            int sel = 0;
            for (int i = 0; i < count; ++i) { if (pg.row(i, label, sizeof label, value, sizeof value)) sel = i; }
            static int first = 0;
            if (sel < first) first = sel;
            if (sel >= first + visible) first = sel + 1 - visible;
            for (int i = first; i < count && i < first + visible; ++i) {
                const bool is_sel = pg.row(i, label, sizeof label, value, sizeof value) != 0;
                const float gy = row_top + (float)(i - first) * step;
                list_text(v, F.body, 34.0f, gy, is_sel && lit ? kListLit : kListText, TR(label));
                list_text(v, F.body, 286.0f - list_w(v, F.body, value), gy, is_sel ? kListText : kListValue, value);
            }
            if (first > 0) list_center(v, F.body, row_top - step, kListDim, "...");
            if (first + visible < count) list_center(v, F.body, row_top + visible * step, kListDim, "...");
            if (const char *note = pg.note ? pg.note() : nullptr) {
                const float wrap = 250.0f, w = std::min(wrap, list_w(v, F.body, TR(note)));
                list_text(v, F.body, 160.0f - w * 0.5f, 200.0f, kListValue, TR(note), 1.0f, wrap);
            }
        } else {
            const std::string title = page_title(ui);
            list_center(v, F.title, 18.0f, kListText, title.c_str());
            const size_t count = recomp_runtime_ui_page_entry_count(ui);
            const float step = list_h(v, F.body) + 5.0f;
            const size_t visible = std::max<size_t>(1, (size_t)((row_bottom - row_top) / step));
            /* scroll only as far as keeps the selection on screen */
            if (g_list_scroll.in != (int)ui->in_section || std::strcmp(g_list_scroll.page, ui->page) != 0)
                g_list_scroll.first = 0;
            g_list_scroll.in = ui->in_section;
            std::snprintf(g_list_scroll.page, sizeof g_list_scroll.page, "%s", ui->page);
            if (ui->row_index < g_list_scroll.first) g_list_scroll.first = ui->row_index;
            if (ui->row_index >= g_list_scroll.first + visible) g_list_scroll.first = ui->row_index + 1 - visible;
            const char *desc = nullptr;
            unsigned desc_col = kListValue;
            for (size_t i = g_list_scroll.first; i < count && i < g_list_scroll.first + visible; ++i) {
                char folder[96] = "";
                const RecompRuntimeUiItem *it = recomp_runtime_ui_page_entry(ui, i, folder, sizeof folder);
                if (!it && !folder[0]) continue;
                const bool sel = i == ui->row_index;
                const bool enabled = !it || recomp_runtime_ui_item_enabled(ui, it);
                const float a = enabled ? 1.0f : 0.45f;
                const float gy = row_top + (float)(i - g_list_scroll.first) * step;
                const char *label = it ? TR(it->label) : TR(folder);
                list_text(v, F.body, 34.0f, gy, sel && lit ? kListLit : (enabled ? kListText : kListDim), label, a);
                if (!it) {
                    list_text(v, F.body, 286.0f - list_w(v, F.body, ">"), gy, kListValue, ">", a);
                } else if (sel && ui->editing_text && it->type == RECOMP_RUNTIME_UI_TEXT && enabled) {
                    list_edit(v, ui, it, 180.0f, 286.0f, gy);
                } else {
                    list_value(v, ui, it, 286.0f, gy, sel, a);
                }
                if (sel && it) {
                    const bool confirming = it->type == RECOMP_RUNTIME_UI_ACTION && ui->status_frames &&
                                            (ui->confirm_item == it || std::strncmp(ui->status, "Press again", 11) == 0);
                    if (confirming) { desc = TR(ui->status); desc_col = kEmber; }
                    else if (it->description && it->description[0]) desc = TR(it->description);
                }
            }
            if (g_list_scroll.first > 0) list_center(v, F.body, row_top - step, kListDim, "...");
            if (g_list_scroll.first + visible < count) list_center(v, F.body, row_top + visible * step, kListDim, "...");
            if (desc) {
                const float wrap = 250.0f;
                const float w = std::min(wrap, list_w(v, F.body, desc));
                list_text(v, F.body, 160.0f - w * 0.5f, 200.0f, desc_col, desc, 1.0f, wrap);
            }
        }
        /* "Saved" and other short notes, above the controls */
        if (ui->status_frames && !ui->confirm_item && std::strncmp(ui->status, "Press again", 11) != 0)
            list_center(v, F.body, 214.0f, kListLit, TR(ui->status));
        if (ui->status_frames) recomp_runtime_ui_advance_status(ui, io.DeltaTime * 60.0f);
        list_hints(v, ui->in_section != 0 || g_direct_open, 226.0f);
    }
    ImGui::End();
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
}

void render(RecompRuntimeUi *ui) {
    if (!F.body) return;  // fonts not loaded (no fonts hook): nothing sensible to draw
    pixel_font_texture();
    if (!ui->open) {
        if (recomp_runtime_ui_toast_visible(ui)) draw_toast(ui);
        return;
    }
    spyro_menu_model = ui;
    prune_model(ui);
    order_sections(ui);
    if (g_pixel) { render_list(ui); return; }
    ImGuiIO &io = ImGui::GetIO();
    const ImVec2 display = io.DisplaySize;
    if (display.x <= 0 || display.y <= 0) return;
    const float s = F.scale;

    /* the game behind, darkened and tinted towards the app's twilight */
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), display,
        IM_COL32(8, 4, 20, (int)std::lround(255.0f * std::clamp(ui->dim, 0.0f, 1.0f))));

    const float margin = 24 * s;
    const float W = std::min(display.x - 2 * margin, 960 * s);
    const float H = std::min(display.y - 2 * margin, 640 * s);
    const ImVec2 p0((display.x - W) * 0.5f, (display.y - H) * 0.5f), p1(p0.x + W, p0.y + H);

    ImGui::SetNextWindowPos(p0);
    ImGui::SetNextWindowSize(ImVec2(W, H));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 6 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 3 * s);
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, white(0.18f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, white(0.25f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, white(0.3f));
    ImGui::PushFont(F.body);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                   ImGuiWindowFlags_NoScrollWithMouse |
                                   (ui->editing_text ? 0 : ImGuiWindowFlags_NoNavInputs);
    if (ImGui::Begin("##spyro-menu", nullptr, flags)) {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const float R = 22 * s, pad = 28 * s;
        /* panel, with a faint glow of the game's colour behind the gem */
        dl->AddRectFilled(p0, p1, rgb(kDusk, std::clamp(ui->opacity, 0.0f, 1.0f)), R);
        /* each glow ring is kept inside the panel's rounded outline (a plain clip
         * rectangle let it fill the square corner outside the rounding) */
        {
            const ImVec2 c(p0.x + 60 * s, p0.y + 44 * s);
            ImVec2 pts[96];
            for (int k = 0; k < 24; ++k) {
                const float rr = (260 - k * 10) * s;
                for (int i = 0; i < 96; ++i) {
                    const float t = 6.2831853f * (float)i / 96.0f;
                    pts[i] = inside_rounded(ImVec2(c.x + rr * std::cos(t), c.y + rr * std::sin(t)), p0, p1, R);
                }
                dl->AddConvexPolyFilled(pts, 96, rgb(kWorld.g2, 0.0045f));
            }
        }
        dl->AddRect(p0, p1, white(0.08f), R, 0, 1.0f);

        /* header: gem, game title, "Game menu", paused pill */
        const float gem_w = 46 * s, gem_h = 42 * s;
        gem(dl, ImVec2(p0.x + pad, p0.y + pad), gem_w, gem_h, kWorld);
        const float tx = p0.x + pad + gem_w + 16 * s;
        /* the title steps down a size when it would run under the pills */
        const float pills_w = text_size(F.key, TR("Paused")).x + 40 * s;
        ImFont *title_font = F.title;
        if (text_size(title_font, kWorld.title).x > p1.x - pad - pills_w - tx) title_font = F.head;
        const ImVec2 tsz = text_size(title_font, kWorld.title);
        const ImVec2 ssz = text_size(F.small, TR("Game menu"));
        const float ty = p0.y + pad + (gem_h - tsz.y - ssz.y) * 0.5f;
        text(dl, title_font, ImVec2(tx, ty), rgb(kText), kWorld.title);
        text(dl, F.small, ImVec2(tx, ty + tsz.y), rgb(kMist), TR("Game menu"));
        const float pill_y = p0.y + pad + gem_h * 0.5f - (text_size(F.key, "X").y + 10 * s) * 0.5f;
        float pill_x = p1.x - pad;
        if (paused(ui)) pill_x -= pill(dl, ImVec2(pill_x, pill_y), s, TR("Paused"), kWorld.g1, true) + 8 * s;
        /* "Saved" and the like; a "Press again" prompt shows on its row instead */
        if (ui->status_frames && !ui->confirm_item && std::strncmp(ui->status, "Press again", 11) != 0)
            pill(dl, ImVec2(pill_x, pill_y), s, TR(ui->status), kEmerald, true);

        /* footer */
        const float hint_h = 24 * s;
        const float foot_y = p1.y - pad - hint_h;
        dl->AddLine(ImVec2(p0.x + pad, foot_y - 18 * s), ImVec2(p1.x - pad, foot_y - 18 * s), white(0.08f));
        draw_hints(dl, ImVec2(p0.x + pad, foot_y), s, ui->in_section != 0);
        if (ui->status_frames) recomp_runtime_ui_advance_status(ui, io.DeltaTime * 60.0f);

        /* body: section list on the left, the page on the right */
        const float body_y = p0.y + pad + gem_h + 26 * s;
        const float body_h = foot_y - 18 * s - 14 * s - body_y;
        const float nav_w = 196 * s, nav_x = p0.x + pad;
        const float item_gap = 4 * s;
        /* sections squeeze to fit a short window instead of running into the footer */
        const float item_h = ui->section_count
            ? std::max(text_size(F.head, "X").y + 6 * s,
                       std::min(42 * s, body_h / (float)ui->section_count - item_gap))
            : 42 * s;
        for (size_t i = 0; i < ui->section_count; ++i) {
            const ImVec2 a(nav_x, body_y + i * (item_h + item_gap)), b(nav_x + nav_w, a.y + item_h);
            const bool sel = i == ui->section_index;
            if (sel) {
                dl->AddRectFilled(a, b, white(ui->in_section ? 0.07f : 0.12f), item_h * 0.5f);
                if (!ui->in_section)
                    dl->AddRect(a, b, rgb(kWorld.g2, 0.9f), item_h * 0.5f, 0, 2.0f * s);
            }
            const char *name = TR(ui->sections[i]);
            const ImVec2 ns = text_size(F.head, name);
            if (sel) dl->AddCircleFilled(ImVec2(a.x + 20 * s, a.y + item_h * 0.5f), 4 * s, rgb(kWorld.g2), 12);
            text(dl, F.head, ImVec2(a.x + 34 * s, a.y + (item_h - ns.y) * 0.5f),
                 rgb(sel ? kText : kMist), name);
        }

        const float page_x = nav_x + nav_w + 24 * s;
        const float page_w = p1.x - pad - page_x;
        const std::string title = page_title(ui);
        text(dl, F.head, ImVec2(page_x + 16 * s, body_y + 10 * s), rgb(kWorld.g1), title.c_str());
        const float list_y = body_y + 10 * s + text_size(F.head, "X").y + 12 * s;
        ImGui::SetCursorScreenPos(ImVec2(page_x, list_y));
        ImGui::BeginChild("##page", ImVec2(page_w, body_y + body_h - list_y), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                              ImGuiWindowFlags_NoScrollWithMouse |
                              (ui->editing_text ? 0 : ImGuiWindowFlags_NoNavInputs));
        draw_rows(ui, s, page_w - (ImGui::GetScrollMaxY() > 0 ? 10 * s : 0));
        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::PopFont();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(5);
    if (recomp_runtime_ui_toast_visible(ui)) draw_toast(ui);
}

}  // namespace

/* Called by spyro_menu.cpp when the menu attaches. */
void spyro_menu_ui_install(const char *assets_dir) {
    if (!assets_dir || !assets_dir[0]) return;  // no fonts: keep recomp-ui's own look
    g_font_dir = std::string(assets_dir) + "/spyro";
    recomp_runtime_ui_fonts_hook = fonts_hook;
    recomp_runtime_ui_custom_render = render;
}

#else
void spyro_menu_ui_install(const char *) {}
#endif
