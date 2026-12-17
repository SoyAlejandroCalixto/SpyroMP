/* mods/spyro-mp/native/spyro_mp.c - Spyro 2 online multiplayer, game side.
 *
 * The entry point of the mod. Every game tick (an override of the main
 * loop's update, 0x8001B140) our Spyro's state is published to the network
 * layer (spyro_mp_net.cpp), the other players in our level are collected and
 * the world sync runs (spyro_mp_world.c).
 *
 * Drawing: the game draws Spyro with DrawSpyro() (0x80041DBC), a function
 * without arguments that reads Spyro's state block. An override of it, on
 * the call the object pass makes from 0x8004C620, draws our Spyro and then,
 * for each remote player, swaps that player's state in (Spyro block, shadow
 * state, flame state), calls DrawSpyro, the shadow (0x800495E8) and the
 * flame (0x80048F04) again and swaps ours back. The game's own code, and with
 * it openpete's native renderer, does the drawing; the renderer's player
 * feeder keeps one record per call, so each ghost gets its own model, shadow
 * and flame.
 *
 * Sparx: the moby pass (0x80043858) lists the visible mobys of the array at
 * [0x80066F14], 0x58 bytes each, stopping at a moby whose byte +0x48 is 0xFF,
 * and 0x80044504 draws the list. After the ghosts the remote Sparx mobys
 * (copied from their snapshots) are written with an end marker into unused
 * kernel RAM, 0x80066F14 is pointed there, both steps run and the pointer is
 * put back.
 *
 * Name tags: right after DrawSpyro the GTE still holds Spyro's model
 * transform; its translation (TRX, TRY, TRZ) is the ghost's origin in camera
 * space, which the projection (OFX, OFY, H) turns into a screen point.
 *
 * Tests: SPYRO_MP_FAKE=<dx> draws a ghost of our own Spyro dx units away.
 */
#include "mod_plugins.h"
#include "spyro_mp_net.h"
#include "spyro_mp_effects.h"
#include <psx_runtime.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Spyro 2 NTSC-U (SCUS-94425) addresses ------------------------------ */
#define SPYRO_MP_UPDATE      0x8001B140u  /* main loop: update, once a tick */
#define SPYRO_MP_BLOCK_ADDR  0x80069FF0u  /* Spyro state: x,y,z (s32) at +0,+4,+8 */
#define SPYRO_MP_STATE_ADDR  0x800681C8u  /* game state, 0 = gameplay */
#define SPYRO_MP_LEVEL_ADDR  0x80066F90u  /* current level id */
#define SPYRO_MP_DRAW_SPYRO  0x80041DBCu  /* DrawSpyro(void) */
#define SPYRO_MP_DRAW_RA     0x8004C628u  /* return address of the object pass's call at 0x8004C620 */
#define SPYRO_MP_DRAW_SHADOW 0x800495E8u  /* DrawSpyroShadow(void) */
#define SPYRO_MP_SHADOW_ADDR 0x800698D0u  /* shadow state: ground point x,y,z at +4,+8,+0xC */
#define SPYRO_MP_DRAW_FLAME  0x80048F04u  /* draws the flame breath */
#define SPYRO_MP_FLAME_ADDR  0x8006AA1Cu  /* flame state; +0x30..+0xAF unused by DrawFlame */
#define SPYRO_MP_MOBYS_PTR   0x80066F14u  /* the level's moby array */
#define SPYRO_MP_SPARX_PTR   0x80067028u  /* our Sparx moby (type 0x78) */
#define SPYRO_MP_LIST_MOBYS  0x80043858u  /* moby pass: lists the visible mobys */
#define SPYRO_MP_DRAW_MOBYS  0x80044504u  /* draws the listed mobys */
#define SPYRO_MP_READ_PAD    0x8001271Cu  /* fills g_Pad from the controller, first thing in the update */
#define SPYRO_MP_ADD_GEM     0x80039678u  /* AddGem(gem moby) */
#define SPYRO_MP_TERRAIN_ANIM 0x8002365Cu /* TerrainAnimFlags(id, and, or) */
#define SPYRO_MP_START_DIALOG 0x80015BE4u /* StartDialog(moby, ...) */
#define SPYRO_MP_PAD_STATE   0x800683A0u  /* g_Pad.state: held, pressed, released (u32 each) */
#define SPYRO_MP_TITLE_PHASE 0x80067E08u  /* title phase; substate at +4 */
#define SPYRO_MP_STATE_TITLE 0x0Bu

const openpete_mod_api_t* g_mp_api;
static openpete_mod_t* g_self;

void spyro_mp_world_tick(CPUState* cpu);   /* spyro_mp_world.c */
void spyro_mp_world_add_gem(uint32_t gem);
uint32_t spyro_mp_world_anim_flags(uint32_t id);
void spyro_mp_world_anim_changed(uint32_t id, uint32_t and_mask, uint32_t or_bits);
int spyro_mp_world_refuse_dialog(uint32_t moby);
int spyro_mp_menu_pad(uint32_t raw, uint32_t* block);   /* spyro_mp_menu.c */
void spyro_mp_menu_tick(CPUState* cpu);
void spyro_mp_room_input(openpete_mod_t* self, uint32_t* block);
void spyro_mp_room_names(void);
int spyro_mp_interaction_init(openpete_mod_t* self);
int spyro_mp_interaction_roll(void);
void spyro_mp_interaction_tick(openpete_mod_t* self, SpyroMpSnapshot* me, CPUState* cpu);

