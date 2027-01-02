/* Spyro 2 multiplayer - shared world: the tick, the levels and the messages. */
#include "../actors/actors.h"

#define W_POWERUP_KILLS 0x80066EFCu  /* local spirits collected, used by gate scripts */

uint32_t g_base;           /* moby array of the current level, 0 = none */
int g_count;
uint16_t g_level;
unsigned g_frame;
CPUState* g_cpu;                    /* this tick's, for game calls */
openpete_mod_t* g_self;

int spyro_mp_world_init(openpete_mod_t* self) {
    g_self = self;
    if (natives_init(self) != 0 || talk_init(self) != 0 || player_shots_init(self) != 0 ||
        shots_init(self) != 0 || speedway_init(self) != 0) return -1;
    for (int k = 0; g_levels[k]; ++k)
        if (g_levels[k]->init && g_levels[k]->init(self) != 0) return -1;
    return 0;
}

void spyro_mp_world_reset(void) {
    for (int k = 0; g_levels[k]; ++k) if (g_levels[k]->reset) g_levels[k]->reset();
    g_base = 0;
    talk_forget();
    debug_reset();
    jar_reset();
    progress_reset();
    events_reset();
    challenges_forget();
}

/* Whether this level already shows a partner's carried object: the hockey
 * puck, Gulp's bombs, the seeds and the marsh items have their own copies. */
int spyro_mp_world_shares_items(uint32_t level) { return level_module(level)->shares_items; }

/* The level first, then the actors that several levels share, then the common ones. */
static void dispatch(const uint8_t* msg, int len, int from, const Tick* tick) {
    const Packet p = { msg, len, from, tick };
    if (len < 1 || challenges_receive(&p) || (g_here->receive && g_here->receive(&p)) || actors_receive(&p)) return;
    switch (msg[0]) {
    case 'W': if (len >= 8 && tick) snapshots_receive(msg, len, from, tick); break;
    case 'D': if (len >= 8) despawns_receive(msg, len); break;
    case 'L': if (len >= 10) summary_receive(msg, len); break;
    case 'h': if (len >= 8) hit_receive(msg, len, from); break;
    case 'F': if (len >= W_SHOT_HEAD) shot_receive(msg, len); break;
    case 'G': if (len == 10) gem_receive(msg); break;
    case 'H': if (len == 12) spawned_gem_receive(msg, from); break;
    case 'J': if (len == W_DROP_LEN) container_gems_receive(msg); break;
    case 'A': if (len == 12) anim_receive(msg, from); break;
    case 'U': if (len == W_LEVEL_EVENT_BYTES) level_events_receive(msg); break;
    case 'Q': if (len == PORTAL_LEN && same_level(msg)) portal_receive(msg); break;
    case 'B': if (len == W_BITS_LEN) merge_bits(msg); break;
    case 'P':
        if (len != W_PROGRESS_LEN) break;
        merge_progress(msg);
        speedway_merge_victories(msg[1]);
        break;
    case 't': if (len == 5 && msg[1] == 'p') teleport_receive(&p); break;
    case 'T': if (len == 13) debug_teleport_receive(msg); break;
    }
}

/* Paused or talking, only what changes counters, terrain and a level's own story counts. */
static int heard_while_paused(uint8_t tag) {
    return tag == 'G' || tag == 'H' || tag == 'A' || tag == 'J' || tag == 'U' || tag == 'V' || tag == 'c' || tag == W_GLIMMER_MSG;
}

/* Every tick, before anything else: who left, and whose level is being loaded again. */
static void levels_frame(const Frame* f, unsigned left) {
    for (int k = 0; g_levels[k]; ++k) {
        const LevelModule* l = g_levels[k];
        const unsigned why = left | (f->level && f->level != l->id ? LEFT_LEVEL : 0);
        if (why && l->leave) l->leave(why);
        if (l->frame) l->frame(f);
    }
    actors_frame(f);
    speedway_frame(f);
    const LevelModule* here = level_module(f->level);
    if (f->state == 3 && here->reload) here->reload();
}

static void suspended_tick(const Frame* f) {
    static uint8_t buf[SPYRO_MP_MSG_MAX];
    /* Paused or talking in the same level: gems picked up meanwhile by
     * the others still count (only the counters are written). */
    const int same = f->slot >= 0 && f->level && g_base && f->base == g_base && f->level == g_level;
    const int shared = same && !speedway_level(f->level);
    if (speedway_suspended(f, same)) return;
    if (g_here->suspended) g_here->suspended(f, same);
    if (!same) g_base = 0;
    int from, len;
    while ((len = spyro_mp_net_recv_msg(buf, sizeof buf, &from)) > 0)
        if (shared && heard_while_paused(buf[0])) dispatch(buf, len, from, NULL);
    if (!shared) return;
    challenges_tick(f->state);
    send_dyn_gems();
    jar_paused(f->level);
    if (g_here->paused) g_here->paused(f->state);
    /* The coach can offer the next match before dialogue ends. */
    if (f->state == 1 && g_frame % 15 == 0 && g_here->awarded && g_here->awarded()) send_progress();
    if ((f->state == 1 || f->state == 4) && g_frame % W_SUMMARY == 0) send_level_events();
}

