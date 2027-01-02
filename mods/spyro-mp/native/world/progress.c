/* Spyro 2 multiplayer - what the save keeps: orbs, talismans, payments, gems by level.
 *
 * In any level, as long as we are in gameplay, each player sends what it has every
 * W_PROGRESS frames and receivers merge it in, so the host's save gets what a joiner
 * earns elsewhere (addresses from cheat code lists, see RAM_MAP.md):
 *   u8 'P', u8 speedway victories, u16 0, 32 x u32 gems of level n (0x8006AC04 + 4n),
 *   32 bytes orbs of level n (bit flags, 0x80069FD0 + n),
 *   32 bytes talisman of level n (0x8006B264 + n),
 *   37 x u16 Moneybags paid flags (see merge_payments)
 * Gems per level take the larger value and the total (0x800670CC) goes up by
 * the same amount, except for the level we are in (n = [0x80066F54]: its
 * gems are merged by collected moby, including the durable 'B' summary);
 * orb flags are OR'ed and the orb total (0x8006702C) goes up
 * by the new bits; talismans are OR'ed. */
#include "level.h"

/* Moneybags. The game keeps what can be bought in a table at 0x80064670:
 * W_PAYMENTS entries of { s16 price, s16 paid } (1 = paid; the swim, climb
 * and headbash abilities are entries 4, 5 and 6). Paying takes the price off
 * the gem total (dialogue opcode at 0x8003A6C4). The flags go out with the
 * progress message; a receiver that had not paid sets the flag and pays the
 * price too. What the payment opens is built at level load from the flag
 * (Glimmer's Moneybags code, 0x8007DED0: under 10 ticks into the level a
 * set flag puts the bridge out and despawns him), so a level we are not in
 * needs nothing more. For the level we are in, kPayLive says what the
 * payer's game does on the spot: Glimmer's bridge is terrain animation 1,
 * started by 0x8002365C(1, 0xFC, 0) (0x8007E0A8). */

/* Guidebook and level gems. The guidebook lists a level by name (and lets
 * it be opened) only when its byte in W_VISITED is set (0x8004F6F4), and
 * its percentage (0x8003CCB4) comes from the level's gems, orbs and
 * talisman. Which gems of a level were taken is kept in W_GEM_BITS (bit
 * per moby index, set by AddGem); the level load (0x8001D340) counts the
 * level's gems again from those bits and moves the total by the
 * difference, so merging only the counts was undone the moment the other
 * player entered the level (one player 161 gems there, the other 251). So
 * both go out every W_BITS_EVERY frames and are OR'ed in:
 *   u8 'B', u8 0, u16 0, W_LEVELS bytes visited, W_LEVELS x 32 bytes gem bits
 * In the active level, apply only missing bits with a local gem mapping.
 * The same bit is checked by the live messages before adding value. */

#define W_GLIMMER_LEVEL_INDEX 1
#define W_TALISMAN_LEVEL 0x800648F4u  /* + n: nonzero = level n has a talisman */
#define W_TOTAL_TALISMANS 0x80067108u  /* word; Elora opens Gulp's door at exactly 14 */
#define W_PAY_FREE    2
#define W_TERRAIN_ANIM 0x8002365Cu  /* (id, and-mask, or-bits) on the flags of terrain animation id */

static const struct { uint16_t level; uint8_t entry, anim; } kPayLive[] = {
    { 11, 3, 1 },   /* Glimmer: the bridge (100 gems) */
};
static int s_pay_live[W_PAYMENTS];   /* entry paid by another player, effect still to run */

unsigned g_pay_merged;
unsigned g_prog_sent, g_prog_recv, g_prog_merged;
unsigned g_bits_sent, g_bits_recv, g_bits_merged;

/* Entries without a price that only remember what was done: Ripto beaten, and
 * the tokens, the gate and the theatre door of Dragon Shores. */
static int pay_progress(int k) { return k == 15 || (k >= 19 && k <= 28) || k == 34 || k == 35; }

static void merge_payments(const uint8_t* theirs) {
    for (int k = 0; k < W_PAYMENTS; ++k) {
        uint16_t paid; memcpy(&paid, theirs + 2 * k, 2);
        const uint32_t e = W_PAY_TABLE + 4u * (uint32_t)k;
        const int16_t price = (int16_t)rd16(e);
        if (pay_progress(k) && paid == 1 && !price && !rd16(e + 2)) { wr16(e + 2, 1); ++g_pay_merged; }
        /* 2 is an ability nobody paid for: the host's cheat grants those. */
        if (!paid || paid == W_PAY_FREE || rd16(e + 2) || price <= 0) continue;
        /* The durable gem summary can arrive after this progress packet.
         * Retry with the next progress packet once its price can be debited. */
        const uint32_t total = psx_mod_read_word(W_TOTAL_GEMS);
        if (total < (uint32_t)price) continue;
        wr16(e + 2, paid);
        psx_mod_write_word(W_TOTAL_GEMS, total - (uint32_t)price);
        s_pay_live[k] = 1;
        ++g_pay_merged;
    }
}

