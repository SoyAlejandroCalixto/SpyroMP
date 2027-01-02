/* Winter Tundra. Its rock (type 682) spawns its orb while the breaker's native
 * update runs, so a replicated despawn has to spawn it as well. The rock is
 * marked collected only once the orb is taken, as the game does: until then it
 * comes back on a reload, which gives whoever lost the orb another try. */
#include "../world/level.h"

#define W_TUNDRA_INDEX  21u
#define W_TUNDRA_ROCK   682u
#define W_ORB_TYPE      113u
#define W_ROCK_ORB      2u     /* orb number, orb AI +0x12 */

static int tundra_rock(int i) {
    return g_level == W_TUNDRA && i < g_count && moby_type(g_base + (uint32_t)i * W_MOBY) == W_TUNDRA_ROCK;
}

/* What 0x80078AE4-0x80078B28 does. 0: no room, try again on the next summary. */
static int rock_orb_taken(void) {
    return (psx_mod_read_byte(W_LEVEL_ORBS + W_TUNDRA_INDEX) >> W_ROCK_ORB) & 1;
}

static int spawn_rock_orb(uint32_t rock) {
    if (rock_orb_taken()) return 1;
    const uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    const uint32_t spawn = psx_mod_read_word(W_SPAWN_FN_PTR);
    if (!g_cpu || !in_ram(slot) || !in_ram(limit) || !in_ram(spawn) ||
        slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY) return 0;
    CPUState* c = g_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = W_ORB_TYPE;
    c->a1 = rock;
    g_mp_api->call(c, spawn);
    const uint32_t orb = c->v0;
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
    if (!in_ram(orb) || !in_ram(psx_mod_read_word(orb))) return 0;
    psx_mod_write_byte(psx_mod_read_word(orb) + 0x12, W_ROCK_ORB);
    psx_mod_write_byte(psx_mod_read_word(orb) + 0x13, 0);
    psx_mod_write_byte(orb + 0x54, W_ROCK_ORB);
    psx_mod_write_word(orb + 0x14, psx_mod_read_word(orb + 0x14) + 300u);
    return 1;
}

/* A partner took the orb: ours goes too, unless we are already taking it. */
static void remove_rock_orb(void) {
    if (g_level != W_TUNDRA || !g_base || !g_cpu || psx_mod_read_word(W_LEVEL_ADDR) != W_TUNDRA) return;
    for (int i = 0; i < g_count; ++i)
        if (tundra_rock(i)) mark_collected(i);
    for (int i = g_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        const int parent = psx_mod_read_byte(m + 0x3A);
        if (moby_type(m) == W_ORB_TYPE && !psx_mod_read_byte(m + 0x48) && tundra_rock(parent)) despawn_spawned(m);
    }
}

static int tundra_despawning(int i, uint32_t m) {
    if (!tundra_rock(i)) return DESPAWN_NOW;
    if (!spawn_rock_orb(m)) return DESPAWN_LATER;
    return rock_orb_taken() ? DESPAWN_NOW : DESPAWN_UNCOLLECTED;
}

static void tundra_orbs_arrived(unsigned level_index, uint8_t bits) {
    if (level_index == W_TUNDRA_INDEX && (bits & (1u << W_ROCK_ORB))) remove_rock_orb();
}

const LevelModule tundra_level = {
    .id = W_TUNDRA,
    .despawning = tundra_despawning,
    .orbs_arrived = tundra_orbs_arrived,
};
