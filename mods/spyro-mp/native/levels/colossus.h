/* Colossus, split in two: colossus.c and the hockey match in colossus_hockey.c. */
#pragma once
#include "../world/level.h"

#define W_COLOSSUS_MONK 0x10Fu
#define W_HOCKEY_OPPONENT 0x113u
#define W_HOCKEY_GOALIE 0x117u
#define W_HOCKEY_PUCK  0x153u

/* colossus_hockey.c */
void hockey_reset(void);
void hockey_reload(void);
void hockey_receive(const uint8_t* msg, int len, int from, const Player* me, const Player* others, int n);
void hockey_tick(const Player* me, const Player* others, int n);
int hockey_coach_busy(uint32_t npc);
void hockey_late_tick(void);
