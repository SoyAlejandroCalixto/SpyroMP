/* Spyro 2 multiplayer - shared world (phase 3, prototype): level objects.
 *
 * Modelled on sm64coopdx: every player runs the game's own AI for every
 * object ("moby"), and for each object the player closest to it is its owner.
 * Ten times a second the owner sends the object's state to the others, who
 * overwrite their copy. Ownership is worked out by everyone from the players'
 * positions, so it needs no messages of its own.
 *
 * An object's state is its 0x58-byte moby (except the pointer at +0, the same
 * everywhere) plus the block that pointer leads to (its AI data). The block's
 * size is not known per type: it is taken as the distance to the next moby's
 * block (capped at kAiMax). Both players loaded the same level the same way,
 * so the mobys, their blocks and the pointers in them are at the same
 * addresses on both sides.
 *
 * Only objects that changed since we last sent them, near us, are sent.
 * Gems (type 1), the decorations of type 200 and Sparx (0x78) are skipped:
 * gems spin all the time and are handled as pickups later; every player has
 * their own Sparx.
 *
 * Message (SPYRO_MP_MSG_MAX bytes at most):
 *   u8 'W', u8 count, u16 level, u32 moby array address,
 *   count x (u16 index, u16 ai bytes, 0x54 moby bytes from +4, ai bytes)
 *
 * Debug server: {"cmd":"mod_cmd","name":"world","args":"status"}
 * Tests with a second instance (no debug server): SPYRO_MP_WORLD_LOG=<file>
 * appends the status and the positions of the objects listed in
 * SPYRO_MP_WORLD_WATCH (comma-separated indexes) once a second.
 */
#include "mod_plugins.h"
#include "spyro_mp_net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W_STATE_ADDR  0x800681C8u  /* game state, 0 = gameplay */
#define W_LEVEL_ADDR  0x80066F90u  /* current level id */
#define W_SPYRO_ADDR  0x80069FF0u  /* Spyro x,y,z (s32) */
#define W_MOBYS_PTR   0x80066F14u  /* pointer to the level's moby array */
#define W_MOBY        0x58
#define W_MAX_MOBYS   512
#define W_AI_MAX      256          /* bytes of AI block sent at most */
#define W_SYNC_DIST   16000        /* we send only objects this close to us */
#define W_EVERY       6            /* frames between sends (60 Hz / 6 = 10 Hz) */
#define W_RESEND      30           /* resend an unchanged object after this many sends */

static uint32_t s_base;           /* moby array of the current level, 0 = none */
static int s_count;
static uint16_t s_level;
static uint16_t s_ai_len[W_MAX_MOBYS];
static uint32_t s_sent_hash[W_MAX_MOBYS];
static uint8_t s_sent_age[W_MAX_MOBYS];
static unsigned s_frame;
static unsigned s_stat_sent, s_stat_recv, s_stat_applied;
static uint16_t s_sent_n[W_MAX_MOBYS], s_applied_n[W_MAX_MOBYS], s_kept_n[W_MAX_MOBYS];

static int32_t rd(uint32_t a) { return (int32_t)psx_mod_read_word(a); }

static int in_ram(uint32_t p) { return p >= 0x80000000u && p < 0x80200000u; }

static int cmp_u32(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y;
}

/* A new level (or a reloaded one): count the mobys and size their blocks. */
static void scan(uint32_t base, uint16_t level) {
    static uint32_t ptrs[W_MAX_MOBYS];
    s_base = base;
    s_level = level;
    s_count = 0;
    while (s_count < W_MAX_MOBYS) {
        const uint32_t m = base + (uint32_t)s_count * W_MOBY;
        if (!rd(m) && !rd(m + 0x0C) && !rd(m + 0x10) && !rd(m + 0x14)) break;
        ++s_count;
    }
    int np = 0;
    for (int i = 0; i < s_count; ++i) {
        const uint32_t p = psx_mod_read_word(base + (uint32_t)i * W_MOBY);
        if (in_ram(p)) ptrs[np++] = p;
    }
    qsort(ptrs, (size_t)np, sizeof(ptrs[0]), cmp_u32);
    for (int i = 0; i < s_count; ++i) {
        const uint32_t p = psx_mod_read_word(base + (uint32_t)i * W_MOBY);
        uint32_t len = 0;
        if (in_ram(p) && !(p & 3)) {
            for (int k = 0; k < np; ++k)
                if (ptrs[k] > p) { len = ptrs[k] - p; break; }
            if (len > W_AI_MAX) len = W_AI_MAX;
            /* the last block (or one followed by the moby array) */
            if (p < base && p + len > base) len = base - p;
        }
        s_ai_len[i] = (uint16_t)(len & ~3u);
        s_sent_hash[i] = 0;
        s_sent_age[i] = 0;
        s_sent_n[i] = s_applied_n[i] = s_kept_n[i] = 0;
    }
}

