/* Spyro 2 multiplayer - the objects of the level.
 *
 * Ten times a second the owner of an object sends its state to the others, who
 * overwrite their copy.
 *
 * An object's state is its 0x58-byte moby (except the pointer at +0, the same
 * everywhere) plus the block that pointer leads to (its AI data). The block's
 * size is not known per type: it is taken as the distance to the next moby's
 * block (capped at W_AI_MAX). Both players loaded the same level the same way,
 * so the mobys, their blocks and the pointers in them are at the same
 * addresses on both sides.
 *
 * Only objects that changed since we last sent them, near us, are sent.
 * Decorations of type 200 and Sparx (0x78) are skipped (every player has
 * their own Sparx). Gems have messages of their own (gems.c).
 *
 * Message (SPYRO_MP_MSG_MAX bytes at most):
 *   u8 'W', u8 count, u16 level, u32 moby array address,
 *   count x (u16 index, u16 ai bytes | 0x8000 when gone, 0x58 moby bytes,
 *            ai bytes)
 * While an object is "gone" its +0 holds no AI pointer (0x9FA0 seen) and the
 * receiver writes that value too; otherwise +0 is left alone. This state is
 * not final: an enemy hit this way had its AI pointer back about a second
 * later. So a receiver follows the owner both ways, gone and back: freezing
 * a copied gone state (ignoring later updates) left the game unable to pick
 * up gems.
 *
 * Despawned objects. The game removes a moby with Despawn (0x8004132C):
 * unlinks it from its bucket list (head [0x80067174] + 4 * (s16)+0x34, next
 * pointer at +4) and sets byte +0x48 to 0xFD (-3). A despawned moby is not
 * streamed. When one of ours despawns (not a gem: gems use 'G'), message
 *   u8 'D', u8 n, u16 level, u32 moby array address, n x u16 index
 * tells the others, who despawn it the same way (despawn_local). A gem
 * container is removed by the drop or pickup path so its gem can appear.
 * A killed
 * enemy also goes through MarkCollected (0x8004C3D4): its index bit in the
 * level's collected bits (0x80067190) and += (byte +0x53 & 0x7F) on the
 * counter at 0x80066FB0 (the HUD shows it); despawn_local does that too.
 *
 * Level handover: a player who comes into a level others are in must get
 * what they already did there. Every W_SUMMARY frames each player sends
 *   u8 'L', u8 0, u16 level, u32 moby array address, u16 count,
 *   gems bitmap, despawned bitmap (count bits each)
 * and a receiver picks up the gems it still has (as for 'G') and despawns
 * the objects it still has. */
#include "../actors/actors.h"

#define W_RETURN_PORTAL 0x1AA   /* rises with the talisman */
#define W_RESEND      30           /* resend an unchanged object after this many sends */

static uint32_t s_sent_hash[W_MAX_MOBYS];
static uint8_t s_sent_age[W_MAX_MOBYS];

uint16_t g_ai_len[W_MAX_MOBYS];
uint32_t g_ai_ptr[W_MAX_MOBYS];   /* its AI block when the level was set up */
unsigned g_sum_sent, g_sum_recv, g_sum_gems;
uint8_t g_desp_done[W_MAX_MOBYS];  /* despawned here or told; announced */
unsigned g_desp_sent, g_desp_applied;
unsigned g_stat_sent, g_stat_recv, g_stat_applied, g_gone_sent, g_gone_recv, g_gone_applied;
uint16_t g_sent_n[W_MAX_MOBYS], g_applied_n[W_MAX_MOBYS], g_kept_n[W_MAX_MOBYS];
int g_setup;                       /* g_count .. g_setup: spawned at level setup */
uint16_t g_setup_type[W_MAX_MOBYS];
unsigned g_applied_at[W_MAX_MOBYS];   /* g_frame of the last update applied from another player */
uint8_t g_local_actor[W_MAX_MOBYS];
unsigned g_snap_n, g_snap_big;
uint64_t g_snap_sum;
int64_t g_snap_max;

static int cmp_u32(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y;
}

/* Some scripts control the local Spyro through several level actors. Keep
 * their initial links before any live updates or native script transitions. */
void mark_local_links(int i, uint32_t ai, uint32_t first, uint32_t last) {
    g_local_actor[i] = 1;
    for (uint32_t off = first; off <= last; off += 4) {
        const uint32_t linked = psx_mod_read_word(ai + off);
        if (linked < (uint32_t)g_count) g_local_actor[linked] = 1;
    }
}

