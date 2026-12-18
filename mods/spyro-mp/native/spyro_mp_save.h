#ifndef SPYRO_MP_SAVE_H
#define SPYRO_MP_SAVE_H

#include "mod_plugins.h"

enum { MP_SAVE_SLOTS = 3 };
enum { MP_SAVE_EMPTY, MP_SAVE_VALID, MP_SAVE_INVALID };

typedef struct {
    int state;
    unsigned level;
} SpyroMpSaveSlot;

int spyro_mp_save_init(openpete_mod_t* self);
int spyro_mp_save_scan(SpyroMpSaveSlot slots[MP_SAVE_SLOTS]);
int spyro_mp_save_load(CPUState* cpu, int slot);
void spyro_mp_save_complete_card(uint8_t* card);
void spyro_mp_save_level_name(unsigned level, char* out, unsigned cap);
int spyro_mp_save_can_write(void);
int spyro_mp_save_begin(int slot);
int spyro_mp_save_tick(void);
int spyro_mp_save_busy(void);
int spyro_mp_save_active_slot(void);
void spyro_mp_save_forget_slot(void);

#endif
