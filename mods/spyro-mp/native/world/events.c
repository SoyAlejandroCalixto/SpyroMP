/* Spyro 2 multiplayer - events that must arrive. Messages get lost, so each one is sent
 * W_DYN_SENDS times with a serial number, and the receivers count it once.
 *
 * What a level changes for good ('U') is a summary instead: it is sent again and again,
 * so it also reaches whoever joins later.
 *   u8 'U', u8 bits, u16 level, u32 moby array address */
#include "level.h"

/* Spawned gems: a gem that comes out of a basket, a vase, ... is a moby
 * spawned past the fixed array (the level's spawn function sets its +0x3A
 * to the container's index), at an index that differs between players, and
 * Despawn leaves 0xFE in its +0x48, not 0xFD. So 'G' never announced them:
 * those gems were the ones that did not count for the other player. They
 * are taken from AddGem itself (spyro_mp_world_add_gem, called by the
 * override of 0x80039678) and announced as
 *   u8 'H', u8 colour, u16 level, u32 moby array address, u8 container
 *   index (0xFF = none), u8 0, u16 serial
 * Messages are unreliable, so each is sent W_DYN_SENDS times, a few frames
 * apart; live-only gems are keyed by (sender, serial), and container gems
 * are also keyed by their durable collected bit. */
#define W_DYN_PENDING 32
#define W_DYN_SENDS   4
#define W_DYN_SEEN    64

typedef struct { uint8_t msg[12]; uint8_t sends; unsigned due; } DynGem;   /* msg[0] = 0: free */

static DynGem s_dyn[W_DYN_PENDING];
static uint16_t s_dyn_serial;
static uint16_t s_dyn_seen[SPYRO_MP_MAX_PLAYERS][W_DYN_SEEN];
static uint8_t s_dyn_seen_n[SPYRO_MP_MAX_PLAYERS], s_dyn_seen_at[SPYRO_MP_MAX_PLAYERS];

/* Queues a 12-byte message for the repeated sends (see above); bytes 10-11
 * get its serial. */
void queue_rel(const uint8_t* msg10) {
    DynGem* d = 0;
    for (int i = 0; i < W_DYN_PENDING && !d; ++i)
        if (!s_dyn[i].msg[0]) d = &s_dyn[i];
    if (!d) d = &s_dyn[s_dyn_serial % W_DYN_PENDING];
    const uint16_t serial = ++s_dyn_serial;
    memcpy(d->msg, msg10, 10);
    memcpy(d->msg + 10, &serial, 2);
    d->sends = 0;
    d->due = g_frame;
}

void send_dyn_gems(void) {
    static const unsigned gap[W_DYN_SENDS] = { 0, 10, 30, 90 };
    for (int i = 0; i < W_DYN_PENDING; ++i) {
        DynGem* d = &s_dyn[i];
        if (!d->msg[0] || (int)(g_frame - d->due) < 0) continue;
        if (!spyro_mp_net_send_msg(d->msg, sizeof(d->msg))) continue;
        ++g_dyn_sent;
        if (++d->sends < W_DYN_SENDS) d->due += gap[d->sends] - gap[d->sends - 1];
        else d->msg[0] = 0;
    }
}

int dyn_seen(int from, uint16_t serial) {
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS) return 1;
    for (int i = 0; i < s_dyn_seen_n[from]; ++i)
        if (s_dyn_seen[from][i] == serial) return 1;
    s_dyn_seen[from][s_dyn_seen_at[from]] = serial;
    s_dyn_seen_at[from] = (uint8_t)((s_dyn_seen_at[from] + 1) % W_DYN_SEEN);
    if (s_dyn_seen_n[from] < W_DYN_SEEN) ++s_dyn_seen_n[from];
    return 0;
}

void send_level_events(void) {
    if (g_here->send_events) g_here->send_events();
}

void send_event_bits(uint8_t bits) {
    if (!bits) return;
    uint8_t msg[W_LEVEL_EVENT_BYTES] = { 'U', bits };
    memcpy(msg + 2, &g_level, 2);
    memcpy(msg + 4, &g_base, 4);
    spyro_mp_net_send_msg(msg, sizeof msg);
}

void level_events_receive(const uint8_t* msg) {
    if (same_level(msg) && g_here->take_events) g_here->take_events(msg[1]);
}

void events_reset(void) {
    memset(s_dyn, 0, sizeof s_dyn);
    memset(s_dyn_seen_n, 0, sizeof s_dyn_seen_n);
    memset(s_dyn_seen_at, 0, sizeof s_dyn_seen_at);
}
