/* Aquaria Towers: the shark that eats Spyro (0x9C, update 0x80078058). It chases in
 * state 0xA, swallows in 2 and calls the death routine in 3 (0x800788E8), always on
 * the local Spyro and at any distance. So it belongs to whoever it chases until the
 * death or its own. The others park their copy: a state its update ignores, with the
 * same animation. */
#include "actors.h"

#define SHARK_TYPE    0x9Cu
#define SHARK_PARK    0x40u         /* added to the state; the update stops at 0xA */
#define SHARK_BITE    2u            /* animation that locks the local Spyro in every state (0x800784E4) */

static unsigned s_shark_parked[256];    /* when the copy last heard from its owner */
static int s_shark_inside;              /* one of them has our Spyro */

int shark_is(int i, uint32_t type) { return g_level == W_AQUARIA && type == SHARK_TYPE && i < g_count && i < 256; }

static int shark_full(uint8_t state) { return state == 2 || state == 3; }

static int shark_hunts(uint8_t state) { return state == 0x0A || shark_full(state); }

static int shark_away(uint8_t state) { return state >= SHARK_PARK && state < 0x80; }

/* Who sends it: 1 us, 0 not us, -1 the closest, as usual. */
int shark_ours(int i, uint32_t type) {
    if (!shark_is(i, type)) return -1;
    const uint8_t state = psx_mod_read_byte(g_base + (uint32_t)i * W_MOBY + 0x48);
    return shark_away(state) ? 0 : shark_hunts(state) ? 1 : -1;
}

/* Whether to keep ours when `in` arrives. */
int shark_keep(int i, uint32_t type, uint8_t in, int keep, int from, int slot) {
    if (!shark_is(i, type)) return keep;
    const uint8_t state = psx_mod_read_byte(g_base + (uint32_t)i * W_MOBY + 0x48);
    if (shark_away(state)) return 0;
    if (shark_full(state)) return 1;
    if (shark_full(in)) return 0;
    if (shark_hunts(state)) return !shark_hunts(in) || slot < from;
    return shark_hunts(in) ? 0 : keep;
}

uint8_t shark_state(int i, uint32_t type, uint8_t in) {
    if (!shark_is(i, type) || !shark_hunts(in)) return in;
    s_shark_parked[i] = g_frame;
    return in | SHARK_PARK;
}

/* The sharks of a group take turns with a word in the data of one of them. Each client
 * keeps its own, or a partner's snapshot would let two of them hunt at once. */
int shark_turn(int i, uint32_t type, uint32_t at) {
    return shark_is(i, type) && at == psx_mod_read_word(psx_mod_read_word(g_base + (uint32_t)i * W_MOBY) + 0x0C);
}

void sharks_tick(int n) {
    if (g_level != W_AQUARIA || !g_base) { s_shark_inside = 0; return; }
    int inside = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < g_count && i < 256; ++i) {
            const uint32_t m = g_base + (uint32_t)i * W_MOBY, ai = psx_mod_read_word(m);
            uint8_t state = psx_mod_read_byte(m + 0x48);
            if (moby_type(m) != SHARK_TYPE || !in_ram(ai)) continue;
            const uint32_t turn = psx_mod_read_word(ai + 0x0C);
            if (pass) {     /* taken while one of the group hunts, here or on a partner */
                if (state < 0x80 && (shark_away(state) || shark_hunts(state)) && in_ram(turn)) psx_mod_write_word(turn, 1);
                continue;
            }
            if (in_ram(turn)) psx_mod_write_word(turn, 0);
            if (shark_away(state) && (!n || g_frame - s_shark_parked[i] > 45)) {
                state = 1;                                  /* its owner is gone: back to its round */
                psx_mod_write_byte(m + 0x48, state);
                psx_mod_write_byte(m + 0x45, 0);
                moby_anim(m, 1);
            }
            inside |= shark_full(state);
        }
    /* A partner can kill it with our Spyro inside, and only the native kill shows him again. */
    if (s_shark_inside && !inside) psx_mod_write_word(W_SPYRO_ADDR + 0x260, 0);
    s_shark_inside = inside;
}

/* The bite locks the pad from the animation alone. Hide it from the update of a copy. */
static void sharks_update(CPUState* cpu) {
    int biting[16], n = 0;
    if (g_base && g_level == W_AQUARIA && psx_mod_read_word(W_LEVEL_ADDR) == W_AQUARIA)
        for (int i = 0; i < g_count && i < 256 && n < 16; ++i) {
            const uint32_t m = g_base + (uint32_t)i * W_MOBY;
            if (moby_type(m) != SHARK_TYPE || !shark_away(psx_mod_read_byte(m + 0x48)) ||
                psx_mod_read_byte(m + 0x3D) != SHARK_BITE) continue;
            psx_mod_write_byte(m + 0x3D, 1);
            biting[n++] = i;
        }
    g_mp_api->base(cpu);
    while (n--) {
        const uint32_t m = g_base + (uint32_t)biting[n] * W_MOBY;
        if (shark_away(psx_mod_read_byte(m + 0x48))) psx_mod_write_byte(m + 0x3D, SHARK_BITE);
    }
}

int sharks_init(openpete_mod_t* self) { return g_mp_api->override_ovl(self, 10u, 0x800707C8u, sharks_update); }
