/* Spyro 2 multiplayer - gems and the baskets and vases that hold them.
 *
 * Gems (type 1) are not streamed: when one is picked up (byte +0x48 goes
 * from 1 to 0xFD), message 'G' says so, and the receiver counts it. Each gem is
 * announced once.
 *   u8 'G', u8 0, u16 level, u32 moby array address, u16 index */
#include "level.h"

#define W_GEM_PICKED 0xFDu   /* byte +0x48 of a gem: 1 while it is there */
#define W_GEMS_PICKED  0x800670B0u  /* count; colour ring at W_GEM_RING + (count & 31) */
#define W_GEM_RING     0x80078218u
#define W_ALL_GEMS_MSG 0x800676B8u  /* 0x78 = "all gems" message */
/* 'J': level, moby array address and a bitmap of containers with a live
 * child. The parent's durable gem bit is authoritative once collected.
 * The dynamic slot and all guest pointers belong to the receiving game. */
#define W_DROP_GEM      0x80039334u

static uint8_t s_gem_counted[W_GEM_KEYS]; /* picked by someone else since the level loaded */
static uint8_t s_drop_pending[W_GEM_BYTES], s_drop_sent[W_GEM_BYTES];

uint8_t g_gem_done[W_MAX_MOBYS];   /* gem picked up here or announced */
uint8_t g_gem_colour[W_GEM_KEYS]; /* fixed loose gems and gem-bearing containers */
unsigned g_drop_spawned;
unsigned g_gems_sent, g_gems_recv;
unsigned g_dyn_sent, g_dyn_recv;

int gem_picked(uint32_t m) { return (psx_mod_read_word(m + 0x48) & 0xFF) == W_GEM_PICKED; }

void announce_gems(void) {
    for (int i = 0; i < g_count; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        if (g_gem_done[i] || moby_type(m) != 1 || !gem_picked(m)) continue;
        uint8_t msg[10] = {'G', 0};
        memcpy(msg + 2, &g_level, 2);
        memcpy(msg + 4, &g_base, 4);
        const uint16_t idx = (uint16_t)i;
        memcpy(msg + 8, &idx, 2);
        if (spyro_mp_net_send_msg(msg, sizeof(msg))) { g_gem_done[i] = 1; ++g_gems_sent; }
    }
}

/* MarkCollected (0x8004C3D4) */
void mark_collected(int i) {
    const uint32_t m = g_base + (uint32_t)i * W_MOBY;
    const uint32_t word = W_COLLECTED + 4u * (uint32_t)(i >> 5);
    const uint32_t bit = 1u << (i & 31);
    if (psx_mod_read_word(word) & bit) return;
    psx_mod_write_word(word, psx_mod_read_word(word) | bit);
    psx_mod_write_word(W_COLLECT_SUM, psx_mod_read_word(W_COLLECT_SUM) + (psx_mod_read_byte(m + 0x53) & 0x7Fu));
}

/* AddGem uses the same durable bit for a loose gem and a container's child.
 * The summary counts historic pickups silently, without queueing sounds. */
int count_gem(uint8_t colour, int key, int live) {
    const uint32_t n = psx_mod_read_word(W_LEVEL_INDEX);
    if (n >= W_LEVELS || colour >= 5) return 0;
    if (key >= 0 && key < g_count && key < W_GEM_KEYS) {
        const uint32_t a = W_GEM_BITS + W_GEM_BYTES * n + 4u * (uint32_t)(key >> 5);
        const uint32_t bit = 1u << (key & 31);
        const uint32_t have = psx_mod_read_word(a);
        if (have & bit) return 0;
        psx_mod_write_word(a, have | bit);
        mark_collected(key);
        s_gem_counted[key] = 1;
    }
    const uint32_t value = psx_mod_read_byte(W_GEM_VALUES + colour);
    const uint32_t lg = W_LEVEL_GEMS + 4u * n;
    psx_mod_write_word(lg, psx_mod_read_word(lg) + value);
    psx_mod_write_word(W_TOTAL_GEMS, psx_mod_read_word(W_TOTAL_GEMS) + value);
    if (live) {
        const uint32_t picked = psx_mod_read_word(W_GEMS_PICKED);
        psx_mod_write_byte(W_GEM_RING + (picked & 31u), colour);
        psx_mod_write_word(W_GEMS_PICKED, picked + 1);
        if (psx_mod_read_word(lg) == 100u * psx_mod_read_byte(W_LEVEL_TARGET + n) &&
            (psx_mod_read_byte(W_LEVEL_ORBS + n) != psx_mod_read_byte(W_ORB_TARGET + n) ||
             psx_mod_read_byte(W_TALISMANS + n) == 0))
            psx_mod_write_word(W_ALL_GEMS_MSG, 0x78);
    }
    return 1;
}

