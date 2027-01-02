/* Crush's Dungeon. Everyone fights the same Crush: the one with fewer hit points left is
 * right, and then the one further into the fight. Only the nearest player's throws. */
#include "../world/level.h"

#define W_CRUSH_SPAWN 0x800773A8u

/* Only the nearest player aims the fireball. Native spawn predicts that
 * player's motion and allocates its own trail from the boss's AI arena. */
typedef struct {
    uint8_t tag, level, yaw, spin;
    uint32_t xyz[3], velocity;
} CrushShot;

static int crush_replica, crush_replay;

static void crush_spawn(CPUState* cpu) {
    if (cpu->a0 != 0x90 || cpu->a1 != g_base || g_level != W_CRUSH ||
        !g_base || crush_replay || spyro_mp_net_my_slot() < 0) {
        g_mp_api->base(cpu);
        return;
    }
    if (crush_replica) { cpu->v0 = 0; return; }
    g_mp_api->base(cpu);
    uint32_t m = cpu->v0;
    if (!in_ram(m) || !in_ram(psx_mod_read_word(m))) return;
    uint32_t ai = psx_mod_read_word(m);
    CrushShot shot = {'F', W_CRUSH, psx_mod_read_byte(m + 0x46), psx_mod_read_byte(ai + 9),
                      {0}, psx_mod_read_word(ai)};
    for (int k = 0; k < 3; ++k) shot.xyz[k] = psx_mod_read_word(m + 12 + k * 4);
    spyro_mp_net_send_msg(&shot, sizeof shot);
}

static void crush_receive(const uint8_t* msg) {
    uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!in_ram(slot) || !in_ram(limit) || slot < psx_mod_read_word(W_ARRAY_END) ||
        slot >= limit - W_MOBY) return;
    if (!g_cpu || !g_base || moby_type(g_base) != 143 ||
        psx_mod_read_word(W_SPAWN_FN_PTR) != W_CRUSH_SPAWN) return;
    CrushShot shot;
    memcpy(&shot, msg, sizeof shot);
    const CPUState saved = *g_cpu;
    g_cpu->a0 = 0x90;
    g_cpu->a1 = g_base;
    crush_replay = 1;
    g_mp_api->call(g_cpu, W_CRUSH_SPAWN);
    crush_replay = 0;
    const uint32_t m = g_cpu->v0;
    *g_cpu = saved;
    if (!in_ram(m) || !in_ram(psx_mod_read_word(m))) return;
    const uint32_t ai = psx_mod_read_word(m);
    for (int k = 0; k < 3; ++k) psx_mod_write_word(m + 12 + k * 4, shot.xyz[k]);
    psx_mod_write_word(ai, shot.velocity);
    psx_mod_write_byte(ai + 9, shot.spin);
    psx_mod_write_byte(m + 0x46, shot.yaw);
}

/* A snapshot can skip the update that removes the six shield segments.
 * Release only children that still belong to this local group. */
static void crush_clear_shield(uint32_t ai) {
    uint32_t first = psx_mod_read_word(W_ARRAY_END), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!in_ram(first) || !in_ram(limit) || !g_cpu) return;
    for (unsigned i = 0; i < 6; ++i) {
        uint32_t link = ai + 0x48 + i * 4, child = psx_mod_read_word(link);
        psx_mod_write_word(link, 0);
        if (child < first || child >= limit || (child - first) % W_MOBY ||
            gone_byte(child) || moby_type(child) != 0x219) continue;
        uint32_t data = psx_mod_read_word(child);
        if (in_ram(data) && psx_mod_read_word(data + 4) == i) despawn_spawned(child);
    }
}

static int crush_boss(int i, uint32_t type) { return i == 0 && type == 143; }

static int crush_init(openpete_mod_t* self) { return g_mp_api->override_ovl(self, 13u, W_CRUSH_SPAWN, crush_spawn); }

/* Crush owns six local shield actors at +0x48 and local effect
 * links beyond them. Native cleanup must only see our spawns. */
static uint32_t crush_ai_len(int i, uint32_t m, uint32_t type, uint32_t len) {
    (void)m;
    return crush_boss(i, type) && len > 0x48 ? 0x48 : len;
}

static void crush_sample(const Tick* t) {
    crush_replica = !we_own(t->me, t->others, t->n_others, rd(g_base + 12), rd(g_base + 16), rd(g_base + 20));
}

static int crush_on_receive(const Packet* p) {
    if (p->len != sizeof(CrushShot) || p->msg[0] != 'F' || p->msg[1] != W_CRUSH) return 0;
    if (p->tick) crush_receive(p->msg);
    return 1;
}

static unsigned crush_send_rule(int i, uint32_t m, uint32_t type, int slot) {
    (void)m;
    (void)slot;
    return crush_boss(i, type) ? SEND_FAR | SEND_UNOWNED : 0;
}

/* Send shield presence in place of the local sound handle. */
static uint32_t crush_sent_ai_word(int i, uint32_t ai, int off, uint32_t word) {
    if (!crush_boss(i, moby_type(g_base + (uint32_t)i * W_MOBY))) return word;
    return off == 0x40 ? psx_mod_read_word(ai + 0x48) != 0 : off == 0x24 ? 0 : word;
}

/* A reload starts with seven HP and an idle introduction. Even
 * when closer, that player must adopt the surviving fight. */
static int crush_accept(const Snapshot* s, const Tick* t) {
    if (!crush_boss(s->index, s->type)) return ACCEPT_BY_OWNER;
    const uint32_t m = s->moby, ai = s->ai;
    if (s->gone || s->ai_len != 0x48 || !in_ram(ai)) return ACCEPT_NO;
    const uint8_t* remote = s->src + W_MOBY;
    const int hp = psx_mod_read_byte(ai + 0x28), incoming = remote[0x28];
    const int active = psx_mod_read_byte(ai + 0x2E), started = remote[0x2E];
    if (incoming > 7 || (!incoming && s->src[0x48] != 20)) return ACCEPT_NO;
    if (hp && incoming > hp) return ACCEPT_NO;
    if (!hp && psx_mod_read_byte(m + 0x48) == 20) return ACCEPT_NO;
    if (hp == incoming && (active > started || (active == started &&
        we_own(t->me, t->others, t->n_others, rd(m + 12), rd(m + 16), rd(m + 20))))) return ACCEPT_NO;
    if (!remote[0x40] && psx_mod_read_word(ai + 0x48)) crush_clear_shield(ai);
    return ACCEPT_YES;
}

static int crush_moby_word(const Snapshot* s, uint32_t off, uint32_t* word) {
    (void)word;
    return off != 0x18 || !crush_boss(s->index, s->type); /* local flame contact */
}

static int crush_ai_word(const Snapshot* s, int off, uint32_t* word) {
    if (!crush_boss(s->index, s->type)) return 1;
    if (off == 0x24 || off == 0x40) return 0;
    /* +0x34: time left hurting the local Spyro after a hit. +0x44: how long
     * they have been in mode 4. The other half of each word is Crush's. */
    if (off == 0x34 || off == 0x44)
        *word = (*word & 0xFFFF0000u) | (psx_mod_read_word(s->ai_to + (uint32_t)off) & 0xFFFFu);
    return 1;
}

const LevelModule crush_level = {
    .id = W_CRUSH,
    .init = crush_init,
    .ai_len = crush_ai_len,
    .sample = crush_sample,
    .receive = crush_on_receive,
    .send_rule = crush_send_rule,
    .sent_ai_word = crush_sent_ai_word,
    .accept = crush_accept,
    .moby_word = crush_moby_word,
    .ai_word = crush_ai_word,
};