static int skipped_type(uint32_t moby) {
    const uint32_t t = psx_mod_read_word(moby + 0x34) >> 16;   /* u16 at +0x36 */
    return t == 1 || t == 200 || t == 0x78;
}

/* Who owns the object at (x,y,z): us when no player in our level is closer
 * (ties go to the lower slot). */
typedef struct { int32_t x, y, z; int slot; } Player;

static int64_t dist2(const Player* p, int32_t x, int32_t y, int32_t z) {
    const int64_t dx = p->x - x, dy = p->y - y, dz = p->z - z;
    return dx * dx + dy * dy + dz * dz;
}

static int we_own(const Player* me, const Player* others, int n, int32_t x, int32_t y, int32_t z) {
    const int64_t mine = dist2(me, x, y, z);
    for (int i = 0; i < n; ++i) {
        const int64_t d = dist2(&others[i], x, y, z);
        if (d < mine || (d == mine && others[i].slot < me->slot)) return 0;
    }
    return 1;
}

static uint32_t hash_object(uint32_t moby, int ai_len) {
    uint32_t h = 2166136261u;
    for (uint32_t off = 0x04; off < W_MOBY; off += 4) h = (h ^ psx_mod_read_word(moby + off)) * 16777619u;
    const uint32_t p = psx_mod_read_word(moby);
    for (int off = 0; off < ai_len; off += 4) h = (h ^ psx_mod_read_word(p + (uint32_t)off)) * 16777619u;
    return h | 1u;   /* 0 means "never sent" */
}

static void put16(uint8_t* b, int* n, uint16_t v) { memcpy(b + *n, &v, 2); *n += 2; }
static void put32(uint8_t* b, int* n, uint32_t v) { memcpy(b + *n, &v, 4); *n += 4; }

static void send_owned(const Player* me, const Player* others, int n_others) {
    static uint8_t msg[SPYRO_MP_MSG_MAX];
    int len = 0, count = 0;
    for (int i = 0; i < s_count; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        if (skipped_type(m)) continue;
        const int32_t x = rd(m + 0x0C), y = rd(m + 0x10), z = rd(m + 0x14);
        if (dist2(me, x, y, z) > (int64_t)W_SYNC_DIST * W_SYNC_DIST) continue;
        if (!we_own(me, others, n_others, x, y, z)) continue;
        const int ai = s_ai_len[i];
        const uint32_t h = hash_object(m, ai);
        if (h == s_sent_hash[i] && ++s_sent_age[i] < W_RESEND) continue;
        const int need = 4 + (W_MOBY - 4) + ai;
        if (len && len + need > SPYRO_MP_MSG_MAX) {
            msg[1] = (uint8_t)count;
            if (spyro_mp_net_send_msg(msg, len)) ++s_stat_sent;
            len = 0;
        }
        if (!len) {
            msg[0] = 'W';
            len = 2;
            count = 0;
            put16(msg, &len, s_level);
            put32(msg, &len, s_base);
        }
        put16(msg, &len, (uint16_t)i);
        put16(msg, &len, (uint16_t)ai);
        for (uint32_t off = 0x04; off < W_MOBY; off += 4) put32(msg, &len, psx_mod_read_word(m + off));
        const uint32_t p = psx_mod_read_word(m);
        for (int off = 0; off < ai; off += 4) put32(msg, &len, psx_mod_read_word(p + (uint32_t)off));
        ++count;
        ++s_sent_n[i];
        s_sent_hash[i] = h;
        s_sent_age[i] = 0;
    }
    if (len) {
        msg[1] = (uint8_t)count;
        if (spyro_mp_net_send_msg(msg, len)) ++s_stat_sent;
    }
}

static void apply(const uint8_t* msg, int len, const Player* me, const Player* others, int n_others) {
    if (len < 8 || msg[0] != 'W') return;
    uint16_t level; uint32_t base;
    memcpy(&level, msg + 2, 2);
    memcpy(&base, msg + 4, 4);
    if (level != s_level || base != s_base) return;   /* another level */
    int at = 8;
    for (int k = 0; k < msg[1]; ++k) {
        uint16_t idx, ai;
        if (at + 4 > len) return;
        memcpy(&idx, msg + at, 2);
        memcpy(&ai, msg + at + 2, 2);
        at += 4;
        const int body = (W_MOBY - 4) + ai;
        if (at + body > len) return;
        const uint8_t* src = msg + at;
        at += body;
        if (idx >= s_count || ai != s_ai_len[idx]) continue;
        const uint32_t m = s_base + (uint32_t)idx * W_MOBY;
        /* The sender thought it was the closest; if we see ourselves closer,
         * we keep ours (and send it). */
        if (we_own(me, others, n_others, rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14))) { ++s_kept_n[idx]; continue; }
        ++s_applied_n[idx];
        for (uint32_t off = 0x04; off < W_MOBY; off += 4) {
            uint32_t w; memcpy(&w, src + off - 4, 4);
            psx_mod_write_word(m + off, w);
        }
        const uint32_t p = psx_mod_read_word(m);
        if (in_ram(p))
            for (int off = 0; off < ai; off += 4) {
                uint32_t w; memcpy(&w, src + (W_MOBY - 4) + off, 4);
                psx_mod_write_word(p + (uint32_t)off, w);
            }
        s_sent_hash[idx] = hash_object(m, ai);   /* not ours to resend as changed */
        ++s_stat_applied;
    }
}

