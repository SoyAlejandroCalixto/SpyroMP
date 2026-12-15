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
 * draws its shadow (the game's shadow function, which reads a second block,
 * SPYRO_MP_SHADOW_ADDR, also swapped) and swaps ours back (SWAP_OUT). The
 * game's own renderer does the work. MARK, between the two draws, notes
 * where the ghost landed on screen for its name tag.
 *
 * Sparx: the game draws mobys in two steps: a hand-written pass (0x80043858)
 * walks the moby array from [0x80066F14], 0x58 bytes each (skipping mobys
 * whose byte +0x48 is negative, stopping at 0xFF) and lists the visible ones,
 * then 0x80044504 draws that list. After the ghosts, SPARX_IN builds an array
 * of the remote Sparx mobys (copied from their snapshots) plus an end marker
 * in unused kernel RAM (SPYRO_MP_SPARX_ARRAY) and points 0x80066F14 at it;
 * the stub runs both steps, which then draw only those; SPARX_OUT puts the
 * pointer back. Sparx's colour (health) is in its moby: its AI writes
 * +0x54 = colour table [0x80061ADC + 4 * health], so the copy carries it.
 *
 * Flame breath: DrawFlame (0x80048F04) only reads the flame state at
 * SPYRO_MP_FLAME_ADDR (origin, 8 part frames, rotation); SWAP_IN swaps the
 * remote one in with the Spyro block and the stub calls DrawFlame for each
 * ghost. It draws nothing while no flame part is lit, and it does no damage
 * (that is Spyro's flame code, 0x8002F1xx).
 *
 * Debug server: {"cmd":"mod_cmd","name":"mp","args":"status"}
 *               args "fake <dx>"  adds a ghost of our own Spyro dx units away
 *               args "fake 0"     removes it
 */
#include "mod_plugins.h"
#include "cpu_state.h"
#include "spyro_mp_net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Spyro 2 NTSC-U (SCUS-94425) addresses ------------------------------ */
#define SPYRO_MP_BLOCK_ADDR  0x80069FF0u  /* Spyro state: x,y,z (s32) at +0,+4,+8, anim +0x10.. */
#define SPYRO_MP_STATE_ADDR  0x800681C8u  /* game state, 0 = gameplay */
#define SPYRO_MP_LEVEL_ADDR  0x80066F90u  /* current level id */
#define SPYRO_MP_DRAW_SPYRO  0x80041DBCu  /* DrawSpyro(void) */
#define SPYRO_MP_DRAW_SITE   0x8004C620u  /* jal DrawSpyro in the object pass */
#define SPYRO_MP_DRAW_WORD   0x0C01076Fu  /* jal 0x80041DBC */
#define SPYRO_MP_DRAW_SHADOW 0x800495E8u  /* DrawSpyroShadow(void), called right after that site */
#define SPYRO_MP_SHADOW_ADDR 0x800698D0u  /* shadow state: ground point x,y,z at +4,+8,+0xC */
#define SPYRO_MP_STUB_ADDR   0x8000FE00u  /* unused kernel RAM (0x8000E418..0x80010000 stays zero) */
#define SPYRO_MP_SPARX_ARRAY 0x8000F000u  /* (MAX + 1) * 0x58 bytes, same unused RAM */
#define SPYRO_MP_MOBYS_PTR   0x80066F14u  /* the level's moby array */
#define SPYRO_MP_SPARX_PTR   0x80067028u  /* our Sparx moby (type 0x78) */
#define SPYRO_MP_LIST_MOBYS  0x80043858u  /* moby pass: lists the visible mobys */
#define SPYRO_MP_DRAW_MOBYS  0x80044504u  /* draws the listed mobys */
#define SPYRO_MP_DRAW_FLAME  0x80048F04u  /* draws the flame breath */
#define SPYRO_MP_FLAME_ADDR  0x8006AA1Cu  /* flame state; +0x30..+0xAF unused by DrawFlame */

/* Mod guest functions (physical 0x0F000000.., called through KSEG0). */
#define SPYRO_MP_GF_SWAP_IN  0x8F000000u
#define SPYRO_MP_GF_SWAP_OUT 0x8F000010u
#define SPYRO_MP_GF_MARK     0x8F000020u
#define SPYRO_MP_GF_SPARX_IN  0x8F000030u
#define SPYRO_MP_GF_SPARX_OUT 0x8F000040u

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
    0x1040000Fu,                 /* 20 beq   v0,zero,60       (no more players) */
    0x00000000u,                 /* 24 nop                    */
    JAL(SPYRO_MP_DRAW_SPYRO),    /* 28 jal   DrawSpyro        (remote) */
    0x00000000u,                 /* 2c nop                    */
    JAL(SPYRO_MP_GF_MARK),       /* 30 jal   MARK             (notes where it was drawn) */
    0x00000000u,                 /* 34 nop                    */
    JAL(SPYRO_MP_DRAW_SHADOW),   /* 38 jal   DrawShadow       (remote) */
    0x00000000u,                 /* 3c nop                    */
    JAL(SPYRO_MP_DRAW_FLAME),    /* 40 jal   DrawFlame        (remote) */
    0x00000000u,                 /* 44 nop                    */
    JAL(SPYRO_MP_GF_SWAP_OUT),   /* 48 jal   SWAP_OUT         */
    0x00000000u,                 /* 4c nop                    */
    0x26100001u,                 /* 50 addiu s0,s0,1          */
    0x2A010000u | SPYRO_MP_MAX_PLAYERS, /* 54 slti at,s0,MAX  */
    0x1420FFEFu,                 /* 58 bne   at,zero,18       */
    0x00000000u,                 /* 5c nop                    */
    JAL(SPYRO_MP_GF_SPARX_IN),   /* 60 jal   SPARX_IN         */
    0x00000000u,                 /* 64 nop                    */
    0x10400007u,                 /* 68 beq   v0,zero,88       (no Sparx to draw) */
    0x00000000u,                 /* 6c nop                    */
    JAL(SPYRO_MP_LIST_MOBYS),    /* 70 jal   ListMobys        (remote Sparx only) */
    0x00000000u,                 /* 74 nop                    */
    JAL(SPYRO_MP_DRAW_MOBYS),    /* 78 jal   DrawMobys        */
    0x00000000u,                 /* 7c nop                    */
    JAL(SPYRO_MP_GF_SPARX_OUT),  /* 80 jal   SPARX_OUT        */
    0x00000000u,                 /* 84 nop                    */
    0x8FBF0010u,                 /* 88 lw    ra,16(sp)        */
    0x8FB00014u,                 /* 8c lw    s0,20(sp)        */
    0x03E00008u,                 /* 90 jr    ra               */
    0x27BD0018u,                 /* 94  addiu sp,sp,24        */
};

