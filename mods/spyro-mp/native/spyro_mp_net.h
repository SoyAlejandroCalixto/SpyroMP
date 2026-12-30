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
#include "openpete_mod_api.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SPYRO_MP_MAX_PLAYERS 16
#define SPYRO_MP_BLOCK       0x40   /* bytes of Spyro state copied from RAM */
#define SPYRO_MP_SHADOW      0x14   /* bytes of Spyro's shadow state */
#define SPYRO_MP_SPARX       0x58   /* Sparx's moby (all zero: no Sparx) */
#define SPYRO_MP_ITEM        0x4C   /* moby +0x0C..+0x57 of what Spyro carries or has spat */
#define SPYRO_MP_FLAME       0x44   /* flame state: 0x8006AA1C +0..+0x2F, +0xB0..+0xC3 */
#define SPYRO_MP_NAME_LEN    16
#define SPYRO_MP_COLOURS     8      /* OPENPETE_PCOL_MENU_PARTS: seven of the model and the flame, then the name */
#define SPYRO_MP_CHAT_CAP    801
#define SPYRO_MP_CHAT_LINES  50

enum SpyroMpAttack {
    MP_ATTACK_NONE, MP_ATTACK_FLAME, MP_ATTACK_CHARGE, MP_ATTACK_SUPERCHARGE,
    MP_ATTACK_HEADBASH, MP_ATTACK_SWIM, MP_ATTACK_SPIN   /* a moveset's blow, all around the player */
};

typedef struct SpyroMpSnapshot {
    uint16_t level;                  /* level id, 0 = not in a level */
    uint16_t game_state;             /* game state word (0 = gameplay) */
    uint8_t  block[SPYRO_MP_BLOCK];  /* raw Spyro state */
    uint8_t  shadow[SPYRO_MP_SHADOW];/* raw shadow state (ground point under Spyro) */
    uint8_t  sparx[SPYRO_MP_SPARX];  /* raw Sparx moby, or Hunter in Icy's orb ride */
    uint8_t  flame[SPYRO_MP_FLAME];  /* raw flame breath state */
    uint32_t frame;
    uint32_t attack_id;
    uint8_t attack, in_water, can_hit, interactions, effect, cheats;
    uint8_t item[SPYRO_MP_ITEM];     /* its type is 0 when there is none */
    uint16_t item_index;             /* its place in the moby array */
    uint8_t colour[SPYRO_MP_COLOURS][3];   /* his parts, flame and name: hue / 5, saturation %, brightness % (Customize) */
    uint8_t visible;                 /* Spyro stands in the level: others draw him in any game state. 2: there, but hidden */
    uint32_t look;                   /* the character he wears, 0 = Spyro (spyro_mp_character.h) */
    uint8_t pose[6];
} SpyroMpSnapshot;

typedef struct SpyroMpChatLine {
    char name[SPYRO_MP_NAME_LEN], text[SPYRO_MP_CHAT_CAP];
    double time;
} SpyroMpChatLine;

typedef struct SpyroMpPeer {
    uint8_t  slot;                   /* 0 = host */
    char     name[SPYRO_MP_NAME_LEN];
    SpyroMpSnapshot prev, cur;       /* last two snapshots received */
    double   prev_time, cur_time;    /* receive times, seconds */
} SpyroMpPeer;

/* Settings from the mod's config.toml; used in place of multiplayer.ini by
 * the next start (environment variables still override them). */
void spyro_mp_net_configure(const char* mode, const char* name, const char* room,
                            const char* address, int port, int max_players);
/* End the session and wait (up to 3 s) for the network threads. */
void spyro_mp_net_stop(void);
/* Close the host transport and its room without blocking the game thread. */
void spyro_mp_net_close_room(void);
/* The same for a guest in a level, who then returns to the title. */
void spyro_mp_net_leave_game(void);
/* Stop the session (closing its room) and start again from multiplayer.ini;
 * returns at once. Used by the menu's Multiplayer page. */
void spyro_mp_net_restart(void);
/* Our latest snapshot (called once per game frame). */
void spyro_mp_net_publish(const SpyroMpSnapshot* snap);
/* Copy the other players into out[]; returns how many. */
int spyro_mp_net_peers(SpyroMpPeer* out, int max);
int spyro_mp_net_roster(SpyroMpPeer* out, int max);
int spyro_mp_net_chat_send(const char* line);
int spyro_mp_take_command(char* out);
void spyro_mp_feedback(const char* text);
extern double spyro_mp_speed;
enum { MP_SPEED = 1, MP_TELEPORT = 2, MP_FLIGHT = 4, MP_COMPLETE = 8, MP_ABILITIES = 16, MP_FREECAM = 32,
       MP_NO_MOVESETS = 64 };   /* a host that never heard of them allows them */
