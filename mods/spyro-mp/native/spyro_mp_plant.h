/* Fracture Hills: the plant that swallows Spyro (0x60, update 0x80072928).
 * It bites in state 8 (+0x49 = 2 once it has someone), holds in 4 and 5 and
 * spits in 10, and in all of them it hides, locks and hurts the local Spyro
 * without looking at who is inside. So it belongs to whoever it bites until it
 * lets go. The others park their copy: a state its native update ignores, with
 * the same animation. */
#define PLANT_TYPE  0x60u
#define PLANT_PARK  0x40u       /* added to the state; the update stops at 14 */

static unsigned s_plant_parked[256];    /* when the copy last heard from its owner */

static int plant_is(int i, uint32_t type) { return s_level == W_FRACTURE && type == PLANT_TYPE && i < s_count && i < 256; }
static int plant_eats(uint8_t state) { return state == 4 || state == 5 || state == 8 || state == 10; }
static int plant_dies(uint8_t state) { return state == 11 || state == 12; }
static int plant_full(uint8_t state, uint8_t sub) { return state == 4 || state == 5 || state == 10 || (state == 8 && sub == 2); }

/* Who sends it: 1 us whatever the distance, 0 not us, -1 the closest, as usual. */
static int plant_ours(int i, uint32_t type) {
    if (!plant_is(i, type)) return -1;
    const uint8_t state = psx_mod_read_byte(s_base + (uint32_t)i * W_MOBY + 0x48);
    if (state >= PLANT_PARK && state < 0x80) return 0;
    return plant_eats(state) || plant_dies(state) ? 1 : -1;
}

/* Whether to keep ours when `src` arrives. */
static int plant_keep(int i, uint32_t type, const uint8_t* src, int keep, int from, int slot) {
    if (!plant_is(i, type)) return keep;
    const uint32_t m = s_base + (uint32_t)i * W_MOBY;
    const uint8_t state = psx_mod_read_byte(m + 0x48), sub = psx_mod_read_byte(m + 0x49), in = src[0x48];
    if (plant_dies(state)) return 1;
    if (plant_dies(in)) return 0;                       /* a kill also frees whoever is inside */
    if (state >= PLANT_PARK) return 0;
    if (plant_full(state, sub)) return 1;
    if (plant_full(in, src[0x49])) return 0;
    if (plant_eats(state)) return !plant_eats(in) || slot < from;
    return plant_eats(in) ? 0 : keep;
}

static uint8_t plant_state(int i, uint32_t type, uint8_t in) {
    if (!plant_is(i, type) || !plant_eats(in)) return in;
    s_plant_parked[i] = s_frame;
    return in | PLANT_PARK;
}

static int s_plant_inside;              /* one of them has our Spyro */

static void plants_tick(const Player* me, const Player* others, int n) {
    if (s_level != W_FRACTURE || !s_base || psx_mod_read_word(W_LEVEL_ADDR) != W_FRACTURE) {
        s_plant_inside = 0;
        return;
    }
    int inside = 0;
    for (int i = 0; i < s_count && i < 256; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY, ai = psx_mod_read_word(m);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (moby_type(m) != PLANT_TYPE || state >= 0x80 || !in_ram(ai)) continue;
        /* Our copy got to the bite on its own, but it is after someone closer. */
        if (state == 8 && psx_mod_read_byte(m + 0x49) != 2 && n &&
            !we_own(me, others, n, rd(m + 12), rd(m + 16), rd(m + 20)) && s_frame - s_plant_parked[i] > 30) {
            psx_mod_write_byte(m + 0x48, 8 | PLANT_PARK);
            s_plant_parked[i] = s_frame;
        } else if (state >= PLANT_PARK && (!n || s_frame - s_plant_parked[i] > 45)) {
            psx_mod_write_byte(m + 0x48, 9);            /* its owner is gone: back to its place */
            psx_mod_write_byte(m + 0x49, 0);
            shady_anim(m, 9);
        }
        inside |= plant_full(psx_mod_read_byte(m + 0x48), psx_mod_read_byte(m + 0x49));
        /* The plants of a group take turns, and each client keeps its own turn. An
         * update from the network can take a plant out of its attack without passing it. */
        const uint32_t turn = psx_mod_read_word(ai + 4);
        const uint8_t now = psx_mod_read_byte(m + 0x48);
        if (in_ram(turn) && psx_mod_read_word(turn) == m && now != 6 && now != 7 && !plant_eats(now)) psx_mod_write_word(turn, 0);
    }
    /* Only the spit shows Spyro again (+0x260), and a killed plant never gets to it. */
    if (s_plant_inside && !inside) psx_mod_write_word(W_SPYRO_ADDR + 0x260, 0);
    s_plant_inside = inside;
}