int64_t dist2(const Player* p, int32_t x, int32_t y, int32_t z) {
    const int64_t dx = p->x - x, dy = p->y - y, dz = p->z - z;
    return dx * dx + dy * dy + dz * dz;
}

/* Who owns the object at (x,y,z): us when no player in our level is closer
 * (ties go to the lower slot). */
int we_own(const Player* me, const Player* others, int n, int32_t x, int32_t y, int32_t z) {
    const int64_t mine = dist2(me, x, y, z);
    for (int i = 0; i < n; ++i) {
        const int64_t d = dist2(&others[i], x, y, z);
        if (d < mine || (d == mine && others[i].slot < me->slot)) return 0;
    }
    return 1;
}

/* The closest player owns an object, except while someone else holds it. */
int we_own_moby(uint32_t m, const Player* me, const Player* others, int n_others) {
    const int holder = hit_holder((int)((m - g_base) / W_MOBY), me, others, n_others);
    if (holder >= 0) return holder == me->slot;
    return we_own(me, others, n_others, rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14));
}

/* Index i is synced: in the fixed array, or spawned at setup and still the
 * same kind of object (not a gem, not Sparx). */
static int tracked(int i) {
    if (i < g_count) return 1;
    if (i >= g_setup) return 0;
    const uint32_t t = moby_type(g_base + (uint32_t)i * W_MOBY);
    return t == g_setup_type[i] && t != 1 && t != 0x78;
}

/* A new level (or a reloaded one): count the mobys and size their blocks. */
void scan(uint32_t base, uint16_t level) {
    static uint32_t ptrs[W_MAX_MOBYS];
    g_base = base;
    g_level = level;
    g_here = level_module(level);
    for (int k = 0; g_levels[k]; ++k) if (g_levels[k]->load) g_levels[k]->load();
    player_shots_load();
    g_count = 0;
    memset(g_local_actor, 0, sizeof g_local_actor);
    /* Only the fixed array: the mobys spawned after it (gems out of a
     * basket, ...) are not at the same index on every instance, and a count
     * that took some of them in differed between players, so every level
     * summary ('L') was refused. */
    const uint32_t end = psx_mod_read_word(W_ARRAY_END);
    if (in_ram(end) && end > base && (end - base) % W_MOBY == 0 && (end - base) / W_MOBY <= W_MAX_MOBYS)
        g_count = (int)((end - base) / W_MOBY);
    else
        while (g_count < W_MAX_MOBYS) {
            const uint32_t m = base + (uint32_t)g_count * W_MOBY;
            if (!rd(m) && !rd(m + 0x0C) && !rd(m + 0x10) && !rd(m + 0x14)) break;
            ++g_count;
        }
    int np = 0;
    for (int i = 0; i < g_count; ++i) {
        const uint32_t p = psx_mod_read_word(base + (uint32_t)i * W_MOBY);
        if (in_ram(p)) ptrs[np++] = p;
    }
    qsort(ptrs, (size_t)np, sizeof(ptrs[0]), cmp_u32);
    collectibles_load();
    for (int i = 0; i < g_count; ++i) {
        const uint32_t m = base + (uint32_t)i * W_MOBY;
        const uint32_t p = psx_mod_read_word(m), type = moby_type(m);
        uint32_t len = 0;
        if (in_ram(p) && !(p & 3)) {
            /* Up to the next block of the fixed array. The last one has no
             * known end: what follows can be the data of a moby spawned
             * later, which differs between instances (copying over it made
             * that moby read a bad pointer and crash), so it gets none. */
            for (int k = 0; k < np; ++k)
                if (ptrs[k] > p) { len = ptrs[k] - p; break; }
            if (len > W_AI_MAX) len = W_AI_MAX;
            /* the last block (or one followed by the moby array) */
            if (p < base && p + len > base) len = base - p;
        }
        if (g_here->ai_len) len = g_here->ai_len(i, m, type, len);
        g_ai_len[i] = (uint16_t)(len & ~3u);
        g_ai_ptr[i] = p;
        if (g_here->scan_actor) g_here->scan_actor(i, m, p, type, len);
        /* gems: only changes from here on (no first send, no resends) */
        s_sent_hash[i] = type == 1 ? hash_object(m, 0) : 0;
        s_sent_age[i] = 0;
        g_desp_done[i] = 0;
        g_sent_n[i] = g_applied_n[i] = g_kept_n[i] = 0;
        collectibles_scan(i, m);
    }
    /* The mobys spawned while the level was set up, between the fixed array
     * and the array's end marker (+0x48 = 0xFF): parts of fixed objects,
     * like the swim ring of Sunny Beach's ring enemy. They are spawned the
     * same way on every instance, so they sit at the same index; each is
     * still checked against the type it had here. Without them a ring
     * stayed floating for everyone but the player who killed its owner. */
    g_setup = g_count;
    while (g_setup < W_MAX_MOBYS) {
        const uint32_t m = base + (uint32_t)g_setup * W_MOBY;
        if (psx_mod_read_byte(m + 0x48) == 0xFF) break;
        g_setup_type[g_setup] = (uint16_t)moby_type(m);
        if (g_here->scan_spawned) g_here->scan_spawned(g_setup);
        g_ai_len[g_setup] = 0;   /* their AI blocks have no known size: moby bytes only */
        g_ai_ptr[g_setup] = psx_mod_read_word(m);
        s_sent_hash[g_setup] = 0;
        s_sent_age[g_setup] = 0;
        g_gem_done[g_setup] = 0;
        g_desp_done[g_setup] = 0;
        g_applied_at[g_setup] = 0;
        g_sent_n[g_setup] = g_applied_n[g_setup] = g_kept_n[g_setup] = 0;
        ++g_setup;
    }
    for (int i = 0; i < g_count; ++i) { g_setup_type[i] = (uint16_t)moby_type(base + (uint32_t)i * W_MOBY); g_applied_at[i] = 0; }
    if (test_mode_log()) {
        char line[512];
        int n = snprintf(line, sizeof line, "scan level %u: %d fixed, %d spawned at setup:", level, g_count, g_setup - g_count);
        for (int i = g_count; i < g_setup && n < (int)sizeof line - 24; ++i) {   /* index:type<parent index:parent type */
            const uint8_t par = psx_mod_read_byte(base + (uint32_t)i * W_MOBY + 0x3A);
            n += snprintf(line + n, sizeof line - (size_t)n, " %d:%u<%u:%u", i, g_setup_type[i], par,
                          par < g_count ? (unsigned)moby_type(base + (uint32_t)par * W_MOBY) : 0u);
        }
        test_log_line(line);
    }
}

