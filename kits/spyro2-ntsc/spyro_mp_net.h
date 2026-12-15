/* Spyro 2 multiplayer - network layer (UDP, host-as-server star).
 *
 * One player hosts: their game is also the server. Every client sends its
 * Spyro snapshot to the host ~30 times a second; the host sends each client
 * the snapshots of everyone else. No dedicated server.
 *
 * Configuration: multiplayer.ini next to the executable, overridden by
 * environment variables (handy for several instances on one PC):
 *   mode        off | host | join        SPYRO_MP_MODE
 *   address     host to join (IPv4/name) SPYRO_MP_ADDR
 *   port        UDP port (27542)         SPYRO_MP_PORT
 *   name        player name              SPYRO_MP_NAME
 *   max_players 1..24, host only (8)     SPYRO_MP_MAX
 */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SPYRO_MP_MAX_PLAYERS 16
#define SPYRO_MP_BLOCK       0x40   /* bytes of Spyro state copied from RAM */
#define SPYRO_MP_NAME_LEN    16

typedef struct SpyroMpSnapshot {
    uint16_t level;                  /* level id, 0 = not in a level */
    uint16_t game_state;             /* game state word (0 = gameplay) */
    uint8_t  block[SPYRO_MP_BLOCK];  /* raw Spyro state */
} SpyroMpSnapshot;

typedef struct SpyroMpPeer {
    uint8_t  slot;                   /* 0 = host */
    char     name[SPYRO_MP_NAME_LEN];
    SpyroMpSnapshot prev, cur;       /* last two snapshots received */
    double   prev_time, cur_time;    /* receive times, seconds */
} SpyroMpPeer;

/* Start the network thread from the configuration (no-op when mode = off). */
void spyro_mp_net_start(void);
/* Stop the session (closing its room) and start again from multiplayer.ini;
 * returns at once. Used by the menu's Multiplayer page. */
void spyro_mp_net_restart(void);
/* Our latest snapshot (called once per game frame). */
void spyro_mp_net_publish(const SpyroMpSnapshot* snap);
/* Copy the other players into out[]; returns how many. */
int spyro_mp_net_peers(SpyroMpPeer* out, int max);
/* Monotonic seconds (same clock as SpyroMpPeer times). */
double spyro_mp_net_now(void);
/* One-line status for the debug server / menu. */
void spyro_mp_net_status(char* out, int cap);

#ifdef __cplusplus
}
#endif
