/* Spyro 2 multiplayer - operations on one object of the level (a "moby", 0x58 bytes). */
#include "level.h"

/* Gems (type 1) spin and sparkle all the time: words 0x20..0x30 and
 * 0x44/0x4C change every frame. Their hash leaves those (and the AI block)
 * out, so a gem is sent only when it is picked up. */
static int gem_volatile(uint32_t off) { return (off >= 0x20 && off <= 0x30) || off == 0x44 || off == 0x4C; }

uint32_t hash_object(uint32_t moby, int ai_len) {
    uint32_t h = 2166136261u;
    const int gem = moby_type(moby) == 1;
    for (uint32_t off = 0x08; off < W_MOBY; off += 4)   /* not the bucket link (+0x04, +0x34) */
        if (off != 0x34 && (!gem || !gem_volatile(off))) h = (h ^ psx_mod_read_word(moby + off)) * 16777619u;
    const uint32_t p = psx_mod_read_word(moby);
    h = (h ^ p) * 16777619u;
    if (in_ram(p) && !gem)
        for (int off = 0; off < ai_len; off += 4) h = (h ^ psx_mod_read_word(p + (uint32_t)off)) * 16777619u;
    return h | 1u;   /* 0 means "never sent" */
}

int popcount8(unsigned v) { int c = 0; for (; v; v &= v - 1) ++c; return c; }

unsigned popcount16(unsigned mask) {
    return popcount8(mask & 255) + popcount8(mask >> 8);
}

/* Moves a copy to the bucket of the position it was given. The game only does
 * it when its own update moves the actor, so one that arrived by network and
 * stands still stays in the old bucket, where our Spyro's fire never looks. */
void relink_bucket(uint32_t m) {
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    const int cell = (rd(m + 0x0C) >> 13) + ((rd(m + 0x10) >> 13) << 5);
    if (bucket < 0 || bucket == cell || cell < 0 || cell >= 1024 || !g_cpu) return;
    /* The native unlink never ends if the moby is missing from its list. */
    uint32_t at = psx_mod_read_word(psx_mod_read_word(W_BUCKETS) + 4u * (uint32_t)bucket);
    for (int k = 0; at != m; ++k, at = psx_mod_read_word(at + 4)) if (k > 600 || !in_ram(at)) return;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = m;
    g_cpu->a1 = 2;
    g_mp_api->call(g_cpu, 0x80041538u);
    *g_cpu = saved;
}

/* Takes moby m out of bucket list b (head [W_BUCKETS] + 4b, next at +4). */
void unlink_bucket(uint32_t m, int16_t b) {
    uint32_t slot = psx_mod_read_word(W_BUCKETS) + 4u * (uint32_t)b;
    for (int n = 0; n < 4096 && in_ram(slot); ++n) {
        const uint32_t v = psx_mod_read_word(slot);
        if (v == m) { psx_mod_write_word(slot, psx_mod_read_word(m + 4)); return; }
        if (!in_ram(v)) return;
        slot = v + 4;
    }
}

/* Despawned the way index i is: 0xFD in the fixed array, 0xFE after it. */
int despawned_i(int i) {
    return psx_mod_read_byte(g_base + (uint32_t)i * W_MOBY + 0x48) == (i < g_count ? 0xFDu : 0xFEu);
}

/* What Despawn (0x8004132C) does to a moby of the fixed array. A moby
 * spawned at setup goes through the game's own Despawn, which also keeps
 * the spawned array's free list and AI block allocator; the bucket unlink is
 * ours (Despawn's walk never ends on a moby missing from its list) and
 * +0x34 = -1 tells Despawn to skip its own. */
void despawn_spawned(uint32_t m) {
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    psx_mod_write_word(m + 0x34, (psx_mod_read_word(m + 0x34) & 0xFFFF0000u) | 0xFFFFu);
    CPUState* c = g_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = m;
    g_mp_api->call(c, W_DESPAWN_FN);
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
}

void moby_place(uint32_t m, const uint32_t pos[3], uint32_t turn) {
    if (!g_cpu) return;
    for (int k = 0; k < 3; ++k) psx_mod_write_word(m + 0x0C + 4u * (uint32_t)k, pos[k]);
    psx_mod_write_word(m + 0x44, turn);
    const CPUState saved = *g_cpu;
    g_cpu->a0 = m;
    g_cpu->a1 = 6; /* 2 moves it to its new drawing sector, 4 rebuilds the matrix */
    g_mp_api->call(g_cpu, 0x80041538u);
    *g_cpu = saved;
}