typedef struct { uint8_t block[SPYRO_MP_BLOCK], shadow[SPYRO_MP_SHADOW], sparx[SPYRO_MP_SPARX], flame[SPYRO_MP_FLAME]; int has_sparx; char name[SPYRO_MP_NAME_LEN]; } Ghost;

/* Where each ghost was drawn, for name tags (spyro_pixel_ui.cpp). Right after
 * DrawSpyro the GTE still holds Spyro's model transform: its translation
 * (TRX, TRY, TRZ) is Spyro's origin in camera space, so the screen point is
 * OFX + H*TRX/TRZ, OFY + H*TRY/TRZ (PS1 pixels). Written on the emulation
 * thread, read on the GL thread; a torn read only misplaces one frame. */
typedef struct { float x, y, depth; char name[SPYRO_MP_NAME_LEN]; } GhostTag;
static GhostTag s_tags[2][SPYRO_MP_MAX_PLAYERS];
static int s_tag_count[2];
static volatile int s_tag_front;   /* the complete set the overlay reads */
static int s_tag_back_count;

static Ghost s_draw[SPYRO_MP_MAX_PLAYERS];
static int s_draw_count;
static uint8_t s_saved[SPYRO_MP_BLOCK], s_saved_shadow[SPYRO_MP_SHADOW], s_saved_flame[SPYRO_MP_FLAME];
static int s_swapped;
static int s_fake_dx;
static int s_draws_this_frame;   /* ghosts drawn so far in this draw pass */

static uint32_t s_frames, s_draws;

static void read_ram(uint32_t addr, uint8_t* out, uint32_t n) {
    for (uint32_t i = 0; i < n; i += 4) {
        uint32_t w = psx_mod_read_word(addr + i);
        memcpy(out + i, &w, 4);
    }
}

static void write_ram(uint32_t addr, const uint8_t* in, uint32_t n) {
    for (uint32_t i = 0; i < n; i += 4) {
        uint32_t w;
        memcpy(&w, in + i, 4);
        psx_mod_write_word(addr + i, w);
    }
}