static void debug_log(void);

static void world_vblank(void) {
    static uint8_t buf[SPYRO_MP_MSG_MAX];
    ++s_frame;
    debug_log();
    const int my_slot = spyro_mp_net_my_slot();
    const uint32_t state = psx_mod_read_word(W_STATE_ADDR);
    const uint16_t level = (uint16_t)psx_mod_read_word(W_LEVEL_ADDR);
    const uint32_t base = psx_mod_read_word(W_MOBYS_PTR);
    int from;
    if (my_slot < 0 || state != 0 || !level || !in_ram(base)) {
        s_base = 0;
        while (spyro_mp_net_recv_msg(buf, sizeof(buf), &from) > 0) {}
        return;
    }
    if (base != s_base || level != s_level) scan(base, level);

    Player me = { rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8), my_slot };
    static SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    Player others[SPYRO_MP_MAX_PLAYERS];
    int n_others = 0;
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    for (int i = 0; i < n; ++i) {
        if (peers[i].cur.level != level || peers[i].cur.game_state != 0) continue;
        Player* o = &others[n_others++];
        memcpy(&o->x, peers[i].cur.block + 0, 4);
        memcpy(&o->y, peers[i].cur.block + 4, 4);
        memcpy(&o->z, peers[i].cur.block + 8, 4);
        o->slot = peers[i].slot;
    }

    int len;
    while ((len = spyro_mp_net_recv_msg(buf, sizeof(buf), &from)) > 0) {
        ++s_stat_recv;
        apply(buf, len, &me, others, n_others);
    }
    if (n_others && s_frame % W_EVERY == 0) send_owned(&me, others, n_others);
}

static void debug_log(void) {
    static FILE* f;
    static int tried, watch[8], n_watch;
    if (!tried) {
        tried = 1;
        const char* path = getenv("SPYRO_MP_WORLD_LOG");
        if (path && *path) f = fopen(path, "w");
        const char* w = getenv("SPYRO_MP_WORLD_WATCH");
        while (w && *w && n_watch < 8) {
            watch[n_watch++] = atoi(w);
            w = strchr(w, ',');
            if (w) ++w;
        }
    }
    if (!f || s_frame % 60) return;
    fprintf(f, "f=%u level=%u mobys=%d sent=%u recv=%u applied=%u", s_frame, s_level, s_count,
            s_stat_sent, s_stat_recv, s_stat_applied);
    for (int i = 0; i < n_watch; ++i)
        if (s_base && watch[i] < s_count) {
            const uint32_t m = s_base + (uint32_t)watch[i] * W_MOBY;
            fprintf(f, " [%d %d,%d,%d s%u a%u k%u]", watch[i], rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14),
                    s_sent_n[watch[i]], s_applied_n[watch[i]], s_kept_n[watch[i]]);
        }
    fputc('\n', f);
    fflush(f);
}

static int world_command(const char* args, char* reply, int cap) {
    int n = snprintf(reply, (size_t)cap, "level=%u base=%08x mobys=%d sent=%u msgs recv=%u objects applied=%u",
                     s_level, s_base, s_count, s_stat_sent, s_stat_recv, s_stat_applied);
    int i;   /* "watch <i> <j> ...": per-object sent/applied/kept counts */
    const char* a = args && !strncmp(args, "watch", 5) ? args + 5 : 0;
    while (a && sscanf(a, "%d", &i) == 1 && n < cap - 48) {
        if (i >= 0 && i < s_count)
            n += snprintf(reply + n, (size_t)(cap - n), " [%d s%u a%u k%u]", i, s_sent_n[i], s_applied_n[i], s_kept_n[i]);
        while (*a == ' ') ++a;
        while (*a && *a != ' ') ++a;
    }
    return 0;
}

PSX_MOD_CONSTRUCTOR(spyro_register_world) {
    (void)psx_mod_register_vblank_plugin("spyro.world", world_vblank);
    (void)psx_mod_register_command("world", world_command);
}
