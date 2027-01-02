/* Spyro 2 multiplayer - what Spyro fires.
 *
 * A superflame shot (type 0x1E3) is a dynamic moby. Its spawn is announced
 * once and replicated through the level's spawn function (shot_receive):
 *   u8 'F', u8 0, u16 level, u32 moby array address, 3 x s32 position,
 *   moby +0x44 word (angles), AI words +0 and +4 (velocity, lifetime)
 * The copies do no damage. Whoever fired says what the shot hit ('h', see
 * hit_tick) and owns those objects for W_HIT_HOLD frames. */
#include "level.h"

static uint8_t s_shot_seen[W_MAX_MOBYS];  /* superflame shot: 1 ours and announced, 2 the copy of another player's */

HitHold g_hit[W_MAX_MOBYS];     /* objects held by whoever hit them with a superflame shot */

/* The bubbles of Aquaria and what Spyro spits in the last fight carry more of their AI
 * block than a superflame shot (LevelModule.bubble). */
static int shot_is_bubble(uint32_t m) { return g_here->bubble.type && moby_type(m) == g_here->bubble.type; }

/* Both damage functions, 0x8004055C and 0x8003DC64, get the object that does the damage at
 * sp+0x14 and OR it into +0x18 of what they hit. The copy of someone else's superflame shot
 * is only for show: what it touches here may be somewhere else on the shooter's screen.
 * Whoever fired holds what the shot hit, and the others follow it as if they stood closest. */
static void shot_damage(CPUState* cpu) {
    const uint32_t shot = in_ram(cpu->sp + 0x17) ? psx_mod_read_word(cpu->sp + 0x14) : 0;
    const uint32_t slot = g_base && shot >= g_base ? (shot - g_base) / W_MOBY : W_MAX_MOBYS;
    if (slot >= W_MAX_MOBYS || !in_ram(shot + W_MOBY - 1) || (shot - g_base) % W_MOBY ||
        (moby_type(shot) != W_SHOT_TYPE && !shot_is_bubble(shot))) {
        g_mp_api->base(cpu);
        return;
    }
    uint32_t damage[W_MAX_MOBYS];
    int n = 0;
    for (; n < W_MAX_MOBYS; ++n) {
        const uint32_t m = g_base + (uint32_t)n * W_MOBY;
        if (!in_ram(m + W_MOBY - 1) || (n >= g_count && psx_mod_read_byte(m + 0x48) == 0xFF)) break;
        damage[n] = psx_mod_read_word(m + 0x18);
    }
    g_mp_api->base(cpu);
    for (int i = 0; i < n; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY, now = psx_mod_read_word(m + 0x18);
        if (s_shot_seen[slot] == 2) { if (now != damage[i]) psx_mod_write_word(m + 0x18, damage[i]); }
        else if ((now & ~damage[i]) && i < g_setup) g_hit[i].news = 1;
    }
}

int player_shots_init(openpete_mod_t* self) {
    return g_mp_api->override_addr(self, 0x8004055Cu, shot_damage) != 0 ||
           g_mp_api->override_addr(self, 0x8003DC64u, shot_damage) != 0 ? -1 : 0;
}

void player_shots_load(void) {
    memset(s_shot_seen, 0, sizeof s_shot_seen);
    memset(g_hit, 0, sizeof g_hit);
}

/* Superflame shots are dynamic mobys, so moby streaming never carries them.
 * Announce each new local shot once with its position, angles and the first
 * eight AI bytes (s16 velocity x/y/z, lifetime at +7). Children of a shot
 * share its type but start with no velocity. */
void shot_tick(int n_others) {
    for (int i = g_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        const uint32_t ai = psx_mod_read_word(m);
        const int bubble = shot_is_bubble(m);
        if ((!bubble && moby_type(m) != W_SHOT_TYPE) || psx_mod_read_byte(m + 0x48) >= 0x80 ||
            psx_mod_read_byte(m + 0x3A) != 0xFF || !in_ram(ai) ||
            (bubble ? (!in_ram(ai + 19) || psx_mod_read_byte(m + 0x48) != 0)
                    : (!psx_mod_read_word(ai) && !(psx_mod_read_word(ai + 4) & 0xFFFF)))) {
            /* A copy that explodes is still a copy. */
            if (s_shot_seen[i] != 2 || psx_mod_read_byte(m + 0x48) >= 0x80 || psx_mod_read_byte(m + 0x3A) != 0xFF ||
                (moby_type(m) != W_SHOT_TYPE && !bubble)) s_shot_seen[i] = 0;
            continue;
        }
        if (s_shot_seen[i]) continue;
        s_shot_seen[i] = 1;
        if (!n_others || psx_mod_read_byte(m + 0x48) != 0) continue;   /* already exploding */
        uint8_t msg[W_SHOT_MAX] = { 'F' };
        int len = 2;
        put16(msg, &len, g_level);
        put32(msg, &len, g_base);
        for (uint32_t off = 0x0C; off < 0x18; off += 4) put32(msg, &len, psx_mod_read_word(m + off));
        put32(msg, &len, psx_mod_read_word(m + 0x44));
        const int bytes = bubble ? g_here->bubble.ai_bytes : W_SHOT_AI;
        for (int off = 0; off < bytes; off += 4) put32(msg, &len, psx_mod_read_word(ai + off));
        if (spyro_mp_net_send_msg(msg, len)) ++g_shot_sent;
    }
}

