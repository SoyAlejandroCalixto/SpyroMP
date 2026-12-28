/* mods/spyro-mp/native/spyro_mp_character.h - which character the player is. */
#ifndef SPYRO_MP_CHARACTER_H
#define SPYRO_MP_CHARACTER_H
#include <stdint.h>

typedef struct {
    char id[64];        /* the mod's, "" for Spyro */
    char name[32];
    char about[2][256]; /* English and Spanish */
    char needs[2][256]; /* what is missing before anyone can wear it, or "" */
    int moves;          /* it has its own */
} SpyroMpCharacter;

/* Tick context, all of them. */
int  spyro_mp_character_list(SpyroMpCharacter* out, int cap);   /* Spyro first, then the characters of the mods that are on, by name */
const char* spyro_mp_character_chosen(void);                    /* an id, also one whose mod is off now */
void spyro_mp_character_try(const char* id);                    /* wear it without choosing it; NULL ends that */
int  spyro_mp_character_choose(const char* id);                 /* 0 when saved; it is worn either way */
void spyro_mp_character_face_camera(int open);                  /* every tick, with the page open or not */

/* The others. `look` names a character in every game, 0 = Spyro, and `pose` is its clip, the
 * next one, their frames, the sixteenths between them and these bits. */
enum { MP_POSE_FINE = 0x10, MP_POSE_NO_FLAME = 0x20, MP_POSE_NO_SPARX = 0x40 };   /* the low four: the rest of the yaw */
#define MP_CHARACTER_OBJECTS 8
void spyro_mp_character_publish(uint32_t* look, uint8_t pose[6]);
int  spyro_mp_character_find(uint32_t look);
uint32_t spyro_mp_character_other(uint32_t at, int which, const uint8_t pose[6], const int32_t position[3], uint32_t turn);
int  spyro_mp_character_hit(void);                              /* what the moveset hits with in this tick, an op_char_hit_t */

#endif