static void gameplay_tick(CPUState* cpu, const Frame* f) {
    static uint8_t buf[SPYRO_MP_MSG_MAX];
    static SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    if (f->base != g_base || f->level != g_level) scan(f->base, (uint16_t)f->level);

    const Player me = { rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8), f->slot };
    Player others[SPYRO_MP_MAX_PLAYERS];
    int n_others = 0;
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    for (int i = 0; i < n; ++i) {
        if (peers[i].cur.level != f->level || peers[i].cur.game_state != 0) continue;
        Player* o = &others[n_others++];
        memcpy(&o->x, peers[i].cur.block + 0, 4);
        memcpy(&o->y, peers[i].cur.block + 4, 4);
        memcpy(&o->z, peers[i].cur.block + 8, 4);
        o->slot = peers[i].slot;
    }
    const Tick tick = { cpu, &me, others, n_others, peers, n };

    challenges_open(f->slot);
    if (g_here->sample) g_here->sample(&tick);
    char line[SPYRO_MP_CHAT_CAP];
    if (spyro_mp_take_command(line)) cheat_command(line, &me, others, n_others);
    if (speedway_level(f->level)) {
        speedway_play(&tick);
        return;
    }
    int from, len;
    while ((len = spyro_mp_net_recv_msg(buf, sizeof buf, &from)) > 0) {
        ++g_stat_recv;
        dispatch(buf, len, from, &tick);
    }
    challenges_tick(0);
    if (g_here->tick) g_here->tick(&tick);
    actors_tick(&tick);
    shot_tick(n_others);
    hit_tick(f->slot, n_others);
    cannon_tick(n_others);
    if (g_here->late_tick) g_here->late_tick(&tick);
    run_pay_live(cpu);
    portal_tick(n_others);
    debug_pay_tick();
    if (n > 0) {
        send_dyn_gems();
        sync_container_gems();
    }
    if (n_others) {
        announce_gems();
        announce_despawns();
    }
    if (n > 0 && g_frame % W_PROGRESS == 0) send_progress();
    if (n > 0 && g_frame % W_BITS_EVERY == 30) send_bits();
    if (n_others && g_frame % W_SUMMARY == 0) {
        send_summary();
        send_level_events();
    }
    if (n_others && g_frame % W_EVERY == 0) send_owned(&me, others, n_others);
}

/* Called by spyro_mp.c once a tick. */
void spyro_mp_world_tick(CPUState* cpu) {
    ++g_frame;
    talk_forget();
    g_cpu = cpu;
    debug_gem_tick();
    debug_log();
    const int slot = spyro_mp_net_my_slot(), demo = psx_mod_read_word(W_DEMO_ADDR) != 0;
    cheats_frame(slot);
    const Frame f = {
        .level = (uint16_t)psx_mod_read_word(W_LEVEL_ADDR),
        .base = psx_mod_read_word(W_MOBYS_PTR),
        .state = psx_mod_read_word(W_STATE_ADDR),
        .slot = demo ? -1 : slot,
    };
    if (f.slot < 0 || (f.level && f.level != g_level)) challenges_forget();
    levels_frame(&f, (slot < 0 ? LEFT_ROOM : 0) | (demo ? LEFT_FOR_DEMO : 0));
    if (f.slot < 0 || f.state != 0 || !f.level || !in_ram(f.base)) suspended_tick(&f);
    else gameplay_tick(cpu, &f);
}

/* Use the level total behind the HUD for powerup gates during gameplay.
 * The native counter also receives local spirit pickups. Restore its
 * original value plus any increments from this update so a spirit never
 * adds to the shared total a second time on the next tick. */
void spyro_mp_world_update_game(CPUState* cpu) {
    if (g_here->before_update) g_here->before_update();
    const uint32_t level = psx_mod_read_word(W_LEVEL_ADDR);
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (!level || speedway_level(level) || !tick || psx_mod_read_word(W_STATE_ADDR) != 0 ||
        psx_mod_read_word(W_DEMO_ADDR) || spyro_mp_net_my_slot() < 0) {
        g_mp_api->base(cpu);
        return;
    }
    const uint32_t local = psx_mod_read_word(W_POWERUP_KILLS);
    const uint32_t kills = psx_mod_read_word(W_COLLECT_SUM);
    const uint32_t gate_kills = g_here->gate_kills ? g_here->gate_kills(local, kills) : kills;
    if (gate_kills == local) {
        g_mp_api->base(cpu);
        return;
    }
    psx_mod_write_word(W_POWERUP_KILLS, gate_kills);
    g_mp_api->base(cpu);
    const uint32_t updated = psx_mod_read_word(W_POWERUP_KILLS);
    if (psx_mod_read_word(W_LEVEL_ADDR) == level &&
        psx_mod_read_word(W_LEVEL_TICK) >= tick && updated >= gate_kills)
        psx_mod_write_word(W_POWERUP_KILLS, local + (updated - gate_kills));
}
