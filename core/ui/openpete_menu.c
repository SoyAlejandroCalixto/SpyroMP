// core/ui/openpete_menu.c - in-game settings menu state + logic.
// See openpete_menu.h.
//
// Every value row writes through the setter of the knob registry row it names
// (ROW_SURFACE), the setter the dev overlay's row writes through, so the menu
// and the overlay change a setting by one path. Those setters are
// presentation and pacing state, never gameplay-readable RAM, with one
// deliberate exception: FREECAM's row raises the free camera's engage request
// (the F key's), an opt-in gameplay-state divergence by design
// (openpete_freecam.h). This file is state + apply; the
// panel is drawn by the native renderer and the row glyphs by the text-moby
// builder, both reading the layout and row strings defined here.

#include "openpete_menu.h"
#include "openpete_player_colour.h"
#include "openpete.h"                /* openpete_options_t, openpete_set_render_fps */
#include "openpete_native_render.h"  /* set_aspect / set_ssaa / set_vsync */
#include "openpete_log.h"
#include "openpete_settings_save.h" /* autosave of the persisted rows */
#include "openpete_osd.h"           /* announce every change the player makes */
#include "openpete_freecam.h"        /* freecam active (FREECAM row re-sync) */
#include "openpete_knobs.h"          /* the registry rows the value rows write */
#include "openpete_mods.h"           /* loaded-mod enumeration (MOD rows) */
#include "openpete_launcher.h"        /* EXIT GAME back to the launcher */
#include "no_lod.h"         /* openpete_no_lod_wanted, openpete_fog_mode_pinned */
#include "openpete_host_input.h"     /* the published mouse snapshot */
#include "openpete_host_mouse.h"     /* totals, ownership, probe */
#include "openpete_devui.h"
#include "openpete_keymap.h"         /* CONTROLS: the pad actions' sources */
#include "openpete_rebind.h"         /* CONTROLS: capture, remove, restore */
#include "openpete_state_keys.h"     /* ADVANCED: the save-state keys switch */

#include <SDL3/SDL.h>               /* the typed-text spinlock */
#include <math.h>
#include <stddef.h>
#include "openpete_disc_image.h"   /* disc_image_has_language */
#include "openpete_language.h"     /* openpete_tr */
#include <stdio.h>
#include <ctype.h>
#include <string.h>

/* --- rows ---------------------------------------------------------------- */
enum { ROW_DISPLAY, ROW_ASPECT, ROW_FPS, ROW_FOV, ROW_SHOWFPS, ROW_VSYNC, ROW_SSAA,
       ROW_WOBBLE, ROW_PIXEL, ROW_TEXMAP, ROW_DITHER, ROW_LOD, ROW_FOG, ROW_LANG,
       ROW_VISUAL, ROW_PREFS, ROW_CUSTOMIZE, ROW_CONTROLS, ROW_ADVANCED, ROW_QUIT,
       ROW_COUNT,
       /* MODSEL/MODEN are parked past ROW_COUNT: hidden from display +
        * navigation, but their plumbing stays live and compiled - the case
        * labels below and the mod enumeration. Move a row back before
        * ROW_COUNT (and restore its ROW_LABEL entry) to re-show it.
        * FREECAM is parked too: the ADVANCED page shows it. */
       ROW_MODSEL, ROW_MODEN, ROW_FREECAM };

static const char* const ROW_LABEL[ROW_COUNT] = {
    "WINDOW MODE", "ASPECT", "FPS LIMIT", "FOV", "SHOW FPS", "VSYNC", "SSAA", "WOBBLE",
    "PIXELATION", "TEXTURES", "DITHER", "LOD", "FOG", "LANGUAGE", "DISPLAY", "PREFERENCES",
    "CUSTOMIZE",
    "CONTROLS", "CHEATS", "EXIT GAME",
};


/* Per row: the id, which is also the OSD coalescing key, the knob registry
 * row the row moves (NULL for the action rows and the mod rows), a hint
 * naming what the row changes, written in the glyph set notify_row
 * documents, and whether a change is saved to openpete.toml. FREECAM is a
 * session toggle: saving it would start the next launch with Spyro frozen
 * under the free camera. The key is
 * NAMED, not indexed, because the hotkeys that front the same settings (L,
 * F, Alt+Enter) raise their toasts from run.c and native_render.c and must
 * land on the SAME toast - a player who flips LOD with the key and then with
 * the row should see one toast repaint, not two stack. Indexed by row through ROW_MODEN, the parked rows included; the
 * surface dump reads it through openpete_menu_surface_row. */
static const struct { const char* id; const char* knob; const char* hint; int persist; }
ROW_SURFACE[ROW_FREECAM + 1] = {
    [ROW_DISPLAY] = { "menu.display",    "fullscreen",       "Play in a window or in fullscreen.",                    1 },
    [ROW_ASPECT]  = { "menu.aspect",     "aspect",           "The shape of the picture. Auto follows your window or screen.",          1 },
    [ROW_FPS]     = { "menu.fps",        "render_fps",       "How many pictures are drawn each second. Higher is smoother but asks more of your graphics card.",               1 },
    [ROW_FOV]     = { "menu.fov",        "fov",              "How wide the camera sees. Default keeps the view of the original game.",                1 },
    [ROW_SHOWFPS] = { "menu.showfps",    "perf_stats",       "Show the frames per second in a corner of the screen.",               1 },
    [ROW_VSYNC]   = { "menu.vsync",      "vsync",            "Wait for the screen before showing each picture. Removes tearing and may add a little delay.",            1 },
    [ROW_SSAA]    = { "menu.ssaa",       "ssaa",             "Draw at a higher resolution and scale it down. Smoother edges, at a high cost for your graphics card.",           1 },
    [ROW_WOBBLE]  = { "menu.wobble",     "vertex_precision", "Make shapes tremble as they move, like on the original PlayStation.",      1 },
    [ROW_PIXEL]   = { "menu.pixelation", "raster_quantize",  "Draw the game with big pixels, like on the original PlayStation.",    1 },
    [ROW_TEXMAP]  = { "menu.texmap",     "texture_mapping",  "Choose between corrected textures and the warped textures of the original PlayStation.",           1 },
    [ROW_DITHER]  = { "menu.dither",     "dither",           "Use the reduced colours and dot pattern of the original PlayStation.",            1 },
    [ROW_LOD]     = { "menu.lod",        "lod",              "Keep full detail at any distance, or simplify what is far away like the original game.", 1 },
    [ROW_FOG]     = { "menu.fog",        "fog",              "Fade distant scenery like the original game.",                            1 },
    [ROW_LANG]    = { "menu.language",   NULL,               "The language of the texts and voices of the game. Each player in a room can use their own.",  0 },
    [ROW_VISUAL]  = { "menu.visual",     NULL,               "Screen, picture quality and the original PlayStation look.",                    0 },
    [ROW_PREFS]   = { "menu.prefs",      NULL,               "Language, frame rate and camera view.",             0 },
    [ROW_CUSTOMIZE] = { "menu.customize", NULL,              "Your name and the colour of your Spyro. Everyone in the room sees them.",  0 },
    [ROW_CONTROLS] = { "menu.controls",  NULL,               "Choose the key and the controller button of each action.",                 0 },
    [ROW_ADVANCED] = { "menu.advanced",  NULL,               "Extra commands for your room, abilities and testing tools.",     0 },
    [ROW_QUIT]    = { "menu.quit",       NULL,               "Close the game and go back to your desktop.",                           0 },
    [ROW_COUNT]   = { NULL,              NULL,               NULL,                                      0 },
    [ROW_MODSEL]  = { "menu.modsel",     NULL,               "CHOOSE A MOD",                            0 },
    [ROW_MODEN]   = { "menu.moden",      NULL,               "TURN THE MOD ON OR OFF",                  0 },
    [ROW_FREECAM] = { "menu.freecam",    "freecam",          "FLY THE CAMERA FREELY",                   0 },
};

int openpete_menu_surface_row(int i, openpete_menu_surface_t* out) {
    const int row = (i < ROW_COUNT) ? i : i + 1;   /* skip the ROW_COUNT gap */
    if (i < 0 || row > ROW_FREECAM) return -1;
    out->id        = ROW_SURFACE[row].id;
    out->knob      = ROW_SURFACE[row].knob;
    out->hint      = ROW_SURFACE[row].hint;
    out->displayed = row < ROW_COUNT;
    return 0;
}

/* EXIT is a CENTERED row: no value column, its label spans the panel centre
 * (openpete_menu_row_centered), and it sits below a gap so it reads as an
 * action separate from the settings above it.
 *
 * It arms on the first press and quits on the second. "Increase value" is the
 * same input the player uses on every other row (Right / d-pad / cross) and the
 * cursor wraps, so a one-press exit sits one stray keypress away from throwing
 * out the progress since their last save. Moving the cursor disarms. */
static int s_quit_armed;

static int lang_current(void);
static void lang_change(void);

/* Aspect presets (label + width/height). */
static const struct { const char* label; float wh; } s_aspect[] = {
    { "AUTO",  0.0f          },   /* follow the window/fullscreen shape (default) */
    { "4:3",   4.0f  / 3.0f  },
    { "16:10", 16.0f / 10.0f },
    { "16:9",  16.0f / 9.0f  },
    { "21:9",  21.0f / 9.0f  },
    { "32:9",  32.0f / 9.0f  },
};
#define N_ASPECT ((int)(sizeof(s_aspect) / sizeof(s_aspect[0])))

/* FOV ladder: index 0 = the game's projection (setter 0), then vertical
 * degrees in 5° steps over the flag's [30,120] range. */
#define FOV_MIN 30
#define FOV_MAX 120
#define FOV_STEP 5
#define N_FOV (1 + (FOV_MAX - FOV_MIN) / FOV_STEP)
/** @brief Map an FOV ladder index to the vertical field of view in degrees.
 *
 * @param idx The ladder index; index 0 or below selects the game's projection.
 * @return 0 for the game's projection, else FOV_MIN + (idx - 1) * FOV_STEP. */
static float fov_val(int idx) { return idx <= 0 ? 0.0f : (float)(FOV_MIN + (idx - 1) * FOV_STEP); }

/* Ladder stops at OPENPETE_SSAA_MAX - 8X/16X ask for more render-target VRAM
 * than an 8GB card has (see openpete.h). 3X is a genuine rung, not a
 * power-of-two gap-filler: the resolve pass box-filters the exact NxN source
 * block, so an odd factor is as well defined as an even one, and 3X costs
 * ~44% less render-target area than 4X.
 *
 * Factor 1 reads OFF, not "1X": it is not a supersampling amount but the
 * absence of one - no supersampled target, no resolve pass. (The PIXELATION
 * ladder below spells its own no-op step the same way, where 1X IS a
 * setting.) */
static const int   s_ssaa_vals[]   = { 1, 2, 3, 4 };
static const char* s_ssaa_labels[] = { "OFF", "2X", "3X", "4X" };
#define N_SSAA ((int)(sizeof(s_ssaa_vals) / sizeof(s_ssaa_vals[0])))

/* The PS1-look pair is two independent rows, each driving one setter, so the
 * menu offers the whole space the CLI knobs do:
 *   WOBBLE     - the integer-grid vertex snap (--vertex-precision), ON/OFF.
 *   PIXELATION - the scene point-resample (--raster-quantize N), OFF or a
 *                multiplier of the 512x240 PSX raster.
 * Snapping without quantizing leaves the snap's residual hairline cracks
 * visible; quantizing without snapping is a pixelated image with smooth
 * vertex motion. Both are reachable, neither row writes the other's setter.
 *
 * The ladder stops at 16X, the maximum --raster-quantize accepts. */
static const int   s_pix_vals[]   = { 0, 1, 2, 4, 8, 16 };
static const char* s_pix_labels[] = { "OFF", "1X", "2X", "4X", "8X", "16X" };
#define N_PIX ((int)(sizeof(s_pix_vals) / sizeof(s_pix_vals[0])))

/* FPS ladder: fixed entries, whatever the monitor refresh. The final entry is an
 * UNLIMITED sentinel: a render-fps so high the wall-clock pacer never sleeps on
 * the render deadline, so presenting is GPU-bound (uncapped). It's a normal
 * render-fps value to the pacer - the sim still ticks at its fixed ~29.913 Hz;
 * only presentation is uncapped (subject to vsync). Displayed as "UNLIMITED". */
#define FPS_UNLIMITED 1000000
static const int s_fps_vals[] = { 30, 60, 90, 120, 144, 240, FPS_UNLIMITED };
#define N_FPS ((int)(sizeof(s_fps_vals) / sizeof(s_fps_vals[0])))

/* --- live selection ------------------------------------------------------ */
static int s_open       = 0;
static int s_cursor     = 0;
static int s_aspect_idx = 0;   /* AUTO     */
static int s_fov_idx    = 0;   /* default  */
static int s_fps_idx    = 0;   /* first ladder entry (30) */
static int s_showfps_idx = 1;  /* ON - mirrors the live vk FPS overlay */
static int s_vsync_idx  = 1;   /* ON       */
static int s_ssaa_idx   = 0;   /* 1X       */
static int s_wobble_idx = 0;   /* OFF - re-synced from the live snap on open */
static int s_pixel_idx  = 0;   /* OFF - re-synced from the live quantize on open */
static int s_texmap_idx = 0;   /* CORRECT (perspective) - re-synced from the live mode on open */
static int s_dither_idx = 0;   /* OFF - re-synced from the live flag on open */
static int s_lod_idx    = 0;   /* ORIGINAL */
static int s_freecam_idx = 0;  /* OFF - re-synced from the live state on open */
static unsigned s_tick  = 0;   /* wobble/shimmer phase (draw step) */

/* --- helpers ------------------------------------------------------------- */
/** @brief Reduce an index into [0, n), wrapping negatives from the top.
 *
 * @param i The index, any sign.
 * @param n The range length.
 * @return i modulo n in [0, n); 0 when n is 0 or less. */
static int wrap_idx(int i, int n) {
    if (n <= 0) return 0;
    i %= n;
    if (i < 0) i += n;
    return i;
}

/** @brief Spell a two-state row's value.
 *
 * @param v The row's state.
 * @return "ON" for non-zero, else "OFF". */
static const char* on_off(int v) { return v ? "ON" : "OFF"; }

/** @brief Find the entry of a ladder nearest to a value, for seeding a row.
 *
 * Ties go to the earlier entry.
 * @param vals The ladder.
 * @param n The ladder's length.
 * @param want The value to match.
 * @return The index of the nearest entry; 0 when n is 0 or less. */
static int nearest_idx(const int* vals, int n, int want) {
    int best = 0, bestd = -1;
    for (int i = 0; i < n; i++) {
        int d = vals[i] - want; if (d < 0) d = -d;
        if (bestd < 0 || d < bestd) { bestd = d; best = i; }
    }
    return best;
}

/** @brief Read the WOBBLE row's index from the chosen vertex precision.
 *
 * Each row re-seeds from its own live setting when the menu opens.
 * @return 1 while integer vertex precision is chosen, else 0. */
