/* Spyro 2 multiplayer - the levels with something of their own. To add one, write its
 * file in levels/ and add it here. */
#include "level.h"
#include "../levels/levels.h"

const LevelModule* const g_levels[] = {
    &glimmer_level, &idol_level, &colossus_level,
    &hurricos_level, &aquaria_level, &sunny_level, &crush_level,
    &skelos_level, &glacier_level, &breeze_level, &zephyr_level,
    &scorch_level, &shady_level, &magma_level, &fracture_level, &gulp_level,
    &tundra_level, &marsh_level, &cloud_level,
    &robotica_level, &metropolis_level, &shores_level, &ripto_level,
    0
};

static const LevelModule plain_level;
const LevelModule* g_here = &plain_level;

const LevelModule* level_module(uint32_t level) {
    for (int k = 0; g_levels[k]; ++k) if (g_levels[k]->id == level) return g_levels[k];
    return &plain_level;
}