/* Objects that each client runs by itself. Their shared effects travel
 * through the level's own messages or the progress summaries. */
static int local_script_actor(int i, uint32_t type) {
    /* A portal opens for each player on its own, from the shared talismans
     * and payments. Its scenery is a separate record (+0x40, how far it is
     * drawn) which only this update fills, so a copied open portal shows an
     * empty frame. */
    if (type == W_LEVEL_PORTAL || type == W_RETURN_PORTAL) return 1;
    return g_local_actor[i] || balls_local(type) || jar_local(type) ||
           (g_here->local_actor && g_here->local_actor(i, type));
}

static int level_held(int i) { return g_here->held && g_here->held(i); }
static int level_own_removal(int i) { return g_here->own_removal && g_here->own_removal(i); }

/* What Despawn (0x8004132C) does to a moby of the fixed array. A moby
 * spawned at setup goes through the game's own (despawn_spawned). */
void despawn_local(int i) {
    const uint32_t m = g_base + (uint32_t)i * W_MOBY;
    if (local_script_actor(i, moby_type(m)) || (g_here->keeps && g_here->keeps(i))) return;
    if (i >= g_count) {
        if (!tracked(i) || gone_byte(m) || !g_cpu) return;
        despawn_spawned(m);
        g_desp_done[i] = 1;
        ++g_desp_applied;
        return;
    }
    if (despawned(m) || m >= psx_mod_read_word(W_ARRAY_END)) return;
    const int how = g_here->despawning ? g_here->despawning(i, m) : DESPAWN_NOW;
    if (how == DESPAWN_LATER) return;
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    if (how != DESPAWN_UNCOLLECTED) mark_collected(i);
    psx_mod_write_byte(m + 0x48, (uint8_t)W_DESPAWNED);
    g_desp_done[i] = 1;
    ++g_desp_applied;
}