static int wobble_idx_from_live(void) {
    return openpete_native_get_vertex_precision() ? 1 : 0;
}

/** @brief Read the PIXELATION row's index from the live raster quantize multiplier.
 *
 * A multiplier off the ladder (a CLI or dev-overlay 3x) shows its nearest
 * entry and is rewritten only when the row is stepped.
 * @return The index of the nearest ladder entry. */
static int pixel_idx_from_live(void) {
    return nearest_idx(s_pix_vals, N_PIX, openpete_native_get_raster_quantize());
}

/* Mod menu rows: MOD cycles the loaded-mod selection;
 * MOD ENABLED shows + live-toggles the selected mod (applied at the
 * next tick boundary by the loader). Data comes straight from the
 * loader enumeration - zero mods shows NONE and the rows no-op. */
static int s_modsel_idx = 0;

/* FOG row entries, in the knob registry fog row's order: AUTO follows the
 * LOD mode (openpete_fog_mode_pinned() == OPENPETE_FOG_AUTO), the rest pin
 * openpete_fog_mode_t 0..2. Entry = pinned mode + 1. */
static const char* const s_fog_labels[] = { "AUTO", "ORIGINAL", "PER-PIXEL", "OFF" };
#define N_FOG ((int)(sizeof(s_fog_labels) / sizeof(s_fog_labels[0])))

/** @brief Read the FOG row's entry from the live fog pin.
 *
 * The row keeps no shadow index, so the --fog flag, the dev overlay's Fog row
 * and a config load all show here without a re-seed.
 * @return 0 while the fog form follows the LOD mode, else the pinned mode + 1. */
static int fog_idx_from_live(void) {
    return wrap_idx(openpete_fog_mode_pinned() + 1, N_FOG);
}

/** @brief Spell a row's current value for the glyph builder, the OSD, and the log.
 *
 * DISPLAY and MOD ENABLED read live state; FOV shows DEFAULT or both angles
 * for the live aspect; EXIT is empty. An unknown row reads "?".
 * @param row The row index.
 * @param buf Scratch space for formatted values.
 * @param buflen Size of @p buf in bytes.
 * @return A static string or @p buf. */
static const char* value_str(int row, char* buf, int buflen) {
    switch (row) {
    /* DISPLAY reads the LIVE window state each frame (no shadow index) - like
     * MOD ENABLED - so Alt+Enter can never leave it stale. */
    case ROW_DISPLAY:
        return openpete_native_fullscreen_active() ? "FULLSCREEN" : "WINDOWED";
    case ROW_ASPECT: return s_aspect[s_aspect_idx].label;
    case ROW_FOV: {
        /* Both angles for the live aspect: the vertical is the setting, the
         * horizontal follows Hor+. The default reads DEFAULT, the value column
         * being too narrow for the game's own pair as well. */
        if (s_fov_idx <= 0) return "DEFAULT";
        double v = 0.0, h = 0.0;
        openpete_native_fov_angles(&v, &h);
        snprintf(buf, (size_t)buflen, "%.0fV %.0fH", v, h);
        return buf;
    }
    case ROW_FPS: {
        int v = (s_fps_idx < N_FPS) ? s_fps_vals[s_fps_idx] : 0;
        if (v >= FPS_UNLIMITED) return "UNLIMITED";
        /* tiny itoa (no snprintf dependency needed, but it's available) */
        snprintf(buf, (size_t)buflen, "%d", v);
        return buf;
    }
    case ROW_SHOWFPS:  return on_off(s_showfps_idx);
    case ROW_VSYNC:    return on_off(s_vsync_idx);
    case ROW_SSAA:     return s_ssaa_labels[s_ssaa_idx];
    case ROW_WOBBLE:   return on_off(s_wobble_idx);
    case ROW_PIXEL:    return s_pix_labels[s_pixel_idx];
    case ROW_TEXMAP:   return s_texmap_idx ? "AFFINE" : "CORRECT";
    case ROW_DITHER:   return s_dither_idx ? "15-BIT" : "OFF";
    case ROW_LOD: return s_lod_idx ? "EXTENDED" : "ORIGINAL";
    case ROW_FOG:      return s_fog_labels[fog_idx_from_live()];
    case ROW_LANG:     return lang_current() ? "SPANISH" : "ENGLISH";
    case ROW_FREECAM:  return on_off(s_freecam_idx);
    case ROW_ADVANCED: return "";   /* centered: the label IS the row */
    case ROW_CONTROLS: return "";
    case ROW_VISUAL:   return "";
    case ROW_PREFS:    return "";
    case ROW_CUSTOMIZE: return "";
    case ROW_QUIT:     return "";   /* centered: the label IS the row */
    case ROW_MODSEL: {
        const char* id = openpete_mods_id(s_modsel_idx);
        return id ? id : "NONE";
    }
    case ROW_MODEN: {
        const char* id = openpete_mods_id(s_modsel_idx);
        if (!id) return "-";
        return on_off(openpete_mods_is_enabled(id));
    }
    default:           return "?";
    }
}

/** @brief Announce a row's current value on the OSD as "LABEL: VALUE", or the label alone when the value is empty.
 *
 * Coalesced per row through the row's ROW_SURFACE id, so holding Right through
 * the FPS ladder repaints one toast instead of stacking a dozen, and the
 * hotkeys that front the same settings repaint the same toast. Every string
 * is authored inside the glyph set the game's own text mobys cover (0-9 A-Z
 * % / ? + ^ . ' and a faked colon); anything outside it renders as a space.
 * A row outside [0, ROW_COUNT) is ignored.
 * @param row The row index. */
static void notify_row(int row) {
    char vb[16];
    if (row < 0 || row > ROW_FREECAM || row == ROW_COUNT) return;
    const char* kb = ROW_SURFACE[row].id;
    const char* label = row < ROW_COUNT ? ROW_LABEL[row] : row == ROW_FREECAM ? "FREECAM" : "";
    const char* value = value_str(row, vb, sizeof vb);
    if (value && *value) openpete_osd_notify("host", kb, 0, "%s: %s", openpete_tr(label), openpete_tr(value));
    else                 openpete_osd_notify("host", kb, 0, "%s", openpete_tr(label));
}

/** @brief Log a row's label and value under the "menu" channel.
 *
 * @param what The event name printed before the row, such as "opened".
 * @param row The row index. */
static void log_row(const char* what, int row) {
    char vb[16];
    OPL_INFO_F("menu", "%s: [%s] = %s", what, row < ROW_COUNT ? ROW_LABEL[row] : ROW_SURFACE[row].id,
               value_str(row, vb, sizeof vb));
}

/** @brief Log the cursor row's label and value under the "menu" channel.
 *
 * @param what The event name printed before the row, such as "opened". */
static int s_page;   /* MENU_PAGE_*; the sub-pages are defined further down */

/* The settings rows are spread over three pages: the main page lists the
 * sections, VISUAL and PREFERENCES list the value rows. Each table maps a
 * page's visible index to its ROW_* row; -1 is the page's BACK row. */
static const int SET_MAIN[] = { ROW_VISUAL, ROW_PREFS, ROW_CONTROLS, ROW_ADVANCED, ROW_QUIT };
/* With the online mod, CHEATS is a section of Room Setup instead, and the
 * player has a name and a colour. */
static const int SET_MAIN_MOD[] = { ROW_CUSTOMIZE, ROW_VISUAL, ROW_PREFS, ROW_CONTROLS, ROW_QUIT };
static const int SET_VIS[]  = { ROW_DISPLAY, ROW_ASPECT, ROW_VSYNC, ROW_SSAA, ROW_WOBBLE, ROW_PIXEL,
                                ROW_TEXMAP, ROW_DITHER, ROW_LOD, ROW_FOG, -1 };
static const int SET_PREF[] = { ROW_FPS, ROW_SHOWFPS, ROW_FOV, -1 };
static const int SET_PREF_MOD[] = { ROW_LANG, ROW_FPS, ROW_SHOWFPS, ROW_FOV, -1 };   /* the mod speaks the other language */
#define N_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))

/** @brief The settings-family table of the current page, or NULL on another page. */
static const int* set_table(int* n) {
    switch (s_page) {
    case MENU_PAGE_SETTINGS:
        if (openpete_mods_is_enabled("spyro-mp")) { *n = N_OF(SET_MAIN_MOD); return SET_MAIN_MOD; }
        *n = N_OF(SET_MAIN); return SET_MAIN;
    case MENU_PAGE_VISUAL:   *n = N_OF(SET_VIS);  return SET_VIS;
    case MENU_PAGE_PREFS:
        if (openpete_mods_is_enabled("spyro-mp")) { *n = N_OF(SET_PREF_MOD); return SET_PREF_MOD; }
        *n = N_OF(SET_PREF); return SET_PREF;
    default:                 *n = 0;              return NULL;
    }
}

/** @brief The ROW_* row at a visible index of a settings-family page; -1 for BACK, -2 off the page. */
static int set_row(int i) {
    int n;
    const int* t = set_table(&n);
    return (t && i >= 0 && i < n) ? t[i] : -2;
}

/** @brief The visible index of a ROW_* row on the main settings page. */
static int set_main_index(int row) {
    const int mod = openpete_mods_is_enabled("spyro-mp");
    const int* t = mod ? SET_MAIN_MOD : SET_MAIN;
    for (int i = 0; i < (mod ? N_OF(SET_MAIN_MOD) : N_OF(SET_MAIN)); i++)
        if (t[i] == row) return i;
    return 0;
}

static int set_family(void) {
    return s_page == MENU_PAGE_SETTINGS || s_page == MENU_PAGE_VISUAL || s_page == MENU_PAGE_PREFS;
}

static void log_page_state(const char* what);
static void log_state(const char* what) {
    if (!set_family() || set_row(s_cursor) < 0) log_page_state(what);
    else log_row(what, set_row(s_cursor));
}

/** @brief Log and toast a row the menu changed, at the drain that applied the row's write.
 *
 * openpete_menu_adjust queues this call behind the row's write
 * (knob_request_call runs requests in queue order), so value_str's live
 * reads (FOV's angles, the FOG pin) see the value the write set rather than
 * the one before it.
 * @param arg The row index, an int.
 * @param w The writer (unused). */
static void announce_row(const void* arg, knob_writer_t w) {
    int row = 0;
    (void)w;
    memcpy(&row, arg, sizeof row);
    log_row("set", row);
    notify_row(row);
}

/** @brief Queue a write of the knob registry row a menu row names; the host loop's next drain applies it through the row's setter.
 *
 * A row the build compiles out, a restart-only row, or a full request
 * queue is logged and changes nothing.
 * @param row The menu row index; its ROW_SURFACE knob names the registry row.
 * @param v The value in the registry row's vocabulary (an enum row's index).
 * @return 0 when the write was queued, else -1. */
static int menu_row_write(int row, double v) {
    const char* id = ROW_SURFACE[row].knob;
    knob_desc_t* k = knob_registry_find(id);
    if (!k || k->mut != KNOB_LIVE || !k->set_num ||
        knob_request_num(k, v, knob_writer(KNOB_WRITER_MENU)) != 0) {
        OPL_WARN_F("menu", "%s: row %s refused %g", ROW_SURFACE[row].id, id ? id : "-", v);
        return -1;
    }
    return 0;
}

/** @brief Perform the EXIT row once it is armed twice: return to the launcher and request a cooperative shutdown.
 *
 * The host-fiber loop drains and tears down on its next iteration, so the
 * memory card flushes like any other exit. A session picked on the
 * launcher's game page then starts the launcher again
 * (openpete_launcher_return_request). The quit row's fire cancels that
 * return, so this row does not write it. */
static void exit_game(void) {
    if (s_quit_armed < 2) return;
    OPL_INFO_F("menu", "%s", "exit requested");
    (void)openpete_launcher_return_request();   /* host-control: exempt: the launcher return */
    openpete_request_shutdown();                /* host-control: exempt: the launcher return */
}

/** @brief Write a row's selected value through its registry row, or perform the row's action.
 *
 * DISPLAY writes the opposite of the live window state, which the fullscreen
 * row's setter turns into the toggle request Alt+Enter raises; FOG writes the
 * entry @p step away from the live pin; FREECAM writes the engage request,
 * which the camera site applies only when it differs from the live state.
 * The other value rows write the entry their shadow index selects. ADVANCED
 * and EXIT act (open the page, exit_game); the mod rows apply nothing here:
 * their adjust step sets the live state directly. A row whose ROW_SURFACE
 * persist flag is set marks its knob for the settings writer, which saves it
 * after the debounce interval, on menu close or at shutdown; DISPLAY is
 * marked too, since the writer reads the window state the request has
 * settled by then.
 * @param row The row index.
 * @param step The adjust direction, +1 or -1; FOG reads it. */
static void apply_row(int row, int step) {
    double v;
    switch (row) {
    case ROW_DISPLAY:  v = openpete_native_fullscreen_active() ? 0.0 : 1.0;   break;
    case ROW_ASPECT:   v = s_aspect_idx;                                     break;
    case ROW_FOV:      v = fov_val(s_fov_idx);                               break;
    case ROW_FPS:      v = s_fps_vals[s_fps_idx];                            break;
    /* SHOW FPS is the two-state view of the stats level: on restores the
     * last non-off level, so a toggle never demotes a detailed readout. */
    case ROW_SHOWFPS:
        v = s_showfps_idx ? openpete_native_perf_stats_last() : OPENPETE_PERF_OFF;
        break;
    case ROW_VSYNC:    v = s_vsync_idx;                                      break;
    case ROW_SSAA:     v = s_ssaa_idx;    /* the registry ladder is s_ssaa_vals */ break;
    case ROW_WOBBLE:   v = s_wobble_idx;                                     break;
    case ROW_PIXEL:    v = s_pix_vals[s_pixel_idx];                          break;
    /* Queued: the renderer re-bakes its pipelines at a later present (a
     * one-time device-idle hitch); the value string reads the local index. */
    case ROW_TEXMAP:   v = s_texmap_idx;                                     break;
    case ROW_DITHER:   v = s_dither_idx;                                     break;
    case ROW_LOD:      v = s_lod_idx;                                        break;
    /* Entry 0 unpins (OPENPETE_FOG_AUTO): the fog form follows LOD again. */
    case ROW_FOG:      v = wrap_idx(fog_idx_from_live() + step, N_FOG);      break;
    case ROW_FREECAM:  v = s_freecam_idx;                                    break;
    case ROW_LANG:     return;   /* lang_change saved it */
    case ROW_VISUAL:   openpete_menu_open_page(MENU_PAGE_VISUAL);   return;
    case ROW_PREFS:    openpete_menu_open_page(MENU_PAGE_PREFS);    return;
    case ROW_ADVANCED: openpete_menu_open_page(MENU_PAGE_ADVANCED); return;
    case ROW_CUSTOMIZE: openpete_menu_open_page(MENU_PAGE_CUSTOMIZE); return;
    case ROW_CONTROLS: openpete_menu_open_page(MENU_PAGE_CONTROLS); return;
    case ROW_QUIT:     exit_game();     return;
    default:           return;
    }
    (void)menu_row_write(row, v);
    if (ROW_SURFACE[row].persist)
        openpete_settings_save_mark(ROW_SURFACE[row].knob);
}