typedef struct {
    uint8_t block[SPYRO_MP_BLOCK], shadow[SPYRO_MP_SHADOW], sparx[SPYRO_MP_SPARX], flame[SPYRO_MP_FLAME];
    int has_sparx;
    uint8_t effect;
    char name[SPYRO_MP_NAME_LEN];
} Ghost;

static Ghost s_draw[SPYRO_MP_MAX_PLAYERS];
static int s_draw_count;
static int s_inside;      /* our own nested DrawSpyro calls */
static int s_fake_dx;

static void read_ram(uint32_t addr, uint8_t* out, uint32_t n) {
    const void* p = g_mp_api->guest(addr);
    if (p) memcpy(out, p, n); else memset(out, 0, n);
}

static void write_ram(uint32_t addr, const uint8_t* in, uint32_t n) {
    void* p = g_mp_api->guest(addr);
    if (p) memcpy(p, in, n);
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

/* m_IsFlameActive, flame state +0x98. DrawFlame itself ignores it, but
 * OpenPete's native renderer redraws each flame record at present only when
 * it is set. A ghost's flame is active while any of its 8 parts has a frame
 * (+0x20..+0x27), so it is not sent over the network.
 * Byte +0x9A (set with +0x98 by Spyro's flame code, 0x8002FC20) makes
 * DrawSpyro copy the model's camera-space rotation into the flame's attach
 * matrix (+0xB0, spyrodraw.s 0x800422CC). Without it a ghost's flame kept
 * the matrix of the sender's camera and pointed wherever that camera looked;
 * with it DrawSpyro rebuilds the matrix from the ghost's own facing and our
 * camera. */
#define FLAME_ACTIVE_OFF 0x98u
static void write_flame_active(const uint8_t* in) {
    uint32_t on = 0;
    for (int k = 0; k < 8; ++k) on |= in[0x20 + k];
    psx_mod_write_word(SPYRO_MP_FLAME_ADDR + FLAME_ACTIVE_OFF, on ? 0x00010001u : 0u);   /* +0x98, +0x9A */
}

static int32_t rd32(const uint8_t* b, int off) { int32_t v; memcpy(&v, b + off, 4); return v; }
static void wr32(uint8_t* b, int off, int32_t v) { memcpy(b + off, &v, 4); }

/* ---- card access for the network layer (tick context) ------------------ */

int spyro_mp_card_copy(uint8_t* dst) {
    return g_mp_api->card_image_copy(g_self, 0, dst, 131072u);
}

int spyro_mp_card_bind(const char* path, const uint8_t* image) {
    const int first = g_mp_api->card_bind(g_self, 0, path, image);
    if (first != 0) return first;
    return g_mp_api->card_bind(g_self, 1, path, NULL);
}

/* ---- drawing ------------------------------------------------------------- */

/* Name tags: where each ghost was drawn in the last tick, as a fraction of
 * the PS1 screen, and its camera depth. Written in tick context, drawn by
 * the present hook, which knows the window's aspect; both run on the sim
 * thread, so no lock is needed. */
typedef struct { float u, v, depth; char name[SPYRO_MP_NAME_LEN]; } Tag;
static Tag s_tags[SPYRO_MP_MAX_PLAYERS];
static int s_tag_count;
static uint8_t s_local_effect;

/* Notes where a ghost landed: right after DrawSpyro the GTE still holds its
 * model transform, whose translation (TRX, TRY, TRZ) is its origin in camera
 * space; the projection (OFX, OFY, H) turns that into a screen point. */
static int project_spyro(CPUState* cpu, SpyroMpEffect* point) {
    const int32_t trz = (int32_t)cpu->gte_ctrl[7];
    if (trz <= 0) return 0;
    const float h = (float)(uint16_t)cpu->gte_ctrl[26];
    const float ofx = (float)(int32_t)cpu->gte_ctrl[24] / 65536.0f;
    const float ofy = (float)(int32_t)cpu->gte_ctrl[25] / 65536.0f;
    if (ofx <= 0 || ofy <= 0) return 0;
    point->u = (ofx + h * (float)(int32_t)cpu->gte_ctrl[5] / (float)trz) / (2.0f * ofx);
    point->v = (ofy + h * (float)(int32_t)cpu->gte_ctrl[6] / (float)trz) / (2.0f * ofy);
    point->depth = (float)trz;
    return 1;
}

static void mark_tag(const SpyroMpEffect* point, const char* name) {
    if (!name[0] || s_tag_count >= SPYRO_MP_MAX_PLAYERS) return;
    Tag* t = &s_tags[s_tag_count++];
    t->u = point->u;
    t->v = point->v;
    t->depth = point->depth;
    memcpy(t->name, name, SPYRO_MP_NAME_LEN);
}

/* Overlay space is window heights, x in [0, aspect]. The game's 4:3 picture
 * fills the height, centred; a wider window shows more to the sides (Hor+),
 * so a point keeps its 4:3 offset from the centre. */
static void draw_title_entries(const openpete_present_ctx_t* ctx);
static void poll_settings(void);

void spyro_mp_menu_headings(const openpete_present_ctx_t* ctx);

static void on_present(const openpete_present_ctx_t* ctx) {
    spyro_mp_menu_headings(ctx);
    draw_title_entries(ctx);
    for (int i = 0; i < s_tag_count; ++i) {
        const Tag* t = &s_tags[i];
        float cap = 0.03f * 2500.0f / t->depth;
        if (cap > 0.035f) cap = 0.035f;
        if (cap < 0.015f) cap = 0.015f;
        const float y = t->v - 0.09f * 2500.0f / t->depth;
        const float x = ctx->aspect * 0.5f + (t->u - 0.5f) * (4.0f / 3.0f) - 0.3f * cap * (float)strlen(t->name);
        g_mp_api->draw_text(x, y, cap, 0xFFFFFFu, t->name);
    }
}

/* The remote Sparx array the moby pass walks: (MAX + 1) mobys of 0x58
 * bytes, from guest_alloc at entry (the engine refuses mod data in the
 * kernel area below 0x10000, where the recomp port kept it). */
static uint32_t s_sparx_array;

static void draw_sparx(CPUState* cpu) {
    if (!s_sparx_array) return;
    uint32_t at = s_sparx_array;
    for (int i = 0; i < s_draw_count; ++i) {
        if (!s_draw[i].has_sparx) continue;
        write_ram(at, s_draw[i].sparx, SPYRO_MP_SPARX);
        at += SPYRO_MP_SPARX;
    }
    static unsigned dbg;
    if ((++dbg % 300u) == 1u && getenv("SPYRO_MP_DEBUG"))
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "sparx pass: %u mobys, first type %04x", (at - s_sparx_array) / SPYRO_MP_SPARX,
                      s_draw_count ? (unsigned)(s_draw[0].sparx[0x37] << 8 | s_draw[0].sparx[0x36]) : 0u);
    if (at == s_sparx_array) return;
    static const uint8_t end[SPYRO_MP_SPARX] = { [0x48] = 0xFF };
    write_ram(at, end, SPYRO_MP_SPARX);
    const uint32_t saved = psx_mod_read_word(SPYRO_MP_MOBYS_PTR);
    psx_mod_write_word(SPYRO_MP_MOBYS_PTR, s_sparx_array);
    /* The cull adds the remote Sparx to the frame's draw list rather than
     * replacing the level's mobys (engine, api 15). */
    g_mp_api->moby_cull_append(g_self, 1);
    g_mp_api->call(cpu, SPYRO_MP_LIST_MOBYS);
    g_mp_api->call(cpu, SPYRO_MP_DRAW_MOBYS);
    g_mp_api->moby_cull_append(g_self, 0);
    psx_mod_write_word(SPYRO_MP_MOBYS_PTR, saved);
}

