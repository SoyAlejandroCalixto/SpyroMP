#pragma once

enum { MP_FX_SPARK = 1, MP_FX_BUBBLES, MP_FX_WAVE };

typedef struct SpyroMpEffect {
    float u, v, depth;
    unsigned char effect; /* High nibble is the kind, low nibble is its age. */
} SpyroMpEffect;

void spyro_mp_effects_publish(const SpyroMpEffect* effects, int n);