void announce_despawns(void) {
    uint8_t msg[8 + 2 * 64];
    int n = 0;
    for (int i = 0; i < g_setup && n < 64; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        const uint32_t type = moby_type(m);
        if (g_desp_done[i] || type == 1 || level_own_removal(i) || local_script_actor(i, type) || !despawned_i(i)) continue;
        if (i >= g_count && (moby_type(m) != g_setup_type[i] || g_setup_type[i] == 0x78)) continue;
        const uint16_t idx = (uint16_t)i;
        memcpy(msg + 8 + 2 * n++, &idx, 2);
    }
    if (!n) return;
    msg[0] = 'D'; msg[1] = (uint8_t)n;
    memcpy(msg + 2, &g_level, 2);
    memcpy(msg + 4, &g_base, 4);
    if (spyro_mp_net_send_msg(msg, 8 + 2 * n)) {
        for (int k = 0; k < n; ++k) { uint16_t idx; memcpy(&idx, msg + 8 + 2 * k, 2); g_desp_done[idx] = 1; }
        g_desp_sent += (unsigned)n;
    }
}

void despawns_receive(const uint8_t* msg, int len) {
    if (!same_level(msg) || len < 8 + 2 * msg[1]) return;
    for (int k = 0; k < msg[1]; ++k) {
        uint16_t idx; memcpy(&idx, msg + 8 + 2 * k, 2);
        if (idx < g_setup && !gem_container(idx) && moby_type(g_base + (uint32_t)idx * W_MOBY) != 1)
            despawn_local(idx);
    }
}

void send_summary(void) {
    static uint8_t msg[10 + 2 * (W_MAX_MOBYS / 8)];
    const int bytes = (g_count + 7) / 8;
    memset(msg, 0, sizeof(msg));
    msg[0] = 'L';
    memcpy(msg + 2, &g_level, 2);
    memcpy(msg + 4, &g_base, 4);
    const uint16_t count = (uint16_t)g_count;
    memcpy(msg + 8, &count, 2);
    for (int i = 0; i < g_count; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        const uint32_t type = moby_type(m);
        if (type == 1 && (g_gem_done[i] || gem_picked(m))) msg[10 + (i >> 3)] |= (uint8_t)(1u << (i & 7));
        else if (type != 1 && !level_own_removal(i) && !local_script_actor(i, type) && despawned(m))
            msg[10 + bytes + (i >> 3)] |= (uint8_t)(1u << (i & 7));
    }
    if (spyro_mp_net_send_msg(msg, 10 + 2 * bytes)) ++g_sum_sent;
}

void summary_receive(const uint8_t* msg, int len) {
    uint16_t count;
    memcpy(&count, msg + 8, 2);
    const int bytes = (count + 7) / 8;
    if (!same_level(msg) || count != g_count || len < 10 + 2 * bytes) return;
    ++g_sum_recv;
    const uint8_t* gems = msg + 10;
    const uint8_t* desp = gems + bytes;
    for (int i = 0; i < g_count; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        if (((gems[i >> 3] >> (i & 7)) & 1) && !g_gem_done[i] && moby_type(m) == 1 && !gem_picked(m))
            g_sum_gems += (unsigned)pick_gem(i);
        if (((desp[i >> 3] >> (i & 7)) & 1) && moby_type(m) != 1 && !gem_container((unsigned)i))
            despawn_local(i);
    }
}

/* Before a native Despawn in a level whose actors come and go on their own on each
 * client. It walks the actor's bucket until it finds it: one that is not there any more
 * would keep it walking forever. 1: already gone. */
int despawn_guard(uint32_t m) {
    if (!in_ram(m) || gone_byte(m)) return 1;
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) {
        uint32_t v = psx_mod_read_word(psx_mod_read_word(W_BUCKETS) + 4u * (uint32_t)bucket);
        for (int n = 0; n < 4096 && in_ram(v) && v != m; ++n) v = psx_mod_read_word(v + 4);
        if (v != m) psx_mod_write_word(m + 0x34, psx_mod_read_word(m + 0x34) | 0xFFFFu);
    }
    return 0;
}