static void on_draw_spyro(CPUState* cpu) {
    const uint32_t ra = cpu->ra;
    const int roll = !s_inside && ra == SPYRO_MP_DRAW_RA ? spyro_mp_interaction_roll() : 0;
    const uint32_t roll_addr = SPYRO_MP_BLOCK_ADDR + 0x10;
    const uint8_t original = roll ? psx_mod_read_byte(roll_addr) : 0;
    if (roll) psx_mod_write_byte(roll_addr, (uint8_t)(original + roll));
    g_mp_api->base(cpu);
    if (roll) psx_mod_write_byte(roll_addr, original);
    if (s_inside || ra != SPYRO_MP_DRAW_RA) return;
    s_tag_count = 0;
    SpyroMpEffect effects[SPYRO_MP_MAX_PLAYERS + 1];
    int n_effects = 0;
    if (s_local_effect && project_spyro(cpu, &effects[n_effects]))
        effects[n_effects++].effect = s_local_effect;
    if (s_draw_count == 0) {
        spyro_mp_effects_publish(effects, n_effects);
        return;
    }
    s_inside = 1;
    uint8_t saved[SPYRO_MP_BLOCK], saved_shadow[SPYRO_MP_SHADOW], saved_flame[SPYRO_MP_FLAME];
    read_ram(SPYRO_MP_BLOCK_ADDR, saved, SPYRO_MP_BLOCK);
    read_ram(SPYRO_MP_SHADOW_ADDR, saved_shadow, SPYRO_MP_SHADOW);
    read_flame(saved_flame);
    const uint32_t saved_active = psx_mod_read_word(SPYRO_MP_FLAME_ADDR + FLAME_ACTIVE_OFF);
    for (int i = 0; i < s_draw_count; ++i) {
        write_ram(SPYRO_MP_BLOCK_ADDR, s_draw[i].block, SPYRO_MP_BLOCK);
        write_ram(SPYRO_MP_SHADOW_ADDR, s_draw[i].shadow, SPYRO_MP_SHADOW);
        write_flame(s_draw[i].flame);
        write_flame_active(s_draw[i].flame);
        g_mp_api->call(cpu, SPYRO_MP_DRAW_SPYRO);
        if (project_spyro(cpu, &effects[n_effects])) {
            mark_tag(&effects[n_effects], s_draw[i].name);
            if (s_draw[i].effect) effects[n_effects++].effect = s_draw[i].effect;
        }
        g_mp_api->call(cpu, SPYRO_MP_DRAW_SHADOW);
        g_mp_api->call(cpu, SPYRO_MP_DRAW_FLAME);
    }
    write_ram(SPYRO_MP_BLOCK_ADDR, saved, SPYRO_MP_BLOCK);
    write_ram(SPYRO_MP_SHADOW_ADDR, saved_shadow, SPYRO_MP_SHADOW);
    write_flame(saved_flame);
    psx_mod_write_word(SPYRO_MP_FLAME_ADDR + FLAME_ACTIVE_OFF, saved_active);
    draw_sparx(cpu);
    spyro_mp_effects_publish(effects, n_effects);
    s_inside = 0;
}

