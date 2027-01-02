/* Spyro 2 multiplayer - the module of each level, and what a level offers to others. */
#pragma once
#include "../world/level.h"

extern const LevelModule glimmer_level, idol_level, colossus_level, hurricos_level, aquaria_level,
    sunny_level, crush_level, skelos_level, glacier_level, breeze_level, zephyr_level, scorch_level,
    shady_level, magma_level, fracture_level, gulp_level, tundra_level, marsh_level, cloud_level,
    robotica_level, metropolis_level, shores_level, ripto_level;

#define MT_BALL   0x1BEu              /* what a saucer shoots; it holds it at AI +0x3C */

/* metropolis.c */
void metro_shot_ready(uint32_t m, uint32_t shooter);
void metro_ball_drop(uint32_t m);

/* ripto.c */
int ripto_active(void);
int ripto_leads(void);
