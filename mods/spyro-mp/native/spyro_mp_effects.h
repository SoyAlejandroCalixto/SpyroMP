#pragma once
#include "spyro_mp_net.h"

enum { MP_FX_SPARK = 1, MP_FX_BUBBLES, MP_FX_WAVE };

typedef struct SpyroMpEffect {
    float u, v, depth;
    unsigned char effect; /* High nibble is the kind, low nibble is its age. */
} SpyroMpEffect;

void spyro_mp_effects_publish(const SpyroMpEffect* effects, int n);

/* A name over a ghost: where he was drawn, as a fraction of the PS1 screen, and
 * his camera depth. */
typedef struct SpyroMpTag {
    float u, v, depth;
    unsigned rgb; /* 0xRRGGBB */
    char name[SPYRO_MP_NAME_LEN];
} SpyroMpTag;

void spyro_mp_tags_publish(const SpyroMpTag* tags, int n);
