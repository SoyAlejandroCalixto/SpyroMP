/* Spyro Recomp Trilogy - "Hide black borders" (NTSC versions), always on.
 *
 * The NTSC Spyro games draw only the middle rows of their 240-line picture
 * and leave thin black bars above and below (a CRT hid them in its
 * overscan). This mod feature (mods/preloaded/packages/spyro.crop-borders,
 * off by default) hides SPYRO_CROP_ROWS rows at the top and bottom; the 4:3
 * presentation then stretches the rest to full height, as a CRT did.
 * The app and the in-game menu switch it in mods/state.toml; the menu also
 * applies it live (spyro_menu.cpp). The runtime side is framework patch
 * level 8 (g_psx_display_crop_rows in gpu.c). */
#include "mod_plugins.h"

#ifndef SPYRO_CROP_ROWS
#define SPYRO_CROP_ROWS 0
#endif

extern int g_psx_display_crop_rows;

int spyro_crop_rows(void) { return SPYRO_CROP_ROWS; }

/* The player's choice, kept apart from g_psx_display_crop_rows because
 * widescreen (spyro_widescreen.c) hides the bars in 16:9 scenes on its own
 * and goes back to this choice in 4:3 scenes. */
int g_spyro_crop_user;

/* Always on: the bars are hidden from the start, whatever mods/state.toml
 * says (the menu no longer offers the choice). The mod feature stays
 * registered, or a state.toml that lists it would refuse to start. */
static void spyro_crop_activate(void) {
    g_spyro_crop_user = SPYRO_CROP_ROWS > 0;
    g_psx_display_crop_rows = SPYRO_CROP_ROWS;
}

PSX_MOD_CONSTRUCTOR(spyro_register_crop) {
    spyro_crop_activate();
    (void)psx_mod_register_activation_plugin("spyro.crop-borders", spyro_crop_activate);
}
