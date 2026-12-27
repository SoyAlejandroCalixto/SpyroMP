/* core/include/openpete_player_colour.h - the player's own body colour.
 *
 * A colour is a hue rotation, a saturation and a brightness applied to the
 * purple part of the player model: the palettes the native renderer derives
 * (openpete_native_player_clut), the model's tinted vertex colours and the
 * settings menu's swatch. The belly, horns and wing membranes keep theirs:
 * their hues lie between 0 and 60 degrees and the body's between 195 and 330,
 * so the hue alone tells them apart. */
#ifndef OPENPETE_PLAYER_COLOUR_H
#define OPENPETE_PLAYER_COLOUR_H

#include <math.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The ranges a packed colour holds; hue is in steps of 5 degrees. */
#define OPENPETE_PCOL_HUE_STEP 5
#define OPENPETE_PCOL_SAT_MAX  200
#define OPENPETE_PCOL_VAL_MIN  40
#define OPENPETE_PCOL_VAL_MAX  160

static inline int openpete_pcol_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/** @brief Pack a colour into one word, 0 for the original purple.
 * @param hue Rotation in degrees.
 * @param sat Saturation in percent of the original.
 * @param val Brightness in percent of the original.
 * @return The packed colour. */
static inline uint32_t openpete_pcol_pack(int hue, int sat, int val) {
    hue = ((hue % 360) + 360) % 360 / OPENPETE_PCOL_HUE_STEP;
    sat = openpete_pcol_clamp(sat, 0, OPENPETE_PCOL_SAT_MAX);
    val = openpete_pcol_clamp(val, OPENPETE_PCOL_VAL_MIN, OPENPETE_PCOL_VAL_MAX);
    if (!hue && sat == 100 && val == 100) return 0u;
    return 1u << 24 | (uint32_t)hue << 16 | (uint32_t)sat << 8 | (uint32_t)val;
}

/** @brief Apply a packed colour to one RGB value in 0..1; a hue outside the body's is left alone. */
static inline void openpete_pcol_apply(uint32_t packed, float rgb[3]) {
    if (!packed) return;
    const float hi = fmaxf(rgb[0], fmaxf(rgb[1], rgb[2])), lo = fminf(rgb[0], fminf(rgb[1], rgb[2])), d = hi - lo;
    if (d <= 0.0f) return;
    float h = hi == rgb[0] ? (rgb[1] - rgb[2]) / d : hi == rgb[1] ? 2.0f + (rgb[2] - rgb[0]) / d : 4.0f + (rgb[0] - rgb[1]) / d;
    h *= 60.0f;
    if (h < 0.0f) h += 360.0f;
    if (h < 170.0f || h > 340.0f) return;
    h = fmodf(h + (float)((packed >> 16) & 0xFFu) * OPENPETE_PCOL_HUE_STEP, 360.0f) / 60.0f;
    const float s = fminf(1.0f, d / hi * (float)((packed >> 8) & 0xFFu) / 100.0f);
    const float v = fminf(1.0f, hi * (float)(packed & 0xFFu) / 100.0f);
    for (int i = 0; i < 3; i++) {
        const float k = fmodf((float)(5 - 2 * i) + h, 6.0f);   /* red 5, green 3, blue 1 */
        rgb[i] = v - v * s * fmaxf(0.0f, fminf(1.0f, fminf(k, 4.0f - k)));
    }
}

/** @brief Apply a packed colour to a packed 0x00BBGGRR colour. */
static inline uint32_t openpete_pcol_rgb8(uint32_t packed, uint32_t c) {
    float f[3];
    uint32_t out = 0;
    for (int i = 0; i < 3; i++) f[i] = (float)((c >> (8 * i)) & 0xFFu) / 255.0f;
    openpete_pcol_apply(packed, f);
    for (int i = 0; i < 3; i++) out |= (uint32_t)(f[i] * 255.0f + 0.5f) << (8 * i);
    return out;
}

/** @brief Apply a packed colour to a 15-bit VRAM word, keeping its top bit; an opaque word never becomes the transparent 0. */
static inline uint16_t openpete_pcol_rgb555(uint32_t packed, uint16_t w) {
    if (!packed || !w) return w;
    float f[3];
    unsigned out = w & 0x8000u;
    for (int i = 0; i < 3; i++) f[i] = (float)((w >> (5 * i)) & 31u) / 31.0f;
    openpete_pcol_apply(packed, f);
    for (int i = 0; i < 3; i++) out |= (unsigned)(f[i] * 31.0f + 0.5f) << (5 * i);
    return (uint16_t)(out ? out : 0x0421u);
}

#ifdef __cplusplus
}
#endif
#endif /* OPENPETE_PLAYER_COLOUR_H */