void send_owned(const Player* me, const Player* others, int n_others) {
    static uint8_t msg[SPYRO_MP_MSG_MAX];
    int len = 0, count = 0;
    for (int i = 0; i < g_setup; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        const uint32_t type = moby_type(m);
        if (type == 1 || type == 200 || type == 0x78 || local_script_actor(i, type) ||
            gone_byte(m) || !tracked(i) || level_held(i)) continue;
        const unsigned rule = g_here->send_rule ? g_here->send_rule(i, m, type, me->slot) : 0;
        if (rule & SEND_NEVER) continue;
        const uint32_t p = psx_mod_read_word(m);
        const int gone = i < g_count && !in_ram(p);
        const int hit = hit_holder(i, me, others, n_others) == me->slot;
        /* The damage travels in the object. Let our own update read it, or whoever gets it
         * would count the hit too. If it never does, the object ignores damage or is out of
         * our update's reach. It goes once more with the damage, back to whoever is closest. */
        const int unread = hit && psx_mod_read_word(m + 0x18);
        if (unread && g_hit[i].until - g_frame > W_HIT_HOLD - 30) continue;
        if (!(rule & SEND_FAR) && !hit &&
            dist2(me, rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14)) > (int64_t)W_SYNC_DIST * W_SYNC_DIST) continue;
        if (!(rule & SEND_UNOWNED)) {
            const int plant = plant_ours(i, type), ours = plant < 0 ? shark_ours(i, type) : plant;
            if (ours < 0 ? !we_own_moby(m, me, others, n_others) : !ours) continue;
        }
        const int ai = gone ? 0 : g_ai_len[i];
        const uint32_t h = hash_object(m, ai);
        if (!(rule & SEND_UNCHANGED) && !unread && h == s_sent_hash[i] && ++s_sent_age[i] < W_RESEND) continue;
        const int need = 4 + W_MOBY + ai;
        if (len && len + need > SPYRO_MP_MSG_MAX) {
            msg[1] = (uint8_t)count;
            if (spyro_mp_net_send_msg(msg, len)) ++g_stat_sent;
            len = 0;
        }
        if (!len) {
            msg[0] = 'W';
            len = 2;
            count = 0;
            put16(msg, &len, g_level);
            put32(msg, &len, g_base);
        }
        put16(msg, &len, (uint16_t)i);
        put16(msg, &len, (uint16_t)(ai | (gone ? 0x8000 : 0)));
        for (uint32_t off = 0; off < W_MOBY; off += 4) put32(msg, &len, psx_mod_read_word(m + off));
        for (int off = 0; off < ai; off += 4) {
            const uint32_t word = psx_mod_read_word(p + (uint32_t)off);
            put32(msg, &len, g_here->sent_ai_word ? g_here->sent_ai_word(i, p, off, word) : word);
        }
        ++count;
        if (unread) g_hit[i].until = 0;
        g_gone_sent += gone;
        ++g_sent_n[i];
        s_sent_hash[i] = h;
        s_sent_age[i] = 0;
    }
    if (len) {
        msg[1] = (uint8_t)count;
        if (spyro_mp_net_send_msg(msg, len)) ++g_stat_sent;
    }
}

/* Whether the sender's copy replaces ours. Both may think that they stand closest. */
static int snapshot_wins(const Snapshot* s, const Tick* t) {
    const int verdict = g_here->accept ? g_here->accept(s, t) : ACCEPT_BY_OWNER;
    if (verdict != ACCEPT_BY_OWNER) return verdict == ACCEPT_YES;
    const int slot = t->me->slot, holder = hit_holder(s->index, t->me, t->others, t->n_others);
    if (holder >= 0 && holder != slot && holder != s->from) return 0; /* sent before the hit */
    int keep = we_own_moby(s->moby, t->me, t->others, t->n_others);
    keep = plant_keep(s->index, s->type, s->src, keep, s->from, slot);
    keep = shark_keep(s->index, s->type, s->src[0x48], keep, s->from, slot);
    if (g_here->keep) keep = g_here->keep(s, t, keep);
    if (keep) ++g_kept_n[s->index];
    return !keep;
}

static void snapshot_apply(const Snapshot* s) {
    const int i = s->index;
    const uint32_t m = s->moby, type = s->type;
    const uint8_t* src = s->src;
    /* Never the bucket link: +0x04 (next moby in the bucket list) and the
     * word at +0x34 (bucket index; +0x36 is the type, the same on both).
     * They describe OUR lists; the sender's values leave the moby in a
     * list its index does not name, and the game's next relink
     * (0x80041538) or Despawn walks that list forever without finding it.
     * relink_bucket, below, then moves it to the bucket of its position:
     * the game only does that for actors its own update moves. */
    for (uint32_t off = (s->gone || !in_ram(s->ai)) ? 0 : 4; off < W_MOBY; off += 4) {
        if (off == 0x04 || off == 0x34) continue;
        uint32_t w; memcpy(&w, src + off, 4);
        if (g_here->moby_word && !g_here->moby_word(s, off, &w)) continue;
        /* A hit of ours that its update has not read yet, and not one the sender will read. */
        if (off == 0x18 && plant_is(i, type)) w = (w & ~0x70000u) | (psx_mod_read_word(m + off) & 0x70000u);
        if (off == 0x18 && shark_is(i, type)) w |= psx_mod_read_word(m + off); /* our shot, not read yet */
        if (off == 0x48) w = (w & ~0xFFu) | shark_state(i, type, plant_state(i, type, (uint8_t)w));
        /* State 1 would fire a second, real cannonball from here. */
        if (type == W_CANNON && cannon_level(g_level) && off == 0x48 && src[0x48] == 1) w = (w & ~0xFFu) | 2;
        psx_mod_write_word(m + off, w);
    }
    if (!s->gone)
        for (int off = 0; off < s->ai_len; off += 4) {
            uint32_t w; memcpy(&w, src + W_MOBY + off, 4);
            if (shark_turn(i, type, s->ai_to + (uint32_t)off)) continue;
            if (g_here->ai_word && !g_here->ai_word(s, off, &w)) continue;
            psx_mod_write_word(s->ai_to + (uint32_t)off, w);
        }
}