/* We may have broken the container locally and left its child unpicked. */
void remove_gem_source(int key) {
    despawn_local(key);
    if (g_setup_type[key] == 1 || !g_cpu) return;
    for (int i = g_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        if (!gone_byte(m) && moby_type(m) == 1 && psx_mod_read_byte(m + 0x3A) == key)
            despawn_spawned(m);
    }
}

int gem_container(unsigned key) {
    return key < (unsigned)g_count && key < UINT8_MAX &&
        g_gem_colour[key] != W_NO_COLOUR && g_setup_type[key] != 1;
}

static int spawn_container_gem(unsigned key) {
    const uint32_t parent = g_base + key * W_MOBY;
    const uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT);
    const uint32_t limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!in_ram(slot + W_MOBY - 1) || !in_ram(slot) || !in_ram(limit) ||
        slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY ||
        !in_ram(psx_mod_read_word(W_SPAWN_FN_PTR)) ||
        psx_mod_read_byte(parent + 0x50) != psx_mod_read_byte(W_GEM_VALUES + g_gem_colour[key]))
        return 0;
    CPUState* c = g_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = parent;
    c->a1 = 1;   /* Toss at the container, without the local Spyro's attack influencing it. */
    c->a2 = c->a3 = 0;
    g_mp_api->call(c, W_DROP_GEM);
    const int spawned = c->v0 == slot && moby_type(slot) == 1;
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
    if (spawned) {
        despawn_local((int)key);
        ++g_drop_spawned;
    }
    return spawned;
}

void sync_container_gems(void) {
    uint8_t msg[W_DROP_LEN] = {'J'};
    uint8_t* live = msg + 8;
    const unsigned level_index = psx_mod_read_word(W_LEVEL_INDEX);
    if (level_index >= W_LEVELS) return;
    const uint32_t collected = W_GEM_BITS + W_GEM_BYTES * level_index;
    for (int i = g_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        if (gone_byte(m) || moby_type(m) != 1) continue;
        const unsigned key = psx_mod_read_byte(m + 0x3A);
        if (gem_container(key)) live[key / 8] |= 1u << (key % 8);
    }
    int any_live = 0;
    for (unsigned byte = 0; byte < W_GEM_BYTES; ++byte) {
        const unsigned taken = psx_mod_read_byte(collected + byte);
        live[byte] &= ~taken;
        s_drop_pending[byte] &= ~taken;
        if (s_drop_pending[byte]) {
            for (unsigned bit = 0; bit < 8; ++bit) {
                const unsigned mask = 1u << bit;
                if (!(s_drop_pending[byte] & mask)) continue;
                const unsigned key = byte * 8 + bit;
                if (!gem_container(key)) s_drop_pending[byte] &= ~mask;
                else if (live[byte] & mask) {
                    despawn_local((int)key);
                    s_drop_pending[byte] &= ~mask;
                } else if (spawn_container_gem(key)) {
                    s_drop_pending[byte] &= ~mask;
                    live[byte] |= mask;
                }
            }
        }
        any_live |= live[byte];
    }
    if (!any_live) {
        memset(s_drop_sent, 0, sizeof s_drop_sent);
        return;
    }
    if (memcmp(live, s_drop_sent, W_GEM_BYTES) == 0 && g_frame % W_SUMMARY != 0) return;
    memcpy(msg + 2, &g_level, 2);
    memcpy(msg + 4, &g_base, 4);
    if (spyro_mp_net_send_msg(msg, sizeof msg)) memcpy(s_drop_sent, live, W_GEM_BYTES);
}