/* --- public -------------------------------------------------------------- */
void openpete_menu_init(const openpete_options_t* opts) {
    if (!opts) return;

    /* Aspect: nearest FIXED preset to an explicit launch --aspect (the i=1
     * start skips the AUTO entry - its 0.0 sentinel isn't a ratio); unset /
     * `--aspect auto` -> AUTO (follow the window, the default). */
    if (opts->aspect_w_over_h > 0.0f) {
        int best = 1; float bestd = -1.0f;
        for (int i = 1; i < N_ASPECT; i++) {
            float d = s_aspect[i].wh - opts->aspect_w_over_h;
            if (d < 0.0f) d = -d;
            if (bestd < 0.0f || d < bestd) { bestd = d; best = i; }
        }
        s_aspect_idx = best;
    } else {
        s_aspect_idx = 0;   /* AUTO */
    }
    /* FOV: nearest ladder step to the launch --fov (0 = the game's projection). */
    if (opts->fov_deg > 0.0f) {
        int i = (int)((opts->fov_deg - (float)FOV_MIN) / (float)FOV_STEP + 0.5f) + 1;
        s_fov_idx = i < 1 ? 1 : (i >= N_FOV ? N_FOV - 1 : i);
    } else {
        s_fov_idx = 0;
    }

    /* FPS: exact/nearest in the ladder, seeded from the LIVE pacer target -
     * the host pacer resolves the --render-fps default (display refresh when
     * unset, windowed) and publishes it before this init, so opts->render_fps may
     * still hold the -1 sentinel. 0 = legacy match-sim -> the 30 entry. */
    {
        int live_fps = openpete_get_render_fps();
        s_fps_idx = nearest_idx(s_fps_vals, N_FPS,
                                live_fps > 0 ? live_fps : 30);
    }

    /* VSync: -1 (unset) defaults to ON (FIFO); 0/1 as given. */
    s_vsync_idx = (opts->vsync == 0) ? 0 : 1;

    /* SHOW FPS is the two-state view of the three-level stats overlay: ON
     * whenever anything is drawn. The M overlay's Performance stats row picks
     * WHICH level, and toggling this row off and on restores it. */
    s_showfps_idx = (opts->perf_stats != OPENPETE_PERF_OFF) ? 1 : 0;

    /* SSAA: nearest supported factor. */
    s_ssaa_idx = nearest_idx(s_ssaa_vals, N_SSAA, opts->ssaa > 0 ? opts->ssaa : 1);

    /* WOBBLE / PIXELATION: the native renderer has already resolved
     * --vertex-precision and the --raster-quantize auto default (which pairs
     * with the snap when unset) - read each live value. */
    s_wobble_idx = wobble_idx_from_live();
    s_pixel_idx  = pixel_idx_from_live();

    /* TEXTURE: the renderer resolved --texture-mapping at its init. */
    s_texmap_idx = openpete_native_get_texture_mapping();

    /* DITHER (PS1 15-bit colour). */
    s_dither_idx = opts->dither ? 1 : 0;

    /* LOD (draw distance / detail policy). */
    s_lod_idx = (opts->lod == OPENPETE_LOD_EXTENDED) ? 1 : 0;

    s_cursor = 0;
}

/* --- mouse consumer ------------------------------------------------------ */

/* Markers: the press and wheel totals this consumer last consumed. Snapped
 * to the current totals on the open edge and on every poll where the dev
 * overlay owns the mouse, so a press made before the menu opened or on the
 * fill-tag inspector's panel is never delivered as a row click. */
static uint64_t s_m_press[OPENPETE_MOUSE_BUTTONS];
static int64_t  s_m_wheel;
static float    s_m_px = -1.0f, s_m_py = -1.0f;

/** @brief Set the press, wheel, and position markers to the current mouse state.
 *
 * Presses and wheel motion that happened before the call are then not counted
 * by the next openpete_menu_mouse_poll, and a pointer at rest is not a move. */
static void menu_mouse_snap(void) {
    for (int b = 0; b < OPENPETE_MOUSE_BUTTONS; b++)
        s_m_press[b] = openpete_host_mouse_press_total(b);
    s_m_wheel = openpete_host_mouse_wheel_total();
    /* The position too: a pointer resting on a row when the menu opens or
     * the overlay closes is not a hover until it moves. */
    openpete_mouse_state_t st;
    openpete_host_input_mouse(&st);
    s_m_px = st.px; s_m_py = st.py;
}

/** @brief Convert a wheel total to whole notches, truncating toward zero.
 *
 * A notch is OPENPETE_MOUSE_WHEEL_UNIT wheel units.
 * @param total The signed wheel total.
 * @return The notch count, negative for a negative total. */
static int64_t wheel_notches(int64_t total) {
    const int64_t u = OPENPETE_MOUSE_WHEEL_UNIT;
    return total >= 0 ? total / u : -((-total + u - 1) / u);
}

/* --- Room Setup page ---------------------------------------------------
 * A second page of this menu: the online mod's (spyro-mp) session settings,
 * opened from the title screen's Room Setup entry (openpete_menu_open_page).
 * Its values are the mod's [[config]] rows; APPLY writes them and the mod
 * reloads, which restarts its session. Text rows (room key, host
 * address) are typed: Enter or a click starts, Enter keeps, Escape drops.
 * Typed characters come from the event pump (openpete_menu_text_event). */
enum { RR_MODE, RR_KEY, RR_MAX, RR_ADDR, RR_INTERACTIONS, RR_MODS, RR_CHEATS, RR_APPLY, RR_BACK, RR_COUNT };
static const char* const RR_LABEL[RR_COUNT] = {
    "MODE", "ROOM KEY", "MAX PLAYERS", "HOST ADDRESS", "PLAYER HITS", "MODS", "CHEATS", "APPLY", "BACK",
};
static const char* const RR_HINT[RR_COUNT] = {
    "Off plays alone. Host opens a room for your friends. Join enters the room of a friend.",
    "A secret word for your room. Everyone who types the same key plays together.", "How many players fit in your room, counting you. Only matters when you host.",
    "Only needed to join without a room key. Type the IP address of the host.", "Let players push each other with their attacks. The host decides for the whole room.",
    "Characters and other additions you have installed.", "Extra commands for your room, abilities and testing tools.", "Save these settings and use them from now on.", "Return to the title screen. Changes you did not apply are lost.",
};
static const char* const RR_KEY_NAME[RR_COUNT] = {
    "session.mode", "session.room", "session.max_players", "direct.address",
    "session.interactions", NULL, NULL, NULL, NULL,
};
#define ROOM_MOD_ID "spyro-mp"
#define ROOM_TEXT_CAP 48

static int  s_room_mode;                  /* 0 off, 1 host, 2 join */
static int  s_room_max = 8;
static int  s_room_interactions = 1;
static char s_room_text[RR_COUNT][ROOM_TEXT_CAP];
static int  s_room_draft;                 /* MODS or CHEATS is open over the page: keep its unsaved rows */
static int  s_room_found;                 /* the mod is loaded */
static int  s_edit_row = -1;              /* text row being typed, -1 none */
static char s_edit_buf[ROOM_TEXT_CAP];

/* Characters typed on the pump thread, read on the host loop. */
static SDL_SpinLock s_typed_lock;
static char s_typed[64];
static int  s_typed_n;

static const char* const ROOM_MODES[3] = { "off", "host", "join" };

static int room_mod_index(void) {
    for (int i = 0; i < openpete_mods_count(); i++) {
        const char* id = openpete_mods_id(i);
        if (id && strcmp(id, ROOM_MOD_ID) == 0) return i;
    }
    return -1;
}

#define LANG_KEY       "game.language"
#define LANG_SETTLE_MS 3000u   /* the loader applies a saved row a moment later */
static int      s_lang_spanish;
static uint64_t s_lang_saved_at;

/** @brief Report whether the game speaks Spanish: the mod's setting, or the one just saved. */
static int lang_current(void) {
    if (!disc_image_has_language()) return 0;
    if (s_lang_saved_at && SDL_GetTicks() - s_lang_saved_at < LANG_SETTLE_MS) return s_lang_spanish;
    const int mi = room_mod_index();
    const int rows = mi < 0 ? 0 : openpete_mods_cfg_row_count(mi);
    for (int r = 0; r < rows; r++) {
        openpete_mods_cfg_row_t row;
        if (openpete_mods_cfg_row(mi, r, &row) && row.key && strcmp(row.key, LANG_KEY) == 0)
            return row.sval && strcmp(row.sval, "spanish") == 0;
    }
    return 0;
}

/** @brief Switch between English and Spanish and save it in the mod's config. */
static void lang_change(void) {
    if (!disc_image_has_language()) return;
    const int spanish = !lang_current();
    openpete_mods_cfg_edit_t e;
    memset(&e, 0, sizeof e);
    e.key = LANG_KEY; e.type = 's'; e.sval = spanish ? "spanish" : "english";
    const int rc = openpete_mods_cfg_apply(room_mod_index(), 1, &e);   /* host-control: exempt: mod config */
    OPL_INFO_F("menu", "language: %s -> %d", e.sval, rc);
    if (rc != 0) return;
    s_lang_spanish = spanish;
    s_lang_saved_at = SDL_GetTicks();
}

static int room_text_row(int row) { return row == RR_KEY || row == RR_ADDR; }

static int room_action_only(int row) { return room_text_row(row) || row == RR_MODS || row == RR_CHEATS || row == RR_APPLY || row == RR_BACK; }

/** @brief Read the mod's current config into the page's rows. */
static void room_load(void) {
    const int mi = room_mod_index();
    s_room_found = mi >= 0;
    if (mi < 0) return;
    const int rows = openpete_mods_cfg_row_count(mi);
    for (int r = 0; r < rows; r++) {
        openpete_mods_cfg_row_t row;
        if (!openpete_mods_cfg_row(mi, r, &row) || !row.key) continue;
        for (int k = 0; k < RR_COUNT; k++) {
            if (!RR_KEY_NAME[k] || strcmp(RR_KEY_NAME[k], row.key) != 0) continue;
            if (k == RR_MAX) s_room_max = (int)row.ival;
            else if (k == RR_INTERACTIONS) s_room_interactions = row.ival != 0;
            else if (k == RR_MODE) {
                s_room_mode = 0;
                for (int m = 0; m < 3; m++)
                    if (row.sval && strcmp(row.sval, ROOM_MODES[m]) == 0) s_room_mode = m;
            } else snprintf(s_room_text[k], ROOM_TEXT_CAP, "%s", row.sval ? row.sval : "");
        }
    }
}

/** @brief Write the page's rows into the mod's config; the mod reloads and restarts its session. */
static void room_apply(void) {
    const int mi = room_mod_index();
    if (mi < 0) {
        openpete_osd_notify("host", "menu.room", 0, "%s", openpete_tr("The online mod is not installed"));
        return;
    }
    openpete_mods_cfg_edit_t e[5];
    memset(e, 0, sizeof e);
    e[0].key = RR_KEY_NAME[RR_MODE]; e[0].type = 's'; e[0].sval = ROOM_MODES[s_room_mode];
    e[1].key = RR_KEY_NAME[RR_KEY];  e[1].type = 's'; e[1].sval = s_room_text[RR_KEY];
    e[2].key = RR_KEY_NAME[RR_MAX];  e[2].type = 'i'; e[2].ival = s_room_max;
    e[3].key = RR_KEY_NAME[RR_ADDR]; e[3].type = 's'; e[3].sval = s_room_text[RR_ADDR];
    e[4].key = RR_KEY_NAME[RR_INTERACTIONS]; e[4].type = 'b'; e[4].ival = s_room_interactions;
    const int rc = openpete_mods_cfg_apply(mi, 5, e);
    OPL_INFO_F("menu", "room setup: apply mode=%s -> %d", ROOM_MODES[s_room_mode], rc);
    openpete_osd_notify("host", "menu.room", 0, "%s", openpete_tr(
                        rc != 0 ? "Couldn't save the room settings" : s_room_mode == 0 ? "Playing alone"
                                : s_room_mode == 1 ? "Saved. Your room opens when you start playing" : "Looking for the host..."));
}

/* The Customize page's rows; its NAME is typed like Room Setup's text. */
#define CU_NAME_MAX 15   /* the mod's names hold 15 letters */
enum { CU_NAME, CU_COLOUR0, CU_RESET = CU_COLOUR0 + OPENPETE_PCOL_MENU_PARTS, CU_BACK, CU_COUNT };   /* CU_COLOUR0..: a row per colour */
static char s_cu_name[ROOM_TEXT_CAP];

/** @brief The stored text of a typed row on the current page. */
static char* edit_text(int row) { return s_page == MENU_PAGE_CUSTOMIZE ? s_cu_name : s_room_text[row]; }

/** @brief Report whether a row of the current page is typed. */
static int page_text_row(int row) {
    return (s_page == MENU_PAGE_ROOM && room_text_row(row)) || (s_page == MENU_PAGE_CUSTOMIZE && row == CU_NAME);
}

static void room_edit_begin(int row) {
    s_edit_row = row;
    snprintf(s_edit_buf, sizeof s_edit_buf, "%s", edit_text(row));
    SDL_LockSpinlock(&s_typed_lock);
    s_typed_n = 0;
    SDL_UnlockSpinlock(&s_typed_lock);
}

static void room_edit_end(int keep) {
    if (s_edit_row >= 0 && keep) snprintf(edit_text(s_edit_row), ROOM_TEXT_CAP, "%s", s_edit_buf);
    s_edit_row = -1;
}

/** @brief Apply the characters the pump queued to the text being typed (host loop). */
static void room_take_typed(void) {
    char buf[64];
    int n;
    SDL_LockSpinlock(&s_typed_lock);
    n = s_typed_n;
    memcpy(buf, s_typed, (size_t)n);
    s_typed_n = 0;
    SDL_UnlockSpinlock(&s_typed_lock);
    for (int i = 0; i < n && s_edit_row >= 0; i++) {
        const char c = buf[i];
        size_t len = strlen(s_edit_buf);
        if (c == '\b') { if (len) s_edit_buf[len - 1] = 0; }
        else if (c == '\r') room_edit_end(1);
        else if (c == 27) room_edit_end(0);
        else if (len + 1 < sizeof s_edit_buf && len < (s_page == MENU_PAGE_CUSTOMIZE ? CU_NAME_MAX : 20)) { s_edit_buf[len] = c; s_edit_buf[len + 1] = 0; }
    }
}

int openpete_menu_text_editing(void) { return s_open && s_edit_row >= 0; }