/* moby_place, halfway there each time unless it is far. */
void moby_glide(uint32_t m, const int32_t pos[3], const uint8_t turn[4]) {
    uint32_t to[3], word;
    int64_t far = 0;
    for (uint32_t c = 0; c < 3; ++c) {
        const int64_t d = (int64_t)pos[c] - rd(m + 12 + 4 * c);
        far += d * d;
    }
    for (uint32_t c = 0; c < 3; ++c) {
        const int32_t at = rd(m + 12 + 4 * c);
        to[c] = (uint32_t)(far > 1500LL * 1500 ? pos[c] : at + (pos[c] - at) / 2);
    }
    memcpy(&word, turn, 4);
    /* +0x47 is not part of the turn. */
    word = (word & 0xFFFFFFu) | (psx_mod_read_word(m + 0x44) & 0xFF000000u);
    if (far || word != psx_mod_read_word(m + 0x44)) moby_place(m, to, word);
}

/* Calls a function of the game and leaves the registers as they were. */
void call_native(uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2) {
    if (!g_cpu) return;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = a0;
    g_cpu->a1 = a1;
    g_cpu->a2 = a2;
    g_mp_api->call(g_cpu, fn);
    *g_cpu = saved;
}

/* A new object of its parent's own, such as an effect, as the level's code makes
 * them. 0 when there is no room for more. */
uint32_t moby_spawn(uint32_t type, uint32_t parent) {
    const uint32_t fn = psx_mod_read_word(W_SPAWN_FN_PTR), slot = psx_mod_read_word(W_SPAWN_NEXT);
    const uint32_t limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!g_cpu || !in_ram(fn) || !in_ram(slot) || !in_ram(limit) || slot < psx_mod_read_word(W_ARRAY_END) ||
        slot >= limit - 0x15u * W_MOBY) return 0;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = type;
    g_cpu->a1 = parent;
    g_mp_api->call(g_cpu, fn);
    const uint32_t m = g_cpu->v0;
    *g_cpu = saved;
    return in_ram(m) && moby_type(m) == type && in_ram(psx_mod_read_word(m)) ? m : 0;
}

/* Despawns object i, and marks it collected, as the game does. */
void moby_hide(int i) {
    const uint32_t m = g_base + (uint32_t)i * W_MOBY;
    if (gone_byte(m)) return;
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    psx_mod_write_word(m + 0x34, psx_mod_read_word(m + 0x34) | 0xFFFFu);
    mark_collected(i);
    psx_mod_write_byte(m + 0x48, (uint8_t)W_DESPAWNED);
}

void moby_anim(uint32_t m, uint8_t anim) {
    if (psx_mod_read_byte(m + 0x3D) == anim) return;
    psx_mod_write_byte(m + 0x40, 0x72);
    psx_mod_write_byte(m + 0x3D, anim);
    psx_mod_write_byte(m + 0x3F, 0);
}

void moby_copy(uint8_t* out, uint32_t from, int len) {
    for (int k = 0; k < len; ++k) out[k] = psx_mod_read_byte(from + (uint32_t)k);
}

/* The body of actor m, except its links and the hit it has just received. The
 * same animation keeps its own frame, or it would stutter with the network. */
void moby_wear(uint32_t m, const uint8_t* body, int same) {
    uint32_t pos[3], turn;
    int64_t far = 0;
    const int anim = same && psx_mod_read_byte(m + 0x3D) == body[0x3D - 8] && psx_mod_read_byte(m + 0x3C) == body[0x3C - 8];
    for (uint32_t off = 8; off < W_MOBY; off += 4) {
        uint32_t w;
        if (off == 0x18 || off == 0x34 || (off >= 12 && off < 0x18) || off == 0x44) continue;
        if (anim && (off == 0x3C || off == 0x40)) continue;
        memcpy(&w, body + off - 8, 4);
        psx_mod_write_word(m + off, w);
    }
    memcpy(pos, body + 4, sizeof pos);
    memcpy(&turn, body + 0x44 - 8, 4);
    for (int c = 0; c < 3; ++c) {
        const int64_t d = (int64_t)(int32_t)pos[c] - rd(m + 12 + 4 * (uint32_t)c);
        far += d * d;
    }
    if (far < 1024LL * 1024)
        for (int c = 0; c < 3; ++c) {
            const int32_t at = rd(m + 12 + 4 * (uint32_t)c);
            pos[c] = (uint32_t)(at + ((int32_t)pos[c] - at) / 2);
        }
    moby_place(m, pos, turn);
}
