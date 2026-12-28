/* core/include/openpete_player_colour.h - the player's own colours, per part.
 *
 * A colour is a hue rotation, a saturation and a brightness applied to one part
 * of the player model: the palettes the native renderer derives
 * (openpete_native_player_clut), the model's tinted vertex colours and the
 * settings menu's swatches. The body is purple, with hues between 195 and 330
 * degrees, and every other part lies between 0 and 60. A palette holds at most
 * the body and one other part, so the hue tells the two apart, and the palette
 * says which part the other one is (game_layout.player.palette_part). */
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

/* The parts. Each has its own colour; the flame is the breath, not the model. */
enum { OPENPETE_PCOL_BODY, OPENPETE_PCOL_BELLY, OPENPETE_PCOL_WINGS, OPENPETE_PCOL_HORNS, OPENPETE_PCOL_CREST,
       OPENPETE_PCOL_TAIL, OPENPETE_PCOL_FLAME, OPENPETE_PCOL_PARTS,
       OPENPETE_PCOL_NAME = OPENPETE_PCOL_PARTS, OPENPETE_PCOL_MENU_PARTS };   /* the name: menu only, no part of the model */

/** @brief A player's packed colours, 0 for a part's own. */
typedef struct {
    uint32_t part[OPENPETE_PCOL_PARTS];
    uint32_t hidden;   /* openpete_mod_api::player_draw_hidden: no model, but its shadow and flame */
} openpete_player_look_t;

/** @brief The part a palette of the player model holds besides the body. */
typedef struct {
    uint16_t x, y;     /* the palette in VRAM */
    uint8_t  part;
    uint8_t  grey;     /* the part of its faces whose vertex colours are all greys, when it serves two; 0 = the same */
} openpete_palette_part_t;

/** @brief Pack a colour into one word, 0 for the original.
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

/** @brief Apply packed colours to one RGB value in 0..1.
 * @param body The colour for the body's hues.
 * @param other The colour for every other hue.
 * @param rgb The value; a grey stays as it is. */
static inline void openpete_pcol_apply(uint32_t body, uint32_t other, float rgb[3]) {
    if (!body && !other) return;
    const float hi = fmaxf(rgb[0], fmaxf(rgb[1], rgb[2])), lo = fminf(rgb[0], fminf(rgb[1], rgb[2])), d = hi - lo;
    if (d <= 0.0f) return;
    float h = hi == rgb[0] ? (rgb[1] - rgb[2]) / d : hi == rgb[1] ? 2.0f + (rgb[2] - rgb[0]) / d : 4.0f + (rgb[0] - rgb[1]) / d;
    h *= 60.0f;
    if (h < 0.0f) h += 360.0f;
    const uint32_t packed = h < 170.0f || h > 340.0f ? other : body;
    if (!packed) return;
    h = fmodf(h + (float)((packed >> 16) & 0xFFu) * OPENPETE_PCOL_HUE_STEP, 360.0f) / 60.0f;
    const float s = fminf(1.0f, d / hi * (float)((packed >> 8) & 0xFFu) / 100.0f);
    const float v = fminf(1.0f, hi * (float)(packed & 0xFFu) / 100.0f);
    for (int i = 0; i < 3; i++) {
        const float k = fmodf((float)(5 - 2 * i) + h, 6.0f);   /* red 5, green 3, blue 1 */
        rgb[i] = v - v * s * fmaxf(0.0f, fminf(1.0f, fminf(k, 4.0f - k)));
    }
}

/** @brief openpete_pcol_apply on a packed 0x00BBGGRR colour. */
static inline uint32_t openpete_pcol_rgb8(uint32_t body, uint32_t other, uint32_t c) {
    float f[3];
    uint32_t out = 0;
    for (int i = 0; i < 3; i++) f[i] = (float)((c >> (8 * i)) & 0xFFu) / 255.0f;
    openpete_pcol_apply(body, other, f);
    for (int i = 0; i < 3; i++) out |= (uint32_t)(f[i] * 255.0f + 0.5f) << (8 * i);
    return out;
}

/** @brief openpete_pcol_apply on a 15-bit VRAM word, keeping its top bit; an opaque word never becomes the transparent 0. */
static inline uint16_t openpete_pcol_rgb555(uint32_t body, uint32_t other, uint16_t w) {
    if ((!body && !other) || !w) return w;
    float f[3];
    unsigned out = w & 0x8000u;
    for (int i = 0; i < 3; i++) f[i] = (float)((w >> (5 * i)) & 31u) / 31.0f;
    openpete_pcol_apply(body, other, f);
    for (int i = 0; i < 3; i++) out |= (unsigned)(f[i] * 31.0f + 0.5f) << (5 * i);
    return (uint16_t)(out ? out : 0x0421u);
}

/** @brief A plain colour, not a turn of another, as 0xRRGGBB.
 * @param hue Degrees.
 * @param sat Saturation, 0 to 100.
 * @param val Brightness, 0 to 100. */
static inline uint32_t openpete_pcol_plain(int hue, int sat, int val) {
    uint32_t out = 0;
    for (int i = 0; i < 3; i++) {
        const float k = fmodf((float)(5 - 2 * i) + (float)hue / 60.0f, 6.0f), v = (float)val / 100.0f;
        const float c = v - v * (float)sat / 100.0f * fmaxf(0.0f, fminf(1.0f, fminf(k, 4.0f - k)));
        out = out << 8 | (uint32_t)(c * 255.0f + 0.5f);
    }
    return out;
}

/** @brief The colour of what a palette holds besides the body.
 * @param look The player's colours.
 * @param map The game's palettes that hold another part.
 * @param n Its length.
 * @param x The palette's VRAM column.
 * @param y The palette's VRAM row.
 * @param grey Whether the face's vertex colours are all greys.
 * @return The packed colour, 0 for a palette of the body alone. */
static inline uint32_t openpete_pcol_other(const openpete_player_look_t* look, const openpete_palette_part_t* map, int n,
                                           int x, int y, int grey) {
    for (int i = 0; i < n; i++)
        if (map[i].x == x && map[i].y == y) return look->part[grey && map[i].grey ? map[i].grey : map[i].part];
    return 0u;
}

/** @brief Whether a player's colours differ from the original's in any part of the model. */
static inline int openpete_pcol_any(const openpete_player_look_t* look) {
    uint32_t any = 0;
    for (int i = 0; i < OPENPETE_PCOL_FLAME; i++) any |= look->part[i];
    return any != 0;
}

#ifdef __cplusplus
}
#endif
#endif /* OPENPETE_PLAYER_COLOUR_H */