/* ---- title screen -------------------------------------------------------- */

int spyro_mp_net_card_wait(void);   /* spyro_mp_net.cpp */

/* A joiner plays on the host's save: at the title's memory card choice
 * (phase 0, substate 2) the game is kept from reading the card until the
 * host's card is in, by reading no buttons. */
/* ---- title: no memory card choice ----------------------------------------
 * After Press Start the game asks which card to use, then reads it. The
 * player never sees that: card 1 is taken by tapping cross through those
 * steps, their messages are not drawn, and neither is the "Memory Card 1,
 * triangle to Return" line; triangle on the New Game / Load Game row (back
 * to the card choice) is ignored. A joiner waits at the choice until the
 * host's card is in (spyro_mp_net_card_wait). Buttons: the PSX pad word (see on_read_pad). */
#define TITLE_OVERLAY      34u           /* titlescreen_and_loading */
#define TITLE_CARD_LINE    0x80077E3Cu   /* draws "Memory Card 1  (tri) to Return" */
#define TITLE_THUMBNAIL    0x80079CA8u
#define TITLE_SPRITE       0x80079878u   /* draws a menu sprite (x, y, id, highlight) */
#define SPR_ACCESSING 0x20u              /* "Accessing MEMORY CARDS..." */
#define SPR_SELECT    0x29u              /* "Select MEMORY CARD:" */
#define SPR_SLOT1     0x42u
#define SPR_SLOT2     0x43u
#define TITLE_SCREEN       0x80067E04u
#define TITLE_SCREEN_TICKS 0x80067E00u
#define TITLE_FRAMES       0x80067E10u
#define TITLE_CURSOR       0x80067E14u
#define TITLE_LOAD_FLAG    0x80067E20u
#define TITLE_FILE         0x80067E24u
#define TITLE_CARD_CACHE   0x80067E70u
#define TITLE_RA_NEW_GAME  0x8007C9C0u   /* return addresses of the row's two sprites */
#define TITLE_RA_LOAD_GAME 0x8007CB60u
#define TITLE_RA_FILE_PCT  0x8007C8F4u

/* Entries under the New Game / Load Game row: down moves onto them, cross
 * or start opens the settings menu on that page. */
enum { TITLE_ROW = 0, TITLE_ROOM = 1, TITLE_SETTINGS = 2, TITLE_ENTRIES = 3 };
static volatile int s_title_cursor;
static volatile int s_title_row_shown;   /* the row is on screen (last tick) */
static volatile int s_title_blink_lit;   /* the game's highlight blink: lit 11 of 16 frames */
static volatile int s_title_join;
static volatile int s_title_join_status; /* 1 waiting, 2 timed out, 3 loading */
static int s_join_loading, s_join_file, s_host_file = -1;
static unsigned s_join_card_seen;
static double s_join_deadline;
static volatile int s_title_loading;     /* Start taken: the card steps run behind LOADING */

static int on_title(void) { return psx_mod_read_word(SPYRO_MP_STATE_ADDR) == SPYRO_MP_STATE_TITLE; }

/* (phase, substate) after Press Start: (0,2) card choice, (0,3), (2,4) card
 * read waiting for cross, then (1,1) the New Game / Load Game row. */
static int card_steps(uint32_t ph, uint32_t sub) {
    return (ph == 0 && (sub == 2 || sub == 3)) || (ph == 2 && sub == 4);
}

/* Input on the title goes through the engine's pad filter (api->pad_filter):
 * buttons pressed or held up there reach the game as real input from the
 * next tick on, edges included. Writing the game's own pad state does not
 * do: the card read step waits on more than g_Pad.state. The player's own
 * buttons come from api->pad_unfiltered, in the PSX pad word's bit
 * positions. */
#define RAW_START    0x0008u
#define RAW_UP       0x0010u
#define RAW_RIGHT    0x0020u
#define RAW_DOWN     0x0040u
#define RAW_LEFT     0x0080u
#define RAW_TRIANGLE 0x1000u
#define RAW_CROSS    0x4000u

/* LOADING waits until the box has slid down into place. After Start the
 * phases run (0,3) ~0.9 s, (1,0) 41 frames, (2,0) ~1.3 s, (2,4) ~0.3 s;
 * the box slides down during (1,0), so LOADING shows from its frame 10
 * and through phase 2. Tuned by eye in a running game. */
static int loading_shown(uint32_t ph, uint32_t sub) {
    if (ph == 2) return 1;
    return ph == 1 && sub == 0 && psx_mod_read_word(SPYRO_MP_TITLE_PHASE + 8) >= 10u;
}

static void reread_title_card(void) {
    psx_mod_write_word(TITLE_SCREEN, 0);
    psx_mod_write_word(TITLE_SCREEN_TICKS, 0);
    psx_mod_write_word(SPYRO_MP_TITLE_PHASE, 0);
    psx_mod_write_word(SPYRO_MP_TITLE_PHASE + 4, 2);
    psx_mod_write_word(TITLE_FRAMES, 0);
    s_title_row_shown = 0;
}