/* Puts gem i on our Spyro: the game picks it up the normal way. */
int pick_gem(int i) {
    const uint32_t m = g_base + (uint32_t)i * W_MOBY;
    g_gem_done[i] = 1;
    /* A gem from a container counts as the container (+0x3A: its index). */
    const uint8_t owner = psx_mod_read_byte(m + 0x3A);
    const int counted = count_gem(psx_mod_read_byte(m + 0x49), owner != 0xFF ? owner : i, 1);
    despawn_local(i);
    return counted;
}

/* 1: this gem already counted. One that Sparx is bringing us when a partner
 * picks theirs still reaches AddGem, some 20 frames after we removed it. */
int spyro_mp_world_add_gem(uint32_t gem) {
    if (!g_base || gem < g_base || !in_ram(gem) || spyro_mp_net_my_slot() < 0) return 0;
    const uint32_t index = (gem - g_base) / W_MOBY;
    const uint32_t key = index < (uint32_t)g_count ? index : psx_mod_read_byte(gem + 0x3A);
    if (key < (uint32_t)g_count && key < W_GEM_KEYS && s_gem_counted[key]) return 1;
    if (index < (uint32_t)g_count) return 0;
    uint8_t m[10] = { 'H', psx_mod_read_byte(gem + 0x49) };
    memcpy(m + 2, &g_level, 2);
    memcpy(m + 4, &g_base, 4);
    m[8] = psx_mod_read_byte(gem + 0x3A);
    queue_rel(m);
    return 0;
}

void collectibles_load(void) {
    memset(g_gem_colour, W_NO_COLOUR, sizeof g_gem_colour);
    memset(s_drop_pending, 0, sizeof s_drop_pending);
    memset(s_drop_sent, 0, sizeof s_drop_sent);
}

void collectibles_scan(int i, uint32_t m) {
    g_gem_done[i] = 0;
    if (i >= W_GEM_KEYS) return;
    s_gem_counted[i] = 0;
    /* This is the native level loader's map for revaluing saved bits.
     * Take it from our level before applying any live moby updates. */
    if (psx_mod_read_byte(m + 0x3B) != 0x7D) return;
    const uint8_t value = psx_mod_read_byte(m + 0x50);
    for (uint8_t colour = 0; colour < 5; ++colour)
        if (value == psx_mod_read_byte(W_GEM_VALUES + colour)) {
            g_gem_colour[i] = colour;
            break;
        }
}

void gem_receive(const uint8_t* msg) {
    uint16_t idx;
    memcpy(&idx, msg + 8, 2);
    if (!same_level(msg) || idx >= g_count || g_gem_done[idx]) return;
    const uint32_t m = g_base + (uint32_t)idx * W_MOBY;
    if (moby_type(m) == 1 && !gem_picked(m)) g_gems_recv += (unsigned)pick_gem(idx);
}

void spawned_gem_receive(const uint8_t* msg, int from) {
    uint16_t serial;
    memcpy(&serial, msg + 10, 2);
    if (!same_level(msg) || dyn_seen(from, serial)) return;
    const int key = msg[8] != 0xFF ? msg[8] : -1;
    if (count_gem(msg[1], key, 1)) ++g_dyn_recv;
    if (msg[1] < 5 && key >= 0 && g_gem_colour[key] != W_NO_COLOUR) remove_gem_source(key);
}

void container_gems_receive(const uint8_t* msg) {
    if (!same_level(msg)) return;
    for (unsigned i = 0; i < W_GEM_BYTES; ++i) s_drop_pending[i] |= msg[8 + i];
}