/* The flame state's two parts DrawFlame reads (see SPYRO_MP_FLAME). */
static void read_flame(uint8_t* out) {
    read_ram(SPYRO_MP_FLAME_ADDR, out, 0x30);
    read_ram(SPYRO_MP_FLAME_ADDR + 0xB0, out + 0x30, 0x14);
}

static void write_flame(const uint8_t* in) {
    write_ram(SPYRO_MP_FLAME_ADDR, in, 0x30);
    write_ram(SPYRO_MP_FLAME_ADDR + 0xB0, in + 0x30, 0x14);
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
    if (i == 0) {   /* a new draw pass: publish the last one's tags */
        const int back = !s_tag_front;
        s_tag_count[back] = s_tag_back_count;
        s_tag_front = back;
        s_tag_back_count = 0;
        s_draws_this_frame = 0;
    }
    if (s_swapped || i >= (uint32_t)s_draw_count) { cpu->gpr[2] = 0; return; }
    read_ram(SPYRO_MP_BLOCK_ADDR, s_saved, SPYRO_MP_BLOCK);
    read_ram(SPYRO_MP_SHADOW_ADDR, s_saved_shadow, SPYRO_MP_SHADOW);
    write_ram(SPYRO_MP_BLOCK_ADDR, s_draw[i].block, SPYRO_MP_BLOCK);
    write_ram(SPYRO_MP_SHADOW_ADDR, s_draw[i].shadow, SPYRO_MP_SHADOW);
    read_flame(s_saved_flame);
    write_flame(s_draw[i].flame);
    s_swapped = 1;
    s_draws++;
    cpu->gpr[2] = 1;
}

static void gf_mark(CPUState* cpu, uint32_t address) {
    (void)address;
    if (!s_swapped) return;
    const int32_t trz = (int32_t)cpu->gte_ctrl[7];
    const int back = !s_tag_front;
    if (trz > 0 && s_tag_back_count < SPYRO_MP_MAX_PLAYERS) {
        GhostTag* t = &s_tags[back][s_tag_back_count++];
        const float h = (float)(uint16_t)cpu->gte_ctrl[26];
        t->x = (float)(int32_t)cpu->gte_ctrl[24] / 65536.0f + h * (float)(int32_t)cpu->gte_ctrl[5] / (float)trz;
        t->y = (float)(int32_t)cpu->gte_ctrl[25] / 65536.0f + h * (float)(int32_t)cpu->gte_ctrl[6] / (float)trz;
        t->depth = (float)trz;
        memcpy(t->name, s_draw[s_draws_this_frame].name, SPYRO_MP_NAME_LEN);
    }
    ++s_draws_this_frame;
}

static void gf_swap_out(CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    if (!s_swapped) return;
    write_ram(SPYRO_MP_BLOCK_ADDR, s_saved, SPYRO_MP_BLOCK);
    write_ram(SPYRO_MP_SHADOW_ADDR, s_saved_shadow, SPYRO_MP_SHADOW);
    write_flame(s_saved_flame);
    s_swapped = 0;
}

static uint32_t s_saved_mobys;   /* 0x80066F14 while SPARX_IN has it */
static uint32_t s_sparx_draws;

static void gf_sparx_in(CPUState* cpu, uint32_t address) {
    (void)address;
    cpu->gpr[2] = 0;
    if (s_saved_mobys) return;
    uint32_t at = SPYRO_MP_SPARX_ARRAY;
    for (int i = 0; i < s_draw_count; ++i) {
        if (!s_draw[i].has_sparx) continue;
        write_ram(at, s_draw[i].sparx, SPYRO_MP_SPARX);
        at += SPYRO_MP_SPARX;
    }
    if (at == SPYRO_MP_SPARX_ARRAY) return;
    static const uint8_t end[SPYRO_MP_SPARX] = { [0x48] = 0xFF };
    write_ram(at, end, SPYRO_MP_SPARX);
    s_saved_mobys = psx_mod_read_word(SPYRO_MP_MOBYS_PTR);
    psx_mod_write_word(SPYRO_MP_MOBYS_PTR, SPYRO_MP_SPARX_ARRAY);
    s_sparx_draws++;
    cpu->gpr[2] = 1;
}

static void gf_sparx_out(CPUState* cpu, uint32_t address) {
    (void)cpu; (void)address;
    if (!s_saved_mobys) return;
    psx_mod_write_word(SPYRO_MP_MOBYS_PTR, s_saved_mobys);
    s_saved_mobys = 0;
}