static int title_cached_file(void) {
    const uint32_t cache = psx_mod_read_word(TITLE_CARD_CACHE);
    if (cache < 0x80010000u || cache >= 0x801ff000u) return -1;
    const int host_file = spyro_mp_net_card_file();
    if (host_file >= 0 && host_file < 3 &&
        psx_mod_read_byte(cache + 0x211u + (uint32_t)host_file * 0x600u))
        return host_file;
    for (int i = 0; i < 3; ++i)
        if (psx_mod_read_byte(cache + 0x211u + (uint32_t)i * 0x600u)) return i;
    return -1;
}

static void on_read_pad(CPUState* cpu) {
    g_mp_api->base(cpu);
    static int filtering;
    if (!on_title()) {
        s_title_cursor = TITLE_ROW;
        s_title_row_shown = 0;
        s_title_loading = 0;
        s_title_join = s_title_join_status = s_join_loading = s_join_card_seen = 0;
        s_join_deadline = 0;
        /* the pause menu overlay (spyro_mp_menu.c) */
        uint32_t block = 0;
        spyro_mp_room_input(g_self, &block);
        if (block != 0xFFFFu) {
            uint32_t menu_block = 0;
            spyro_mp_menu_pad(~g_mp_api->pad_unfiltered(g_self) & 0xFFFFu, &menu_block);
            block |= menu_block;
        }
        if (block) { g_mp_api->pad_filter(g_self, 0, block, 2); filtering = 1; }
        else if (filtering) { g_mp_api->pad_filter(g_self, 0, 0, 0); filtering = 0; }
        return;
    }
    const uint32_t raw = ~g_mp_api->pad_unfiltered(g_self) & 0xFFFFu;
    static uint32_t prev;
    const uint32_t edge = raw & ~prev;
    prev = raw;
    const uint32_t ph = psx_mod_read_word(SPYRO_MP_TITLE_PHASE);
    const uint32_t sub = psx_mod_read_word(SPYRO_MP_TITLE_PHASE + 4);
    uint32_t press = 0, block = 0;
    s_title_join = spyro_mp_net_is_join();
    if (!s_title_join) {
        s_join_deadline = 0;
        s_title_join_status = s_join_loading = 0;
    }
    static int title_card_read;
    if (ph == 2 && sub == 0) {
        if (!title_card_read) s_join_card_seen = spyro_mp_net_card_epoch();
        title_card_read = 1;
    } else {
        title_card_read = 0;
    }
    if (sub == 5 && (ph == 0 || ph == 1)) {
        const uint32_t file = psx_mod_read_word(TITLE_FILE);
        s_host_file = psx_mod_read_word(TITLE_LOAD_FLAG) && file < 3 ? (int)file : -1;
    }
    {
        static uint32_t lph = 99, lsub = 99, lfr;
        if ((ph != lph || sub != lsub) && getenv("SPYRO_MP_DEBUG"))
            g_mp_api->log(g_self, OP_MOD_LOG_INFO, "title phase %u,%u (previous ended at frame %u)", ph, sub, lfr);
        lph = ph; lsub = sub;
        lfr = psx_mod_read_word(SPYRO_MP_TITLE_PHASE + 8);
    }
    static int started;   /* the player pressed Start (or cross) on Press Start */
    if (card_steps(ph, sub)) {
        /* (0,2) is the Press Start screen: it waits for the player's Start
         * (cross also works, as in the game). Left alone for ~19 s it moves
         * to (0,3) by itself and on to the attract demo; that is not a
         * Start, so nothing is pressed then. After the player's Start the
         * card choice and read run on their own: card 1 is kept and cross
         * is pressed through them, with LOADING drawn in the empty box. */
        s_title_cursor = TITLE_ROW;
        s_title_row_shown = 0;
        block = RAW_TRIANGLE | RAW_CROSS | RAW_LEFT | RAW_RIGHT;
        if (ph == 0 && sub == 2 && !started && (edge & (RAW_START | RAW_CROSS))) started = 1;
        const uint32_t frames = psx_mod_read_word(SPYRO_MP_TITLE_PHASE + 8);
        const int wait = s_join_deadline > 0 && !spyro_mp_net_card_ready();
        s_title_loading = started && loading_shown(ph, sub);
        if (started && !wait && (frames & 2)) press = RAW_CROSS;   /* press, release, press... */
    } else if (s_join_loading && ph == 1 && sub != 1) {
        block = 0xffffu;
        s_title_row_shown = 0;
        s_title_loading = 1;
        s_title_join_status = 3;
        const uint32_t frames = psx_mod_read_word(TITLE_FRAMES);
        /* Phase 1, substate 2 is the Load Game file picker. */
        if (s_join_file >= 0 && sub == 2)
            psx_mod_write_word(TITLE_CURSOR, (uint32_t)s_join_file);
        if (frames >= 5 && (frames & 2)) press = RAW_CROSS;
    } else if (ph == 1 && sub == 1) {
        started = 0;
        s_title_loading = 0;
        s_title_row_shown = 1;
        s_title_blink_lit = (psx_mod_read_word(SPYRO_MP_TITLE_PHASE + 8) & 0xFu) < 11u;
        if (edge & RAW_DOWN) s_title_cursor = (s_title_cursor + 1) % TITLE_ENTRIES;
        if (edge & RAW_UP) s_title_cursor = (s_title_cursor + TITLE_ENTRIES - 1) % TITLE_ENTRIES;
        block = RAW_TRIANGLE | RAW_UP | RAW_DOWN;
        if (s_title_join) {
            block |= RAW_CROSS | RAW_START | RAW_LEFT | RAW_RIGHT;
            if (edge & RAW_TRIANGLE) {
                s_join_deadline = 0;
                s_title_join_status = 0;
            }
            if (s_title_cursor == TITLE_ROW && (edge & (RAW_CROSS | RAW_START)) && !s_join_loading)
                s_join_deadline = spyro_mp_net_now() + 15.0;
            if (s_join_deadline > 0 && spyro_mp_net_card_ready()) {
                if (s_join_card_seen != spyro_mp_net_card_epoch()) {
                    /* The native title needs to read the newly bound image. */
                    reread_title_card();
                    started = 1;
                } else {
                    s_join_deadline = 0;
                    s_join_file = title_cached_file();
                    if (getenv("SPYRO_MP_DEBUG"))
                        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "join title: selected file %d (host file %d)",
                                      s_join_file, spyro_mp_net_card_file());
                    s_join_loading = 1;
                    s_title_join_status = 3;
                }
            }
            if (s_join_loading) {
                psx_mod_write_word(TITLE_CURSOR, s_join_file >= 0 ? 1u : 0u);
                if (psx_mod_read_word(TITLE_FRAMES) >= 5 && (psx_mod_read_word(TITLE_FRAMES) & 2))
                    press = RAW_CROSS;
            } else if (s_join_deadline > 0 && spyro_mp_net_now() >= s_join_deadline) {
                s_join_deadline = 0;
                s_title_join_status = 2;
            } else if (s_join_deadline > 0) {
                s_title_join_status = 1;
            }
        }
        if (!s_title_join && spyro_mp_net_guest_card()) {
            /* The old cache belongs to the guest session. Restore and read
             * the local card before letting New Game or Load Game use it. */
            reread_title_card();
            started = 1;
            block |= RAW_CROSS | RAW_START;
        } else if (s_title_cursor != TITLE_ROW && !s_join_loading) {
            if (edge & (RAW_CROSS | RAW_START))
                g_mp_api->menu_open(g_self, s_title_cursor == TITLE_ROOM ? "room" : "settings");
            block |= RAW_CROSS | RAW_START | RAW_LEFT | RAW_RIGHT;
        }
    } else {
        /* Between the card steps ((0,0), (1,0), (2,0)) the box is still
         * empty: LOADING stays while a Start is being followed. */
        s_title_loading = started && loading_shown(ph, sub);
        s_title_cursor = TITLE_ROW;
        s_title_row_shown = 0;
    }
    if (press || block) { g_mp_api->pad_filter(g_self, press, block, 2); filtering = 1; }
    else if (filtering) { g_mp_api->pad_filter(g_self, 0, 0, 0); filtering = 0; }
    if (getenv("SPYRO_MP_DEBUG") && edge)
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "title ph=%u sub=%u edge=%04x cursor=%d", ph, sub, edge, s_title_cursor);
}

