/* One orb or egg challenge played by several people, for any game.
 *
 * It decides what every challenge needs decided, and nothing about the game itself: no
 * addresses, no actors, no calls to the network. The level tells it what its own player did
 * and asks what it may do next. tests/challenge_test.c plays it over a bad network.
 *
 * What it guarantees once messages arrive:
 *   - Everybody has the same targets done, also whoever joins late.
 *   - One player alone gets the zap, the camera and the dialogue: the last to hit. If they die
 *     or leave before the prize, another player takes over.
 *   - The round goes on when whoever started it dies or leaves and somebody is still playing.
 *   - A round that fails starts over for everybody together, once.
 *   - A win beats a failure that happened at the same time.
 *
 * In each tick, in any game state (also during a dialogue, a death and a reload):
 *   1. Say what the game did since the last tick: challenge_hit, challenge_undo, challenge_lost...
 *      It must come before the messages, or a remote hit would look like ours.
 *   2. challenge_receive for each message.
 *   3. challenge_tick, and send what challenge_pack writes.
 *   4. Apply the answers to the actors: challenge_done for each target, challenge_shown to the
 *      counter that the native script reads, and challenge_mine before its reward scene. */
#pragma once
#include <stdint.h>

#define CHALLENGE_TARGETS 64
#define CHALLENGE_PLAYERS 16
#define CHALLENGE_SCRIPT  32    /* bytes of cursor, timers and so on that the leader shares */
#define CHALLENGE_MSG_MAX (18 + CHALLENGE_SCRIPT + 4 * CHALLENGE_TARGETS)

enum { CHALLENGE_LEAD_FOLLOWS = 1 };   /* the lead goes to whoever stays beside it, as in an escort */

typedef struct {
    uint16_t level;
    uint8_t id;             /* different for each challenge of the level */
    uint8_t targets;        /* 1 to CHALLENGE_TARGETS */
    uint8_t goal;           /* how many of them are enough. 0: all */
    uint8_t flags;          /* CHALLENGE_LEAD_FOLLOWS */
} ChallengeDef;

/* The room as this client sees it. One bit per slot, ours included. */
typedef struct {
    uint32_t frame;         /* goes up by one in each tick, about 30 a second */
    int slot;               /* ours */
    uint32_t present;       /* in the level */
    uint32_t dead;          /* dying or reloading. A dialogue is not a death */
    uint32_t near;          /* taking part: beside any target that is left */
} ChallengeView;

typedef struct {
    uint16_t term;          /* goes up each time it changes hands. 0: never given */
    uint8_t who;            /* slot + 1. 0: nobody */
    uint8_t taken;          /* they have begun */
} ChallengeTurn;

typedef struct {
    const ChallengeDef* def;
    /* Shared. */
    uint16_t attempt;       /* of the round. Goes up when it starts over */
    uint8_t awarded;
    uint32_t event[CHALLENGE_TARGETS];   /* last thing that happened to each: clock, done, who */
    ChallengeTurn finisher, lead;
    uint16_t script_turn;   /* goes up with each change of script */
    uint8_t script[CHALLENGE_SCRIPT];
    /* Of this client. */
    ChallengeView view;
    uint32_t clock, full_since, finisher_bad, lead_bad, lost_since, next_send;
    uint32_t heard, heard_at[CHALLENGE_PLAYERS];   /* who wrote since the last tick, and when */
    uint16_t world;         /* attempt that our actors belong to */
    uint8_t sends;          /* copies left to send of the last change */
} Challenge;

/* On entering the level, and on leaving it. */
void challenge_init(Challenge* c, const ChallengeDef* def, int slot);

/* --- what our player did --- */
/* Target k fell, or came back in the challenges where it can. 0: it already was, or it does not count. */
int challenge_hit(Challenge* c, int k);
int challenge_undo(Challenge* c, int k);
/* Our player died or was caught. The round starts over only if nobody else is playing it. */
void challenge_lost(Challenge* c);
/* The rules ended the round, such as a clock at zero. attempt: challenge_attempt when it began. */
int challenge_restart(Challenge* c, uint16_t attempt);
/* Our actors are as the level loads them: after a reload, or when challenge_rebuild asked. */
void challenge_rebuilt(Challenge* c);
/* Our reward scene has begun, and the prize is given. Also award on entering with the prize. */
void challenge_take(Challenge* c);
void challenge_award(Challenge* c);

/* --- the round that one player runs, such as waves or a chase --- */
/* We start it. Two can do it at once: ask challenge_leads again before each use. */
int challenge_lead(Challenge* c);
/* The leader's cursor and timers. Whoever takes over continues from c->script. */
void challenge_script(Challenge* c, const void* data, int len);

/* --- network --- */
/* 1: the message was for this challenge. */
int challenge_receive(Challenge* c, int from, const uint8_t* msg, int len);
void challenge_tick(Challenge* c, const ChallengeView* view);
/* Writes what has to be sent now into out (CHALLENGE_MSG_MAX bytes). 0: nothing. */
int challenge_pack(Challenge* c, uint8_t* out);

/* --- answers --- */
int challenge_done(const Challenge* c, int k);
int challenge_count(const Challenge* c);
/* The count for the native script. One short of the goal until the reward is ours or given,
 * or the script would queue the dialogue and the camera for everybody. */
int challenge_shown(const Challenge* c);
/* The zap, the camera and the dialogue are for our player. Stop the scene when this ends. */
int challenge_mine(const Challenge* c);
int challenge_leads(const Challenge* c);
uint16_t challenge_attempt(const Challenge* c);
/* Put the actors back as the level loads them and call challenge_rebuilt: the round started over. */
int challenge_rebuild(const Challenge* c);