/* How far the updates move our copies (smoothing stats). */
static void snapshot_note(const Snapshot* s) {
    int64_t d2 = 0;
    for (uint32_t c = 0x0C; c < 0x18; c += 4) {
        int32_t to; memcpy(&to, s->src + c, 4);
        const int64_t d = to - rd(s->moby + c);
        d2 += d * d;
    }
    if (d2 <= 0) return;
    ++g_snap_n;
    g_snap_sum += (uint64_t)d2;
    if (d2 > g_snap_max) g_snap_max = d2;
    if (d2 > 200 * 200) ++g_snap_big;
}

static void snapshot_receive(Snapshot* s, const Tick* t) {
    const int i = s->index;
    const uint8_t* src = s->src;
    if (i >= g_setup || !tracked(i)) return;
    const uint32_t m = s->moby = g_base + (uint32_t)i * W_MOBY;
    const uint32_t type = s->type = moby_type(m);
    if (local_script_actor(i, type) || level_held(i) || (g_here->refuse && g_here->refuse(s))) return;
    if (gone_byte(m) || src[0x48] >= 0xFDu) return;   /* 'D' does those */
    if (shots_stale(i, type, src)) return;
    if ((uint32_t)(src[0x36] | src[0x37] << 8) != type) return;   /* not the same object */
    const uint32_t p = s->ai = psx_mod_read_word(m);
    if (i >= g_count && (s->gone || s->ai_len || !in_ram(p))) return;   /* spawned at setup: moby bytes only, never +0 */
    /* Back from gone: the sender's AI block is at the same address. */
    uint32_t sp = 0;
    if (!s->gone) memcpy(&sp, src, 4);
    s->ai_to = sp;
    if (!s->gone && (!in_ram(sp) || s->ai_len != g_ai_len[i])) return;
    /* Its data only where OUR moby has it (or had it at level setup,
     * when it is gone here): an AI block written anywhere else lands on
     * someone else's data. */
    if (!s->gone && s->ai_len && sp != p && (in_ram(p) || sp != g_ai_ptr[i])) return;
    if (!snapshot_wins(s, t)) return;
    if (g_here->applying) g_here->applying(s);
    ++g_applied_n[i];
    g_applied_at[i] = g_frame ? g_frame : 1;
    snapshot_note(s);
    g_gone_applied += s->gone;
    snapshot_apply(s);
    s_sent_hash[i] = hash_object(m, s->gone ? 0 : s->ai_len);   /* not ours to resend as changed */
    if (src[0x18] | src[0x19] | src[0x1A] | src[0x1B]) g_hit[i].until = 0;   /* see send_owned */
    if (!s->gone) relink_bucket(m);
    if (g_here->applied) g_here->applied(s);
    shots_saw(i, type, src);
    ++g_stat_applied;
}

void snapshots_receive(const uint8_t* msg, int len, int from, const Tick* t) {
    if (!same_level(msg)) return;
    int at = 8;
    for (int k = 0; k < msg[1]; ++k) {
        uint16_t idx, ai;
        if (at + 4 > len) return;
        memcpy(&idx, msg + at, 2);
        memcpy(&ai, msg + at + 2, 2);
        at += 4;
        Snapshot s = { .index = idx, .from = from, .ai_len = ai & 0x7FFF, .gone = (ai & 0x8000) != 0 };
        g_gone_recv += s.gone;
        if (at + W_MOBY + s.ai_len > len) return;
        s.src = msg + at;
        at += W_MOBY + s.ai_len;
        snapshot_receive(&s, t);
    }
}