static void on_card_line(CPUState* cpu) {
    if (!on_title()) { g_mp_api->base(cpu); return; }
    cpu->v0 = 0;
}

static void on_title_thumbnail(CPUState* cpu) {
    if (s_title_join && (s_title_row_shown || s_join_loading)) {
        cpu->v0 = 0;
        return;
    }
    g_mp_api->base(cpu);
}

static void on_title_sprite(CPUState* cpu) {
    if (on_title()) {
        const uint32_t id = cpu->a2 & 0xFFu;
        const int choice = psx_mod_read_word(SPYRO_MP_TITLE_PHASE) == 2 &&
                           psx_mod_read_word(SPYRO_MP_TITLE_PHASE + 4) == 4;
        if (id == SPR_ACCESSING || (choice && (id == SPR_SELECT || id == SPR_SLOT1 || id == SPR_SLOT2))) {
            cpu->v0 = 0;
            return;
        }
        if (s_title_join && (s_join_loading || (s_title_row_shown &&
            (cpu->ra == TITLE_RA_NEW_GAME || cpu->ra == TITLE_RA_LOAD_GAME || cpu->ra == TITLE_RA_FILE_PCT)))) {
            cpu->v0 = 0;
            return;
        }
        /* While an entry has the cursor, neither New Game nor Load Game is lit. */
        if (s_title_cursor != TITLE_ROW && (cpu->ra == TITLE_RA_NEW_GAME || cpu->ra == TITLE_RA_LOAD_GAME))
            cpu->a3 = 0;
    }
    g_mp_api->base(cpu);
}

/* The entries' labels, centred at the bottom of the screen under Spyro, in
 * the game's gold letters; the one with the cursor blinks like the game's
 * own highlight (lit 11 of 16 frames). While the card steps run after
 * Press Start, LOADING fills the empty box instead. */
