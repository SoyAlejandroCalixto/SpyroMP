/* Spyro Recomp Trilogy - optional 16:9 widescreen (work in progress).
 *
 * A runtime mod feature (mods/preloaded/packages/spyro.widescreen), off by
 * default.
 *
 * Camera: right after the game has built its camera matrices from the
 * camera angles (SPYRO_WS_CAMERA_HOOK, the instruction after that call), the
 * first matrix row - camera-space X - is scaled by 3/4. The game then
 * projects a 4/3 wider view into its 4:3 picture, which the runtime shows
 * stretched to 16:9. The runtime's own GTE squash stays off, since the camera
 * already carries it.
 *
 * Wide in every state of SPYRO_WS_STATES once a level is loaded: playing,
 * conversations, pause, loading flights and fades, so switches between 16:9
 * and 4:3 stay rare. Only the title screen, the storybook pages and the 3D
 * cutscenes keep the original 4:3 camera (they show props that were never
 * meant to be seen at the sides), and the runtime presents those frames
 * 4:3 too. When the game leaves a wide state with a widened camera still in
 * place, the widening is undone so the 4:3 view is not squeezed.
 *
 * The kit's [widescreen] gameplay_state_addr is only a fallback: this mod
 * sets the runtime's state gate every frame, so 16:9 frames and the widened
 * camera always agree (e.g. state 0 during the boot logos, before any level
 * is loaded, stays 4:3).
 *
 * NTSC: the black bars at the top and bottom are hidden in 16:9 scenes (as
 * with "Hide black borders"), so 16:9 fills the screen; 4:3 scenes follow
 * the player's "Hide black borders" choice.
 *
 * Per kit (compile definitions):
 *   SPYRO_WS_CAMERA_HOOK   address of the instruction after the call
 *   SPYRO_WS_CAMERA_WORD   that instruction word
 *   SPYRO_WS_CAMERA_REG    register holding the camera struct base, or -1 when
 *                          SPYRO_WS_MATRIX_A/B are absolute addresses (Spyro 1)
 *   SPYRO_WS_MATRIX_A/B    offsets of the two camera matrices from it
 *   SPYRO_WS_STATE_ADDR    game state word, 0 = gameplay
 *   SPYRO_WS_LEVEL_ADDR    current level id, 0 until a level is loaded
 *   SPYRO_WS_STATES        bit mask of the state values shown wide
 *                          (bit n = state n); must match the kit's
 *                          [widescreen] gameplay_state_values
 */
#include "mod_plugins.h"
#include "cpu_state.h"

#include <stdio.h>
#include <stdlib.h>

#ifndef SPYRO_WS_LEVEL_ADDR
#define SPYRO_WS_LEVEL_ADDR 0u
#endif

#ifndef SPYRO_WS_STATES
#define SPYRO_WS_STATES 1u
#endif

#ifndef SPYRO_WS_CAMERA_HOOK
#define SPYRO_WS_CAMERA_HOOK 0u
#endif

extern void gte_set_display_aspect(int num, int den);
extern int g_psx_display_crop_rows;   /* framework patch level 8 */
extern int spyro_crop_rows(void);     /* spyro_crop.c */
extern int g_spyro_crop_user;         /* spyro_crop.c */
extern void gpu_ws_set_gameplay_state_gate(uint32_t addr, const uint32_t* values, int nvalues);

/* Tunable while testing (debug command "spyro_ws"): X scale in 1/4096. */
static volatile int s_scale = 3072;

/* Scale in use on the camera matrices right now (0 = untouched). */
static int s_applied;
static int s_active;   /* the widescreen feature is on */
static uint32_t s_base;

static void scale_row0(uint32_t matrix, int num, int den) {
    for (uint32_t i = 0; i < 3; ++i) {
        const int32_t v = (int16_t)psx_mod_read_half(matrix + 2u * i);
        psx_mod_write_half(matrix + 2u * i, (uint16_t)(int16_t)((v * num) / den));
    }
}

