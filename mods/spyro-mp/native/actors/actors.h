/* Spyro 2 multiplayer - objects that several levels share. Each file has a table or a
 * list with the levels it works in. */
#pragma once
#include "../world/level.h"

/* Cannonballs a player fires in Breeze Harbor and Zephyr (type 0xC2). They
 * are dynamic mobys, so moby streaming never carries them. Each client shows
 * the others' as copies without damage, which burst where the real one did.
 * AI: +0 velocity, +0xC gravity, +0x10 lifetime, +0x12 damage, +0x13 shake. */
#define W_CANNON      0x10Eu

/* actors.c */
void actors_frame(const Frame* f);
int actors_receive(const Packet* p);
void actors_tick(const Tick* t);

/* balls.c */
int balls_local(uint32_t type);
void balls_tick(const SpyroMpPeer* peers, int n);
int balls_on_receive(const Packet* p);
void balls_frame(const Frame* f);

/* cannon.c */
int cannon_level(uint32_t level);
void cannon_tick(int n_others);
int cannon_on_receive(const Packet* p);

/* jar.c */
void jar_tick(const SpyroMpPeer* peers, int n);
void jar_frame(const Frame* f);
int jar_on_receive(const Packet* p);
void jar_paused(uint32_t level);
void jar_reset(void);
int jar_local(uint32_t type);

/* plant.c */
int plant_is(int i, uint32_t type);
int plant_ours(int i, uint32_t type);
int plant_keep(int i, uint32_t type, const uint8_t* src, int keep, int from, int slot);
uint8_t plant_state(int i, uint32_t type, uint8_t in);
void plants_tick(const Player* me, const Player* others, int n);

/* shark.c */
int shark_is(int i, uint32_t type);
int shark_ours(int i, uint32_t type);
int shark_keep(int i, uint32_t type, uint8_t in, int keep, int from, int slot);
uint8_t shark_state(int i, uint32_t type, uint8_t in);
int shark_turn(int i, uint32_t type, uint32_t at);
void sharks_tick(int n);
int sharks_init(openpete_mod_t* self);

/* shots.c */
int shots_active(void);
void shots_spawn(CPUState* cpu);
void shots_saw(int i, uint32_t type, const uint8_t* src);
int shots_stale(int i, uint32_t type, const uint8_t* src);
void shots_tick(const Player* me, const Player* others, int n);
int shots_init(openpete_mod_t* self);
int shots_on_receive(const Packet* p);
void shots_frame(const Frame* f);