static void draw_title_entries(const openpete_present_ctx_t* ctx) {
    /* Present context: no guest reads; the tick left what is needed. */
    if (s_title_loading) {
        /* Centred in the box: the game's letters run ~0.74 cap wide. */
        const float cap = 0.050f, w = 0.74f * cap * 7.0f;
        g_mp_api->draw_text(ctx->aspect * 0.5f - w * 0.5f, 0.153f, cap, 0xA09020u, "LOADING");
        return;
    }
    if (!s_title_row_shown) return;
    if (s_title_join) {
        const char* label = s_title_join_status == 1 ? "CONNECTING" :
                            s_title_join_status == 2 ? "SERVER UNAVAILABLE" :
                            s_title_join_status == 3 ? "LOADING" : "JOIN TO SERVER";
        const float h = .040f;
        const float w = .65f * h * (float)strlen(label);
        const int active = s_title_cursor == TITLE_ROW && s_title_blink_lit;
        g_mp_api->draw_text(ctx->aspect*.5f - w*.5f, .156f, h, active ? 0xA09020u : 0x605010u, label);
    }
    static const char* const label[2] = { "ROOM SETUP", "SETTINGS" };
    const float cap = 0.040f;
    const int lit = s_title_blink_lit;
    for (int i = 0; i < 2; ++i) {
        const int on = s_title_cursor == i + 1;
        const float w = 0.62f * cap * (float)strlen(label[i]);
        g_mp_api->draw_text(ctx->aspect * 0.5f - w * 0.5f, 0.880f + 0.058f * (float)i, cap,
                            on && lit ? 0xA09020u : 0x605010u, label[i]);
    }
}

/* ---- once a tick --------------------------------------------------------- */

static void collect_ghosts(const SpyroMpSnapshot* me, uint32_t state, uint32_t level) {
    s_draw_count = 0;
    if (state != 0 || level == 0) { s_tag_count = 0; return; }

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
        g->effect = now - p->cur_time < 0.18 ? p->cur.effect : 0;
        g->has_sparx = (p->cur.sparx[0x37] << 8 | p->cur.sparx[0x36]) == 0x78;
        memcpy(g->name, p->name, SPYRO_MP_NAME_LEN);
        g->name[SPYRO_MP_NAME_LEN - 1] = 0;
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
    static unsigned dbg;
    if ((++dbg % 150u) == 1u && getenv("SPYRO_MP_DEBUG")) {
        char st[128];
        spyro_mp_net_status(st, sizeof st);
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "%s | %d peers, %d ghosts in level %u", st, n, s_draw_count, level);
    }
    if (s_fake_dx && s_draw_count < SPYRO_MP_MAX_PLAYERS) {
        Ghost* g = &s_draw[s_draw_count++];
        memcpy(g->block, me->block, SPYRO_MP_BLOCK);
        memcpy(g->shadow, me->shadow, SPYRO_MP_SHADOW);
        memcpy(g->sparx, me->sparx, SPYRO_MP_SPARX);
        memcpy(g->flame, me->flame, SPYRO_MP_FLAME);
        wr32(g->block, 0, rd32(me->block, 0) + s_fake_dx);
        wr32(g->shadow, 4, rd32(me->shadow, 4) + s_fake_dx);
        wr32(g->flame, 0, rd32(me->flame, 0) + s_fake_dx);
        g->has_sparx = (me->sparx[0x37] << 8 | me->sparx[0x36]) == 0x78;
        /* debug ghost: its Sparx right above its head, easy to see */
        for (int k = 0; k < 3; ++k) wr32(g->sparx, 0x0C + 4 * k, rd32(g->block, 4 * k) + (k == 2 ? 300 : 0));
        snprintf(g->name, SPYRO_MP_NAME_LEN, "Fake");
    }
}

static void on_update(CPUState* cpu) {
    g_mp_api->base(cpu);
    spyro_mp_net_card_tick(on_title() &&
        psx_mod_read_word(SPYRO_MP_TITLE_PHASE) == 0 &&
        psx_mod_read_word(SPYRO_MP_TITLE_PHASE + 4) <= 2, s_host_file);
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
    spyro_mp_interaction_tick(g_self, &me, cpu);
    s_local_effect = me.effect;
    if (state != 0) spyro_mp_effects_publish(NULL, 0);
    me.block[0x10] += spyro_mp_interaction_roll();
    spyro_mp_net_publish(&me);
    collect_ghosts(&me, state, level);
    spyro_mp_world_tick(cpu);
    spyro_mp_menu_tick(cpu);
    spyro_mp_room_names();
    if (getenv("SPYRO_MP_PAUSE_LOG")) {   /* tests: game state, level and the game's pause variables on each change */
        static uint32_t last[5];
        const uint32_t v[5] = { state, psx_mod_read_word(0x800698F0u), psx_mod_read_word(0x800698F4u), psx_mod_read_word(0x800698F8u), level };
        if (memcmp(v, last, sizeof v)) {
            memcpy(last, v, sizeof v);
            fprintf(stdout, "pause state=%u sub=%u row=%u page=%u level=%u\n", v[0], v[1], v[2], v[3], v[4]);
            fflush(stdout);
        }
    }
    poll_settings();
    {   /* Room Setup's status line, twice a second */
        static unsigned n;
        if ((n++ % 15u) == 0u) {
            char st[128];
            spyro_mp_net_status(st, sizeof st);
            g_mp_api->ui_status(g_self, "Session: %s", st);
            /* Each change of the session state (room open, key in use,
             * joined, a player in or out, the host lost) is shown on
             * screen and logged: the player has no other way to see it. */
            static char last[128];
            if (strcmp(st, last) != 0 && strcmp(st, "starting") != 0 && strcmp(st, "restarting") != 0) {
                snprintf(last, sizeof last, "%s", st);
                g_mp_api->log(g_self, OP_MOD_LOG_INFO, "session: %s", st);
                if (strcmp(st, "off") != 0) g_mp_api->notify(g_self, "session", 6000u, "ONLINE: %s", st);
            }
        }
    }
}

/* AddGem(gem): the world sync announces the gems that were spawned (out of
 * a basket, ...) from here; see spyro_mp_world.c. */
