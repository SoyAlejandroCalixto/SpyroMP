/* Spyro 2 multiplayer - game side (phase 1: see the other Spyros).
 *
 * Every frame (VBlank) our Spyro's state block is published to the network
 * layer (spyro_mp_net.cpp) and the other players in our level are collected.
 *
 * Drawing: the game draws Spyro with DrawSpyro(), a function without
 * arguments that reads Spyro's state block. The game itself already calls it
 * twice in its object-drawing pass, changing the block in between. We patch
 * the normal call (SPYRO_MP_DRAW_SITE) to a small MIPS stub in unused kernel
 * RAM that draws our Spyro and then, for each remote player, swaps that
 * player's state block in (guest function SWAP_IN), calls DrawSpyro again and
 * swaps ours back (SWAP_OUT). The game's own renderer does the work.
 *
 * Debug server: {"cmd":"mod_cmd","name":"mp","args":"status"}
 *               args "fake <dx>"  adds a ghost of our own Spyro dx units away
 *               args "fake 0"     removes it
 */
#include "mod_plugins.h"
#include "cpu_state.h"
#include "spyro_mp_net.h"

#include <stdio.h>
#include <string.h>

/* ---- Spyro 2 NTSC-U (SCUS-94425) addresses ------------------------------ */
#define SPYRO_MP_BLOCK_ADDR  0x80069FF0u  /* Spyro state: x,y,z (s32) at +0,+4,+8, anim +0x10.. */
#define SPYRO_MP_STATE_ADDR  0x800681C8u  /* game state, 0 = gameplay */
#define SPYRO_MP_LEVEL_ADDR  0x80066F90u  /* current level id */
#define SPYRO_MP_DRAW_SPYRO  0x80041DBCu  /* DrawSpyro(void) */
#define SPYRO_MP_DRAW_SITE   0x8004C620u  /* jal DrawSpyro in the object pass */
#define SPYRO_MP_DRAW_WORD   0x0C01076Fu  /* jal 0x80041DBC */
#define SPYRO_MP_STUB_ADDR   0x8000FE00u  /* unused kernel RAM (0x8000E418..0x80010000 stays zero) */

/* Mod guest functions (physical 0x0F000000.., called through KSEG0). */
#define SPYRO_MP_GF_SWAP_IN  0x8F000000u
#define SPYRO_MP_GF_SWAP_OUT 0x8F000010u

#define JAL(a) (0x0C000000u | (((a) & 0x0FFFFFFFu) >> 2))

static const uint32_t k_stub[] = {
    0x27BDFFE8u,                 /* 00 addiu sp,sp,-24        */
    0xAFBF0010u,                 /* 04 sw    ra,16(sp)        */
    0xAFB00014u,                 /* 08 sw    s0,20(sp)        */
    JAL(SPYRO_MP_DRAW_SPYRO),    /* 0c jal   DrawSpyro        (ours) */
    0x00000000u,                 /* 10 nop                    */
    0x00008021u,                 /* 14 addu  s0,zero,zero     */
    JAL(SPYRO_MP_GF_SWAP_IN),    /* 18 jal   SWAP_IN          */
    0x02002021u,                 /* 1c  addu a0,s0,zero       */
    0x10400009u,                 /* 20 beq   v0,zero,48       (no more players) */
    0x00000000u,                 /* 24 nop                    */
    JAL(SPYRO_MP_DRAW_SPYRO),    /* 28 jal   DrawSpyro        (remote) */
    0x00000000u,                 /* 2c nop                    */
    JAL(SPYRO_MP_GF_SWAP_OUT),   /* 30 jal   SWAP_OUT         */
    0x00000000u,                 /* 34 nop                    */
    0x26100001u,                 /* 38 addiu s0,s0,1          */
    0x2A010000u | SPYRO_MP_MAX_PLAYERS, /* 3c slti at,s0,24   */
    0x1420FFF5u,                 /* 40 bne   at,zero,18       */
    0x00000000u,                 /* 44 nop                    */
    0x8FBF0010u,                 /* 48 lw    ra,16(sp)        */
    0x8FB00014u,                 /* 4c lw    s0,20(sp)        */
    0x03E00008u,                 /* 50 jr    ra               */
    0x27BD0018u,                 /* 54  addiu sp,sp,24        */
};

typedef struct { uint8_t block[SPYRO_MP_BLOCK]; } Ghost;

static Ghost s_draw[SPYRO_MP_MAX_PLAYERS];
static int s_draw_count;
static uint8_t s_saved[SPYRO_MP_BLOCK];
static int s_swapped;
static int s_fake_dx;
static uint32_t s_frames, s_draws;

static void read_block(uint8_t* out) {
    for (uint32_t i = 0; i < SPYRO_MP_BLOCK; i += 4) {
        uint32_t w = psx_mod_read_word(SPYRO_MP_BLOCK_ADDR + i);
        memcpy(out + i, &w, 4);
    }
}