/* The abilities cheat. The game's own button code (0x80054540) also marks
 * swim, climb and headbash with 2: usable, and left out when a load takes
 * what was paid off the gem total (0x80076C68). */
void unlock_abilities(int on) {
    if (!on || psx_mod_read_word(W_STATE_ADDR) || psx_mod_read_word(W_DEMO_ADDR)) return;
    for (uint32_t k = 4; k <= 6; ++k) {
        const uint32_t paid = W_PAY_TABLE + 4u * k + 2u;
        if (!rd16(paid)) wr16(paid, W_PAY_FREE);
    }
}

void run_pay_live(CPUState* cpu) {
    for (int k = 0; k < W_PAYMENTS; ++k) {
        if (!s_pay_live[k]) continue;
        s_pay_live[k] = 0;
        for (size_t i = 0; i < sizeof(kPayLive) / sizeof(kPayLive[0]); ++i) {
            if (kPayLive[i].entry != k || kPayLive[i].level != g_level || !cpu) continue;
            const uint32_t a0 = cpu->a0, a1 = cpu->a1, a2 = cpu->a2, v0 = cpu->v0;
            cpu->a0 = kPayLive[i].anim;
            cpu->a1 = 0xFC;
            cpu->a2 = 0;
            g_mp_api->call(cpu, W_TERRAIN_ANIM);
            cpu->a0 = a0; cpu->a1 = a1; cpu->a2 = a2; cpu->v0 = v0;
        }
    }
}

void send_progress(void) {
    uint8_t msg[W_PROGRESS_LEN] = {'P', (uint8_t)speedway_victories()};
    for (int n = 0; n < W_LEVELS; ++n) {
        const uint32_t g = psx_mod_read_word(W_LEVEL_GEMS + 4u * (uint32_t)n);
        memcpy(msg + 4 + 4 * n, &g, 4);
        msg[4 + 4 * W_LEVELS + n] = psx_mod_read_byte(W_LEVEL_ORBS + (uint32_t)n);
        msg[4 + 5 * W_LEVELS + n] = psx_mod_read_byte(W_TALISMANS + (uint32_t)n);
    }
    for (int k = 0; k < W_PAYMENTS; ++k) {
        const uint16_t paid = rd16(W_PAY_TABLE + 4u * (uint32_t)k + 2);
        memcpy(msg + 4 + 6 * W_LEVELS + 2 * k, &paid, 2);
    }
    if (spyro_mp_net_send_msg(msg, sizeof(msg))) ++g_prog_sent;
}

/* Glimmer stores the tutorial's seen flag in the same table as gems.
 * Keep it local even when a peer visits Glimmer before we enter it. */
static uint32_t shared_collectible_bits(int level_index, int word, uint32_t bits) {
    if (level_index == W_GLIMMER_LEVEL_INDEX && word == W_GLIMMER_TUTORIAL_ZOE / 32)
        bits &= ~(1u << (W_GLIMMER_TUTORIAL_ZOE % 32));
    return bits;
}

void send_bits(void) {
    static uint8_t msg[W_BITS_LEN];
    memset(msg, 0, sizeof(msg));
    msg[0] = 'B';
    for (int n = 0; n < W_LEVELS; ++n) msg[4 + n] = psx_mod_read_byte(W_VISITED + (uint32_t)n);
    for (int k = 0; k < 8 * W_LEVELS; ++k) {
        const uint32_t w = shared_collectible_bits(k / 8, k % 8,
            psx_mod_read_word(W_GEM_BITS + 4u * (uint32_t)k));
        memcpy(msg + 4 + W_LEVELS + 4 * k, &w, 4);
    }
    if (spyro_mp_net_send_msg(msg, sizeof(msg))) ++g_bits_sent;
}

int collect_saved_gem(int key) {
    if (g_gem_colour[key] == W_NO_COLOUR || !count_gem(g_gem_colour[key], key, 0)) return 0;
    if (g_setup_type[key] == 1) g_gem_done[key] = 1;
    remove_gem_source(key);
    return 1;
}