static void on_add_gem(CPUState* cpu) {
    spyro_mp_world_add_gem(cpu->a0);
    g_mp_api->base(cpu);
}

/* TerrainAnimFlags(id, and, or): a change made by gameplay is sent to the
 * others (spyro_mp_world.c, message 'A'). */
static void on_terrain_anim(CPUState* cpu) {
    const uint32_t id = cpu->a0, and_mask = cpu->a1, or_bits = cpu->a2;
    const uint32_t before = spyro_mp_world_anim_flags(id);
    g_mp_api->base(cpu);
    if (spyro_mp_world_anim_flags(id) != before) spyro_mp_world_anim_changed(id, and_mask, or_bits);
}

/* StartDialog(moby, ...): not for an NPC whose state is another player's. */
static void on_start_dialog(CPUState* cpu) {
    if (spyro_mp_world_refuse_dialog(cpu->a0)) {
        static unsigned n;
        if (getenv("SPYRO_MP_DEBUG") && (n++ % 30u) == 0u)
            g_mp_api->log(g_self, OP_MOD_LOG_INFO, "dialog of moby %08x refused: its state is another player's", cpu->a0);
        return;
    }
    g_mp_api->base(cpu);
}

/* The game is quitting, or the mod reloads after its settings were applied:
 * close the session and hand the player's own card back. */
static void on_shutdown(void) {
    spyro_mp_net_stop();
    /* Keep the guest image isolated if a live game unloads this mod. */
}

/* Room Setup: the [[config]] rows of mod.toml, written by the in-game
 * Room Setup page. Returns 1 when they differ from the last read. */
static int read_settings(int polling) {
    char mode[16], name[SPYRO_MP_NAME_LEN], room[64], address[128];
    /* A poll needs the mode key present: a missing file or a refused read
     * gives defaults, which must not restart a running session. */
    if (!g_mp_api->config_str(g_self, "session.mode", "off", mode, sizeof mode) && polling) return 0;
    g_mp_api->config_str(g_self, "session.name", "Spyro", name, sizeof name);
    g_mp_api->config_str(g_self, "session.room", "", room, sizeof room);
    g_mp_api->config_str(g_self, "direct.address", "127.0.0.1", address, sizeof address);
    const int port = (int)g_mp_api->config_int(g_self, "direct.port", 27542);
    const int max_players = (int)g_mp_api->config_int(g_self, "session.max_players", 8);
    static char last[320];
    char sig[320];
    snprintf(sig, sizeof sig, "%s|%s|%s|%s|%d|%d", mode, name, room, address, port, max_players);
    if (strcmp(sig, last) == 0) return 0;
    snprintf(last, sizeof last, "%s", sig);
    spyro_mp_net_configure(mode, name, room, address, port, max_players);
    return 1;
}

/* Apply on the Room Setup page rewrites config.toml and the engine re-reads
 * it, but it reloads only mods built from source: this prebuilt mod is not
 * entered again. So the settings are polled here and a change restarts the
 * session on them. */
static void poll_settings(void) {
    static unsigned n;
    if ((n++ % 30u) != 0u) return;
    if (read_settings(1)) {
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "room settings changed: restarting the session");
        spyro_mp_net_restart();
    }
}

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_mp_api = api;
    g_self = self;
    if (api->api_version < 15u) {
        api->log(self, OP_MOD_LOG_ERROR, "needs mod api 15 (memory cards, menu pages); this engine has %u", api->api_version);
        return 1;
    }
    const char* e = getenv("SPYRO_MP_FAKE");
    s_fake_dx = e && *e ? atoi(e) : 0;
    if (api->override_addr(self, SPYRO_MP_UPDATE, on_update) != 0) return 2;
    if (api->override_addr(self, SPYRO_MP_DRAW_SPYRO, on_draw_spyro) != 0) return 3;
    if (spyro_mp_interaction_init(self) != 0) return 9;
    if (api->override_addr(self, SPYRO_MP_READ_PAD, on_read_pad) != 0) return 4;
    if (api->override_addr(self, SPYRO_MP_ADD_GEM, on_add_gem) != 0) return 7;
    if (api->override_addr(self, SPYRO_MP_TERRAIN_ANIM, on_terrain_anim) != 0) return 8;
    if (api->override_addr(self, SPYRO_MP_START_DIALOG, on_start_dialog) != 0) return 9;
    if (api->override_ovl(self, TITLE_OVERLAY, TITLE_CARD_LINE, on_card_line) != 0) return 5;
    if (api->override_ovl(self, TITLE_OVERLAY, TITLE_SPRITE, on_title_sprite) != 0) return 6;
    if (api->override_ovl(self, TITLE_OVERLAY, TITLE_THUMBNAIL, on_title_thumbnail) != 0) return 10;
    api->register_shutdown_hook(self, on_shutdown);
    api->register_present_hook(self, on_present);
    void* view = NULL;
    s_sparx_array = api->guest_alloc(self, (SPYRO_MP_MAX_PLAYERS + 1u) * SPYRO_MP_SPARX, 8u, 0u, &view);
    if (!s_sparx_array) api->log(self, OP_MOD_LOG_WARN, "no guest memory for the remote Sparx; they are not drawn");
    read_settings(0);
    /* Install the guest cards before the game's initial card probe. */
    spyro_mp_net_card_tick(0, -1);
    spyro_mp_net_start();
    return 0;
}
