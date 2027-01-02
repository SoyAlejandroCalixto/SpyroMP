/* Spyro 2 multiplayer - what the rest of the mod uses of the shared world (world/, levels/). */
#pragma once
#include "mod_plugins.h"

int spyro_mp_world_init(openpete_mod_t* self);
void spyro_mp_world_tick(CPUState* cpu);
void spyro_mp_world_update_game(CPUState* cpu);
void spyro_mp_world_reset(void);
int spyro_mp_world_command(const char* args, char* reply, int cap);

int spyro_mp_world_add_gem(uint32_t gem);
int spyro_mp_world_refuse_dialog(uint32_t moby);
int spyro_mp_world_quiet_camera(uint32_t s4, uint32_t s5);
int spyro_mp_world_shares_items(uint32_t level);

uint32_t spyro_mp_world_anim_flags(uint32_t id);
void spyro_mp_world_anim_changed(uint32_t id, uint32_t and_mask, uint32_t or_bits);
int spyro_mp_world_gate_started(uint32_t id);
int spyro_mp_world_door_kept(uint32_t id, uint32_t and_mask);

/* The boats and rides of Dragon Shores. */
uint32_t spyro_mp_world_shores_ride(void);
int spyro_mp_world_shores_seat(int32_t seat[3], uint8_t* yaw);
int spyro_mp_world_shores_shows(int slot, int moby);
uint32_t spyro_mp_world_shores_mate(uint32_t at, const uint8_t* boat, int slot, int moby);

void spyro_mp_breeze_hud(CPUState* cpu);
void spyro_mp_zephyr_hud(CPUState* cpu);
void spyro_mp_speedway_pad(void);
int spyro_mp_retry_hint(unsigned* grey);   /* y of the text, 0 = none */