void merge_bits(const uint8_t* msg) {
    ++g_bits_recv;
    const uint32_t here = psx_mod_read_word(W_LEVEL_INDEX);
    for (int n = 0; n < W_LEVELS; ++n) {
        if (msg[4 + n] && !psx_mod_read_byte(W_VISITED + (uint32_t)n)) {
            psx_mod_write_byte(W_VISITED + (uint32_t)n, msg[4 + n]);
            ++g_bits_merged;
        }
        for (int j = 0; j < W_GEM_BYTES / 4; ++j) {
            const uint32_t a = W_GEM_BITS + W_GEM_BYTES * (uint32_t)n + 4u * (uint32_t)j;
            uint32_t theirs;
            memcpy(&theirs, msg + 4 + W_LEVELS + W_GEM_BYTES * n + 4 * j, 4);
            theirs = shared_collectible_bits(n, j, theirs);
            const uint32_t mine = psx_mod_read_word(a);
            const uint32_t missing = theirs & ~mine;
            if (!missing) continue;
            if ((uint32_t)n != here) {
                psx_mod_write_word(a, mine | theirs);
                ++g_bits_merged;
                continue;
            }
            for (int bit = 0; bit < 32; ++bit) {
                const int key = j * 32 + bit;
                if ((missing & (1u << bit)) && collect_saved_gem(key)) ++g_bits_merged;
            }
        }
    }
}

int merge_orbs(unsigned n, uint8_t flags) {
    const uint8_t have = psx_mod_read_byte(W_LEVEL_ORBS + n);
    const uint8_t missing = flags & ~have;
    if (!missing) return 0;
    psx_mod_write_byte(W_LEVEL_ORBS + n, have | missing);
    psx_mod_write_byte(W_TOTAL_ORBS, (uint8_t)(psx_mod_read_byte(W_TOTAL_ORBS) + popcount8(missing)));
    if (g_here->orbs_arrived) g_here->orbs_arrived(n, missing);
    /* The challenge giver keeps its own "first win pending" word. Clear it
     * with the shared orb, or a repeat plays the award scene again. */
    static const uint8_t courses[] = {7, 14, 19, 24};
    for (unsigned i = 0; i < 4; ++i)
        if (n == courses[i] && (missing & 1)) psx_mod_write_word(0x80061970u + i * 0x58, 0);
    return 1;
}

/* The game keeps the total apart from the flags and only recounts it when a
 * save loads. Count the same way: beating Crush also sets a flag, but his
 * level has no talisman. */
void sync_talisman_total(void) {
    uint32_t total = 0;
    for (uint32_t n = 0; n < W_LEVELS; ++n)
        if (psx_mod_read_byte(W_TALISMAN_LEVEL + n)) total += psx_mod_read_byte(W_TALISMANS + n) != 0;
    if (psx_mod_read_word(W_TOTAL_TALISMANS) != total) psx_mod_write_word(W_TOTAL_TALISMANS, total);
}

void merge_progress(const uint8_t* msg) {
    ++g_prog_recv;
    /* the level we are in: by its index (level ids skip numbers, so
     * id - 10 is right for the first world only) */
    const uint32_t here = psx_mod_read_word(W_LEVEL_INDEX);
    for (int n = 0; n < W_LEVELS; ++n) {
        uint32_t theirs; memcpy(&theirs, msg + 4 + 4 * n, 4);
        const uint32_t a = W_LEVEL_GEMS + 4u * (uint32_t)n;
        const uint32_t mine = psx_mod_read_word(a);
        if ((uint32_t)n != here && theirs > mine && theirs <= 1000) {   /* not our level (see above); 400 gems at most */
            psx_mod_write_word(a, theirs);
            psx_mod_write_word(W_TOTAL_GEMS, psx_mod_read_word(W_TOTAL_GEMS) + (theirs - mine));
            ++g_prog_merged;
        }
        if (merge_orbs(n, msg[4 + 4 * W_LEVELS + n])) ++g_prog_merged;
        const uint8_t tal = msg[4 + 5 * W_LEVELS + n];
        if (tal && !psx_mod_read_byte(W_TALISMANS + (uint32_t)n)) {
            psx_mod_write_byte(W_TALISMANS + (uint32_t)n, tal);
            ++g_prog_merged;
        }
    }
    sync_talisman_total();
    merge_payments(msg + 4 + 6 * W_LEVELS);
}

void progress_reset(void) { memset(s_pay_live, 0, sizeof s_pay_live); }
