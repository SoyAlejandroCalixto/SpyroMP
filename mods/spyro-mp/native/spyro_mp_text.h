/* mods/spyro-mp/native/spyro_mp_text.h - our own texts in the player's
 * language: the pause menu, the guidebook, the title screen, the room's
 * notices and the chat. The game's own texts are in spyro_mp_language.h. */
#ifndef SPYRO_MP_TEXT_H
#define SPYRO_MP_TEXT_H

#ifdef __cplusplus
extern "C" {
#endif

/* lang_tick sets it once the game's own strings are in that language too. */
void spyro_mp_set_spanish(int on);
int  spyro_mp_spanish(void);   /* any thread */

/* The Spanish of one of our strings, or the string itself. Notices and the
 * texts of the title screen use the game's 3D letters, which have no opening
 * question or exclamation mark. */
const char* spyro_mp_tr(const char* english);

/* Turn the accents of a string of the disc ("Metro@apolis") into UTF-8, in place. */
void spyro_mp_disc_text(char* s);

#ifdef __cplusplus
}
#endif

#endif