int openpete_menu_text_event(int ch) {
    if (!openpete_menu_text_editing()) return 0;
    /* The game's font has letters, digits, '.' and '-'; nothing else is typed. */
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    const int ok = (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '-' ||
                   ch == '\b' || ch == '\r' || ch == 27;
    if (!ok) return 1;
    SDL_LockSpinlock(&s_typed_lock);
    if (s_typed_n < (int)sizeof s_typed) s_typed[s_typed_n++] = (char)ch;
    SDL_UnlockSpinlock(&s_typed_lock);
    return 1;
}

static const char* room_value(int row, char* buf, int buflen) {
    if (row == s_edit_row) { snprintf(buf, (size_t)buflen, "%s-", s_edit_buf); return buf; }
    switch (row) {
    case RR_MODE: return s_room_mode == 0 ? "OFF" : s_room_mode == 1 ? "HOST" : "JOIN";
    case RR_MAX:  snprintf(buf, (size_t)buflen, "%d", s_room_max); return buf;
    case RR_INTERACTIONS: return s_room_interactions ? "ON" : "OFF";
    case RR_KEY:  return s_room_text[RR_KEY][0] ? "HIDDEN" : "NONE";
    case RR_ADDR:
        snprintf(buf, (size_t)buflen, "%s", s_room_text[row]);
        for (char* p = buf; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
        return buf[0] ? buf : "NONE";
    default: return "";
    }
}

static void room_adjust(int step) {
    switch (s_cursor) {
    case RR_MODE: s_room_mode = wrap_idx(s_room_mode + step, 3); break;
    case RR_INTERACTIONS: s_room_interactions = !s_room_interactions; break;
    case RR_MAX:
        s_room_max += step;
        if (s_room_max < 2) s_room_max = 16;
        if (s_room_max > 16) s_room_max = 2;
        break;
    default:
        break;   /* text rows are typed through activate (Enter, cross, a click) */
    }
}

static void room_activate(void) {
    if (room_text_row(s_cursor)) {
        if (s_edit_row == s_cursor) room_edit_end(1);
        else room_edit_begin(s_cursor);
    } else if (s_cursor == RR_MODS || s_cursor == RR_CHEATS) {
        s_room_draft = 1;
        openpete_menu_open_page(s_cursor == RR_MODS ? MENU_PAGE_MODS : MENU_PAGE_ADVANCED);
    } else if (s_cursor == RR_APPLY) {
        room_apply();
    } else if (s_cursor == RR_BACK) {
        openpete_menu_toggle();
    }
}

/* --- CUSTOMIZE and one color's page -----------------------------------------
 * The player's name and colours in the online mod. A colour is seen at once
 * (the mod reads openpete_menu_part_colour while these pages are open) and
 * leaving a page saves what changed to the mod's [[config]] rows. */

/* The color rows, in this order. */
static const struct {
    int part;
    const char *label, *key, *hint;
    float base[3];      /* the part's own colour, for the bars and the swatches */
} CC_ROW[OPENPETE_PCOL_MENU_PARTS] = {
    { OPENPETE_PCOL_NAME,  "NAME COLOR",     "player.name_colour", "The name over your Spyro.",                { 1.00f, 1.00f, 1.00f } },
    { OPENPETE_PCOL_BODY,  "BODY COLOR",     NULL,                 "The purple of your Spyro.",                { 0.60f, 0.44f, 0.86f } },
    { OPENPETE_PCOL_BELLY, "BELLY COLOR",    "player.belly",       "His chest, belly and under his tail.",     { 0.92f, 0.70f, 0.44f } },
    { OPENPETE_PCOL_WINGS, "WINGS COLOR",    "player.wings",       "His wings.",                               { 0.72f, 0.36f, 0.22f } },
    { OPENPETE_PCOL_HORNS, "HORNS COLOR",    "player.horns",       "His two horns.",                           { 0.62f, 0.43f, 0.24f } },
    { OPENPETE_PCOL_CREST, "CREST COLOR",    "player.crest",       "The spikes on his head and neck.",         { 0.93f, 0.67f, 0.16f } },
    { OPENPETE_PCOL_TAIL,  "TAIL TIP COLOR", "player.tail",        "The tip of his tail.",                     { 0.93f, 0.68f, 0.40f } },
    { OPENPETE_PCOL_FLAME, "FLAME COLOR",    "player.flame",       "The fire he breathes.",                    { 1.00f, 0.55f, 0.12f } },
};

/* One colour's page. */
enum { CP_HUE, CP_SAT, CP_VAL, CP_RESET, CP_BACK, CP_COUNT };
static const char* const CP_LABEL[CP_COUNT] = { "HUE", "SATURATION", "BRIGHTNESS", "ORIGINAL COLOR", "BACK" };
static const char* const CP_HINT[CP_COUNT] = {
    NULL,
    "How strong the color is. At 0 it is grey.",
    "How light or dark the color is.",
    "Go back to the original color.",
    "Return to Customize.",
};
static const char* const CU_BODY_KEY[3] = { "player.hue", "player.saturation", "player.brightness" };
typedef struct { int lo, hi, normal; } cu_range_t;
static int  s_cu_colour[OPENPETE_PCOL_MENU_PARTS][3];   /* by part */
static int  s_cu_saved[OPENPETE_PCOL_MENU_PARTS][3];
static char s_cu_saved_name[ROOM_TEXT_CAP];
static int  s_cu_row;                     /* the CC_ROW whose page is open */
static int  s_cu_drag = -1;               /* the slider the mouse holds */
static uint64_t s_cu_saved_at;            /* when a page last saved, 0 never */
#define CU_SETTLE_MS 3000u                /* the loader applies a saved row a moment later: until then the page's own values hold */
#define CU_BAR_X0 0.340f
#define CU_BAR_X1 0.455f

/** @brief Report whether the page is Customize or the one of a color. */
static int cu_page(void) { return s_page == MENU_PAGE_CUSTOMIZE || s_page == MENU_PAGE_COLOUR; }

/** @brief Report whether a row of Customize opens a color. */
static int cu_colour_row(int row) { return row >= CU_COLOUR0 && row < CU_RESET; }

static int cu_slider(int row) { return s_page == MENU_PAGE_COLOUR && row >= CP_HUE && row <= CP_VAL ? row - CP_HUE : -1; }

/** @brief The range of a slider. A part's colour turns its own; the name's is a plain colour, white at first. */
static cu_range_t cu_range(int part, int k) {
    static const cu_range_t PART[3] = {
        { 0, 360 - OPENPETE_PCOL_HUE_STEP, 0 }, { 0, OPENPETE_PCOL_SAT_MAX, 100 },
        { OPENPETE_PCOL_VAL_MIN, OPENPETE_PCOL_VAL_MAX, 100 },
    };
    static const cu_range_t NAME[3] = { { 0, 360 - OPENPETE_PCOL_HUE_STEP, 0 }, { 0, 100, 0 }, { OPENPETE_PCOL_VAL_MIN, 100, 100 } };
    return part == OPENPETE_PCOL_NAME ? NAME[k] : PART[k];
}

/** @brief Store a slider's value within its range. A hue chosen for a white name also gives it colour. */
static void cu_set(int part, int k, int v) {
    const cu_range_t r = cu_range(part, k);
    s_cu_colour[part][k] = openpete_pcol_clamp(v, r.lo, r.hi);
    if (part == OPENPETE_PCOL_NAME && k == 0 && s_cu_colour[part][1] == 0) s_cu_colour[part][1] = 100;
}

static void cu_reset(int part) {
    for (int k = 0; k < 3; k++) s_cu_colour[part][k] = cu_range(part, k).normal;
}

static void cu_load(void) {
    const int mi = room_mod_index();
    const int rows = mi < 0 ? 0 : openpete_mods_cfg_row_count(mi);
    s_cu_drag = -1;
    if (s_cu_saved_at && SDL_GetTicks() - s_cu_saved_at < CU_SETTLE_MS) return;
    for (int i = 0; i < OPENPETE_PCOL_MENU_PARTS; i++) cu_reset(i);
    for (int r = 0; r < rows; r++) {
        openpete_mods_cfg_row_t row;
        if (!openpete_mods_cfg_row(mi, r, &row) || !row.key) continue;
        if (strcmp(row.key, "session.name") == 0)
            snprintf(s_cu_name, sizeof s_cu_name, "%.*s", CU_NAME_MAX, row.sval ? row.sval : "");
        for (int k = 0; k < 3; k++)
            if (strcmp(row.key, CU_BODY_KEY[k]) == 0) cu_set(OPENPETE_PCOL_BODY, k, (int)row.ival);
        for (int i = 0; i < OPENPETE_PCOL_MENU_PARTS; i++) {
            int c[3];
            if (CC_ROW[i].key && strcmp(row.key, CC_ROW[i].key) == 0 && row.sval &&
                sscanf(row.sval, "%d,%d,%d", &c[0], &c[1], &c[2]) == 3)
                for (int k = 2; k >= 0; k--) s_cu_colour[CC_ROW[i].part][k] = openpete_pcol_clamp(c[k], cu_range(CC_ROW[i].part, k).lo, cu_range(CC_ROW[i].part, k).hi);
        }
    }
    memcpy(s_cu_saved, s_cu_colour, sizeof s_cu_saved);
    memcpy(s_cu_saved_name, s_cu_name, sizeof s_cu_saved_name);
}

/** @brief Write the rows that changed into the mod's config. */
static void cu_save(void) {
    openpete_mods_cfg_edit_t e[1 + 3 + OPENPETE_PCOL_MENU_PARTS];
    char text[OPENPETE_PCOL_MENU_PARTS][16];
    int n = 0;
    memset(e, 0, sizeof e);
    if (!s_cu_name[0]) snprintf(s_cu_name, sizeof s_cu_name, "SPYRO");
    if (strcmp(s_cu_name, s_cu_saved_name) != 0) { e[n].key = "session.name"; e[n].type = 's'; e[n++].sval = s_cu_name; }
    for (int i = 0; i < OPENPETE_PCOL_MENU_PARTS; i++) {
        const int part = CC_ROW[i].part;
        const int *now = s_cu_colour[part], *was = s_cu_saved[part];
        if (CC_ROW[i].key && memcmp(now, was, sizeof s_cu_saved[part]) != 0) {
            snprintf(text[i], sizeof text[i], "%d,%d,%d", now[0], now[1], now[2]);
            e[n].key = CC_ROW[i].key; e[n].type = 's'; e[n++].sval = text[i];
        }
        for (int k = 0; k < 3 && !CC_ROW[i].key; k++)
            if (now[k] != was[k]) { e[n].key = CU_BODY_KEY[k]; e[n].type = 'i'; e[n++].ival = now[k]; }
    }
    if (!n) return;
    const int rc = openpete_mods_cfg_apply(room_mod_index(), n, e);   /* host-control: exempt: mod config */
    OPL_INFO_F("menu", "customize: %d setting(s) -> %d", n, rc);
    if (rc != 0) { openpete_osd_notify("host", "menu.customize", 0, "%s", openpete_tr("Couldn't save your Spyro")); return; }
    memcpy(s_cu_saved, s_cu_colour, sizeof s_cu_saved);
    memcpy(s_cu_saved_name, s_cu_name, sizeof s_cu_saved_name);
    s_cu_saved_at = SDL_GetTicks();
}

int openpete_menu_part_colour(int part, int out[3]) {
    if (!s_open || !cu_page() || part < 0 || part >= OPENPETE_PCOL_MENU_PARTS) return 0;
    memcpy(out, s_cu_colour[part], sizeof s_cu_colour[part]);
    return 1;
}

int openpete_menu_on_slider(void) { return s_open && s_edit_row < 0 && cu_slider(s_cursor) >= 0; }

static void cu_adjust(int step) {
    const int k = cu_slider(s_cursor), part = CC_ROW[s_cu_row].part;
    if (k < 0) return;
    const int v = s_cu_colour[part][k] + step * 5;
    cu_set(part, k, k == 0 ? (v + 360) % 360 : v);
}

/** @brief Move a slider to a point of its bar.
 * @param k The slider.
 * @param x The pointer, in window heights. */
static void cu_point(int k, float x) {
    const int part = CC_ROW[s_cu_row].part;
    const cu_range_t r = cu_range(part, k);
    float at = (x - CU_BAR_X0) / (CU_BAR_X1 - CU_BAR_X0);
    at = at < 0.0f ? 0.0f : at > 1.0f ? 1.0f : at;
    cu_set(part, k, r.lo + 5 * (int)(at * (float)((r.hi - r.lo) / 5) + 0.5f));
}

static void cu_activate(void) {
    if (s_page == MENU_PAGE_CUSTOMIZE) {
        if (s_cursor == CU_NAME) {
            if (s_edit_row == CU_NAME) room_edit_end(1);
            else room_edit_begin(CU_NAME);
        } else if (cu_colour_row(s_cursor)) {
            s_cu_row = s_cursor - CU_COLOUR0;
            openpete_menu_open_page(MENU_PAGE_COLOUR);
        } else if (s_cursor == CU_RESET) {
            for (int i = 0; i < OPENPETE_PCOL_MENU_PARTS; i++) cu_reset(i);
        } else if (s_cursor == CU_BACK) {
            openpete_menu_open_page(MENU_PAGE_SETTINGS);
            s_cursor = set_main_index(ROW_CUSTOMIZE);
        }
    } else if (s_cursor == CP_RESET) {
        cu_reset(CC_ROW[s_cu_row].part);
    } else if (s_cursor == CP_BACK) {
        openpete_menu_open_page(MENU_PAGE_CUSTOMIZE);
        s_cursor = CU_COLOUR0 + s_cu_row;
    }
}

static int cu_rows(void) { return s_page == MENU_PAGE_CUSTOMIZE ? CU_COUNT : CP_COUNT; }

/** @brief Report whether a row is written across the panel: every one without a value. */
static int cu_centered(int row) {
    return s_page == MENU_PAGE_CUSTOMIZE ? row >= CU_RESET : row >= CP_RESET;
}

static const char* cu_label(int row) {
    if (row < 0 || row >= cu_rows()) return "";
    if (s_page == MENU_PAGE_COLOUR) return CP_LABEL[row];
    if (cu_colour_row(row)) return CC_ROW[row - CU_COLOUR0].label;
    return row == CU_NAME ? "NAME" : row == CU_RESET ? "ORIGINAL COLORS" : "BACK";
}

static const char* cu_hint(int row) {
    if (row < 0 || row >= cu_rows()) return "";
    if (s_page == MENU_PAGE_COLOUR) return CP_HINT[row] ? CP_HINT[row] : CC_ROW[s_cu_row].hint;
    if (cu_colour_row(row)) return CC_ROW[row - CU_COLOUR0].hint;
    return row == CU_NAME ? "The name other players see over your Spyro."
         : row == CU_RESET ? "Give your name, your Spyro and his flame their own colors back." : "Return to the settings.";
}

static const char* cu_value(int row, char* buf, int buflen) {
    if (s_page == MENU_PAGE_CUSTOMIZE && row == CU_NAME) {
        if (s_edit_row == CU_NAME) { snprintf(buf, (size_t)buflen, "%s-", s_edit_buf); return buf; }
        snprintf(buf, (size_t)buflen, "%s", s_cu_name[0] ? s_cu_name : "SPYRO");
        for (char* p = buf; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
        return buf;
    }
    const int k = cu_slider(row);
    if (k < 0) return "";
    snprintf(buf, (size_t)buflen, k == 0 ? "%d" : "%d%%", s_cu_colour[CC_ROW[s_cu_row].part][k]);
    return buf;
}

/** @brief A part's own colour at a brightness, turned into a colour of its page, as 0xRRGGBB. */
static uint32_t cu_shade(int row, const int c[3], float light) {
    float rgb[3];
    if (CC_ROW[row].part == OPENPETE_PCOL_NAME) {
        const uint32_t plain = openpete_pcol_plain(c[0], c[1], c[2]);
        for (int i = 0; i < 3; i++) rgb[i] = light * (float)((plain >> (16 - 8 * i)) & 0xFFu) / 255.0f;
    } else {
        const uint32_t p = openpete_pcol_pack(c[0], c[1], c[2]);
        for (int i = 0; i < 3; i++) rgb[i] = CC_ROW[row].base[i] * light;
        openpete_pcol_apply(p, p, rgb);
    }
    return (uint32_t)(rgb[0] * 255.0f) << 16 | (uint32_t)(rgb[1] * 255.0f) << 8 | (uint32_t)(rgb[2] * 255.0f);
}

static void cu_text(openpete_menu_text_t* out) {
    if (s_page == MENU_PAGE_CUSTOMIZE)
        for (int i = 0; i < OPENPETE_PCOL_MENU_PARTS; i++) out->chip[CU_COLOUR0 + i] = 0xFF000000u | cu_shade(i, s_cu_colour[CC_ROW[i].part], 1.0f);
    if (s_page != MENU_PAGE_COLOUR) return;
    const int part = CC_ROW[s_cu_row].part;
    const int* now = s_cu_colour[part];
    out->sliders = 3;
    out->bar_x0 = CU_BAR_X0; out->bar_x1 = CU_BAR_X1;
    for (int k = 0; k < 3; k++) {
        const cu_range_t r = cu_range(part, k);
        out->slider[k].row = CP_HUE + k;
        out->slider[k].at = (float)(now[k] - r.lo) / (float)(r.hi - r.lo);
        for (int i = 0; i < OPENPETE_MENU_RAMP; i++) {
            int c[3] = { now[0], now[1], now[2] };
            c[k] = r.lo + (r.hi - r.lo) * i / (OPENPETE_MENU_RAMP - 1);
            if (part == OPENPETE_PCOL_NAME && k == 0 && c[1] == 0) c[1] = 100;   /* as cu_set does */
            out->slider[k].ramp[i] = cu_shade(s_cu_row, c, 1.0f);
        }
    }
    for (int i = 0; i < 4; i++) out->swatch[i] = cu_shade(s_cu_row, now, 0.46f + 0.18f * (float)i);
    out->swatch_y0 = out->row_y[CP_RESET] + out->row_h * 1.0f;
    out->swatch_y1 = out->swatch_y0 + out->row_h * 1.6f;
    out->hint_y0 = out->swatch_y1 + out->row_h * 0.4f;
}

/* --- CONTROLS page -------------------------------------------------------
 * One row per PSX button, showing its first keyboard key and first pad
 * button. Activating a row starts the keymap's capture (the overlay's
 * Controls page does the same): the input pressed is added, and once the
 * rebind drain has applied it, the row's older sources of the same kind
 * (keyboard, or pad) are removed, so pressing a key replaces the key and
 * pressing a pad button replaces the pad button. */
static const struct { openpete_action_t a; const char* label; } CT_ROW[] = {
    { OPK_PAD_CROSS, "CROSS" }, { OPK_PAD_CIRCLE, "CIRCLE" }, { OPK_PAD_SQUARE, "SQUARE" },
    { OPK_PAD_TRIANGLE, "TRIANGLE" }, { OPK_PAD_L1, "L1" }, { OPK_PAD_L2, "L2" }, { OPK_PAD_R1, "R1" },
    { OPK_PAD_R2, "R2" }, { OPK_PAD_START, "START" }, { OPK_PAD_SELECT, "SELECT" },
    { OPK_PAD_DPAD_UP, "UP" }, { OPK_PAD_DPAD_DOWN, "DOWN" }, { OPK_PAD_DPAD_LEFT, "LEFT" },
    { OPK_PAD_DPAD_RIGHT, "RIGHT" },
    { OPK_ROOM_CHAT, "ROOM CHAT" }, { OPK_ROOM_PLAYERS, "PLAYERS" },
};

static int ct_buttons(void) {
    const int count = (int)(sizeof CT_ROW / sizeof CT_ROW[0]);
    return openpete_mods_is_enabled("spyro-mp") ? count : count - 2;
}

#define CT_BUTTONS (ct_buttons())
#define CT_RESET CT_BUTTONS
#define CT_BACK (CT_BUTTONS + 1)
#define CT_COUNT (CT_BUTTONS + 2)

static int        s_ct_pending = -1;            /* row whose capture is running, -1 none */
static int        s_ct_idle_ticks;              /* ticks the capture has been idle */
static km_source_t s_ct_before[KM_MAX_SOURCES]; /* the row's sources when the capture began */
static int        s_ct_before_n;

static int ct_is_pad(const km_source_t* s) { return s->kind == KM_SRC_PADBTN || s->kind == KM_SRC_PADAXIS; }

static int ct_same(const km_source_t* a, const km_source_t* b) {
    return a->kind == b->kind && a->code == b->code && a->invert == b->invert &&
           a->device == b->device && a->hold == b->hold;
}

/** @brief Write a source in the menu's glyph set: upper case, the "pad:" prefix dropped. */
static void ct_source_text(const km_source_t* s, char* out, size_t cap) {
    static const char* const CLICK[] = { "LCLICK", "MCLICK", "RCLICK", "MOUSE4", "MOUSE5" };
    if (s->kind == KM_SRC_MOUSEBTN && s->code >= KM_MOUSE_LEFT && s->code <= KM_MOUSE_X2) {
        snprintf(out, cap, "%s", CLICK[s->code]);
        return;
    }
    char t[64];
    openpete_keymap_source_label(s, t, sizeof t);
    const char* p = strncmp(t, "pad:", 4) == 0 ? t + 4 : t;
    /* Short forms, so "key / pad" fits the value column: LEFT SHIFT reads
     * LSHIFT, D-PAD LEFT reads DLEFT. */
    static const struct { const char* from; const char* to; } SHORT[] = {
        { "D-PAD ", "D" }, { "D-Pad ", "D" }, { "D-pad ", "D" }, { "Left ", "L" }, { "LEFT ", "L" },
        { "Right ", "R" }, { "RIGHT ", "R" },
    };
    size_t n = 0;
    while (*p && n + 1 < cap && n < 8) {
        int hit = 0;
        for (size_t k = 0; k < sizeof SHORT / sizeof SHORT[0] && !hit; k++) {
            const size_t fl = strlen(SHORT[k].from);
            if (strncmp(p, SHORT[k].from, fl) == 0) {
                for (const char* q = SHORT[k].to; *q && n + 1 < cap; q++) out[n++] = *q;
                p += fl;
                hit = 1;
            }
        }
        if (hit) continue;
        out[n++] = (*p >= 'a' && *p <= 'z') ? (char)(*p - 32) : *p;
        p++;
    }
    out[n] = 0;
}

static const char* ct_value(int row, char* buf, int buflen) {
    if (row >= CT_BUTTONS) return "";
    if (row == s_ct_pending) return openpete_tr("PRESS A KEY");
    km_source_t src[KM_MAX_SOURCES];
    const int n = openpete_keymap_sources(CT_ROW[row].a, src, KM_MAX_SOURCES);
    char key[16] = "-", pad[16] = "-";
    int have_key = 0, have_pad = 0;
    for (int i = 0; i < n; i++) {
        if (!ct_is_pad(&src[i]) && !have_key) { ct_source_text(&src[i], key, sizeof key); have_key = 1; }
        else if (ct_is_pad(&src[i]) && !have_pad) { ct_source_text(&src[i], pad, sizeof pad); have_pad = 1; }
    }
    snprintf(buf, (size_t)buflen, "%s / %s", key, pad);
    return buf;
}

static void ct_activate(void) {
    if (s_cursor == CT_BACK) { openpete_menu_open_page(MENU_PAGE_SETTINGS); s_cursor = set_main_index(ROW_CONTROLS); return; }
    if (s_cursor == CT_RESET) {
        /* The host actions too: a button may have taken their key. */
        for (int a = 0; a < OPK_PAD2_CROSS; a++) openpete_rebind_request_restore(a);   /* host-control: exempt: key bindings */
        openpete_osd_notify("host", "menu.controls", 0, "%s", openpete_tr("Controls reset"));
        return;
    }
    if (s_ct_pending >= 0 || KM_CAPWORD_STATE(openpete_keymap_capture_word()) != KM_CAP_IDLE) return;
    s_ct_before_n = openpete_keymap_sources(CT_ROW[s_cursor].a, s_ct_before, KM_MAX_SOURCES);
    s_ct_pending = s_cursor;
    s_ct_idle_ticks = 0;
    openpete_keymap_capture_any(openpete_mods_is_enabled(ROOM_MOD_ID));
    openpete_rebind_request_capture((int)CT_ROW[s_cursor].a, -1, 0);   /* host-control: exempt: key bindings */
}

/** @brief Follow a running capture: once its new source is in, remove the older ones of the same kind (host loop). */
static void ct_tick(void) {
    if (s_ct_pending < 0) return;
    const openpete_action_t a = CT_ROW[s_ct_pending].a;
    km_source_t now[KM_MAX_SOURCES];
    const int n = openpete_keymap_sources(a, now, KM_MAX_SOURCES);
    int added = -1;
    for (int i = 0; i < n && added < 0; i++) {
        int old = 0;
        for (int j = 0; j < s_ct_before_n; j++) if (ct_same(&now[i], &s_ct_before[j])) old = 1;
        if (!old) added = i;
    }
    if (added >= 0) {
        const int pad = ct_is_pad(&now[added]);
        for (int i = n - 1; i >= 0; i--)
            if (i != added && pad == ct_is_pad(&now[i]))
                openpete_rebind_request_remove((int)a, i);   /* host-control: exempt: key bindings (highest first: lower slots keep their index) */
        OPL_INFO_F("menu", "controls: %s rebound", CT_ROW[s_ct_pending].label);
        s_ct_pending = -1;
        return;
    }
    /* Cancelled (timeout) or the input was already this button's. */
    if (KM_CAPWORD_STATE(openpete_keymap_capture_word()) == KM_CAP_IDLE && ++s_ct_idle_ticks > 30)
        s_ct_pending = -1;
}

/* --- ADVANCED page -------------------------------------------------------
 * Development and odd-job rows, kept off the main list: the free camera,
 * the save-state keys (off unless turned on here: with the online mod they
 * also allow rewind, which can desync a session) and the dev overlay. */
enum { AD_STATES, AD_COMPLETE_GAME, AD_SPEED, AD_TP, AD_COMPLETE_CMD, AD_FLIGHT, AD_FC, AD_ABILITIES, AD_BACK, AD_COUNT };
static const char* const AD_LABEL[AD_COUNT] = { "SAVE STATES", "100% SAVE", "/SPEED", "/TP", "/COMPLETE", "FREE FLIGHT", "FREECAM", "ALL MOVES", "BACK" };
static const char* const AD_HINT[AD_COUNT] = {
    "Testing tool. Saves and loads the exact moment. Can break an online room.",
    "New games start with everything collected. Works when you play alone or host.",
    "Let everyone in your room change their speed by typing /speed in the chat.",
    "Let everyone in your room teleport to another player by typing /tp in the chat.", "Let everyone in your room use /complete, /allgems and /allorbs in the chat.",
    "Let everyone in your room fly freely by typing /ff in the chat.",
    "Let everyone in your room fly the camera, while their Spyro stands still, by typing /fc in the chat.", "Swim, climb and headbash from the start without paying Moneybags. The host decides for the whole room.", "Go back to the previous page.",
};
static const char* const ad_keys[] = {
    "developer.complete_new_game", "developer.speed", "developer.teleport", "developer.complete_cmd", "developer.free_flight",
    "developer.freecam",
    "developer.abilities"
};
static int ad_rows[AD_COUNT], ad_end;

static void ad_load(void) {
    ad_end = AD_COMPLETE_GAME;
    const int mi = room_mod_index();
    if (mi < 0 || !openpete_mods_is_enabled(ROOM_MOD_ID)) return;
    const int count = openpete_mods_cfg_row_count(mi);
    if (!s_room_draft) room_load();
    for (; ad_end < AD_BACK; ++ad_end) {
        if (ad_end == AD_SPEED && s_room_mode == 2) break;
        int i = 0;
        for (; i < count; ++i) {
            openpete_mods_cfg_row_t row;
            if (openpete_mods_cfg_row(mi, i, &row) && row.key &&
                !strcmp(row.key, ad_keys[ad_end - AD_COMPLETE_GAME])) break;
        }
        if (i == count) break;
        ad_rows[ad_end] = i;
    }
}

static int ad_back_row(void) { return ad_end; }
static int ad_row(int row) { return row == ad_back_row() ? AD_BACK : row; }

static int ad_enabled(int row) {
    openpete_mods_cfg_row_t value;
    return row < ad_end && openpete_mods_cfg_row(room_mod_index(), ad_rows[row], &value) && value.ival;
}

static const char* ad_value(int row) {
    switch (ad_row(row)) {
    case AD_STATES:  return on_off(openpete_dev_state_keys_enabled());
    case AD_COMPLETE_GAME: case AD_SPEED: case AD_TP: case AD_FLIGHT: case AD_FC: case AD_COMPLETE_CMD: case AD_ABILITIES: return on_off(ad_enabled(row));
    default:         return "";
    }
}

static void ad_adjust(int step) {
    switch (ad_row(s_cursor)) {
    case AD_STATES:
        openpete_dev_state_keys_set(!openpete_dev_state_keys_enabled());   /* host-control: exempt: session dev switch */
        openpete_osd_notify("host", "menu.states", 0, "%s: %s", openpete_tr("Save states"),
                            openpete_tr(on_off(openpete_dev_state_keys_enabled())));
        break;
    case AD_COMPLETE_GAME: case AD_SPEED: case AD_TP: case AD_FLIGHT: case AD_FC: case AD_COMPLETE_CMD: case AD_ABILITIES: {
        const openpete_mods_cfg_edit_t edit = {
            .key = ad_keys[s_cursor - AD_COMPLETE_GAME], .type = 'b', .ival = !ad_enabled(s_cursor),
        };
        if (openpete_mods_cfg_apply(room_mod_index(), 1, &edit) != 0)   /* host-control: exempt: mod config */
            openpete_osd_notify("host", "menu.complete_game", 0, "%s", openpete_tr("Couldn't save the setting"));
        break;
    }
    default: break;
    }
}

static void ad_activate(void) {
    switch (ad_row(s_cursor)) {
    case AD_BACK:
        if (openpete_mods_is_enabled(ROOM_MOD_ID)) { openpete_menu_open_page(MENU_PAGE_ROOM); s_cursor = RR_CHEATS; }
        else { openpete_menu_open_page(MENU_PAGE_SETTINGS); s_cursor = set_main_index(ROW_ADVANCED); }
        break;
    default:
        /* Cross is also the menu's Right, which has changed the row already. */
        if (!openpete_key_pressed(OPK_MENU_RIGHT)) ad_adjust(+1);   /* host-control: exempt: menu navigation */
        break;
    }
}

/* --- MODS page and its MOD SETTINGS ----------------------------------------
 * The mods the player has installed, one per row. A choice applies at once and
 * holds for the next start. MOD SETTINGS is what the host allows in the room. */
#define MO_PER_PAGE 14
enum { MS_MOVESETS, MS_BACK, MS_COUNT };
static const char* const MS_LABEL[MS_COUNT] = { "MOVESETS", "BACK" };
static const char* const MS_HINT[MS_COUNT] = {
    "Let characters from mods use their own moves. Off, they only change how you look. The host decides for the whole room.",
    "Go back to the previous page.",
};
#define MO_SETTLE_MS 3000u   /* the loader applies a choice a moment later */
static int      s_mo_first;               /* the first mod shown */
static char     s_mo_id[64];              /* the mod just changed, and to what */
static int      s_mo_on;
static uint64_t s_mo_at;
static int      s_ms_on;
static uint64_t s_ms_at;

/** @brief Fill @p out with the n-th installed mod. @return 1, or 0 past the last. */
static int mo_info(int n, openpete_mods_menu_info_t* out) {
    for (int i = 0; i < openpete_mods_count(); i++)
        if (openpete_mods_menu_info(i, out) && !out->builtin && (out->enabled || !openpete_mods_session_active()) && n-- == 0) return 1;
    return 0;
}

static int mo_count(void) {
    openpete_mods_menu_info_t m;
    int n = 0;
    while (mo_info(n, &m)) n++;
    return n;
}

/* The rows: the mods, MORE when they do not fit, MOD SETTINGS and BACK. */
static int mo_shown(void) { const int n = mo_count() - s_mo_first; return n > MO_PER_PAGE ? MO_PER_PAGE : n; }
static int mo_more_row(void) { return mo_count() > MO_PER_PAGE ? mo_shown() : -1; }
static int mo_set_row(void) { return mo_shown() + (mo_more_row() >= 0); }
static int mo_back_row(void) { return mo_set_row() + 1; }

static int mo_page(void) { return s_page == MENU_PAGE_MODS || s_page == MENU_PAGE_MODSET; }

static int mo_on(const openpete_mods_menu_info_t* m) {
    if (s_mo_at && SDL_GetTicks() - s_mo_at < MO_SETTLE_MS) {
        if (strcmp(m->id, s_mo_id) == 0) return s_mo_on;
    }
    return m->enabled;
}

static int ms_on(void) {
    if (s_ms_at && SDL_GetTicks() - s_ms_at < MO_SETTLE_MS) return s_ms_on;
    const int mi = room_mod_index();
    openpete_mods_cfg_row_t row;
    for (int r = 0; mi >= 0 && r < openpete_mods_cfg_row_count(mi); r++)
        if (openpete_mods_cfg_row(mi, r, &row) && row.key && strcmp(row.key, "session.movesets") == 0) return row.ival != 0;
    return 1;
}

static const char* mo_label(int row) {
    if (row == mo_set_row()) return "MOD SETTINGS";
    if (row == mo_back_row()) return "BACK";
    if (row == mo_more_row()) return "MORE MODS";
    static char name[19];   /* what fits before the value */
    openpete_mods_menu_info_t m;
    if (row < 0 || !mo_info(s_mo_first + row, &m)) return "";
    snprintf(name, sizeof name, "%s", m.name);
    if (strlen(m.name) >= sizeof name) memcpy(name + sizeof name - 4, "...", 4);
    return name;
}

static const char* mo_hint(int row) {
    if (row >= 0 && row == mo_set_row() && openpete_mods_refused_count()) {
        static char out[200];   /* a mod that did not load has no row of its own */
        const char *id = NULL, *why = NULL;
        size_t at = (size_t)snprintf(out, sizeof out, "%s", openpete_tr("These mods couldn't load:"));
        for (int i = 0; at < sizeof out && openpete_mods_refused_at(i, &id, &why); i++)
            at += (size_t)snprintf(out + at, sizeof out - at, "%s %s", i ? "," : "", id);
        return out;
    }
    if (row >= 0 && row == mo_set_row())
        return mo_count() ? "What the host allows in the room."
                          : "You have no mods. Put each one in its own folder inside the game's mods folder and restart.";
    if (row == mo_back_row()) return "Go back to the previous page.";
    if (row >= 0 && row != mo_more_row() && openpete_mods_session_active()) return "The host chooses the mods of the room. Yours come back when you leave.";
    if (row >= 0 && row == mo_more_row()) return "Show the other mods.";
    openpete_mods_menu_info_t m;
    if (row < 0 || !mo_info(s_mo_first + row, &m)) return "";
    if (openpete_language_spanish() && m.about_es[0]) return m.about_es;
    if (m.about[0]) return m.about;
    return m.character ? "Another character to play as. Choose it in Pause, under Character." : "This mod has no description.";
}

static const char* mo_value(int row, char* buf, int buflen) {
    openpete_mods_menu_info_t m;
    if (row >= 0 && row == mo_more_row()) {
        snprintf(buf, (size_t)buflen, "%d / %d", s_mo_first / MO_PER_PAGE + 1, (mo_count() + MO_PER_PAGE - 1) / MO_PER_PAGE);
        return buf;
    }
    return row >= 0 && row < mo_shown() && mo_info(s_mo_first + row, &m) ? on_off(mo_on(&m)) : "";
}

static void mo_adjust(int step) {
    if (s_cursor == mo_more_row()) {
        const int pages = (mo_count() + MO_PER_PAGE - 1) / MO_PER_PAGE;
        s_mo_first = wrap_idx(s_mo_first / MO_PER_PAGE + step, pages) * MO_PER_PAGE;
        s_cursor = mo_more_row();
        return;
    }
    openpete_mods_menu_info_t m;
    if (s_cursor >= mo_shown() || !mo_info(s_mo_first + s_cursor, &m) || openpete_mods_session_active()) return;
    const int on = !mo_on(&m), rc = openpete_mods_choose(m.id, on);   /* host-control: exempt: the mod set */
    OPL_INFO_F("menu", "mod %s: %s -> %d", m.id, on ? "on" : "off", rc);
    if (rc != 0) openpete_osd_notify("host", "menu.mods", 0, "%s", openpete_tr("Couldn't save the setting"));
    if (rc < 0) return;
    snprintf(s_mo_id, sizeof s_mo_id, "%s", m.id);
    s_mo_on = on;
    s_mo_at = SDL_GetTicks();
}

static void ms_adjust(void) {
    const openpete_mods_cfg_edit_t edit = { .key = "session.movesets", .type = 'b', .ival = !ms_on() };
    if (openpete_mods_cfg_apply(room_mod_index(), 1, &edit) != 0) {   /* host-control: exempt: mod config */
        openpete_osd_notify("host", "menu.mods", 0, "%s", openpete_tr("Couldn't save the setting"));
        return;
    }
    s_ms_on = edit.ival != 0;
    s_ms_at = SDL_GetTicks();
}

static void mo_activate(void) {
    if (s_page == MENU_PAGE_MODSET) {
        if (s_cursor == MS_BACK) { openpete_menu_open_page(MENU_PAGE_MODS); s_cursor = mo_set_row(); }
        else if (!openpete_key_pressed(OPK_MENU_RIGHT)) ms_adjust();   /* host-control: exempt: menu navigation */
    } else if (s_cursor == mo_back_row()) {
        openpete_menu_open_page(MENU_PAGE_ROOM);
        s_cursor = RR_MODS;
    } else if (s_cursor == mo_set_row()) {
        openpete_menu_open_page(MENU_PAGE_MODSET);
    } else if (!openpete_key_pressed(OPK_MENU_RIGHT)) mo_adjust(+1);   /* host-control: exempt: menu navigation */
}

/* --- page dispatch -------------------------------------------------------- */
static int page_rows(void) {
    switch (s_page) {
    case MENU_PAGE_ROOM:     return RR_COUNT;
    case MENU_PAGE_CUSTOMIZE:
    case MENU_PAGE_COLOUR:   return cu_rows();
    case MENU_PAGE_CONTROLS: return CT_COUNT;
    case MENU_PAGE_ADVANCED: return ad_back_row() + 1;
    case MENU_PAGE_MODS:     return mo_back_row() + 1;
    case MENU_PAGE_MODSET:   return MS_COUNT;
    default: { int n; (void)set_table(&n); return n; }
    }
}

static int page_back_row(void) {
    switch (s_page) {
    case MENU_PAGE_ROOM:     return RR_BACK;
    case MENU_PAGE_CUSTOMIZE:
    case MENU_PAGE_COLOUR:   return cu_rows() - 1;
    case MENU_PAGE_CONTROLS: return CT_BACK;
    case MENU_PAGE_ADVANCED: return ad_back_row();
    case MENU_PAGE_MODS:     return mo_back_row();
    case MENU_PAGE_MODSET:   return MS_BACK;
    default: { int n; (void)set_table(&n); return n - 1; }   /* EXIT or BACK, the last row */
    }
}

static void log_page_state(const char* what) {
    char vb[32];
    OPL_INFO_F("menu", "%s: [%s] = %s", what, openpete_menu_row_label(s_cursor),
               openpete_menu_row_value(s_cursor, vb, (int)sizeof vb));
}

/** @brief Report whether a row performs an action rather than setting a value.
 *
 * The mouse poll gives these rows a left click only; a right click or a
 * wheel notch on them is ignored.
 * @param row The row index.
 * @return Non-zero for DISPLAY, ADVANCED and EXIT. */
static int row_action_only(int row) {
    if (s_page == MENU_PAGE_ROOM) return room_action_only(row);
    if (cu_page()) return cu_slider(row) < 0;
    if (s_page == MENU_PAGE_CONTROLS) return 1;
    if (s_page == MENU_PAGE_ADVANCED) return row == ad_back_row();
    if (mo_page()) return openpete_menu_row_centered(row);
    row = set_row(row);
    return row < 0 || row == ROW_DISPLAY || row == ROW_VISUAL || row == ROW_PREFS ||
           row == ROW_CUSTOMIZE || row == ROW_CONTROLS || row == ROW_ADVANCED || row == ROW_QUIT;
}

/* The close glyph's drawn ink, in overlay units, as the text builder emitted
 * it. Zero width means no build has run yet. */
static float s_close_rect[4];

/* The row cap height the text builder last drew at. Zero means no build yet. */
static float s_row_cap_drawn;

/* The cursor (keys, pad or pointer) stands on the close glyph. s_cursor keeps the row they came
 * from. Pages with a back arrow reach it with Right from the arrow. The others
 * have it as one more stop between the last row and the first. */
static int s_close_sel;

int openpete_menu_close_hovered(void) { return s_open && s_close_sel; }

int openpete_menu_on_back(void) {
    return s_open && !s_close_sel && s_page != MENU_PAGE_SETTINGS && s_page != MENU_PAGE_ROOM && s_cursor == page_back_row();
}

void openpete_menu_note_row_cap(float cap_h) {
    s_row_cap_drawn = cap_h > 0.0f ? cap_h : 0.0f;
}

void openpete_menu_note_close_rect(float x0, float y0, float x1, float y1) {
    if (x0 != s_close_rect[0] || y0 != s_close_rect[1] ||
        x1 != s_close_rect[2] || y1 != s_close_rect[3])
        openpete_host_mouse_probe_log("menu", "close rect [%g,%g]x[%g,%g]",
                                      x0, x1, y0, y1);
    s_close_rect[0] = x0; s_close_rect[1] = y0;
    s_close_rect[2] = x1; s_close_rect[3] = y1;
}

/** @brief Test whether an overlay-space point lies on the close glyph.
 *
 * Tests the ink rect the text builder published; before its first build the
 * rect has zero width and the layout's close square stands in. Edges are
 * inclusive.
 * @param L The current menu layout.
 * @param x Point x in units of window height.
 * @param y Point y in units of window height.
 * @return Non-zero when the point is on the glyph. */
static int menu_in_close(const openpete_menu_layout_t* L, float x, float y) {
    if (s_close_rect[2] > s_close_rect[0])
        return x >= s_close_rect[0] && x <= s_close_rect[2] &&
               y >= s_close_rect[1] && y <= s_close_rect[3];
    return x >= L->close_x && x <= L->close_x + L->close_cap_h &&
           y >= L->close_y && y <= L->close_y + L->close_cap_h;
}

void openpete_menu_mouse_poll(void) {
    if (!s_open) return;
    /* While Controls waits for an input, a click is that input. */
    if (openpete_host_mouse_owned() == OPENPETE_MOUSE_OWNED_DEVUI || s_ct_pending >= 0) {
        menu_mouse_snap();
        return;
    }
    openpete_mouse_state_t st;
    openpete_host_input_mouse(&st);

    uint64_t press[OPENPETE_MOUSE_BUTTONS];
    for (int b = 0; b < OPENPETE_MOUSE_BUTTONS; b++)
        press[b] = openpete_host_mouse_press_total(b);
    const int64_t wheel = openpete_host_mouse_wheel_total();
    int64_t left        = (int64_t)(press[OPENPETE_MOUSE_BTN_LEFT]  - s_m_press[OPENPETE_MOUSE_BTN_LEFT]);
    const int64_t right = (int64_t)(press[OPENPETE_MOUSE_BTN_RIGHT] - s_m_press[OPENPETE_MOUSE_BTN_RIGHT]);
    const int64_t notch = wheel_notches(wheel) - wheel_notches(s_m_wheel);
    memcpy(s_m_press, press, sizeof press);
    s_m_wheel = wheel;

    if (st.win_h <= 0.0f) return;
    /* Overlay space: units of window height, origin top-left. The divisor is
     * the point height, so a display scale cancels. */
    const float x = st.px / st.win_h, y = st.py / st.win_h;
    openpete_menu_layout_t L;
    openpete_menu_get_layout(&L);

    const int in_panel = x >= L.panel_x0 && x <= L.panel_x1 &&
                         y >= L.panel_y0 && y <= L.panel_y1;
    int hit = -1;
    if (in_panel)
        for (int i = 0; i < L.row_count; i++)
            if (fabsf(y - L.row_y[i]) <= L.row_h * 0.5f) { hit = i; break; }
    if (L.header_back_row >= 0) {
        if (hit == L.header_back_row) hit = -1;
        if (x >= L.header_back_x && x <= L.header_back_x + L.header_back_w &&
            y >= L.close_y && y <= L.close_y + L.close_cap_h)
            hit = L.header_back_row;
    }
    const int in_close = menu_in_close(&L, x, y);

    /* Hover: only a pointer move can take the cursor, and only to a row that
     * differs, so a resting pointer never overrides keyboard nav and a move
     * within the row never disarms EXIT. */
    if (st.px != s_m_px || st.py != s_m_py) {
        s_m_px = st.px; s_m_py = st.py;
        if (in_close && !s_close_sel) { s_close_sel = 1; s_quit_armed = 0; }
        if (hit >= 0 && !in_close && (hit != s_cursor || s_close_sel)) {
            openpete_menu_set_cursor(hit);
            openpete_host_mouse_probe_log("menu", "hover row=%d (%g,%g)", hit, x, y);
        }
    }

    if (s_page == MENU_PAGE_COLOUR) {
        const int k = hit >= 0 ? cu_slider(hit) : -1;
        if (left > 0 && k >= 0 && !in_close) {
            if (hit != s_cursor) openpete_menu_set_cursor(hit);
            s_cu_drag = x >= CU_BAR_X0 - 0.015f && x <= CU_BAR_X1 + 0.015f ? k : -1;
            if (s_cu_drag >= 0) cu_point(k, x);
            left = 0;
        } else if (s_cu_drag >= 0 && (st.buttons & OPENPETE_MOUSE_LEFT)) cu_point(s_cu_drag, x);
        else s_cu_drag = -1;
    }

    for (int64_t n = 0; n < left; n++) {
        if (in_close) {
            openpete_host_mouse_probe_log("menu", "click X -> close");
            openpete_menu_toggle();
            return;
        }
        if (hit < 0) {
            openpete_host_mouse_probe_log("menu", "click outside rows (%g,%g) ignored", x, y);
            continue;
        }
        if (hit != s_cursor) openpete_menu_set_cursor(hit);
        if (openpete_menu_row_centered(hit) || page_text_row(hit) ||
            s_page == MENU_PAGE_CONTROLS || s_page == MENU_PAGE_CUSTOMIZE) {
            openpete_host_mouse_probe_log("menu", "click row=%d -> activate", hit);
            openpete_menu_activate();
        } else {
            openpete_host_mouse_probe_log("menu", "click row=%d -> adjust +1", hit);
            openpete_menu_adjust(+1);
        }
    }
    for (int64_t n = 0; n < right; n++) {
        if (hit < 0 || row_action_only(hit)) {
            openpete_host_mouse_probe_log("menu", "right click row=%d inert", hit);
            continue;
        }
        if (hit != s_cursor) openpete_menu_set_cursor(hit);
        openpete_host_mouse_probe_log("menu", "right click row=%d -> adjust -1", hit);
        openpete_menu_adjust(-1);
    }
    if (notch) {
        if (hit < 0 || row_action_only(hit)) {
            openpete_host_mouse_probe_log("menu", "wheel %lld row=%d inert",
                                          (long long)notch, hit);
        } else {
            if (hit != s_cursor) openpete_menu_set_cursor(hit);
            for (int64_t n = notch > 0 ? notch : -notch; n > 0; n--) {
                openpete_host_mouse_probe_log("menu", "wheel row=%d -> adjust %+d",
                                              hit, notch > 0 ? 1 : -1);
                openpete_menu_adjust(notch > 0 ? +1 : -1);
            }
        }
    }
}

int openpete_menu_toggle(void) {
    s_open = !s_open;
    s_close_sel = 0;
    if (s_open) {
        /* Re-sync the rows a hotkey can change while the menu is closed, so the
         * menu never shows a stale value: SHOW FPS (--perf-stats / the M
         * overlay's Performance stats row), LOD (the "L" toggle flips
         * the wanted LOD mode), and FREECAM (the "F" key / left-stick
         * click). FOG reads the live pin and needs no re-sync. */
        s_showfps_idx = openpete_native_fps_overlay_enabled();
        s_lod_idx     = openpete_no_lod_wanted() ? 1 : 0;
        s_freecam_idx = openpete_freecam_active() ? 1 : 0;
        s_wobble_idx  = wobble_idx_from_live();   /* M-overlay knob moves the snap */
        s_pixel_idx   = pixel_idx_from_live();    /* M-overlay knob moves the quantize */
        s_texmap_idx  = openpete_native_get_texture_mapping();   /* M-overlay row moves it */
        s_dither_idx  = openpete_native_get_dither();            /* M-overlay row moves it */
        s_quit_armed  = 0;   /* never re-open onto a primed EXIT */
        if (s_page == MENU_PAGE_ROOM) {
            if (!s_room_draft) room_load();
            s_room_draft = 0;
        }
        if (cu_page()) cu_load();
        menu_mouse_snap();   /* a press before this open is not a click */
        log_state("opened");
    } else {
        OPL_INFO_F("menu", "%s", "closed");
        /* The press that closes the menu is not one for the game or a hotkey. */
        openpete_host_input_withhold();
        for (int b = KM_MOUSE_LEFT; b <= KM_MOUSE_X2; b++) openpete_keymap_consume_input(KM_SRC_MOUSEBTN, b);
        room_edit_end(0);
        if (cu_page()) cu_save();
        s_room_draft = 0;
        if (s_ct_pending >= 0) { openpete_rebind_request_cancel("menu"); s_ct_pending = -1; }   /* host-control: exempt: key bindings */
        if (s_page != MENU_PAGE_SETTINGS) { s_page = MENU_PAGE_SETTINGS; s_cursor = 0; }
        openpete_settings_save_flush("menu-close");
    }
    return s_open;
}

int openpete_menu_is_open(void) { return s_open; }

int openpete_menu_cursor(void) { return s_close_sel ? -1 : s_cursor; }

void openpete_menu_get_layout(openpete_menu_layout_t* out) {
    if (!out) return;
    /* Full-height, flush-left sidebar. Overlay space: x = window-height
     * fractions (0 = left window edge), y = [0,1] = the FULL window height
     * (window-relative, not the letterboxed game viewport). */
    out->panel_x0 = 0.0f;  out->panel_x1 = 0.62f;
    out->panel_y0 = 0.0f;  out->panel_y1 = 1.0f;
    /* Fill a y for EVERY row the draw loop will visit (row_count), capped only
     * by the row_y array's real capacity. */
    const int cap = (int)(sizeof(out->row_y) / sizeof(out->row_y[0]));
    const int rows = page_rows();
    const int quit = page_back_row();
    const int N = (rows < cap) ? rows : cap;
    out->row_count = N;
    /* Styled after the game's pause menu: a compact block (title + rows) with
     * tight line spacing, TOP-ALIGNED in the panel (a small margin from the top).
     * The title shares one line with the corner glyphs, and is small enough
     * for the longest one to end before them. */
    const float header_y = 0.062f;
    const float title_cap = 0.054f, row_cap = N > 16 ? 0.0270f : 0.0296f;
    /* row_cap is the ceiling the glyph builder shrinks from, to fit the widest
     * value ("FULLSCREEN") in the value column. It sits below the width the
     * column can take, so the clamp is a safety net for a future wider value
     * rather than what sizes the rows: while it is slack the rows draw at
     * row_cap exactly. Spacing is the same multiple of the cap the
     * pause-menu-tuned pitch was, so the list shortens with the glyphs instead
     * of thinning them. */
    const float spacing   = N > 16 ? 0.0395f : 0.0442f;
    const float top_pad   = 0.055f;   /* panel bottom -> EXIT bottom */
    const float title_gap = 0.062f;   /* title bottom -> first row top */
    out->title_cap_h = title_cap;
    out->title_y     = out->panel_y0 + header_y;
    out->row_cap_h   = row_cap;
    out->row_h       = spacing;        /* (selection bar removed; kept ≈ line pitch) */
    const float first = out->panel_y0 + header_y + title_cap * 0.5f + title_gap + row_cap * 0.5f;
    for (int i = 0; i < N; i++)
        out->row_y[i] = first + spacing * (float)i;
    /* EXIT acts, it doesn't set: it leaves the settings block and anchors to
     * the panel's bottom edge at the same inset the title keeps from the top,
     * so the block reads as framed rather than trailing off. Its ink bottom,
     * not its nominal box, is what lands on the inset, hence the drawn cap.
     * The draw and the hit test both read this y. */
    if (quit < N) {
        const float drawn = s_row_cap_drawn > 0.0f ? s_row_cap_drawn : row_cap;
        out->row_y[quit] = out->panel_y1 - top_pad - drawn * 0.5f;
    }
    /* Hint line: centred in the gap between the row above EXIT and EXIT's
     * ink, two row pitches tall, so it never sits inside a row's hit band. */
    out->hint_cap_h = 0.020f;
    out->hint_y = out->row_y[N - 1];
    if (quit < N && quit > 0) {
        const float drawn = s_row_cap_drawn > 0.0f ? s_row_cap_drawn : row_cap;
        const float above = out->row_y[quit - 1] + drawn * 0.5f;
        const float below = out->row_y[quit] - drawn * 0.5f;
        out->hint_y = 0.5f * (above + below);
    }
    /* Split point (labels right-align to label_x, values left-align at value_x).
     * Kept left of centre - reduces the left padding and gives the widest row's
     * value ("EXTENDED") room before the right border. */
    out->label_x = 0.300f;   /* label RIGHT-edge column */
    out->value_x = 0.335f;   /* value LEFT column        */
    /* Close glyph: a square in the panel's top-right corner, on the title's
     * line and clear of its right end. The back arrow sits beside it. */
    const float close_cap = 0.046f, close_pad = header_y - close_cap * 0.5f;
    out->close_cap_h = close_cap;
    out->close_x     = out->panel_x1 - close_pad - close_cap;
    out->close_y     = out->panel_y0 + close_pad;
    const int subpage = s_page == MENU_PAGE_CONTROLS || s_page == MENU_PAGE_ADVANCED ||
                        s_page == MENU_PAGE_VISUAL || s_page == MENU_PAGE_PREFS || cu_page() || mo_page();
    out->header_back_row = subpage ? quit : -1;
    out->header_back_w = close_cap * OPENPETE_MENU_BACK_ASPECT;
    out->header_back_x = out->close_x - out->header_back_w - 0.014f;
    if (subpage) out->row_y[quit] = out->close_y + close_cap * 0.5f;
}

const char* openpete_menu_title(void) {
    switch (s_page) {
    case MENU_PAGE_ROOM:     return "ROOM SETUP";
    case MENU_PAGE_CONTROLS: return "CONTROLS";
    case MENU_PAGE_ADVANCED: return "CHEATS";
    case MENU_PAGE_MODS:     return "MODS";
    case MENU_PAGE_MODSET:   return "MOD SETTINGS";
    case MENU_PAGE_VISUAL:   return "DISPLAY";
    case MENU_PAGE_PREFS:    return "PREFS";
    case MENU_PAGE_CUSTOMIZE: return "CUSTOMIZE";
    case MENU_PAGE_COLOUR:   return CC_ROW[s_cu_row].label;
    default:                 return "SETTINGS";
    }
}

static SDL_AtomicInt s_page_request;   /* page + 1, 0 = none */

void openpete_menu_request_page(int page) { SDL_SetAtomicInt(&s_page_request, page + 1); }

int openpete_menu_take_page_request(void) {
    const int r = SDL_SetAtomicInt(&s_page_request, 0);
    if (r <= 0) return 0;
    openpete_menu_open_page(r - 1);
    return 1;
}

void openpete_menu_open_page(int page) {
    const int draft = s_room_draft;
    if (s_open) openpete_menu_toggle();
    s_room_draft = draft;
    s_page = (page == MENU_PAGE_ROOM || page == MENU_PAGE_CONTROLS || page == MENU_PAGE_ADVANCED ||
              page == MENU_PAGE_VISUAL || page == MENU_PAGE_PREFS || page == MENU_PAGE_CUSTOMIZE || page == MENU_PAGE_COLOUR ||
              page == MENU_PAGE_MODS || page == MENU_PAGE_MODSET)
                 ? page : MENU_PAGE_SETTINGS;
    s_cursor = 0;
    if (s_page == MENU_PAGE_ADVANCED) ad_load();
    openpete_menu_toggle();
}

const char* openpete_menu_row_label(int row) {
    if (s_page == MENU_PAGE_ROOM) {
        if (!s_room_found && row == RR_MODE) return "NOT INSTALLED";
        return (row >= 0 && row < RR_COUNT) ? RR_LABEL[row] : "";
    }
    if (cu_page()) return cu_label(row);
    if (s_page == MENU_PAGE_CONTROLS) {
        if (row == CT_RESET) return "RESET ALL";
        if (row == CT_BACK) return "BACK";
        return (row >= 0 && row < CT_BUTTONS) ? CT_ROW[row].label : "";
    }
    if (s_page == MENU_PAGE_ADVANCED) return (row >= 0 && row <= ad_back_row()) ? AD_LABEL[ad_row(row)] : "";
    if (s_page == MENU_PAGE_MODS) return mo_label(row);
    if (s_page == MENU_PAGE_MODSET) return row >= 0 && row < MS_COUNT ? MS_LABEL[row] : "";
    row = set_row(row);
    if (row == -1) return "BACK";
    if (row == ROW_QUIT && s_quit_armed) return "REALLY EXIT?";
    return (row >= 0 && row < ROW_COUNT) ? ROW_LABEL[row] : "";
}

const char* openpete_menu_row_hint(int row) {
    if (set_row(row) == ROW_LANG && !disc_image_has_language())
        return "For Spanish, put your European disc of Spyro 2 (.bin) in the folder of the USA disc and restart.";
    if (s_close_sel && row < 0) return "Close the menu.";
    if (s_page == MENU_PAGE_CONTROLS) return "";
    if (s_edit_row >= 0) return "Type the new text and press Enter to keep it, or Escape to cancel.";
    if (cu_page()) return cu_hint(row);
    if (s_page == MENU_PAGE_ROOM) {
        return (row >= 0 && row < RR_COUNT) ? RR_HINT[row] : "";
    }
    if (s_page == MENU_PAGE_CONTROLS) {
        if (s_ct_pending >= 0) return "PRESS A KEY OR BUTTON. ESC CANCELS";
        if (row == CT_RESET) return "BACK TO THE DEFAULT KEYS";
        if (row == CT_BACK) return "Return to the settings.";
        return "KEYBOARD / PAD. ENTER TO CHANGE";
    }
    if (s_page == MENU_PAGE_ADVANCED && row >= 0 && row < ad_back_row() && ad_row(row) == AD_STATES) {
        /* Name the keys in use: a config may have moved them. */
        static const openpete_action_t A[3] = { OPK_STATE_SAVE, OPK_STATE_LOAD, OPK_STATE_CYCLE };   // host-control: exempt: names the keys in the hint, reads no input
        static char hint[200];
        char key[3][16];
        for (int i = 0; i < 3; i++) {
            km_source_t src[KM_MAX_SOURCES];
            if (openpete_keymap_sources(A[i], src, KM_MAX_SOURCES) > 0) ct_source_text(&src[0], key[i], sizeof key[i]);
            else snprintf(key[i], sizeof key[i], "%s", openpete_tr("No key"));
        }
        snprintf(hint, sizeof hint, openpete_language_spanish()
                 ? "Herramienta de prueba. %s guarda el momento exacto, %s lo carga y %s cambia de ranura. "
                   "Puede romper una sala en línea."
                 : "Testing tool. %s saves the exact moment, %s loads it and %s changes the slot. "
                   "Can break an online room.", key[0], key[1], key[2]);
        return hint;
    }
    if (s_page == MENU_PAGE_ADVANCED) return (row >= 0 && row <= ad_back_row()) ? AD_HINT[ad_row(row)] : "";
    if (s_page == MENU_PAGE_MODS) return mo_hint(row);
    if (s_page == MENU_PAGE_MODSET) return row >= 0 && row < MS_COUNT ? MS_HINT[row] : "";
    row = set_row(row);
    if (row == -1) return "Return to the settings.";
    if (row < 0 || row >= ROW_COUNT || !ROW_SURFACE[row].hint) return "";
    return ROW_SURFACE[row].hint;
}

/** @brief Copy a menu string in mixed case: "ROOM KEY" reads "Room Key"; abbreviations, button names and chat commands keep their form. */
static void menu_mixed_case(const char* in, char* out, size_t cap) {
    static const char* const KEEP[] = { "FPS", "FOV", "SSAA", "LOD", "L1", "L2", "R1", "R2", "TP" };
    size_t n = 0;
    while (*in && n + 1 < cap) {
        if (*in == ' ') { out[n++] = *in++; continue; }
        const size_t len = strcspn(in, " ");
        int keep = 0;
        for (size_t k = 0; k < sizeof KEEP / sizeof KEEP[0]; k++)
            keep |= strlen(KEEP[k]) == len && strncmp(KEEP[k], in, len) == 0;
        for (size_t i = 0; i < len && n + 1 < cap; i++, in++)
            out[n++] = (i && !keep) || in[-(ptrdiff_t)i] == '/' ? (char)tolower((unsigned char)*in) : *in;
    }
    out[n] = 0;
}

/** @brief Copy a menu string in the player's language: its Spanish as written, else the English in mixed case. */
static void menu_say(const char* in, char* out, size_t cap) {
    const char* es = openpete_tr(in);
    if (es != in) snprintf(out, cap, "%s", es);
    else menu_mixed_case(in, out, cap);
}

void openpete_menu_text(openpete_menu_text_t* out) {
    memset(out, 0, sizeof *out);
    static unsigned ticks;
    if (s_open || ticks++ % 15u == 0) openpete_language_set_spanish(lang_current());   /* host-control: exempt: publishes the saved row */
    if (!s_open) return;
    openpete_menu_layout_t L;
    openpete_menu_get_layout(&L);
    const int cap = (int)(sizeof out->row_y / sizeof out->row_y[0]);
    out->n = L.row_count < cap ? L.row_count : cap;
    out->header_back_row = L.header_back_row;
    out->cursor = openpete_menu_cursor();
    out->row_h = L.row_h;
    out->label_x = L.label_x; out->value_x = L.value_x;
    out->panel_x0 = L.panel_x0; out->panel_x1 = L.panel_x1;
    const int last = page_back_row();
    out->hint_y0 = (last > 0 && last < out->n ? L.row_y[last - 1] : L.panel_y0) + L.row_h * 0.75f;
    out->hint_y1 = L.header_back_row >= 0 || last >= out->n ? L.panel_y1 - 0.030f : L.row_y[last] - L.row_h * 0.9f;
    for (int i = 0; i < out->n; i++) {
        char buf[48];
        out->row_y[i] = L.row_y[i];
        out->centered[i] = (unsigned char)openpete_menu_row_centered(i);
        if (s_page == MENU_PAGE_MODS && i < mo_shown()) snprintf(out->label[i], sizeof out->label[i], "%s", openpete_menu_row_label(i));   /* a mod's own name */
        else menu_say(openpete_menu_row_label(i), out->label[i], sizeof out->label[i]);
        const char* value = openpete_menu_row_value(i, buf, (int)sizeof buf);
        /* What the player types or presses is shown as it is. A stored key
         * reads HIDDEN and an empty one NONE. */
        if ((s_page == MENU_PAGE_ROOM && (i == RR_ADDR || i == s_edit_row)) || s_page == MENU_PAGE_CONTROLS ||
            page_text_row(i))
            snprintf(out->value[i], sizeof out->value[i], "%s",
                     s_page == MENU_PAGE_ROOM && i != s_edit_row ? openpete_tr(value) : value);
        else if (s_page == MENU_PAGE_ROOM && i == RR_MODE && s_room_mode == 0 && openpete_language_spanish())
            snprintf(out->value[i], sizeof out->value[i], "Solo");   /* OFF is "No" on every other row */
        else menu_say(value, out->value[i], sizeof out->value[i]);
    }
    if (cu_page()) cu_text(out);
    snprintf(out->hint, sizeof out->hint, "%s", openpete_tr(openpete_menu_row_hint(openpete_menu_cursor())));
}

int openpete_menu_row_centered(int row) {
    if (s_page == MENU_PAGE_ROOM) return row == RR_MODS || row == RR_CHEATS || row == RR_APPLY || row == RR_BACK;
    if (cu_page()) return cu_centered(row);
    if (s_page == MENU_PAGE_CONTROLS) return row == CT_RESET || row == CT_BACK;
    if (s_page == MENU_PAGE_ADVANCED) return row == ad_back_row();
    if (s_page == MENU_PAGE_MODS) return row == mo_set_row() || row == mo_back_row();
    if (s_page == MENU_PAGE_MODSET) return row == MS_BACK;
    row = set_row(row);
    return row == -1 || row == ROW_VISUAL || row == ROW_PREFS || row == ROW_CUSTOMIZE || row == ROW_CONTROLS ||
           row == ROW_ADVANCED || row == ROW_QUIT;
}

const char* openpete_menu_row_value(int row, char* buf, int buflen) {
    if (s_page == MENU_PAGE_ROOM) return (row >= 0 && row < RR_COUNT) ? room_value(row, buf, buflen) : "";
    if (cu_page()) return cu_value(row, buf, buflen);
    if (s_page == MENU_PAGE_CONTROLS) return (row >= 0 && row < CT_COUNT) ? ct_value(row, buf, buflen) : "";
    if (s_page == MENU_PAGE_ADVANCED) return (row >= 0 && row < AD_COUNT) ? ad_value(row) : "";
    if (s_page == MENU_PAGE_MODS) return mo_value(row, buf, buflen);
    if (s_page == MENU_PAGE_MODSET) return row == MS_MOVESETS ? on_off(ms_on()) : "";
    row = set_row(row);
    if (row < 0 || row >= ROW_COUNT) return "";
    return value_str(row, buf, buflen);
}

unsigned openpete_menu_wobble_phase(void) { return s_tick; }

void openpete_menu_nav(int dy) {
    if (!s_open) return;
    if (s_edit_row >= 0 || s_ct_pending >= 0) return;
    const int rows = page_rows(), root = s_page == MENU_PAGE_SETTINGS || s_page == MENU_PAGE_ROOM;
    if (root && !s_close_sel && s_cursor == (dy > 0 ? rows - 1 : 0)) {
        s_close_sel = 1;
    } else {
        if (root && s_close_sel) s_cursor = dy > 0 ? 0 : rows - 1;
        else s_cursor = wrap_idx(s_cursor + (dy > 0 ? 1 : -1), rows);
        s_close_sel = 0;
    }
    s_quit_armed = 0;   /* leaving the row (or arriving) always re-arms safe */
    log_state("cursor");
}

void openpete_menu_set_cursor(int row) {
    if (!s_open || row < 0 || row >= page_rows() || s_ct_pending >= 0) return;
    s_close_sel = 0;
    if (row == s_cursor) return;
    if (s_edit_row >= 0) room_edit_end(1);
    s_cursor = row;
    s_quit_armed = 0;
    log_state("cursor");
}

void openpete_menu_adjust(int dx) {
    if (!s_open) return;
    const int step = (dx > 0 ? 1 : -1);
    const int root = s_page == MENU_PAGE_SETTINGS || s_page == MENU_PAGE_ROOM;
    if (s_close_sel) {   /* Left returns to the arrow */
        if (!root && step < 0) { s_close_sel = 0; log_state("cursor"); }
        return;
    }
    if (!root && s_cursor == page_back_row()) {
        if (step > 0 && s_ct_pending < 0) { s_close_sel = 1; log_state("cursor"); }
        return;
    }
    if (s_page == MENU_PAGE_ROOM) { if (s_edit_row < 0) room_adjust(step); return; }
    if (cu_page()) { if (s_edit_row < 0) cu_adjust(step); return; }
    if (s_page == MENU_PAGE_CONTROLS) return;
    if (s_page == MENU_PAGE_ADVANCED) { ad_adjust(step); log_state("set"); return; }
    if (s_page == MENU_PAGE_MODS) { mo_adjust(step); log_state("set"); return; }
    if (s_page == MENU_PAGE_MODSET) { ms_adjust(); log_state("set"); return; }
    const int cur = set_row(s_cursor);
    switch (cur) {
    case ROW_DISPLAY:
        /* Two-state cycle: either direction flips windowed <-> fullscreen
         * (apply_row); the SDL call runs on the window-owning thread, not
         * here. The value string reads the live state back.
         *
         * The toast announce_row raises at the drain therefore shows the
         * state BEFORE the flip - it is a request, not a change. It self-corrects: the
         * toggle announces on the same key when it actually runs, a present
         * or two later, and repaints this toast with the truth. */
        break;
    case ROW_ASPECT:   s_aspect_idx = wrap_idx(s_aspect_idx + step, N_ASPECT);   break;
    case ROW_FOV:      s_fov_idx    = wrap_idx(s_fov_idx    + step, N_FOV);       break;
    case ROW_FPS:      s_fps_idx    = wrap_idx(s_fps_idx    + step, N_FPS); break;
    case ROW_SHOWFPS:  s_showfps_idx = wrap_idx(s_showfps_idx + step, 2);         break;
    case ROW_VSYNC:    s_vsync_idx  = wrap_idx(s_vsync_idx  + step, 2);           break;
    case ROW_SSAA:     s_ssaa_idx   = wrap_idx(s_ssaa_idx   + step, N_SSAA);      break;
    case ROW_WOBBLE:   s_wobble_idx = wrap_idx(s_wobble_idx + step, 2);           break;
    case ROW_PIXEL:    s_pixel_idx  = wrap_idx(s_pixel_idx  + step, N_PIX);      break;
    case ROW_TEXMAP:   s_texmap_idx = wrap_idx(s_texmap_idx + step, 2);           break;
    case ROW_DITHER:   s_dither_idx = wrap_idx(s_dither_idx + step, 2);           break;
    case ROW_LOD:      s_lod_idx    = wrap_idx(s_lod_idx    + step, 2);           break;
    case ROW_FOG:      break;   /* apply_row steps from the live pin */
    case ROW_LANG:     lang_change(); break;
    case ROW_FREECAM:  s_freecam_idx = wrap_idx(s_freecam_idx + step, 2);         break;
    case ROW_MODSEL:
        if (openpete_mods_count() > 0)
            s_modsel_idx = wrap_idx(s_modsel_idx + step,
                                    openpete_mods_count());
        break;
    case ROW_MODEN: {
        /* Queue the flip of the SELECTED mod; the loader applies it at
         * the next tick boundary and records the state the value_str
         * reads back - no local shadow index to go stale. */
        const char* id = openpete_mods_id(s_modsel_idx);
        if (id)
            (void)openpete_mods_set_mod_enabled(   /* host-control: exempt: the mod set */
                id, !openpete_mods_is_enabled(id));
        break;
    }
    /* ADVANCED acts on any step and announces nothing: the menu closes
     * under it and the overlay opens. */
    case ROW_ADVANCED:
    case ROW_CONTROLS:
    case ROW_CUSTOMIZE:
    case ROW_VISUAL:
    case ROW_PREFS:
        return;   /* sub-pages open on activate only */
    /* Action rows have no value to cycle - left/right are inert on them.
     * openpete_menu_activate() is the only way in, so a stray Right on the
     * way down the list does not arm EXIT. */
    case ROW_QUIT: return;
    default: return;   /* BACK: no value */
    }
    apply_row(cur, step);
    const int row = cur;
    if (knob_request_call(announce_row, &row, sizeof row, knob_writer(KNOB_WRITER_MENU)) != 0)
        announce_row(&row, knob_writer(KNOB_WRITER_MENU));   /* a full queue: announce now */
}

void openpete_menu_activate(void) {
    if (!s_open) return;
    if (s_close_sel) { openpete_menu_toggle(); return; }
    if (s_page == MENU_PAGE_ROOM) { room_activate(); log_state("activate"); return; }
    if (cu_page()) { cu_activate(); log_state("activate"); return; }
    if (s_page == MENU_PAGE_CONTROLS) { log_state("activate"); ct_activate(); return; }
    if (s_page == MENU_PAGE_ADVANCED) { log_state("activate"); ad_activate(); return; }
    if (mo_page()) { log_state("activate"); mo_activate(); return; }
    if (!openpete_menu_row_centered(s_cursor)) return;   /* value rows: no-op */
    const int cur = set_row(s_cursor);
    if (cur == -1) {   /* BACK on VISUAL / PREFERENCES */
        const int from = s_page == MENU_PAGE_VISUAL ? ROW_VISUAL : ROW_PREFS;
        log_state("activate");
        openpete_menu_open_page(MENU_PAGE_SETTINGS);
        s_cursor = set_main_index(from);
        return;
    }
    if (cur == ROW_QUIT && s_quit_armed < 2) s_quit_armed++;   /* first press arms, second fires */
    apply_row(cur, +1);
    log_state("activate");
    /* EXIT raises no toast: arming already changes the row's own label to
     * REALLY EXIT?. */
}

void openpete_menu_back(void) {
    if (!s_open) return;
    if (s_page == MENU_PAGE_SETTINGS || s_page == MENU_PAGE_ROOM || s_ct_pending >= 0) {
        openpete_menu_toggle();
        return;
    }
    s_close_sel = 0;
    s_cursor = page_back_row();
    openpete_menu_activate();
}

void openpete_menu_tick(void) {
    s_tick++;
    if (s_open && (s_page == MENU_PAGE_ROOM || s_page == MENU_PAGE_CUSTOMIZE)) room_take_typed();
    if (s_open && s_page == MENU_PAGE_CONTROLS) ct_tick();
}

void openpete_menu_draw(void) {
    /* Intentionally empty: the native renderer draws the panel and the
     * text-moby builder draws the glyph rows. */
}
