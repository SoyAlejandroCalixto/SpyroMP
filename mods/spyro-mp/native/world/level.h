/* Spyro 2 multiplayer - what a level adds to the shared world.
 *
 * The world layer (world/) syncs what every level has: objects, gems, progress and
 * terrain. Whatever only one level does lives in its own file in levels/, which fills
 * in a LevelModule. Every member may be left out. The world layer never asks which level
 * it is in: to change how one behaves, change its module, and no other level can notice.
 *
 * Unless a comment says otherwise, only the module of the level we are in is called. */
#pragma once
#include "world.h"
#include "../shared/challenge.h"

/* One tick of gameplay. others: who is in this level and playing. peers: everyone in the room. */
struct Tick {
    CPUState* cpu;
    const Player *me, *others;
    int n_others;
    const SpyroMpPeer* peers;
    int n_peers;
};

/* Any tick, in any state of the game. */
struct Frame {
    uint32_t level, base, state;
    int slot;                     /* ours, -1 outside a room and in the attract mode */
};

/* A message from another player. tick is NULL during a pause or a dialogue. */
struct Packet {
    const uint8_t* msg;
    int len, from;
    const Tick* tick;
};

/* The state of one object as another player sent it. */
struct Snapshot {
    int index, from;
    uint32_t moby, type;
    uint32_t ai;                  /* our object's AI block */
    uint32_t ai_to;               /* where the sender's goes: the same place, even when ours is gone */
    const uint8_t* src;           /* W_MOBY bytes, then ai_len bytes */
    int ai_len, gone;
};

enum { LEFT_ROOM = 1, LEFT_FOR_DEMO = 2, LEFT_LEVEL = 4 };   /* leave() */
enum { ACCEPT_BY_OWNER = -1, ACCEPT_NO, ACCEPT_YES };        /* accept() */
enum { DESPAWN_NOW, DESPAWN_LATER, DESPAWN_UNCOLLECTED };    /* despawning() */
enum {                                                       /* send_rule() */
    SEND_NEVER     = 1,
    SEND_FAR       = 2,           /* from any distance */
    SEND_UNOWNED   = 4,           /* even if someone else is closer */
    SEND_UNCHANGED = 8            /* even if it is as we last sent it */
};

struct LevelModule {
    uint16_t id;
    uint8_t shares_items;         /* it shows what a partner carries by itself */
    struct { uint16_t type; uint8_t ai_bytes; } bubble;   /* its own player projectile */

    /* ---- life cycle ---- */
    /* Its challenges for several players, W_CHALLENGES at most. While we are in the level,
     * g_challenge[k] is the one of row k. Call challenge_hit and the like in sample, and read
     * challenge_done and the like in tick. See shared/challenge.h. */
    const ChallengeDef* challenges;
    int n_challenges;

    int  (*init)(openpete_mod_t* self);   /* once. Overrides of its own native code. 0 = ok */
    void (*load)(void);                   /* any level was loaded: every module */
    void (*scan_actor)(int i, uint32_t m, uint32_t ai, uint32_t type, uint32_t len);
    void (*scan_spawned)(int i);          /* the same for an object spawned during setup */
    uint32_t (*ai_len)(int i, uint32_t m, uint32_t type, uint32_t len);   /* how much of its AI travels */
    void (*reload)(void);                 /* every tick of a death or a reload */
    void (*leave)(unsigned why);          /* every tick we are not in it: every module */
    void (*reset)(void);                  /* the session ended: every module */
    void (*frame)(const Frame* f);        /* every tick, anywhere: every module */
    void (*suspended)(const Frame* f, int same);   /* no gameplay, before the messages. same: still in this level */
    void (*paused)(uint32_t state);       /* a pause, a dialogue or a reload, after the messages */

    /* ---- gameplay, in this order ---- */
    void (*before_update)(void);          /* before the game's own update */
    void (*sample)(const Tick* t);        /* what we did, before the messages change it */
    int  (*receive)(const Packet* p);     /* 1: the message was ours */
    void (*tick)(const Tick* t);          /* after the messages */
    void (*late_tick)(const Tick* t);     /* after the actors that several levels share */

    /* ---- what it shares ---- */
    void (*send_events)(void);            /* 'U', see send_event_bits */
    void (*take_events)(uint8_t bits);
    int  (*awarded)(void);                /* it has an orb or a talisman to tell during a dialogue */
    void (*orbs_arrived)(unsigned level_index, uint8_t bits);

    /* ---- its objects ---- */
    int  (*local_actor)(int i, uint32_t type);     /* each client runs its own, nothing travels */
    int  (*local_anim)(uint32_t id);               /* the same for a terrain animation */
    void (*anim_started)(uint32_t id);
    int  (*held)(int i);                           /* no snapshots for now, either way */
    int  (*own_removal)(int i);                    /* its removal travels in the level's message */
    int  (*keeps)(int i);                          /* a partner's removal must not remove ours */
    int  (*despawning)(int i, uint32_t m);         /* a partner removed it: DESPAWN_* */
    unsigned (*send_rule)(int i, uint32_t m, uint32_t type, int slot);
    uint32_t (*sent_ai_word)(int i, uint32_t ai, int off, uint32_t word);

    /* ---- a received snapshot ---- */
    int  (*refuse)(const Snapshot* s);
    int  (*accept)(const Snapshot* s, const Tick* t);          /* ACCEPT_*: who is right */
    int  (*keep)(const Snapshot* s, const Tick* t, int keep);  /* corrects "ours is closer" */
    void (*applying)(const Snapshot* s);
    int  (*moby_word)(const Snapshot* s, uint32_t off, uint32_t* word);   /* 0: keep ours */
    int  (*ai_word)(const Snapshot* s, int off, uint32_t* word);          /* 0: keep ours */
    void (*applied)(const Snapshot* s);

    /* ---- native code that several levels call (world/natives.c) ----
     * They tell the call apart by cpu->ra. 1: done, skip the native function. */
    int  (*on_distance)(CPUState* cpu);
    int  (*on_camera)(CPUState* cpu);
    int  (*on_sequence_camera)(CPUState* cpu);
    int  (*on_action)(CPUState* cpu);
    int  (*on_relocation)(CPUState* cpu);
    int  (*on_area_check)(CPUState* cpu);
    int  (*on_group_count)(CPUState* cpu);
    int  (*on_talk_check)(CPUState* cpu);          /* cpu->a0: the NPC */
    int  (*on_despawn)(CPUState* cpu);             /* cpu->a0: the object */
    void (*talk_started)(uint32_t npc);
    int  (*allow_dialog)(uint32_t moby, int i);    /* 1: this dialogue belongs to us */
    uint32_t (*gate_kills)(uint32_t local, uint32_t kills);
};

/* Whether p is the level's own summary ('V', level), of the size of its struct. */
static inline int room_packet(const Packet* p, unsigned level, size_t size) {
    return p->len == (int)size && p->msg[0] == 'V' && p->msg[1] == level;
}

#define W_CHALLENGES 8
extern Challenge g_challenge[W_CHALLENGES];
void challenges_forget(void);
void challenges_open(int slot);
int challenges_receive(const Packet* p);
void challenges_tick(uint32_t state);

extern const LevelModule* g_here;                  /* of g_level, never NULL */
extern const LevelModule* const g_levels[];        /* ends with NULL */
const LevelModule* level_module(uint32_t level);   /* never NULL */
