/* Cannonballs a player fires in Breeze Harbor and Zephyr (type 0xC2). They
 * are dynamic mobys, so moby streaming never carries them. Each client shows
 * the others' as copies without damage, which burst where the real one did.
 * AI: +0 velocity, +0xC gravity, +0x10 lifetime, +0x12 damage, +0x13 shake. */
#include "actors.h"

#define W_CANNONBALL  0xC2u
enum { CB_NONE, CB_LOCAL, CB_COPY, CB_DONE };

typedef struct {
    uint8_t tag, level, id, cannon; /* id: per shooter. cannon: its moby index */
    uint32_t burst, xyz[3], ai[5], turn;
} CannonShot;

static struct { uint8_t kind, id, from; } s_ball[W_MAX_MOBYS];
static uint8_t s_ball_id;

int cannon_level(uint32_t level) { return level == W_BREEZE || level == 34u; }

static void cannon_send(uint32_t m, int index, int burst) {
    const uint32_t ai = psx_mod_read_word(m);
    CannonShot shot = { 'F', (uint8_t)g_level, s_ball[index].id, psx_mod_read_byte(m + 0x3A), (uint32_t)burst };
    for (uint32_t k = 0; k < 3; ++k) shot.xyz[k] = psx_mod_read_word(m + 0x0C + 4 * k);
    for (uint32_t k = 0; k < 5; ++k) shot.ai[k] = psx_mod_read_word(ai + 4 * k);
    shot.turn = psx_mod_read_word(m + 0x44);
    spyro_mp_net_send_msg(&shot, sizeof shot);
}

void cannon_tick(int n_others) {
    if (!cannon_level(g_level)) return;
    for (int i = g_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) {
            for (; i < W_MAX_MOBYS; ++i) s_ball[i].kind = CB_NONE;
            return;
        }
        const uint32_t ai = psx_mod_read_word(m);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (moby_type(m) != W_CANNONBALL || state >= 0x80 || !in_ram(ai) || !in_ram(ai + 0x13)) {
            s_ball[i].kind = CB_NONE;
            continue;
        }
        if (state == 0 && (s_ball[i].kind == CB_NONE || s_ball[i].kind == CB_DONE)) {
            s_ball[i].kind = CB_DONE;
            if (!psx_mod_read_byte(ai + 0x12)) continue; /* an enemy's, for show */
            s_ball[i].kind = CB_LOCAL;
            s_ball[i].id = ++s_ball_id;
            if (n_others) cannon_send(m, i, 0);
        } else if (state && s_ball[i].kind == CB_LOCAL) {
            s_ball[i].kind = CB_DONE;
            if (n_others) cannon_send(m, i, 1);
        } else if (state && s_ball[i].kind == CB_COPY) s_ball[i].kind = CB_DONE;
    }
}

static void cannon_place(uint32_t m, const CannonShot* shot) {
    const uint32_t ai = psx_mod_read_word(m);
    for (uint32_t k = 0; k < 3; ++k) psx_mod_write_word(m + 0x0C + 4 * k, shot->xyz[k]);
    for (uint32_t k = 0; k < 5; ++k) psx_mod_write_word(ai + 4 * k, shot->ai[k]);
    wr16(ai + 0x12, 0); /* no damage, no shake: the shooter's own does both */
    psx_mod_write_word(m + 0x44, shot->turn);
}

static void cannon_receive(const uint8_t* msg, int from) {
    CannonShot shot;
    memcpy(&shot, msg, sizeof shot);
    if (!g_cpu || !g_base || shot.level != g_level || shot.cannon >= g_count) return;
    if (shot.burst) {
        for (int i = g_count; i < W_MAX_MOBYS; ++i) {
            if (s_ball[i].kind != CB_COPY || s_ball[i].id != shot.id || s_ball[i].from != from) continue;
            const uint32_t m = g_base + (uint32_t)i * W_MOBY;
            if (moby_type(m) != W_CANNONBALL || psx_mod_read_byte(m + 0x48) || !in_ram(psx_mod_read_word(m))) return;
            cannon_place(m, &shot);
            psx_mod_write_byte(m + 0x48, 0x62); /* bursts in the next update */
            return;
        }
        return;
    }
    const uint32_t cannon = g_base + shot.cannon * W_MOBY, fn = psx_mod_read_word(W_SPAWN_FN_PTR);
    const uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (moby_type(cannon) != W_CANNON || !in_ram(fn) || !in_ram(slot) || !in_ram(limit) ||
        slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY) return;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = W_CANNONBALL;
    g_cpu->a1 = cannon;
    g_mp_api->call(g_cpu, fn);
    const uint32_t m = g_cpu->v0;
    *g_cpu = saved;
    if (!in_ram(m) || m < g_base || (m - g_base) % W_MOBY || moby_type(m) != W_CANNONBALL) return;
    const uint32_t ai = psx_mod_read_word(m), index = (m - g_base) / W_MOBY;
    if (!in_ram(ai) || !in_ram(ai + 0x13)) return;
    cannon_place(m, &shot);
    if (index >= W_MAX_MOBYS) return;
    s_ball[index].kind = CB_COPY;
    s_ball[index].id = shot.id;
    s_ball[index].from = (uint8_t)from;
}

int cannon_on_receive(const Packet* p) {
    if (p->len != sizeof(CannonShot) || p->msg[0] != 'F' || !cannon_level(p->msg[1])) return 0;
    cannon_receive(p->msg, p->from);
    return 1;
}
