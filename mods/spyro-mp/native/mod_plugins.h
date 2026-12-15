/* mods/spyro-mp/native/mod_plugins.h - the few PSXRecomp mod calls the
 * multiplayer sources use, on top of the openpete mod API. Guest reads and
 * writes go through api->guest, so they are legal only in tick context. */
#ifndef SPYRO_MP_MOD_PLUGINS_H
#define SPYRO_MP_MOD_PLUGINS_H

#include <stdint.h>
#include <string.h>
#include <openpete_mod_api.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const openpete_mod_api_t* g_mp_api;   /* spyro_mp.c */

static inline uint32_t psx_mod_read_word(uint32_t a) {
    const void* p = g_mp_api->guest(a);
    uint32_t v = 0;
    if (p) memcpy(&v, p, 4);
    return v;
}

static inline uint8_t psx_mod_read_byte(uint32_t a) {
    const uint8_t* p = (const uint8_t*)g_mp_api->guest(a);
    return p ? *p : 0;
}

static inline void psx_mod_write_word(uint32_t a, uint32_t v) {
    void* p = g_mp_api->guest(a);
    if (p) memcpy(p, &v, 4);
}

static inline void psx_mod_write_byte(uint32_t a, uint8_t v) {
    uint8_t* p = (uint8_t*)g_mp_api->guest(a);
    if (p) *p = v;
}

#ifdef __cplusplus
}
#endif

#endif