extern int spyro_mp_freecam;         /* /fc toggle, local player */
void spyro_mp_freecam_set(int on);
extern int spyro_mp_free_flight;     /* /ff toggle, local player */
int spyro_mp_flight_active(void);    /* toggle on, allowed by the host and in gameplay */
uint32_t spyro_mp_flight_block(void);/* PSX pad bits the flight controls take from the game */
int spyro_mp_room_cheats(void);
int spyro_mp_movesets_allowed(void); /* spyro_mp.c: the host's word in a room, else our own setting */
int spyro_mp_solo_abilities(void);   /* spyro_mp.c */
int spyro_mp_net_chat_lines(SpyroMpChatLine* out, int max);
/* Opaque game messages (world sync), at most SPYRO_MP_MSG_MAX bytes, sent to
 * every other player through the host. Unreliable, like the snapshots.
 * send: queued, returns 0 when the queue is full or the session is off.
 * recv: pops the next one into out (cap bytes); returns its length (0 = none)
 * and the sender's slot. */
#define SPYRO_MP_MSG_MAX 1200
int spyro_mp_net_send_msg(const void* data, int len);
int spyro_mp_net_recv_msg(void* out, int cap, int* from_slot);
/* The joiner reads the host's card from a read-only session image.
 * card_tick runs on the emulation thread and restores local bindings only
 * when leaving join mode at a safe point in the title sequence. */
void spyro_mp_net_card_tick(int safe_to_restore, int host_file);
#define SPYRO_MP_CARD_NEW_GAME (-2)
#define SPYRO_MP_CARD_COMPLETE_GAME (-3)
int spyro_mp_net_card_file(void);
int spyro_mp_net_is_join(void);
int spyro_mp_net_is_host(void);
int spyro_mp_net_guest_exit_requested(void);
int spyro_mp_net_guest_card(void);
int spyro_mp_net_card_ready(void);
void spyro_mp_net_request_card(void);

/* The host's mods, which everyone in the room uses (spyro_mp_mods.c).
 * Host: wanted returns 1 once after a guest asks; offer replaces the list and
 * tells the guests if it is another. */
int spyro_mp_net_mods_wanted(void);
void spyro_mp_net_mods_offer(const openpete_session_mod_t* rows, int n);
/* Guest: ask for the list and read it (-1 = not here yet). changed: the host has
 * another one since. get starts a pack, here tells when it is whole. */
void spyro_mp_net_mods_ask(void);
int spyro_mp_net_mods_list(openpete_session_mod_t* out, int cap);
int spyro_mp_net_mods_changed(void);
int spyro_mp_net_mod_get(int i);
int spyro_mp_net_mod_here(int* chunks);
const uint8_t* spyro_mp_net_mod_pack(void);
/* spyro_mp_mods.c, on the game thread. */
enum { MODS_OFF, MODS_LIST, MODS_ASK, MODS_GET, MODS_APPLY, MODS_READY, MODS_FAIL };
void spyro_mp_mods_join(void);           /* a room is being joined */
void spyro_mp_mods_tick(openpete_mod_t* self, int joined, int title);
int spyro_mp_mods_stage(void);           /* MODS_* */
void spyro_mp_mods_accept(void);         /* the answer to MODS_ASK */
int spyro_mp_mods_progress(int* at, int* of);   /* returns a number that grows as they arrive */
int spyro_mp_mods_lacking(char names[3][24]);   /* how many have to be downloaded */

/* Our slot (0 = host), -1 when not in a session. */
int spyro_mp_net_my_slot(void);
/* Monotonic seconds (same clock as SpyroMpPeer times). */
double spyro_mp_net_now(void);
/* One-line status for the debug server / menu. */
void spyro_mp_net_status(char* out, int cap);
/* The same for the player, in plain words. */
void spyro_mp_net_summary(char* out, int cap);
/* The next message for the on-screen toasts. Returns 0 when there is none. */
int spyro_mp_net_notice(char* out, int cap);

#ifdef __cplusplus
}
#endif
