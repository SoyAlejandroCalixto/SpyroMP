/* spyro_pixel_ui.cpp -- Spyro 2's menus drawn on the PS1's pixel grid.
 *
 *   - The in-game menu (spyro_menu_ui.cpp) is rendered into a 240-line
 *     framebuffer and scaled up to the window without smoothing, so its text
 *     and panels have the same big pixels as the game at any resolution.
 *   - On the title screen, the "Multiplayer" and "Settings" entries under New Game / Load Game
 *     (spyro_title.c) is drawn here: the title has no text font of its own (its
 *     words are pictures), so the label is written in the menu font on a
 *     512x240 layer laid exactly over the game's picture.
 *
 * Both go through spyro_menu.cpp's draw hook, on the GL thread, with the
 * window framebuffer bound. GL entry points come from SDL_GL_GetProcAddress.
 */
#if defined(RECOMP_LAUNCHER) && defined(__has_include)
#if __has_include("psx_menu_host.h") && __has_include("recomp_ui_psx_menu.h") && \
    __has_include("imgui.h") && __has_include("imgui_impl_opengl3.h")
#define SPYRO_PIXEL_UI 1
#endif
#endif

#if defined(SPYRO_PIXEL_UI)
#include "psx_menu_host.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

extern "C" {
extern void (*spyro_menu_draw_hook)(void *ctx, int w, int h, const PsxMenuProvider *menu);
int spyro_title_options_label(void);  /* spyro_title.c: -1 hidden, else lit entry (0 none, 1, 2) */
int spyro_title_loading(uint32_t *seq, uint32_t *x, uint32_t *y);  /* spyro_title.c */
int spyro_mp_tags(float *x, float *y, float *depth, char (*names)[16], int max);  /* spyro_mp.c */
int spyro_ws_wide_now(void) __attribute__((weak));  /* spyro_widescreen.c */
extern int g_psx_display_crop_rows;   /* gpu.c (framework patch level 8) */
extern int g_host_osd_toasts_muted;   /* host_osd.c (framework patch level 18) */
}