static int32_t rd32(const uint8_t* b, int off) { int32_t v; memcpy(&v, b + off, 4); return v; }
static void wr32(uint8_t* b, int off, int32_t v) { memcpy(b + off, &v, 4); }

static void mp_vblank(void) {
    s_frames++;
    spyro_mp_net_card_tick();
    install_code();   /* cheap when already in place; also covers save-state loads */
    const uint32_t state = psx_mod_read_word(SPYRO_MP_STATE_ADDR);
    const uint32_t level = psx_mod_read_word(SPYRO_MP_LEVEL_ADDR);

    SpyroMpSnapshot me;
    memset(&me, 0, sizeof(me));
    me.level = (uint16_t)level;
    me.game_state = (uint16_t)state;
    read_ram(SPYRO_MP_BLOCK_ADDR, me.block, SPYRO_MP_BLOCK);
    read_ram(SPYRO_MP_SHADOW_ADDR, me.shadow, SPYRO_MP_SHADOW);
    read_flame(me.flame);
    const uint32_t sparx = psx_mod_read_word(SPYRO_MP_SPARX_PTR);
    if (state == 0 && sparx >= 0x80000000u && sparx < 0x80200000u && (psx_mod_read_word(sparx + 0x34) >> 16) == 0x78
        && (int8_t)psx_mod_read_byte(sparx + 0x48) >= 0)
        read_ram(sparx, me.sparx, SPYRO_MP_SPARX);
    spyro_mp_net_publish(&me);

    s_draw_count = 0;
    if (state != 0 || level == 0) { s_tag_count[0] = s_tag_count[1] = 0; return; }

    static SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    const double now = spyro_mp_net_now();
    for (int i = 0; i < n && s_draw_count < SPYRO_MP_MAX_PLAYERS; ++i) {
        const SpyroMpPeer* p = &peers[i];
        if (p->cur.level != level || p->cur.game_state != 0) continue;
        Ghost* g = &s_draw[s_draw_count++];
        memcpy(g->block, p->cur.block, SPYRO_MP_BLOCK);
        memcpy(g->shadow, p->cur.shadow, SPYRO_MP_SHADOW);
        memcpy(g->sparx, p->cur.sparx, SPYRO_MP_SPARX);
        memcpy(g->flame, p->cur.flame, SPYRO_MP_FLAME);
        g->has_sparx = (p->cur.sparx[0x37] << 8 | p->cur.sparx[0x36]) == 0x78;
        memcpy(g->name, p->name, SPYRO_MP_NAME_LEN);
        /* Smooth the position between the last two snapshots. */
        double span = p->cur_time - p->prev_time;
        if (span < 1.0 / 120.0) span = 1.0 / 120.0;
        double a = (now - p->cur_time) / span;
        a = a < 0 ? 0 : (a > 1 ? 1 : a);
        for (int k = 0; k < 3; ++k) {
            const int32_t p0 = rd32(p->prev.block, 4 * k), p1 = rd32(p->cur.block, 4 * k);
            wr32(g->block, 4 * k, (int32_t)(p0 + (p1 - p0) * a));
            /* the flame moves with the smoothed Spyro */
            wr32(g->flame, 4 * k, rd32(g->flame, 4 * k) + (rd32(g->block, 4 * k) - p1));
            const int32_t s0 = rd32(p->prev.shadow, 4 + 4 * k), s1 = rd32(p->cur.shadow, 4 + 4 * k);
            wr32(g->shadow, 4 + 4 * k, (int32_t)(s0 + (s1 - s0) * a));
            const int32_t x0 = rd32(p->prev.sparx, 0x0C + 4 * k), x1 = rd32(p->cur.sparx, 0x0C + 4 * k);
            if (g->has_sparx && rd32(p->prev.sparx, 0x34) == rd32(p->cur.sparx, 0x34))
                wr32(g->sparx, 0x0C + 4 * k, (int32_t)(x0 + (x1 - x0) * a));
        }
    }
    if (s_fake_dx && s_draw_count < SPYRO_MP_MAX_PLAYERS) {
        Ghost* g = &s_draw[s_draw_count++];
        memcpy(g->block, me.block, SPYRO_MP_BLOCK);
        memcpy(g->shadow, me.shadow, SPYRO_MP_SHADOW);
        wr32(g->block, 0, rd32(me.block, 0) + s_fake_dx);
        wr32(g->shadow, 4, rd32(me.shadow, 4) + s_fake_dx);
        memcpy(g->sparx, me.sparx, SPYRO_MP_SPARX);
        memcpy(g->flame, me.flame, SPYRO_MP_FLAME);
        wr32(g->flame, 0, rd32(me.flame, 0) + s_fake_dx);
        g->has_sparx = (me.sparx[0x37] << 8 | me.sparx[0x36]) == 0x78;
        {   /* tests: SPYRO_MP_FAKE_MOBY=<index> draws that moby instead of Sparx */
            static int idx = -2;
            if (idx == -2) { const char* e = getenv("SPYRO_MP_FAKE_MOBY"); idx = e && *e ? atoi(e) : -1; }
            const uint32_t base = psx_mod_read_word(SPYRO_MP_MOBYS_PTR);
            if (idx >= 0 && base >= 0x80000000u) { read_ram(base + (uint32_t)idx * SPYRO_MP_SPARX, g->sparx, SPYRO_MP_SPARX); g->has_sparx = 1; }
        }
        /* debug ghost: its Sparx right above its head, easy to see */
        for (int k = 0; k < 3; ++k) wr32(g->sparx, 0x0C + 4 * k, rd32(g->block, 4 * k) + (k == 2 ? 300 : 0));
        snprintf(g->name, SPYRO_MP_NAME_LEN, "Fake");
    }
}