/* Spawn the shot through the level's own spawn function, then replace what
 * it took from our Spyro and camera. The shot's first update also tests the
 * line from itself to the local Spyro and explodes when blocked, so do that
 * update's trail setup here and mark it done (+0x49). The trail record and
 * sound handle stay local. Returns 0 when the message is not a player's shot. */
int shot_receive(const uint8_t* msg, int msg_len) {
    const int ai_bytes = msg_len - W_SHOT_HEAD;
    const int bubble = g_here->bubble.type && ai_bytes == g_here->bubble.ai_bytes;
    if (msg[0] != 'F' || msg[1] || (!bubble && ai_bytes != W_SHOT_AI)) return 0;
    if (!same_level(msg)) return 1;
    const unsigned type = bubble ? g_here->bubble.type : W_SHOT_TYPE;
    const uint32_t fn = psx_mod_read_word(W_SPAWN_FN_PTR);
    const uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!g_cpu || !in_ram(fn) || !in_ram(slot) || !in_ram(limit) ||
        slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY) return 1;
    CPUState* c = g_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = type;
    c->a1 = 0;
    g_mp_api->call(c, fn);
    const uint32_t m = c->v0;
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
    if (!in_ram(m) || m < g_base || (m - g_base) % W_MOBY || moby_type(m) != type) return 1;
    const uint32_t ai = psx_mod_read_word(m);
    if (!in_ram(ai) || !in_ram(ai + (bubble ? 19 : 11))) return 1;
    const uint32_t index = (m - g_base) / W_MOBY;
    if (index < W_MAX_MOBYS) s_shot_seen[index] = 2;
    uint32_t w;
    for (int k = 0; k < 3; ++k) { memcpy(&w, msg + 8 + 4 * k, 4); psx_mod_write_word(m + 0x0C + 4u * (uint32_t)k, w); }
    memcpy(&w, msg + 20, 4); psx_mod_write_word(m + 0x44, w);
    for (int off = 0; off < ai_bytes; off += 4) {
        memcpy(&w, msg + W_SHOT_HEAD + off, 4);
        psx_mod_write_word(ai + off, w);
    }
    ++g_shot_recv;
    if (bubble) return 1;   /* no trail pointer or local line-of-sight test */
    const uint32_t trail = psx_mod_read_word(ai + 8);
    if (in_ram(trail) && in_ram(trail + 0x0F)) {
        wr16(trail, 1);
        wr16(trail + 2, 1);
        for (int k = 0; k < 3; ++k) psx_mod_write_word(trail + 4 + 4u * (uint32_t)k, psx_mod_read_word(m + 0x0C + 4u * (uint32_t)k));
    }
    psx_mod_write_byte(m + 0x49, 1);
    return 1;
}

/* Who holds this object after hitting it from a distance, or -1. */
int hit_holder(int i, const Player* me, const Player* others, int n_others) {
    if (i < 0 || i >= W_MAX_MOBYS || !g_hit[i].until || (int)(g_hit[i].until - g_frame) <= 0) return -1;
    if (g_hit[i].slot == me->slot) return me->slot;
    for (int k = 0; k < n_others; ++k) if (others[k].slot == g_hit[i].slot) return g_hit[i].slot;
    return -1;
}

/* Tells the others what our shots hit:
 *   u8 'h', u8 n, u16 level, u32 moby array address, n x (u16 index, u8 turn) */
void hit_tick(int slot, int n_others) {
    uint8_t msg[8 + 3 * 32] = { 'h' };
    int len = 2, count = 0;
    put16(msg, &len, g_level);
    put32(msg, &len, g_base);
    for (int i = 0; i < g_setup && count < 32; ++i) {
        if (!g_hit[i].news) continue;
        g_hit[i].news = 0;
        const int held = g_hit[i].until && (int)(g_hit[i].until - g_frame) > 0 && g_hit[i].slot == slot;
        g_hit[i].until = g_frame + W_HIT_HOLD;
        if (held && g_frame - g_hit[i].sent < 20) continue;
        if (!held) ++g_hit[i].turn;
        g_hit[i].slot = (uint8_t)slot;
        g_hit[i].sent = g_frame;
        put16(msg, &len, (uint16_t)i);
        msg[len++] = g_hit[i].turn;
        ++count;
    }
    msg[1] = (uint8_t)count;
    if (count && n_others) spyro_mp_net_send_msg(msg, len);
}

void hit_receive(const uint8_t* msg, int len, int from) {
    uint16_t level, i;
    uint32_t base;
    memcpy(&level, msg + 2, 2);
    memcpy(&base, msg + 4, 4);
    if (level != g_level || base != g_base || len != 8 + 3 * msg[1] || from < 0 || from >= SPYRO_MP_MAX_PLAYERS) return;
    for (int k = 0; k < msg[1]; ++k) {
        memcpy(&i, msg + 8 + 3 * k, 2);
        if (i >= g_setup) continue;
        const uint8_t turn = msg[10 + 3 * k];
        const int later = (int8_t)(turn - g_hit[i].turn);
        /* Two hits that crossed on the way: the lowest slot keeps it, on every client. */
        if (g_hit[i].until && (int)(g_hit[i].until - g_frame) > 0 && (later < 0 || (!later && from > g_hit[i].slot))) continue;
        g_hit[i].slot = (uint8_t)from;
        g_hit[i].turn = turn;
        g_hit[i].until = g_frame + W_HIT_HOLD;
    }
}