static int level_loaded(void) {
    return !SPYRO_WS_LEVEL_ADDR || psx_mod_read_word(SPYRO_WS_LEVEL_ADDR) != 0u;
}

static int in_gameplay(void) {
    const uint32_t st = psx_mod_read_word(SPYRO_WS_STATE_ADDR);
    return st < 32u && ((SPYRO_WS_STATES >> st) & 1u) && level_loaded();
}

/* Tell the runtime which state values are presented 16:9 right now: the
 * wide states once a level is loaded, none before. */
static void update_state_gate(void) {
    static const uint32_t never = 0xFFFFFFFFu;
    uint32_t wide[32];
    int n = 0;
    if (level_loaded())
        for (uint32_t i = 0; i < 32u; ++i)
            if ((SPYRO_WS_STATES >> i) & 1u) wide[n++] = i;
    if (n) gpu_ws_set_gameplay_state_gate(SPYRO_WS_STATE_ADDR, wide, n);
    else gpu_ws_set_gameplay_state_gate(SPYRO_WS_STATE_ADDR, &never, 1);
}

static void spyro_widescreen_camera(struct CPUState* cpu, uint32_t address) {
    (void)address;
    s_applied = 0;                        /* the game has just rebuilt them */
    if (!in_gameplay()) return;
#if SPYRO_WS_CAMERA_REG >= 0
    s_base = cpu->gpr[SPYRO_WS_CAMERA_REG];
#else
    (void)cpu;
    s_base = 0;
#endif
    scale_row0(s_base + (uint32_t)(SPYRO_WS_MATRIX_A), s_scale, 4096);
    scale_row0(s_base + (uint32_t)(SPYRO_WS_MATRIX_B), s_scale, 4096);
    s_applied = s_scale;
    psx_mod_counter_add("spyro_ws.camera", 1);
}

/* For overlays: whether this frame is shown 16:9 (the game's 512x240 picture
 * stretched over a 16:9 area) rather than 4:3. Any thread. */
int spyro_ws_wide_now(void) { return s_active && in_gameplay(); }

static void spyro_widescreen_activate(void) {
    s_active = 1;
    (void)psx_mod_set_fixed_display_aspect(16, 9);
    s_applied = 0;
    update_state_gate();
}

static void spyro_widescreen_vblank(void) {
    gte_set_display_aspect(4, 3);
    update_state_gate();
    g_psx_display_crop_rows = (in_gameplay() || g_spyro_crop_user) ? spyro_crop_rows() : 0;
    if (s_applied && !in_gameplay()) {    /* paused with a widened camera */
        scale_row0(s_base + (uint32_t)(SPYRO_WS_MATRIX_A), 4096, s_applied);
        scale_row0(s_base + (uint32_t)(SPYRO_WS_MATRIX_B), 4096, s_applied);
        s_applied = 0;
        psx_mod_counter_add("spyro_ws.unsquash", 1);
    }
}

static int spyro_ws_command(const char* args, char* reply, int cap) {
    int v;
    if (args && sscanf(args, "scale %d", &v) == 1 && v > 0 && v <= 8192) s_scale = v;
    snprintf(reply, (size_t)cap, "scale=%d", s_scale);
    return 0;
}

PSX_MOD_CONSTRUCTOR(spyro_register_widescreen) {
    (void)psx_mod_register_activation_plugin("spyro.widescreen", spyro_widescreen_activate);
    (void)psx_mod_register_vblank_plugin("spyro.widescreen", spyro_widescreen_vblank);
    if (SPYRO_WS_CAMERA_HOOK)
        (void)psx_mod_register_instruction_plugin("spyro.widescreen", SPYRO_WS_CAMERA_HOOK,
                                                  SPYRO_WS_CAMERA_WORD, spyro_widescreen_camera);
    (void)psx_mod_register_command("spyro_ws", spyro_ws_command);
}
