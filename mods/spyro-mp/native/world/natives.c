/* Spyro 2 multiplayer - overrides of native functions that several levels call. Each
 * one asks the level we are in, which knows its own call sites. */
#include "level.h"

#define NATIVE_HOOK(name, hook)                     \
    static void name(CPUState* cpu) {               \
        if (g_here->hook && g_here->hook(cpu)) return; \
        g_mp_api->base(cpu);                        \
    }

NATIVE_HOOK(native_distance, on_distance)
NATIVE_HOOK(native_camera, on_camera)
NATIVE_HOOK(native_sequence_camera, on_sequence_camera)
NATIVE_HOOK(native_action, on_action)
NATIVE_HOOK(native_area_check, on_area_check)
NATIVE_HOOK(native_group_count, on_group_count)
NATIVE_HOOK(native_despawn, on_despawn)

/* A switch can end its scene before our first gameplay tick in the level. */
static void native_relocation(CPUState* cpu) {
    const LevelModule* level = level_module(psx_mod_read_word(W_LEVEL_ADDR));
    if (level->on_relocation && level->on_relocation(cpu)) return;
    g_mp_api->base(cpu);
}

int natives_init(openpete_mod_t* self) {
    static const struct { uint32_t address; void (*hook)(CPUState*); } natives[] = {
        { 0x8001BF6Cu, native_distance },
        { 0x8001F24Cu, native_sequence_camera },
        { 0x8001F4A4u, native_camera },
        { 0x8001F524u, native_relocation },
        { 0x8003873Cu, native_area_check },
        { 0x80039218u, native_group_count },
        { 0x80050648u, native_action },
        { 0x800506ACu, native_action },
        { W_DESPAWN_FN, native_despawn },
    };
    for (unsigned i = 0; i < sizeof natives / sizeof natives[0]; ++i)
        if (g_mp_api->override_addr(self, natives[i].address, natives[i].hook) != 0) return -1;
    return 0;
}