static void write_block(const uint8_t* in) {
    for (uint32_t i = 0; i < SPYRO_MP_BLOCK; i += 4) {
        uint32_t w;
        memcpy(&w, in + i, 4);
        psx_mod_write_word(SPYRO_MP_BLOCK_ADDR + i, w);
    }
}

static void install_code(void) {
    for (uint32_t i = 0; i < sizeof(k_stub) / 4; ++i)
        if (psx_mod_read_word(SPYRO_MP_STUB_ADDR + 4 * i) != k_stub[i])
            psx_mod_write_code_word(SPYRO_MP_STUB_ADDR + 4 * i, k_stub[i]);
    const uint32_t site = psx_mod_read_word(SPYRO_MP_DRAW_SITE);
    if (site == SPYRO_MP_DRAW_WORD)
        psx_mod_write_code_word(SPYRO_MP_DRAW_SITE, JAL(SPYRO_MP_STUB_ADDR));
}

static void gf_swap_in(CPUState* cpu, uint32_t address) {
    (void)address;
    const uint32_t i = cpu->gpr[4];
    if (s_swapped || i >= (uint32_t)s_draw_count) { cpu->gpr[2] = 0; return; }
    read_block(s_saved);
    write_block(s_draw[i].block);
    s_swapped = 1;
    s_draws++;
    cpu->gpr[2] = 1;
}

static void gf_swap_out(CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    if (!s_swapped) return;
    write_block(s_saved);
    s_swapped = 0;
}

static int32_t rd32(const uint8_t* b, int off) { int32_t v; memcpy(&v, b + off, 4); return v; }
static void wr32(uint8_t* b, int off, int32_t v) { memcpy(b + off, &v, 4); }

static void mp_vblank(void) {
    s_frames++;
    install_code();   /* cheap when already in place; also covers save-state loads */
    const uint32_t state = psx_mod_read_word(SPYRO_MP_STATE_ADDR);
    const uint32_t level = psx_mod_read_word(SPYRO_MP_LEVEL_ADDR);

    SpyroMpSnapshot me;
    memset(&me, 0, sizeof(me));
    me.level = (uint16_t)level;
    me.game_state = (uint16_t)state;
    read_block(me.block);
    spyro_mp_net_publish(&me);

    s_draw_count = 0;
    if (state != 0 || level == 0) return;

    static SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    const double now = spyro_mp_net_now();
    for (int i = 0; i < n && s_draw_count < SPYRO_MP_MAX_PLAYERS; ++i) {
        const SpyroMpPeer* p = &peers[i];
        if (p->cur.level != level || p->cur.game_state != 0) continue;
        Ghost* g = &s_draw[s_draw_count++];
        memcpy(g->block, p->cur.block, SPYRO_MP_BLOCK);
        /* Smooth the position between the last two snapshots. */
        double span = p->cur_time - p->prev_time;
        if (span < 1.0 / 120.0) span = 1.0 / 120.0;
        double a = (now - p->cur_time) / span;
        a = a < 0 ? 0 : (a > 1 ? 1 : a);
        for (int k = 0; k < 3; ++k) {
            const int32_t p0 = rd32(p->prev.block, 4 * k), p1 = rd32(p->cur.block, 4 * k);
            wr32(g->block, 4 * k, (int32_t)(p0 + (p1 - p0) * a));
        }
    }
    if (s_fake_dx && s_draw_count < SPYRO_MP_MAX_PLAYERS) {
        Ghost* g = &s_draw[s_draw_count++];
        memcpy(g->block, me.block, SPYRO_MP_BLOCK);
        wr32(g->block, 0, rd32(me.block, 0) + s_fake_dx);
    }
}

void spyro_title_activate(void);  /* spyro_title.c */

static void mp_activate(void) {
    spyro_mp_net_start();
    install_code();
    spyro_title_activate();
}

static void mp_restored(void) {
    s_swapped = 0;
    install_code();
}

static int mp_command(const char* args, char* reply, int cap) {
    int v;
    if (args && sscanf(args, "fake %d", &v) == 1) s_fake_dx = v;
    char st[128];
    spyro_mp_net_status(st, sizeof(st));
    snprintf(reply, (size_t)cap, "%s | drawing %d ghosts, %u remote draws in %u frames, site=%08x fake=%d",
             st, s_draw_count, s_draws, s_frames, psx_mod_read_word(SPYRO_MP_DRAW_SITE), s_fake_dx);
    s_draws = 0;
    s_frames = 0;
    return 0;
}

PSX_MOD_CONSTRUCTOR(spyro_register_multiplayer) {
    (void)psx_mod_register_activation_plugin("spyro.multiplayer", mp_activate);
    (void)psx_mod_register_vblank_plugin("spyro.multiplayer", mp_vblank);
    (void)psx_mod_register_savestate_plugin("spyro.multiplayer", mp_restored);
    (void)psx_mod_register_guest_function_plugin("spyro.multiplayer", SPYRO_MP_GF_SWAP_IN, gf_swap_in);
    (void)psx_mod_register_guest_function_plugin("spyro.multiplayer", SPYRO_MP_GF_SWAP_OUT, gf_swap_out);
    (void)psx_mod_register_command("mp", mp_command);
}