/* For the overlay: copies the ghosts drawn in the last complete frame (screen
 * position in PS1 pixels, camera depth, name); returns how many. */
int spyro_mp_tags(float* x, float* y, float* depth, char (*names)[SPYRO_MP_NAME_LEN], int max) {
    const int f = s_tag_front;
    int n = s_tag_count[f] < max ? s_tag_count[f] : max;
    for (int i = 0; i < n; ++i) {
        x[i] = s_tags[f][i].x;
        y[i] = s_tags[f][i].y;
        depth[i] = s_tags[f][i].depth;
        memcpy(names[i], s_tags[f][i].name, SPYRO_MP_NAME_LEN);
        names[i][SPYRO_MP_NAME_LEN - 1] = 0;
    }
    return n;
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
    unsigned pa, pw;   /* debug: "poke <addr> <word>" patches one code word */
    if (args && sscanf(args, "poke %x %x", &pa, &pw) == 2) {
        snprintf(reply, (size_t)cap, "was %08x", psx_mod_read_word(pa));
        psx_mod_write_code_word(pa, pw);
        return 0;
    }
    char st[128];
    spyro_mp_net_status(st, sizeof(st));
    const int f = s_tag_front;
    snprintf(reply, (size_t)cap, "%s | drawing %d ghosts, %u sparx passes, %u remote draws in %u frames, site=%08x fake=%d tag0=%.0f,%.0f z%.0f",
             st, s_draw_count, s_sparx_draws, s_draws, s_frames, psx_mod_read_word(SPYRO_MP_DRAW_SITE), s_fake_dx,
             s_tag_count[f] ? s_tags[f][0].x : -1.0f, s_tag_count[f] ? s_tags[f][0].y : -1.0f,
             s_tag_count[f] ? s_tags[f][0].depth : -1.0f);
    s_draws = 0;
    s_sparx_draws = 0;
    s_frames = 0;
    return 0;
}

PSX_MOD_CONSTRUCTOR(spyro_register_multiplayer) {
    (void)psx_mod_register_activation_plugin("spyro.multiplayer", mp_activate);
    (void)psx_mod_register_vblank_plugin("spyro.multiplayer", mp_vblank);
    (void)psx_mod_register_savestate_plugin("spyro.multiplayer", mp_restored);
    (void)psx_mod_register_guest_function_plugin("spyro.multiplayer", SPYRO_MP_GF_SWAP_IN, gf_swap_in);
    (void)psx_mod_register_guest_function_plugin("spyro.multiplayer", SPYRO_MP_GF_SWAP_OUT, gf_swap_out);
    (void)psx_mod_register_guest_function_plugin("spyro.multiplayer", SPYRO_MP_GF_SPARX_IN, gf_sparx_in);
    (void)psx_mod_register_guest_function_plugin("spyro.multiplayer", SPYRO_MP_GF_SPARX_OUT, gf_sparx_out);
    (void)psx_mod_register_guest_function_plugin("spyro.multiplayer", SPYRO_MP_GF_MARK, gf_mark);
    (void)psx_mod_register_command("mp", mp_command);
}