namespace {

/* ------------------------------------------------------------------ GL */
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;
typedef unsigned int GLbitfield;
typedef unsigned char GLboolean;

constexpr GLenum kTexture2D = 0x0DE1, kRGBA = 0x1908, kUByte = 0x1401, kNearest = 0x2600,
                 kMagFilter = 0x2800, kMinFilter = 0x2801, kWrapS = 0x2802, kWrapT = 0x2803,
                 kClampEdge = 0x812F, kFramebuffer = 0x8D40, kColor0 = 0x8CE0,
                 kFramebufferBinding = 0x8CA6, kTextureBinding2D = 0x8069, kViewport = 0x0BA2,
                 kColorBufferBit = 0x4000, kScissorTest = 0x0C11, kOne = 1,
                 kOneMinusSrcAlpha = 0x0303, kFramebufferComplete = 0x8CD5,
                 kColorClearValue = 0x0C22;

struct Gl {
    void (*GenTextures)(GLsizei, GLuint *);
    void (*DeleteTextures)(GLsizei, const GLuint *);
    void (*BindTexture)(GLenum, GLuint);
    void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (*TexParameteri)(GLenum, GLenum, GLint);
    void (*GenFramebuffers)(GLsizei, GLuint *);
    void (*DeleteFramebuffers)(GLsizei, const GLuint *);
    void (*BindFramebuffer)(GLenum, GLuint);
    void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum (*CheckFramebufferStatus)(GLenum);
    void (*GetIntegerv)(GLenum, GLint *);
    void (*GetFloatv)(GLenum, GLfloat *);
    GLboolean (*IsEnabled)(GLenum);
    void (*Enable)(GLenum);
    void (*Disable)(GLenum);
    void (*Viewport)(GLint, GLint, GLsizei, GLsizei);
    void (*ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
    void (*Clear)(GLbitfield);
    void (*BlendFunc)(GLenum, GLenum);
    bool ok = false;
} gl;

template <typename T> bool load(T &fn, const char *name) {
    fn = reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
    return fn != nullptr;
}

bool gl_load() {
    if (gl.ok) return true;
    gl.ok = load(gl.GenTextures, "glGenTextures") && load(gl.DeleteTextures, "glDeleteTextures") &&
            load(gl.BindTexture, "glBindTexture") && load(gl.TexImage2D, "glTexImage2D") &&
            load(gl.TexParameteri, "glTexParameteri") &&
            load(gl.GenFramebuffers, "glGenFramebuffers") &&
            load(gl.DeleteFramebuffers, "glDeleteFramebuffers") &&
            load(gl.BindFramebuffer, "glBindFramebuffer") &&
            load(gl.FramebufferTexture2D, "glFramebufferTexture2D") &&
            load(gl.CheckFramebufferStatus, "glCheckFramebufferStatus") &&
            load(gl.GetIntegerv, "glGetIntegerv") && load(gl.GetFloatv, "glGetFloatv") &&
            load(gl.IsEnabled, "glIsEnabled") && load(gl.Enable, "glEnable") &&
            load(gl.Disable, "glDisable") && load(gl.Viewport, "glViewport") &&
            load(gl.ClearColor, "glClearColor") && load(gl.Clear, "glClear") &&
            load(gl.BlendFunc, "glBlendFunc");
    return gl.ok;
}

/* An offscreen RGBA target sampled without smoothing. */
struct Target {
    GLuint tex = 0, fbo = 0;
    int w = 0, h = 0;
    bool ensure(int nw, int nh) {
        if (tex && w == nw && h == nh) return true;
        release();
        GLint prev_tex = 0, prev_fbo = 0;
        gl.GetIntegerv(kTextureBinding2D, &prev_tex);
        gl.GetIntegerv(kFramebufferBinding, &prev_fbo);
        gl.GenTextures(1, &tex);
        gl.BindTexture(kTexture2D, tex);
        gl.TexImage2D(kTexture2D, 0, (GLint)kRGBA, nw, nh, 0, kRGBA, kUByte, nullptr);
        gl.TexParameteri(kTexture2D, kMinFilter, (GLint)kNearest);
        gl.TexParameteri(kTexture2D, kMagFilter, (GLint)kNearest);
        gl.TexParameteri(kTexture2D, kWrapS, (GLint)kClampEdge);
        gl.TexParameteri(kTexture2D, kWrapT, (GLint)kClampEdge);
        gl.GenFramebuffers(1, &fbo);
        gl.BindFramebuffer(kFramebuffer, fbo);
        gl.FramebufferTexture2D(kFramebuffer, kColor0, kTexture2D, tex, 0);
        const bool ok = gl.CheckFramebufferStatus(kFramebuffer) == kFramebufferComplete;
        gl.BindFramebuffer(kFramebuffer, (GLuint)prev_fbo);
        gl.BindTexture(kTexture2D, (GLuint)prev_tex);
        if (!ok) { release(); return false; }
        w = nw; h = nh;
        return true;
    }
    void release() {
        if (fbo) gl.DeleteFramebuffers(1, &fbo);
        if (tex) gl.DeleteTextures(1, &tex);
        fbo = tex = 0; w = h = 0;
    }
};

/* Draws into a Target with the window's framebuffer and viewport kept. */
struct Bind {
    GLint fbo = 0, vp[4] = {0, 0, 0, 0};
    GLfloat clear[4] = {0, 0, 0, 0};
    GLboolean scissor = 0;
    explicit Bind(const Target &t) {
        gl.GetIntegerv(kFramebufferBinding, &fbo);
        gl.GetIntegerv(kViewport, vp);
        gl.GetFloatv(kColorClearValue, clear);
        scissor = gl.IsEnabled(kScissorTest);
        gl.BindFramebuffer(kFramebuffer, t.fbo);
        gl.Viewport(0, 0, t.w, t.h);
        if (scissor) gl.Disable(kScissorTest);
        gl.ClearColor(0, 0, 0, 0);
        gl.Clear(kColorBufferBit);
    }
    ~Bind() {
        gl.BindFramebuffer(kFramebuffer, (GLuint)fbo);
        gl.Viewport(vp[0], vp[1], vp[2], vp[3]);
        gl.ClearColor(clear[0], clear[1], clear[2], clear[3]);
        if (scissor) gl.Enable(kScissorTest);
    }
};

/* --------------------------------------------------------------- ImGui */
std::string g_font_path;   // <exe>/assets/spyro/SpyroMenu-Pixel.ttf
ImGuiContext *g_ctx = nullptr;
bool g_gl_ready = false;
ImFont *g_label_font = nullptr;
Target g_menu, g_label;

/* Title-screen word size: the game's own words are 11 pixels tall. */
constexpr bool kMenuOnGrid = false;
constexpr float kLabelPx = 31.0f;
/* The font's letters sit further apart than the game's. */
constexpr float kLabelSpacing = -3.0f;
/* PS1 coordinates: centred low on the screen, at Spyro's feet. */
constexpr float kLabelCx = 256.0f, kLabelY = 170.0f, kLabelStep = 18.0f;
constexpr ImU32 kLabelNormal = IM_COL32(255, 231, 206, 255);
constexpr ImU32 kLabelLit = IM_COL32(255, 255, 49, 255);
constexpr ImU32 kLabelShadow = IM_COL32(40, 20, 44, 255);

bool imgui_begin() {
    if (!g_ctx) {
        ImGuiContext *prev = ImGui::GetCurrentContext();
        g_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(g_ctx);
        ImGuiIO &io = ImGui::GetIO();
        io.IniFilename = nullptr;
        ImFontConfig cfg;
        cfg.OversampleH = 1;
        cfg.OversampleV = 1;
        cfg.PixelSnapH = true;
        cfg.GlyphExtraAdvanceX = kLabelSpacing;
        if (!g_font_path.empty()) {
            if (FILE *f = std::fopen(g_font_path.c_str(), "rb")) {
                std::fclose(f);
                g_label_font = io.Fonts->AddFontFromFileTTF(g_font_path.c_str(), kLabelPx, &cfg);
            }
        }
        if (!g_label_font) g_label_font = io.Fonts->AddFontDefault();
        ImGui::SetCurrentContext(prev);
    }
    ImGui::SetCurrentContext(g_ctx);
    if (!g_gl_ready) g_gl_ready = ImGui_ImplOpenGL3_Init(nullptr);
    return g_gl_ready;
}

void imgui_frame(float w, float h) {
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(w, h);
    io.DisplayFramebufferScale = ImVec2(1, 1);
    io.DeltaTime = 1.0f / 60.0f;
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
}

void imgui_end() {
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

/* The targets hold colour already weighted by its alpha (ImGui blends alpha
 * as ONE, ONE_MINUS_SRC_ALPHA into a clear target), so they are laid over the
 * window as premultiplied. */
void premultiplied_blend(const ImDrawList *, const ImDrawCmd *) { gl.BlendFunc(kOne, kOneMinusSrcAlpha); }

void composite(ImDrawList *dl, const Target &t, ImVec2 p0, ImVec2 p1) {
    dl->AddCallback(premultiplied_blend, nullptr);
    dl->AddImage((ImTextureID)(intptr_t)t.tex, p0, p1, ImVec2(0, 1), ImVec2(1, 0));
    dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
}

/* Where the game's 512x240 picture lies in the window: 4:3 (16:9 on
 * widescreen frames), fitted, with the rows hidden by "Hide black borders"
 * pushed off the top and bottom. */
void game_rect(int w, int h, ImVec2 &p0, ImVec2 &p1) {
    const float ax = spyro_ws_wide_now && spyro_ws_wide_now() ? 16.0f : 4.0f;
    const float ay = ax == 16.0f ? 9.0f : 3.0f;
    float gw = (float)w, gh = (float)h;
    if (gw * ay > gh * ax) gw = gh * ax / ay; else gh = gw * ay / ax;
    const float x0 = ((float)w - gw) * 0.5f, y0 = ((float)h - gh) * 0.5f;
    const int crop = std::clamp(g_psx_display_crop_rows, 0, 100);
    const float row = gh / (240.0f - 2.0f * (float)crop);
    p0 = ImVec2(x0, y0 - (float)crop * row);
    p1 = ImVec2(x0 + gw, p0.y + 240.0f * row);
}

void draw_text_at(const char *text, float cx, float y, ImU32 col) {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 size = g_label_font->CalcTextSizeA(kLabelPx, FLT_MAX, 0.0f, text);
    const ImVec2 at(std::floor(cx - size.x * 0.5f), y);
    dl->AddText(g_label_font, kLabelPx, ImVec2(at.x + 1, at.y + 1), kLabelShadow, text);
    dl->AddText(g_label_font, kLabelPx, at, col, text);
}

/* The title entries, top to bottom; lit is the entry number (1-based) or 0. */
void draw_label(int lit) {
    const char *const entries[] = {"Multiplayer", "Settings"};
    for (int i = 0; i < 2; ++i)
        draw_text_at(entries[i], kLabelCx, kLabelY + kLabelStep * (float)i, lit == i + 1 ? kLabelLit : kLabelNormal);
}

/* "Loading..." where the game's memory card message would be: shown while
 * spyro_title.c keeps hiding that message (its count moved recently). */
struct Loading { uint32_t seq = 0; double changed = -1.0; } g_loading;
constexpr double kLoadingHoldS = 0.12;
/* From the top the game gives its message to our line top (the font's line
 * box starts ~14 rows above its capitals), in PS1 rows. */
constexpr float kLoadingDy = -13.0f;

bool loading_visible(float *cx, float *y) {
    uint32_t seq = 0, x = 0, top = 0;
    if (!spyro_title_loading(&seq, &x, &top)) { g_loading.changed = -1.0; return false; }
    const double now = (double)SDL_GetTicks() / 1000.0;
    if (seq != g_loading.seq) { g_loading.seq = seq; g_loading.changed = now; }
    if (g_loading.changed < 0 || now - g_loading.changed > kLoadingHoldS) return false;
    (void)x;                  /* the message is wider than one word cell: */
    *cx = 256.0f;             /* centre it on the panel, centred on screen */
    *y = (float)top + kLoadingDy;
    return true;
}

/* Names over the other players' Spyros (spyro_mp.c gives where each was
 * drawn, in the game's 512x240 picture). */
constexpr int kMaxTags = 16;
constexpr float kTagHead = 330.0f;     /* world units from Spyro's origin to above his horns */
constexpr float kTagFarthest = 14000;  /* no name past this camera depth */
struct Tags { int n = 0; float x[kMaxTags], y[kMaxTags], z[kMaxTags]; char name[kMaxTags][16]; };

void draw_tags(const Tags &t) {
    for (int i = 0; i < t.n; ++i) {
        if (t.z[i] > kTagFarthest || !t.name[i][0]) continue;
        const float lift = 341.0f * kTagHead / t.z[i];   /* GTE H = 341 */
        draw_text_at(t.name[i], t.x[i], t.y[i] - lift - 16.0f, kLabelNormal);
    }
}

void pixel_draw(void *ctx, int w, int h, const PsxMenuProvider *menu) {
    /* The menu on the 240-line grid is not decided yet (kMenuOnGrid). */
    const bool open = kMenuOnGrid && menu->is_open && menu->is_open(ctx);
    const bool menu_up = menu->is_open && menu->is_open(ctx);
    const int label = menu_up ? -1 : spyro_title_options_label();
    float load_cx = 0, load_y = 0;
    const bool loading = !menu_up && loading_visible(&load_cx, &load_y);
    Tags tags;
    if (!menu_up) tags.n = spyro_mp_tags(tags.x, tags.y, tags.z, tags.name, kMaxTags);
    if ((!open && label < 0 && !loading && tags.n == 0) || w <= 0 || h <= 0 || !gl_load()) {
        menu->draw(ctx, w, h);
        return;
    }
    ImGuiContext *prev = ImGui::GetCurrentContext();
    if (!imgui_begin()) {
        ImGui::SetCurrentContext(prev);
        menu->draw(ctx, w, h);
        return;
    }
    bool have_menu = false, have_label = false;
    if (open) {
        /* 240 lines, like the game; columns follow the window's shape. */
        const int th = 240, tw = std::max(1, (int)std::lround((double)w * th / h));
        if (g_menu.ensure(tw, th)) {
            Bind b(g_menu);
            ImGui::SetCurrentContext(prev);
            menu->draw(ctx, tw, th);
            ImGui::SetCurrentContext(g_ctx);
            have_menu = true;
        }
    } else if (g_label.ensure(512, 240)) {
        Bind b(g_label);
        imgui_frame(512, 240);
        if (label >= 0) draw_label(label);
        if (loading) draw_text_at("Loading...", load_cx, load_y, kLabelNormal);
        draw_tags(tags);
        imgui_end();
        have_label = true;
    }
    imgui_frame((float)w, (float)h);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    if (have_label) {
        ImVec2 p0, p1;
        game_rect(w, h, p0, p1);
        composite(dl, g_label, p0, p1);
    }
    if (have_menu) composite(dl, g_menu, ImVec2(0, 0), ImVec2((float)w, (float)h));
    imgui_end();
    ImGui::SetCurrentContext(prev);
    if (open && !have_menu) menu->draw(ctx, w, h);
}

/* Registered before the game window opens; fonts come from
 * <exe>/assets/spyro, where the game's CMakeLists.txt stages them. */
struct Install {
    Install() {
        if (const char *base = SDL_GetBasePath()) g_font_path = std::string(base) + "assets/spyro/SpyroMenu-Pixel.ttf";
        spyro_menu_draw_hook = pixel_draw;
        g_host_osd_toasts_muted = 1;  /* setting changes show in the menu itself */
    }
} g_install;

}  // namespace
#endif
