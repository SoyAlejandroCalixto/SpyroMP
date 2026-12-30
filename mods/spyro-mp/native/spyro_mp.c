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
 * What a player carries in the mouth or spits is drawn the same way, from the
 * snapshot's copy of its moby. It is a picture: hits travel on their own.
 *
 * Name tags: the ghost's position goes through the camera matrix like
 * DrawSpyro does, and the projection (OFX, OFY, H) turns it into a screen
 * point. DrawSpyro itself gives up beyond 0x4000 units and leaves no
 * transform; the native renderer draws those ghosts (player_draw_far).
 *
 * Tests: SPYRO_MP_FAKE=<dx> draws a ghost of our own Spyro dx units away.
 */
#include "mod_plugins.h"
#include "spyro_mp_net.h"
#include "spyro_mp_character.h"
#include "spyro_mp_save.h"
#include "spyro_mp_text.h"
#include "spyro_mp_effects.h"
#include <psx_runtime.h>
#include <openpete_player_colour.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Spyro 2 NTSC-U (SCUS-94425) addresses ------------------------------ */
#define SPYRO_MP_UPDATE      0x8001B140u  /* main loop: update, once a tick */
#define SPYRO_MP_BLOCK_ADDR  0x80069FF0u  /* Spyro state: x,y,z (s32) at +0,+4,+8 */
#define SPYRO_MP_STATE_ADDR  0x800681C8u  /* game state, 0 = gameplay */
#define SPYRO_MP_LEVEL_ADDR  0x80066F90u  /* current level id */
#define SPYRO_MP_SUBSTATE    0x800698F0u  /* step within the game state */
#define SPYRO_MP_SUBTIMER    0x800698ECu  /* ticks in that step */
#define SPYRO_MP_CAMERA      0x80067E84u  /* g_Camera: matrix, position at +0x28 */
#define SPYRO_MP_DRAW_SPYRO  0x80041DBCu  /* DrawSpyro(void) */
#define SPYRO_MP_OBJECT_PASS 0x8004C534u  /* calls DrawSpyro only while Spyro is not hidden */
#define SPYRO_MP_HIDDEN      0x8006A250u  /* g_Spyro +0x260: not drawn, inside a plant for example */
#define SPYRO_MP_DRAW_RA     0x8004C628u  /* return address of the object pass's call at 0x8004C620 */
#define SPYRO_MP_REFLECTION_DEPTH 0x2Cu   /* Spyro field cleared by the normal body draw */
#define SPYRO_MP_DRAW_SHADOW 0x800495E8u  /* DrawSpyroShadow(void) */
#define SPYRO_MP_SHADOW_ADDR 0x800698D0u  /* shadow state: ground point x,y,z at +4,+8,+0xC */
#define SPYRO_MP_DRAW_FLAME  0x80048F04u  /* draws the flame breath */
#define SPYRO_MP_FLAME_ADDR  0x8006AA1Cu  /* flame state; +0x30..+0xAF unused by DrawFlame */
#define SPYRO_MP_MOBYS_PTR   0x80066F14u  /* the level's moby array */
#define MOBYS_SPAWNED        0x800670BCu  /* where the spawned mobys start */
#define SPYRO_MP_SPARX_PTR   0x80067028u  /* our Sparx moby (type 0x78) */
#define SPYRO_MP_LIST_MOBYS  0x80043858u  /* moby pass: lists the visible mobys */
#define SPYRO_MP_DRAW_MOBYS  0x80044504u  /* draws the listed mobys with an animated model */
#define SPYRO_MP_READ_PAD    0x8001271Cu  /* fills g_Pad from the controller, first thing in the update */
#define SPYRO_MP_ADD_GEM     0x80039678u  /* AddGem(gem moby) */
#define SPYRO_MP_TERRAIN_ANIM 0x8002365Cu /* TerrainAnimFlags(id, and, or) */
#define SPYRO_MP_START_DIALOG 0x80015BE4u /* StartDialog(moby, ...) */
#define SPYRO_MP_PAD_STATE   0x800683A0u  /* g_Pad.state: held, pressed, released (u32 each) */
#define SPYRO_MP_TITLE_PHASE 0x80067E08u  /* title phase; substate at +4 */
#define SPYRO_MP_STATE_TITLE 0x0Bu
#define SPYRO_MP_DEMO_ADDR 0x80067024u

const openpete_mod_api_t* g_mp_api;
static openpete_mod_t* g_self;

#include "spyro_mp_language.h"

void spyro_mp_world_tick(CPUState* cpu);   /* spyro_mp_world.c */
void spyro_mp_world_update_game(CPUState* cpu);
void spyro_mp_breeze_hud(CPUState* cpu);
void spyro_mp_zephyr_hud(CPUState* cpu);
int spyro_mp_world_quiet_camera(uint32_t s4, uint32_t s5);
void spyro_mp_world_reset(void);
int spyro_mp_world_shares_items(uint32_t level);
uint32_t spyro_mp_world_shores_ride(void);
int spyro_mp_world_shores_seat(int32_t seat[3], uint8_t* yaw);
int spyro_mp_world_shores_shows(int slot, int moby);
uint32_t spyro_mp_world_shores_mate(uint32_t at, const uint8_t* boat, int slot, int moby);
void spyro_mp_speedway_pad(void);
int spyro_mp_world_init(openpete_mod_t* self);
int spyro_mp_world_add_gem(uint32_t gem);
uint32_t spyro_mp_world_anim_flags(uint32_t id);
int spyro_mp_world_gate_started(uint32_t id);
int spyro_mp_world_door_kept(uint32_t id, uint32_t and_mask);
void spyro_mp_world_anim_changed(uint32_t id, uint32_t and_mask, uint32_t or_bits);
int spyro_mp_world_refuse_dialog(uint32_t moby);
int spyro_mp_menu_pad(uint32_t raw, uint32_t* block);   /* spyro_mp_menu.c */
void spyro_mp_menu_tick(CPUState* cpu);
void spyro_mp_room_input(openpete_mod_t* self, uint32_t* block);
void spyro_mp_room_names(void);
int spyro_mp_interaction_init(openpete_mod_t* self);
int spyro_mp_interaction_roll(void);
int spyro_mp_interaction_pose(uint8_t pose[10]);
void spyro_mp_interaction_tick(openpete_mod_t* self, SpyroMpSnapshot* me, CPUState* cpu);
int spyro_mp_character_init(openpete_mod_t* self);   /* spyro_mp_character.c */
void spyro_mp_character_tick(int struck);
void spyro_mp_character_stop(void);
void spyro_mp_character_pad(uint32_t held, uint32_t pressed, uint32_t* hide, uint32_t* press);
int spyro_mp_character_shown(void);
uint32_t spyro_mp_character_mobys(uint32_t at);
void spyro_mp_character_pass(CPUState* cpu, void (*base)(CPUState*));

typedef struct {
    uint8_t block[SPYRO_MP_BLOCK], shadow[SPYRO_MP_SHADOW], sparx[SPYRO_MP_SPARX], flame[SPYRO_MP_FLAME];
    uint8_t item[SPYRO_MP_SPARX];
    int has_sparx, has_item, item_index, slot, hidden;
    uint8_t effect, colour[SPYRO_MP_COLOURS][3], pose[6];
    int character;           /* for spyro_mp_character_other, -1 = Spyro */
    char name[SPYRO_MP_NAME_LEN];
} Ghost;

static Ghost s_draw[SPYRO_MP_MAX_PLAYERS];
static int s_draw_count, s_draw_tags;
static uint32_t s_draw_level;   /* level the ghosts were collected in */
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

/* Name tags of the last tick. Written in tick context and handed to the UI by
 * the present hook; both run on the sim thread. */
static SpyroMpTag s_tags[SPYRO_MP_MAX_PLAYERS];
static int s_tag_count;
static uint8_t s_local_effect;

/* Where the Spyro in the state block lands on screen. DrawSpyro feeds the
 * rotation (camera y - y, camera z - z, x - camera x). */
static int project_spyro(CPUState* cpu, SpyroMpEffect* point) {
    const float in[3] = {
        (float)(int32_t)(psx_mod_read_word(SPYRO_MP_CAMERA + 0x2C) - psx_mod_read_word(SPYRO_MP_BLOCK_ADDR + 4)),
        (float)(int32_t)(psx_mod_read_word(SPYRO_MP_CAMERA + 0x30) - psx_mod_read_word(SPYRO_MP_BLOCK_ADDR + 8)),
        (float)(int32_t)(psx_mod_read_word(SPYRO_MP_BLOCK_ADDR) - psx_mod_read_word(SPYRO_MP_CAMERA + 0x28))
    };
    float view[3] = { 0 };
    for (uint32_t k = 0; k < 9; ++k)
        view[k / 3] += (float)(int16_t)(psx_mod_read_word(SPYRO_MP_CAMERA + (2 * k & ~3u)) >> (k & 1 ? 16 : 0)) * in[k % 3] / 4096.0f;
    const float trz = view[2];
    if (trz <= 0) return 0;
    const float h = (float)(uint16_t)cpu->gte_ctrl[26];
    const float ofx = (float)(int32_t)cpu->gte_ctrl[24] / 65536.0f;
    const float ofy = (float)(int32_t)cpu->gte_ctrl[25] / 65536.0f;
    if (ofx <= 0 || ofy <= 0) return 0;
    point->u = (ofx + h * view[0] / trz) / (2.0f * ofx);
    point->v = (ofy + h * view[1] / trz) / (2.0f * ofy);
    point->depth = trz;
    return 1;
}

static void mark_tag(const SpyroMpEffect* point, const char* name, const uint8_t colour[3]) {
    if (!name[0] || s_tag_count >= SPYRO_MP_MAX_PLAYERS) return;
    SpyroMpTag* t = &s_tags[s_tag_count++];
    t->u = point->u;
    t->v = point->v;
    t->depth = point->depth;
    t->rgb = openpete_pcol_plain(colour[0] * 5, colour[1], colour[2]);
    memcpy(t->name, name, SPYRO_MP_NAME_LEN);
}

static void draw_title_entries(const openpete_present_ctx_t* ctx);
static void poll_settings(void);
static int read_settings(int polling);
static int s_hosting;
static int s_joined;   /* a guest: from Join to Server until the title is back */

void spyro_mp_host_exit_game(void) {
    if (!s_hosting) return;
    s_hosting = 0;
    spyro_mp_net_close_room();
}

void spyro_mp_menu_headings(const openpete_present_ctx_t* ctx);

static void on_present(const openpete_present_ctx_t* ctx) {
    spyro_mp_menu_headings(ctx);
    draw_title_entries(ctx);
    spyro_mp_tags_publish(s_tags, s_tag_count);
}

/* The array the moby pass walks, with the remote Sparx and carried objects:
 * (5 * MAX + 1) mobys of 0x58 bytes and the parts of everyone's characters, from guest_alloc at entry (the engine refuses mod data in the
 * kernel area below 0x10000, where the recomp port kept it). */
static uint32_t s_sparx_array;

/* What a speedway's orb ride puts around Spyro. The targets stay private; the
 * others only see the ride. Canyon: the flyer, whose model includes him. Icy:
 * his glider as the item, and Hunter, who tows it, in the place of Sparx.
 * Speedways have neither Sparx nor objects to carry. */
#define LEVEL_ICY      45u
#define LEVEL_CANYON   55u
#define LEVEL_SHORES   65u /* everyone has a car or boat of their own */
#define CHALLENGE_ON   0x8006ABF8u
#define RIDE_DISTANCE  96u /* draw distance of the ride's targets, up from 32 */
enum { ICY_HUNTER = 16, CANYON_FLYER = 34, TYPE_HUNTER = 0x28B, TYPE_GLIDER = 0x28C,
       TYPE_HUNTER_PART = 0x29B, TYPE_FLYER = 0x2C6 };

static uint32_t moby_kind(uint32_t m) { return psx_mod_read_word(m + 0x34) >> 16; }

/* 28B is only one part of Hunter. Three 29B follow it: one animated, whose
 * animation words travel in the first eight bytes, and two wakes (4 and 5). */
static uint32_t draw_hunter_parts(uint32_t at, const uint8_t* hunter) {
    static const uint8_t states[] = {0, 4, 5};
    if (!(rd32(hunter, 0) | rd32(hunter, 4))) return at;
    for (int i = 0; i < 3; ++i) {
        uint8_t part[SPYRO_MP_SPARX];
        const int state = states[i];
        memcpy(part, hunter, sizeof part);
        memset(part, 0, 0x0C);
        wr32(part, 0x34, (int32_t)(TYPE_HUNTER_PART << 16 | 0xFFFF));
        wr32(part, 0x38, 0x00100000);
        wr32(part, 0x3C, state ? 0x01000000 | state << 8 | state : rd32(hunter, 0));
        wr32(part, 0x40, state ? (int32_t)0xFF000190 : rd32(hunter, 4));
        part[0x45] = 0xFD;
        wr32(part, 0x48, 0x01FF0000 | state);
        wr32(part, 0x4C, (int32_t)(0x00400200 | RIDE_DISTANCE));
        wr32(part, 0x50, 0x00FF0000);
        write_ram(at, part, sizeof part);
        at += SPYRO_MP_SPARX;
    }
    return at;
}

/* An orb, a rock and the like have a fixed model, which another pass draws
 * (0x80046FD8). The native renderer keeps only the last list of that pass, so a
 * second call would hide the level's own. These join the level's array instead,
 * after its last moby. The renderer reads them again when it shows the frame, so
 * they stay until the next update, which restores the array before anything runs. */
#define MODEL_TABLE   0x80068C94u  /* model per type, negative = animated */
#define ARRAY_LIMIT   0x80066FB4u
static int fixed_model(const uint8_t* item) {
    return (int32_t)psx_mod_read_word(MODEL_TABLE + 4u * ((uint32_t)rd32(item, 0x34) >> 16)) > 0;
}

static uint8_t s_tail[(SPYRO_MP_MAX_PLAYERS + 1) * SPYRO_MP_SPARX];
static uint8_t s_tail_mark[0x0C];   /* position of the first one added */
static uint32_t s_tail_at, s_tail_size;

static void tail_restore(void) {
    uint8_t now[sizeof s_tail_mark];
    if (!s_tail_size) return;
    /* A level loaded since then has its own data there. */
    read_ram(s_tail_at + 0x0C, now, sizeof now);
    if (!memcmp(now, s_tail_mark, sizeof now)) write_ram(s_tail_at, s_tail, s_tail_size);
    s_tail_size = 0;
}

static void tail_append(void) {
    static const uint8_t end[SPYRO_MP_SPARX] = { [0x48] = 0xFF };
    tail_restore();
    uint32_t n = 0, at = psx_mod_read_word(MOBYS_SPAWNED);
    const uint32_t array = psx_mod_read_word(SPYRO_MP_MOBYS_PTR), limit = psx_mod_read_word(ARRAY_LIMIT);
    for (int i = 0; i < s_draw_count; ++i) n += s_draw[i].has_item && fixed_model(s_draw[i].item);
    if (!n || array < 0x80000000u || at < array || limit > 0x80200000u) return;
    while (at < limit && psx_mod_read_byte(at + 0x48) != 0xFF) at += SPYRO_MP_SPARX;
    if (at + (n + 1) * SPYRO_MP_SPARX > limit) return;
    s_tail_at = at;
    s_tail_size = (n + 1) * SPYRO_MP_SPARX;
    read_ram(at, s_tail, s_tail_size);
    for (int i = 0; i < s_draw_count; ++i) {
        if (!s_draw[i].has_item || !fixed_model(s_draw[i].item)) continue;
        write_ram(at, s_draw[i].item, SPYRO_MP_SPARX);
        at += SPYRO_MP_SPARX;
    }
    write_ram(at, end, SPYRO_MP_SPARX);
    read_ram(s_tail_at + 0x0C, s_tail_mark, sizeof s_tail_mark);
}

static int s_character;   /* this object pass draws our own character instead of Spyro */
static void draw_sparx(CPUState* cpu) {
    if (!s_sparx_array) return;
    uint32_t at = s_character ? spyro_mp_character_mobys(s_sparx_array) : s_sparx_array;
    int others = 0;
    for (int i = 0; i < s_draw_count; ++i) others |= s_draw[i].character >= 0 && !s_draw[i].hidden;
    for (int i = 0; i < s_draw_count && others; ++i) {
        const int32_t position[3] = { rd32(s_draw[i].block, 0), rd32(s_draw[i].block, 4), rd32(s_draw[i].block, 8) };
        at = spyro_mp_character_other(at, s_draw[i].hidden ? -1 : s_draw[i].character, s_draw[i].pose, position, (uint32_t)rd32(s_draw[i].block, 0x0C));
    }
    for (int i = 0; i < s_draw_count; ++i) {
        if (s_draw[i].has_sparx) {
            write_ram(at, s_draw[i].sparx, SPYRO_MP_SPARX);
            at += SPYRO_MP_SPARX;
            if (rd32(s_draw[i].sparx, 0x34) >> 16 == TYPE_HUNTER) {
                psx_mod_write_word(at - SPYRO_MP_SPARX, 0);
                psx_mod_write_word(at - SPYRO_MP_SPARX + 4, 0);
                at = draw_hunter_parts(at, s_draw[i].sparx);
            }
        }
        if (s_draw[i].has_item && !fixed_model(s_draw[i].item)) {
            write_ram(at, s_draw[i].item, SPYRO_MP_SPARX);
            at += SPYRO_MP_SPARX;
            at = spyro_mp_world_shores_mate(at, s_draw[i].item, s_draw[i].slot, s_draw[i].item_index);
        }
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

/* The primitives of the others go to a buffer of our own. The game sizes its own
 * for one Spyro and never checks its end: in a crowded scene one more ran past it
 * and froze the game. Two halves, as the game draws one while it shows the other. */
#define PRIM_CURSOR 0x80067030u
#define PRIM_END    0x80067034u
#define PRIM_HALF   0x40000u
static uint32_t s_prims;

static uint32_t others_prims(void) {
    static uint32_t last;
    static int half;
    const uint32_t end = psx_mod_read_word(PRIM_END);
    if (end != last) half ^= 1;
    last = end;
    return s_prims + (half ? PRIM_HALF : 0u);
}

/* Our own colours as the network carries them, by part: hue / 5, saturation, brightness. */
static uint8_t s_colour[SPYRO_MP_COLOURS][3];
_Static_assert(SPYRO_MP_COLOURS == OPENPETE_PCOL_MENU_PARTS, "a colour for every row of the menu");

static void set_colour(int part, const int c[3]) {
    s_colour[part][0] = (uint8_t)(openpete_pcol_clamp(c[0], 0, 355) / 5);
    s_colour[part][1] = (uint8_t)openpete_pcol_clamp(c[1], 0, OPENPETE_PCOL_SAT_MAX);
    s_colour[part][2] = (uint8_t)openpete_pcol_clamp(c[2], OPENPETE_PCOL_VAL_MIN, OPENPETE_PCOL_VAL_MAX);
}

/* The engine reads the colours before our DrawSpyro override runs, so our own
 * stays set and only a ghost's draw changes it. */
static void draw_in(const uint8_t c[SPYRO_MP_COLOURS][3]) {
    for (int i = 0; i < OPENPETE_PCOL_PARTS; i++) g_mp_api->player_part_colour(g_self, i, c[i][0] * 5, c[i][1], c[i][2]);
}

/* The colours come from the config, or from the Customize pages while
 * they are open. What a page showed last stays until the config itself changes:
 * it is saved on leaving the page and read back a moment later. */
static void colour_tick(void) {
    static const char* const KEY[SPYRO_MP_COLOURS] = { NULL, "player.belly", "player.wings", "player.horns", "player.crest",
                                                       "player.tail", "player.flame", "player.name_colour" };
    static int saved[SPYRO_MP_COLOURS][3];
    static unsigned n;
    int c[SPYRO_MP_COLOURS][3];
    if (g_mp_api->menu_part_colour(g_self, 0, c[0])) {
        for (int i = 0; i < SPYRO_MP_COLOURS; i++)
            if (g_mp_api->menu_part_colour(g_self, i, c[i])) set_colour(i, c[i]);
        return;
    }
    if (n++ % 30u) return;
    const char* e = getenv("SPYRO_MP_COLOUR");   /* tests: "hue,saturation,brightness" per part, with '/' between them */
    for (int i = 0; i < SPYRO_MP_COLOURS; i++) {
        char text[24];
        c[i][0] = 0; c[i][1] = i == OPENPETE_PCOL_NAME ? 0 : 100; c[i][2] = 100;
        if (KEY[i]) {
            g_mp_api->config_str(g_self, KEY[i], "", text, sizeof text);
            sscanf(text, "%d,%d,%d", &c[i][0], &c[i][1], &c[i][2]);
        } else {
            c[i][0] = (int)g_mp_api->config_int(g_self, "player.hue", 0);
            c[i][1] = (int)g_mp_api->config_int(g_self, "player.saturation", 100);
            c[i][2] = (int)g_mp_api->config_int(g_self, "player.brightness", 100);
        }
        if (!e) continue;
        sscanf(e, "%d,%d,%d", &c[i][0], &c[i][1], &c[i][2]);
        if ((e = strchr(e, '/'))) e++;
    }
    if (memcmp(c, saved, sizeof c) == 0) return;
    memcpy(saved, c, sizeof c);
    for (int i = 0; i < SPYRO_MP_COLOURS; i++) set_colour(i, c[i]);
}

static int s_others_drawn;
static uint8_t s_hit_pose[10];
static int s_struck;
static void draw_others(CPUState* cpu);

/* Scenes that draw Spyro without the object pass: the title and the flight between
 * levels. A character takes his place there too. */
static int draw_instead(CPUState* cpu) {
    if (s_inside || s_character || !spyro_mp_character_shown() || !s_sparx_array) return 0;
    g_mp_api->player_draw_hidden(g_self, 1);
    g_mp_api->base(cpu);
    g_mp_api->player_draw_hidden(g_self, 0);
    s_character = 1;
    const int count = s_draw_count;
    s_draw_count = 0;
    const uint32_t cursor = psx_mod_read_word(PRIM_CURSOR);
    if (s_prims) psx_mod_write_word(PRIM_CURSOR, others_prims());
    draw_sparx(cpu);
    if (s_prims) psx_mod_write_word(PRIM_CURSOR, cursor);
    s_draw_count = count;
    s_character = 0;
    return 1;
}

/* The engine's own DrawSpyro hook dispatches the address again, so this runs
 * inside itself. Only the outer call may draw the others: a second copy hides
 * behind the first, but its flame and shadow add up. */
static void on_draw_spyro(CPUState* cpu) {
    static int running;
    if (running) { g_mp_api->base(cpu); return; }
    const uint32_t ra = cpu->ra;
    const int roll = !s_inside && ra == SPYRO_MP_DRAW_RA ? spyro_mp_interaction_roll() : 0;
    const uint32_t roll_addr = SPYRO_MP_BLOCK_ADDR + 0x10;
    const uint8_t original = roll ? psx_mod_read_byte(roll_addr) : 0;
    if (roll) psx_mod_write_byte(roll_addr, (uint8_t)(original + roll));
    const int hurt = s_struck && !s_inside && ra == SPYRO_MP_DRAW_RA;
    uint8_t saved[sizeof s_hit_pose];
    if (hurt) {
        read_ram(SPYRO_MP_BLOCK_ADDR + 0x14, saved, sizeof saved);
        write_ram(SPYRO_MP_BLOCK_ADDR + 0x14, s_hit_pose, sizeof s_hit_pose);
    }
    running = 1;
    if (!draw_instead(cpu)) g_mp_api->base(cpu);
    running = 0;
    if (hurt) write_ram(SPYRO_MP_BLOCK_ADDR + 0x14, saved, sizeof saved);
    if (roll) psx_mod_write_byte(roll_addr, original);
    if (s_inside || ra != SPYRO_MP_DRAW_RA) return;
    draw_others(cpu);
}

/* While our Spyro is hidden the pass skips him, and the others with him. The
 * update that follows collect_ghosts can start a load. The ghosts then belong to
 * the level before it. */
static int spyro_visible(uint32_t state);
static void on_object_pass(CPUState* cpu) {
    s_others_drawn = 0;
    if (!spyro_visible(psx_mod_read_word(SPYRO_MP_STATE_ADDR)) || psx_mod_read_word(SPYRO_MP_LEVEL_ADDR) != s_draw_level)
        s_draw_count = 0;
    if (!s_inside) tail_append();
    s_character = !s_inside && spyro_mp_character_shown() && !psx_mod_read_word(SPYRO_MP_HIDDEN);
    if (s_character) spyro_mp_character_pass(cpu, g_mp_api->base);
    else g_mp_api->base(cpu);
    if (!s_inside && !s_others_drawn && psx_mod_read_word(SPYRO_MP_HIDDEN)) draw_others(cpu);
    s_character = 0;
}

static void draw_others(CPUState* cpu) {
    s_others_drawn = 1;
    s_tag_count = 0;
    SpyroMpEffect effects[SPYRO_MP_MAX_PLAYERS + 1];
    int n_effects = 0;
    if (s_local_effect && project_spyro(cpu, &effects[n_effects]))
        effects[n_effects++].effect = s_local_effect;
    if (s_draw_count == 0 && !s_character) {
        spyro_mp_effects_publish(effects, n_effects);
        return;
    }
    s_inside = 1;
    uint8_t saved[SPYRO_MP_BLOCK], saved_shadow[SPYRO_MP_SHADOW], saved_flame[SPYRO_MP_FLAME];
    read_ram(SPYRO_MP_BLOCK_ADDR, saved, SPYRO_MP_BLOCK);
    read_ram(SPYRO_MP_SHADOW_ADDR, saved_shadow, SPYRO_MP_SHADOW);
    read_flame(saved_flame);
    const uint32_t saved_active = psx_mod_read_word(SPYRO_MP_FLAME_ADDR + FLAME_ACTIVE_OFF);
    const uint32_t cursor = psx_mod_read_word(PRIM_CURSOR);
    if (s_prims) psx_mod_write_word(PRIM_CURSOR, others_prims());
    for (int i = 0; i < s_draw_count; ++i) {
        /* With a character, Spyro is drawn without his model: his shadow and his flame hang from that draw. */
        const int character = s_draw[i].character >= 0, no_flame = character && (s_draw[i].pose[5] & MP_POSE_NO_FLAME);
        g_mp_api->player_draw_hidden(g_self, character);
        write_ram(SPYRO_MP_BLOCK_ADDR, s_draw[i].block, SPYRO_MP_BLOCK);
        /* Our ghosts join the normal body pass. The sender's depth would
         * select the reflected transform without the matching Z offset. */
        psx_mod_write_word(SPYRO_MP_BLOCK_ADDR + SPYRO_MP_REFLECTION_DEPTH, 0);
        write_ram(SPYRO_MP_SHADOW_ADDR, s_draw[i].shadow, SPYRO_MP_SHADOW);
        write_flame(s_draw[i].flame);
        if (no_flame) psx_mod_write_word(SPYRO_MP_FLAME_ADDR + FLAME_ACTIVE_OFF, 0);
        else write_flame_active(s_draw[i].flame);
        if (!s_draw[i].hidden) {
            g_mp_api->player_draw_far(g_self, 1);
            draw_in(s_draw[i].colour);
            g_mp_api->call(cpu, SPYRO_MP_DRAW_SPYRO);
            g_mp_api->player_draw_far(g_self, 0);
        }
        if (project_spyro(cpu, &effects[n_effects])) {
            if (s_draw_tags) mark_tag(&effects[n_effects], s_draw[i].name, s_draw[i].colour[OPENPETE_PCOL_NAME]);
            if (s_draw[i].effect) effects[n_effects++].effect = s_draw[i].effect;
        }
        if (s_draw[i].hidden) continue;
        g_mp_api->call(cpu, SPYRO_MP_DRAW_SHADOW);
        if (!no_flame) g_mp_api->call(cpu, SPYRO_MP_DRAW_FLAME);
    }
    g_mp_api->player_draw_hidden(g_self, 0);
    draw_in(s_colour);
    write_ram(SPYRO_MP_BLOCK_ADDR, saved, SPYRO_MP_BLOCK);
    write_ram(SPYRO_MP_SHADOW_ADDR, saved_shadow, SPYRO_MP_SHADOW);
    write_flame(saved_flame);
    psx_mod_write_word(SPYRO_MP_FLAME_ADDR + FLAME_ACTIVE_OFF, saved_active);
    draw_sparx(cpu);
    if (s_prims) psx_mod_write_word(PRIM_CURSOR, cursor);
    spyro_mp_effects_publish(effects, n_effects);
    if (s_character) g_mp_api->player_draw_hidden(g_self, 1);
    s_inside = 0;
}

/* ---- title screen -------------------------------------------------------- */

#define TITLE_OVERLAY      34u
#define BREEZE_OVERLAY     17u
#define BREEZE_HUD         0x800711D0u
#define ZEPHYR_OVERLAY     18u
#define ZEPHYR_HUD         0x8006F7D8u
#define CAMERA_MOVE        0x8001F24Cu /* from one point to another, for a script */
#define TITLE_CARD_LINE    0x80077E3Cu
#define TITLE_THUMBNAIL    0x80079CA8u
#define TITLE_SPRITE       0x80079878u
#define TITLE_LOAD_IMAGE   0x800559F8u

/* The owner's edited 320x104 frame, split into the two native sprites
 * and indexed against the title CLUT. Each 160-pixel row is 80 VRAM words. */
enum { TITLE_FRAME_WORDS = 80, TITLE_FRAME_HEIGHT = 104,
       TITLE_FRAME_HALF_BYTES = TITLE_FRAME_WORDS * TITLE_FRAME_HEIGHT * 2 };
static const uint8_t kTitleFrame[] = {
#embed "title_frame.idx"
};
_Static_assert(sizeof kTitleFrame == 2 * TITLE_FRAME_HALF_BYTES, "invalid title frame");
static const uint16_t kTitleFrameRects[2][4] = {
    {512, 352, TITLE_FRAME_WORDS, TITLE_FRAME_HEIGHT},
    {640, 352, TITLE_FRAME_WORDS, TITLE_FRAME_HEIGHT}
};
static uint32_t s_title_frame_data;
static int s_title_frame_uploaded;
#define TITLE_SCREEN       0x80067E04u
#define TITLE_FRAMES       0x80067E10u
#define TITLE_IDLE         0x80067E18u
#define TITLE_PC_IDLE      13u

#define RAW_START    0x0008u
#define RAW_UP       0x0010u
#define RAW_RIGHT    0x0020u
#define RAW_DOWN     0x0040u
#define RAW_LEFT     0x0080u
#define RAW_TRIANGLE 0x1000u
#define RAW_CIRCLE   0x2000u
#define RAW_CROSS    0x4000u

enum { TITLE_NEW, TITLE_LOAD, TITLE_ROOM, TITLE_SETTINGS, TITLE_ENTRIES };
enum { TITLE_STARTUP, TITLE_HOME, TITLE_FILES, TITLE_WAIT, TITLE_ERROR, TITLE_TIMEOUT, TITLE_LAUNCH, TITLE_MODS };
static volatile int s_title_view;
static volatile int s_title_cursor;
static volatile int s_title_join;
static volatile int s_title_started;
static volatile int s_title_blink;
static volatile int s_title_file;
static SpyroMpSaveSlot s_title_slots[MP_SAVE_SLOTS];
static char s_title_level[MP_SAVE_SLOTS][28];
static double s_join_deadline;

int spyro_mp_freecam;

/* The engine's free camera, for /fc. */
void spyro_mp_freecam_set(int on) {
    if (spyro_mp_freecam == on) return;
    const openpete_mod_hc_t h = g_mp_api->host_control_find(g_self, "freecam");
    if (g_mp_api->host_control_set_num(g_self, h, on) == 0) spyro_mp_freecam = on;
}

#define TITLE_SPYRO_CLASS 0   /* the title scene numbers its own classes: 0 is Spyro */
static int on_title(void) { return psx_mod_read_word(SPYRO_MP_STATE_ADDR) == SPYRO_MP_STATE_TITLE; }

static void title_select(int retry) {
    if (spyro_mp_save_scan(s_title_slots) != 0) {
        s_title_view = TITLE_ERROR;
        return;
    }
    for (int i = 0; i < MP_SAVE_SLOTS; ++i) {
        s_title_level[i][0] = 0;
        if (s_title_slots[i].state == MP_SAVE_VALID)
            spyro_mp_save_level_name(s_title_slots[i].level, s_title_level[i], sizeof s_title_level[i]);
    }
    if (!retry) {
        s_title_file = 0;
        for (int i = 0; i < MP_SAVE_SLOTS; ++i) {
            if (s_title_slots[i].state == MP_SAVE_VALID) {
                s_title_file = i;
                break;
            }
        }
    }
    s_title_view = TITLE_FILES;
}

static void title_launch(CPUState* cpu, int slot) {
    if (spyro_mp_save_load(cpu, slot) != 0) {
        s_title_view = TITLE_ERROR;
        return;
    }
    spyro_mp_world_reset();
    s_title_view = TITLE_LAUNCH;
}

static void leave_server(const char* reason) {
    g_mp_api->log(g_self, OP_MOD_LOG_INFO, "leaving session: %s (title view %d, mods %d, slot %d)",
                  reason, s_title_view, spyro_mp_mods_stage(), spyro_mp_net_my_slot());
    if (s_joined) spyro_mp_net_close_room();
    s_joined = 0;
}

static void title_request_join(void) {
    read_settings(1);   /* applied a moment ago */
    s_joined = 1;
    spyro_mp_net_restart();
    spyro_mp_net_request_card();
    spyro_mp_mods_join();
    s_join_deadline = spyro_mp_net_now() + 30.0;   /* finding the room and its host included */
    g_mp_api->log(g_self, OP_MOD_LOG_INFO, "join requested from title");
    s_title_view = TITLE_WAIT;
}

static void title_join(CPUState* cpu) {
    const int host_slot = spyro_mp_net_card_file();
    g_mp_api->log(g_self, OP_MOD_LOG_INFO, "join: mods and host card ready, loading file %d", host_slot);
    if (host_slot == SPYRO_MP_CARD_NEW_GAME) {
        title_launch(cpu, -1);
        return;
    }
    if (spyro_mp_save_scan(s_title_slots) != 0) {
        s_title_view = TITLE_ERROR;
        return;
    }
    if (host_slot >= 0 && host_slot < MP_SAVE_SLOTS) {
        if (s_title_slots[host_slot].state == MP_SAVE_VALID)
            title_launch(cpu, host_slot);
        else
            s_title_view = TITLE_ERROR;
        return;
    }
    int invalid = 0;
    for (int i = 0; i < MP_SAVE_SLOTS; ++i) {
        if (s_title_slots[i].state == MP_SAVE_VALID) {
            title_launch(cpu, i);
            return;
        }
        invalid |= s_title_slots[i].state == MP_SAVE_INVALID;
    }
    if (invalid) s_title_view = TITLE_ERROR;
    else title_launch(cpu, -1);
}

/* The moveset changes what the game has just read. pad_filter would act a tick
 * later, and the game would see every press for one tick before it is hidden. */
static void moveset_pad(void) {
    enum { PAD = 0x800683A0u, SAMPLES = 0x80067018u };   /* held, pressed, released; then one of each per vblank */
    static uint32_t shown;                               /* what the game saw held in the last tick */
    #define SWAPPED(v) (((v) & 0xFFu) << 8 | ((v) >> 8 & 0xFFu))   /* the game keeps the pad word's bytes the other way round */
    uint32_t hide = 0, press = 0;
    const uint32_t edge = psx_mod_read_word(PAD + 4), held = psx_mod_read_word(PAD) | edge;
    spyro_mp_character_pad(SWAPPED(held), SWAPPED(edge), &hide, &press);
    hide = SWAPPED(hide);
    press = SWAPPED(press);
    const uint32_t now = (held & ~hide) | press, begins = press & ~shown, ends = shown & ~now;
    shown = now;
    if (!hide && !press && !(ends & ~psx_mod_read_word(PAD + 8))) return;
    uint32_t n = psx_mod_read_word(SAMPLES);
    if (n > 4) n = 4;
    for (uint32_t i = 0; i <= n; ++i) {
        const uint32_t at = PAD + 16 * i, first = i < 2;   /* the totals and the first sample */
        psx_mod_write_word(at, (psx_mod_read_word(at) & ~hide) | press);
        psx_mod_write_word(at + 4, (psx_mod_read_word(at + 4) & ~hide) | (first ? begins : 0));
        psx_mod_write_word(at + 8, (psx_mod_read_word(at + 8) & ~hide & ~press) | (first ? ends : 0));
    }
    #undef SWAPPED
}

static void on_read_pad(CPUState* cpu) {
    g_mp_api->base(cpu);
    spyro_mp_speedway_pad();
    static int filtering;
    if (!on_title()) {
        s_title_frame_uploaded = 0;
        s_title_cursor = TITLE_NEW;
        s_title_view = TITLE_STARTUP;
        s_title_started = 0;
        uint32_t block = 0;
        spyro_mp_room_input(g_self, &block);
        if (block != 0xFFFFu) {
            uint32_t menu_block = 0;
            spyro_mp_menu_pad(~g_mp_api->pad_unfiltered(g_self) & 0xFFFFu & ~block, &menu_block);
            block |= menu_block;
        }
        block |= spyro_mp_flight_block();   /* /ff reads these itself */
        moveset_pad();
        if (block) { g_mp_api->pad_filter(g_self, 0, block, 2); filtering = 1; }
        else if (filtering) { g_mp_api->pad_filter(g_self, 0, 0, 0); filtering = 0; }
        return;
    }

    spyro_mp_freecam_set(0);
    uint32_t room_block = 0;
    spyro_mp_room_input(g_self, &room_block);   /* closes the chat here */
    const uint32_t raw = ~g_mp_api->pad_unfiltered(g_self) & 0xFFFFu;
    static uint32_t prev;
    const uint32_t edge = raw & ~prev;
    prev = raw;
    const uint32_t ph = psx_mod_read_word(SPYRO_MP_TITLE_PHASE);
    const uint32_t sub = psx_mod_read_word(SPYRO_MP_TITLE_PHASE + 4);
    const uint32_t frames = psx_mod_read_word(TITLE_FRAMES);
    const int join = spyro_mp_net_is_join();
    if (join != s_title_join) {
        s_title_join = join;
        s_title_cursor = TITLE_NEW;
        if (s_title_view != TITLE_STARTUP && s_title_view != TITLE_LAUNCH)
            s_title_view = TITLE_HOME;
    }
    uint32_t press = 0, block = 0;
    s_title_blink = (frames & 15u) < 11u;

    if (s_title_view == TITLE_STARTUP) {
        spyro_mp_save_forget_slot();
        if (ph == 0 && sub == 2) {
            block = RAW_TRIANGLE | RAW_START | RAW_CROSS | RAW_LEFT | RAW_RIGHT;
            /* After 900 idle ticks the title would play a demo. */
            psx_mod_write_word(TITLE_IDLE, 0);
            if (edge & (RAW_START | RAW_CROSS)) s_title_started = 1;
            if (s_title_started && (frames & 2)) press = RAW_CROSS;
        }
        if (s_title_started && psx_mod_read_word(TITLE_SCREEN) == 1) {
            /* The opening native frame has been prepared. Park before its
             * card state calls any probe or presents a create/format dialog. */
            psx_mod_write_word(SPYRO_MP_TITLE_PHASE + 4, TITLE_PC_IDLE);
            s_title_view = TITLE_HOME;
            block = 0xffffu;
            press = 0;
        }
    } else {
        block = 0xffffu;
        const int confirm = (edge & (RAW_START | RAW_CROSS)) != 0;
        const int back = (edge & (RAW_TRIANGLE | RAW_CIRCLE)) != 0;
        /* During a change out of Join, wait for the update hook to restore
         * the local ports before letting the title read any file. */
        if (!join && spyro_mp_net_guest_card()) {
            s_title_view = TITLE_HOME;
        } else if (s_title_view == TITLE_WAIT) {
            if (back || spyro_mp_net_now() >= s_join_deadline) {
                leave_server((edge & RAW_CIRCLE) ? "Circle while joining" :
                             (edge & RAW_TRIANGLE) ? "Triangle while joining" : "join timed out");
                s_title_view = back ? TITLE_HOME : TITLE_TIMEOUT;
            } else if (spyro_mp_mods_stage() == MODS_ASK) {
                s_title_view = TITLE_MODS;
            } else if (spyro_mp_mods_stage() == MODS_FAIL) {
                leave_server("could not load room mods");
                s_title_view = TITLE_TIMEOUT;
            } else if (spyro_mp_net_card_ready() && spyro_mp_mods_stage() == MODS_READY) {
                title_join(cpu);
            } else {
                static int seen;
                int at, of;
                const int grown = spyro_mp_mods_progress(&at, &of);
                if (grown != seen) s_join_deadline = spyro_mp_net_now() + 30.0;   /* a big one takes as long as it takes */
                seen = grown;
            }
        } else if (s_title_view == TITLE_MODS) {
            if (back || spyro_mp_mods_stage() != MODS_ASK) {
                leave_server(back ? "declined room mods" : "mod offer expired");
                s_title_view = back ? TITLE_HOME : TITLE_TIMEOUT;
            } else if (confirm) {
                spyro_mp_mods_accept();
                s_join_deadline = spyro_mp_net_now() + 30.0;
                s_title_view = TITLE_WAIT;
            }
        } else if (s_title_view == TITLE_ERROR || s_title_view == TITLE_TIMEOUT) {
            if (back) s_title_view = TITLE_HOME;
            else if (confirm && join) title_request_join();
            else if (confirm) title_select(1);
        } else if (s_title_view == TITLE_FILES) {
            if (edge & (RAW_DOWN | RAW_RIGHT)) s_title_file = (s_title_file + 1) % MP_SAVE_SLOTS;
            if (edge & (RAW_UP | RAW_LEFT)) s_title_file = (s_title_file + MP_SAVE_SLOTS - 1) % MP_SAVE_SLOTS;
            if (back) s_title_view = TITLE_HOME;
            else if (confirm && s_title_slots[s_title_file].state != MP_SAVE_EMPTY)
                title_launch(cpu, s_title_file);
        } else if (s_title_view == TITLE_HOME) {
            /* New Game over Load Game in the frame, and Room Setup beside
             * Settings under it. */
            const int at = s_title_cursor, last = join ? TITLE_NEW : TITLE_LOAD;
            if (edge & RAW_DOWN) s_title_cursor = at < last ? at + 1 : at == last ? TITLE_ROOM : TITLE_NEW;
            if (edge & RAW_UP) s_title_cursor = at >= TITLE_ROOM ? last : at > TITLE_NEW ? at - 1 : TITLE_ROOM;
            if ((edge & (RAW_LEFT | RAW_RIGHT)) && at >= TITLE_ROOM)
                s_title_cursor = at == TITLE_ROOM ? TITLE_SETTINGS : TITLE_ROOM;
            if (confirm) switch (s_title_cursor) {
                case TITLE_NEW:
                    if (join) title_request_join();
                    else title_launch(cpu, -1);
                    break;
                case TITLE_LOAD: title_select(0); break;
                case TITLE_ROOM: g_mp_api->menu_open(g_self, "room"); break;
                case TITLE_SETTINGS: g_mp_api->menu_open(g_self, "settings"); break;
            }
        }
    }
    if (press || block) { g_mp_api->pad_filter(g_self, press, block, 2); filtering = 1; }
    else if (filtering) { g_mp_api->pad_filter(g_self, 0, 0, 0); filtering = 0; }
}

static void on_title_native_text(CPUState* cpu) {
    if (on_title() && (s_title_started || s_title_view != TITLE_STARTUP)) cpu->v0 = 0;
    else g_mp_api->base(cpu);
}

static void on_title_native_sprite(CPUState* cpu) {
    /* The first three IDs are pieces of the original frame. The PC UI
     * supplies all labels over it. */
    const uint32_t sprite = cpu->a2 & 0xffu;
    if (sprite >= 1 && sprite <= 2 && on_title() && s_title_frame_data && !s_title_frame_uploaded) {
        const CPUState saved = *cpu;
        for (unsigned i = 0; i < 2; ++i) {
            cpu->a0 = s_title_frame_data + i * sizeof kTitleFrameRects[0];
            cpu->a1 = s_title_frame_data + sizeof kTitleFrameRects + i * TITLE_FRAME_HALF_BYTES;
            g_mp_api->call(cpu, TITLE_LOAD_IMAGE);
        }
        *cpu = saved;
        s_title_frame_uploaded = 1;
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "uploaded the edited title frame");
    }
    if (sprite <= 2u) g_mp_api->base(cpu);
    else on_title_native_text(cpu);
}

static void title_text(const openpete_present_ctx_t* ctx, float y, float cap, int selected, const char* text) {
    g_mp_api->draw_text_centered(ctx->aspect * .5f, y, cap, selected ? 0xA09020u : 0x665020u, spyro_mp_tr(text));
}

/* Half the change in the frame's interior height (20 texture rows). */
static const float kTitlePanelTextOffset = .040f;

/* Icon centres are horizontal offsets from the window centre, in window
 * heights. The ImGui layer uses the same positions as the gold captions. */
int spyro_mp_title_prompt(float* y, float* cap, float icons[2]) {
    const int view = s_title_view;
    const int retry = view == TITLE_ERROR || view == TITLE_TIMEOUT || view == TITLE_MODS;
    if (!retry && view != TITLE_WAIT && view != TITLE_FILES) return 0;
    *y = (view == TITLE_FILES ? .283f : .226f) + kTitlePanelTextOffset;
    *cap = .027f;
    icons[0] = retry ? -.210f : -.088f;
    icons[1] = .032f;
    if (view == TITLE_MODS) { icons[0] = -.225f; icons[1] = .042f; }   /* a longer word */
    return retry ? 2 : 1;
}

static void draw_title_prompt(const openpete_present_ctx_t* ctx) {
    float y, cap, icons[2];
    const int count = spyro_mp_title_prompt(&y, &cap, icons);
    for (int i = 0; i < count; ++i)
        g_mp_api->draw_text(ctx->aspect * .5f + icons[i] + cap * .72f, y, cap,
                            0xA09020u, spyro_mp_tr(count == 2 && i == 0 ? (s_title_view == TITLE_MODS ? "DOWNLOAD" : "TO RETRY") : "TO RETURN"));
}

static void draw_title_entries(const openpete_present_ctx_t* ctx) {
    const int view = s_title_view;
    if (view == TITLE_STARTUP || view == TITLE_LAUNCH) {
        if (view == TITLE_LAUNCH) title_text(ctx, .15f + kTitlePanelTextOffset, .046f, 1, "LOADING...");
        return;
    }
    if (view == TITLE_WAIT || view == TITLE_ERROR || view == TITLE_TIMEOUT) {
        const char* message = "UNABLE TO LOAD SAVE DATA";
        char getting[48];
        if (view == TITLE_WAIT) message = "WAITING FOR HOST...";
        if (view == TITLE_WAIT && spyro_mp_mods_stage() == MODS_GET) {
            int at, of;
            spyro_mp_mods_progress(&at, &of);
            snprintf(getting, sizeof getting, spyro_mp_tr("DOWNLOADING MODS %d/%d"), at, of);
            message = getting;
        }
        if (view == TITLE_WAIT && (spyro_mp_mods_stage() == MODS_APPLY || spyro_mp_mods_stage() == MODS_READY)) message = "LOADING...";
        if (view == TITLE_TIMEOUT) message = "UNABLE TO JOIN SERVER";
        title_text(ctx, .124f + kTitlePanelTextOffset, .039f, 1, message);
        draw_title_prompt(ctx);
        return;
    }
    if (view == TITLE_MODS) {
        char names[3][24], line[88];
        const int n = spyro_mp_mods_lacking(names);
        title_text(ctx, .052f + kTitlePanelTextOffset, .034f, 1, "THIS ROOM USES MODS");
        for (int i = 0; i < n && i < 3; ++i) {
            if (i == 2 && n > 3) snprintf(line, sizeof line, spyro_mp_tr("AND %d MORE"), n - 2);
            else snprintf(line, sizeof line, "%s", names[i]);
            title_text(ctx, .102f + kTitlePanelTextOffset + .038f * i, .026f, 0, line);
        }
        draw_title_prompt(ctx);
        return;
    }
    if (view == TITLE_FILES) {
        title_text(ctx, .052f + kTitlePanelTextOffset, .036f, 1, "LOAD GAME");
        for (int i = 0; i < MP_SAVE_SLOTS; ++i) {
            char line[48];
            const int state = s_title_slots[i].state;
            snprintf(line, sizeof line, spyro_mp_tr("FILE %d   %s"), i + 1,
                     state == MP_SAVE_VALID ? (s_title_level[i][0] ? s_title_level[i] : spyro_mp_tr("SAVED GAME")) :
                     spyro_mp_tr(state == MP_SAVE_EMPTY ? "EMPTY" : "UNREADABLE"));
            title_text(ctx, .115f + kTitlePanelTextOffset + .06f * i, .033f,
                       s_title_file == i && s_title_blink, line);
        }
        draw_title_prompt(ctx);
        return;
    }

    /* The entries fill the frame's interior, whose middle is at .213. The one
     * under the cursor grows and breathes. */
    static float grow[2];
    static double before;
    const double now = spyro_mp_net_now();
    const float ease = now - before > .25 ? 1.f : (float)(1. - exp(-14. * (now - before)));
    before = now;
    for (int i = 0; i < (s_title_join ? 1 : 2); ++i) {
        const int on = s_title_cursor == TITLE_NEW + i;
        grow[i] += ((on ? 1.f : 0.f) - grow[i]) * ease;
        const float cap = .062f + grow[i] * (.012f + .0015f * sinf((float)fmod(now, 6.2831853 / 4.) * 4.f));
        const float middle = s_title_join ? .213f : i ? .272f : .154f;
        title_text(ctx, middle - cap * .5f, cap, on, s_title_join ? "JOIN TO SERVER" : i ? "LOAD GAME" : "NEW GAME");
    }
}

/* Room Setup and Settings are ours, not the game's: spyro_mp_menu.c draws
 * them in the menu font. Returns 0 when the title shows something else, else
 * 1 + the entry lit by the cursor (0 Room Setup, 1 Settings, 2 neither). */
int spyro_mp_title_options(void) {
    if (s_title_view != TITLE_HOME) return 0;   /* read on the render thread: no guest memory */
    const int cursor = s_title_cursor;
    return cursor < TITLE_ROOM ? 3 : 1 + cursor - TITLE_ROOM;
}

/* ---- once a tick --------------------------------------------------------- */

/* ---- carried and spat objects -------------------------------------------- */

#define MOUTH_MOBY   0x8006A138u /* the object being bitten, carried or spat */
#define MOUTH_STATE  0x8006A15Cu /* 1 and 2 bite, 3 carries, 4 spits */
enum { ITEM_TICKS = 300, ITEM_STILL = 20 };

static uint32_t moby_index(uint32_t m) { return (m - psx_mod_read_word(SPYRO_MP_MOBYS_PTR)) / SPYRO_MP_SPARX; }

static void publish_ride_moby(SpyroMpSnapshot* me, uint32_t ride) {
    read_ram(ride + 0x0C, me->item, SPYRO_MP_ITEM);
    me->item[0x4C - 0x0C] = RIDE_DISTANCE;
    me->item_index = (uint16_t)moby_index(ride);
}

static void publish_ride(SpyroMpSnapshot* me) {
    const uint32_t array = psx_mod_read_word(SPYRO_MP_MOBYS_PTR);
    if (!me->visible || array < 0x80000000u || !psx_mod_read_byte(CHALLENGE_ON)) return;
    uint32_t ride = 0;
    if (me->level == LEVEL_CANYON) {
        const uint32_t m = array + CANYON_FLYER * SPYRO_MP_SPARX;
        if (moby_kind(m) == TYPE_FLYER && psx_mod_read_byte(m + 0x48) == 1) ride = m;
    } else {
        const uint32_t hunter = array + ICY_HUNTER * SPYRO_MP_SPARX;
        if (moby_kind(hunter) != TYPE_HUNTER || psx_mod_read_byte(hunter + 0x48) != 2) return;
        read_ram(hunter + 0x0C, me->sparx + 0x0C, SPYRO_MP_ITEM);
        me->sparx[0x4C] = RIDE_DISTANCE;
        uint32_t m = psx_mod_read_word(MOBYS_SPAWNED);
        if (m < array) return;
        for (int i = 0; i < 0x100 && psx_mod_read_byte(m + 0x48) != 0xFF; ++i, m += SPYRO_MP_SPARX) {
            const uint32_t part = psx_mod_read_byte(m + 0x48);
            /* Another 28C, in state 1, belongs to Hunter. */
            if (moby_kind(m) == TYPE_GLIDER && !part) ride = m;
            if (moby_kind(m) == TYPE_HUNTER_PART && part < 4) read_ram(m + 0x3C, me->sparx, 8);
        }
    }
    if (ride && psx_mod_read_byte(ride + 0x4C)) publish_ride_moby(me, ride);
}

/* What an NPC gives at the end of a dialogue, an orb or a talisman, is spawned
 * by the talk state (0x80016BF8, 0x80016FB8) on this client alone: show it to the
 * others. Its parent is the NPC, or 0xFF from moby 255 on. An orb ends as a second
 * one in state 0, which only the local camera frames. Before a talisman appears,
 * trails close in on the spot: send it with their type (0x80016DD0). */
#define TALK_GIFT  0x80066F94u  /* type it gives, 0 = nothing */
#define TALK_NPC   0x80066F78u
#define TALK_PHASE 0x80067134u  /* 3 = orb, 4 = talisman */
#define TALK_TIMER 0x80067130u
#define TYPE_ORB   0x71u
#define TYPE_TRAIL 0x81u
static int publish_gift(SpyroMpSnapshot* me) {
    const uint32_t gift = psx_mod_read_word(TALK_GIFT);
    const uint32_t array = psx_mod_read_word(SPYRO_MP_MOBYS_PTR);
    uint32_t m = psx_mod_read_word(MOBYS_SPAWNED);
    const uint32_t npc = psx_mod_read_word(TALK_NPC), phase = psx_mod_read_word(TALK_PHASE);
    if (me->game_state != 1 || !me->visible || !gift || array < 0x80000000u || m < array || npc < array) return 0;
    if (phase != 3 && phase != 4) return 0;
    const uint32_t n = (npc - array) / SPYRO_MP_SPARX, parent = n < 0xFF ? n : 0xFF;
    const uint32_t timer = psx_mod_read_word(TALK_TIMER);
    if (phase == 4 && timer >= 0x14 && timer < 0x51) {
        for (uint32_t k = 0; k < 2; ++k)
            wr32(me->item, 4 * k, ((int32_t)psx_mod_read_word(npc + 0x0C + 4 * k) * 7 + rd32(me->block, 4 * k) * 9) >> 4);
        wr32(me->item, 8, rd32(me->block, 8) + 0x1C0);
        wr32(me->item, 0x28, (int32_t)(TYPE_TRAIL << 16));
        me->item[0x3C] = timer >= 0x48;   /* the last ones are on their way: no more */
        me->item_index = 0xFFFF;
        return 1;
    }
    for (int i = 0; i < 0x100 && psx_mod_read_byte(m + 0x48) != 0xFF; ++i, m += SPYRO_MP_SPARX) {
        const uint32_t state = psx_mod_read_byte(m + 0x48);
        if (moby_kind(m) != gift || state >= 0x80 || (gift == TYPE_ORB && state != 1) ||
            psx_mod_read_byte(m + 0x3A) != parent || !psx_mod_read_byte(m + 0x4C)) continue;
        read_ram(m + 0x0C, me->item, SPYRO_MP_ITEM);
        me->item_index = (uint16_t)moby_index(m);
        return 1;
    }
    return 0;
}

/* Follow the object from the mouth until it lands, breaks or stops. */
static void publish_item(SpyroMpSnapshot* me) {
    static uint32_t item, type, pos[3];
    static int ticks, still;
    const uint32_t array = psx_mod_read_word(SPYRO_MP_MOBYS_PTR), mouth = psx_mod_read_word(MOUTH_STATE);
    const uint32_t held = psx_mod_read_word(MOUTH_MOBY);
    if (publish_gift(me)) return;
    if (me->level == LEVEL_ICY || me->level == LEVEL_CANYON) { item = 0; publish_ride(me); return; }
    const uint32_t car = me->level == LEVEL_SHORES && me->visible ? spyro_mp_world_shores_ride() : 0;
    if (car) {
        int32_t seat[3];
        uint8_t yaw;
        item = 0;
        publish_ride_moby(me, car);
        if (!spyro_mp_world_shores_seat(seat, &yaw)) return;
        for (int k = 0; k < 3; ++k) {
            wr32(me->shadow, 4 + 4 * k, rd32(me->shadow, 4 + 4 * k) + seat[k] - rd32(me->block, 4 * k));
            wr32(me->block, 4 * k, seat[k]);
        }
        me->block[0x0E] = yaw;
        me->visible = 1;
        return;
    }
    if (!me->visible || !me->level || spyro_mp_world_shares_items(me->level)) { item = 0; return; }
    if ((mouth == 3 || mouth == 4) && array >= 0x80000000u && held >= array &&
        held < array + 0x400u * SPYRO_MP_SPARX && (held - array) % SPYRO_MP_SPARX == 0) {
        if (item != held) type = psx_mod_read_word(held + 0x34) >> 16;
        item = held;
        ticks = still = 0;
    }
    if (!item) return;
    int moved = 0;
    for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t v = psx_mod_read_word(item + 0x0C + 4 * k);
        moved |= v != pos[k];
        pos[k] = v;
    }
    still = moved ? 0 : still + 1;
    if (item < array || psx_mod_read_word(item + 0x34) >> 16 != type || psx_mod_read_byte(item + 0x48) >= 0x80 ||
        ++ticks > ITEM_TICKS || (still > ITEM_STILL && mouth != 3)) {
        item = 0;
        return;
    }
    /* In the mouth it has draw distance 0, and the game shows nothing. */
    if (!psx_mod_read_byte(item + 0x4C)) return;
    read_ram(item + 0x0C, me->item, SPYRO_MP_ITEM);
    me->item_index = (uint16_t)moby_index(item);
}

/* A fixed object also exists here, and the world sync may already be moving
 * our copy. Draw the picture only when that copy is somewhere else. */
static int item_shown(const SpyroMpSnapshot* s) {
    const uint32_t array = psx_mod_read_word(SPYRO_MP_MOBYS_PTR), m = array + s->item_index * SPYRO_MP_SPARX;
    const uint32_t fixed = psx_mod_read_word(MOBYS_SPAWNED);
    if (array < 0x80000000u || m < array || m >= fixed || psx_mod_read_word(m + 0x34) >> 16 != rd32(s->item, 0x28) >> 16 ||
        psx_mod_read_byte(m + 0x48) >= 0x80) return 0;
    for (int k = 0; k < 3; ++k)
        if (abs((int32_t)psx_mod_read_word(m + 0x0C + 4u * (uint32_t)k) - rd32(s->item, 4 * k)) > 1500) return 0;
    return 1;
}

/* Whether Spyro stands in the level's own space. Talking (1), a scene (2),
 * a respawn (3) and the pause menu (4) keep him there. A portal (7) flies him
 * out in step 0 and in again in step 4; the steps between load the level and
 * show another scene with his state block. The way into a boss (8) uses the same
 * steps. A whirlwind pad between homeworlds (12) spins him in the air when he
 * leaves and when he arrives; the load itself is state 5. */
static int spyro_visible(uint32_t state) {
    const uint32_t step = psx_mod_read_word(SPYRO_MP_SUBSTATE);
    if (state == 3) return step != 1;
    if (state == 7 || state == 8) return step == 0 || (step == 4 && psx_mod_read_word(SPYRO_MP_SUBTIMER) != 0);
    return state <= 2 || state == 4 || state == 12;
}

static void collect_ghosts(const SpyroMpSnapshot* me, uint32_t state, uint32_t level) {
    s_draw_count = 0;
    s_draw_level = level;
    s_draw_tags = state == 0 || state == 7 || state == 8 || state == 12;
    if (!me->visible || level == 0) { s_tag_count = 0; return; }

    static SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    const double now = spyro_mp_net_now();
    for (int i = 0; i < n && s_draw_count < SPYRO_MP_MAX_PLAYERS; ++i) {
        const SpyroMpPeer* p = &peers[i];
        if (p->cur.level != level || !p->cur.visible) continue;
        Ghost* g = &s_draw[s_draw_count++];
        g->hidden = p->cur.visible == 2;
        memcpy(g->colour, p->cur.colour, sizeof g->colour);
        memcpy(g->block, p->cur.block, SPYRO_MP_BLOCK);
        memcpy(g->shadow, p->cur.shadow, SPYRO_MP_SHADOW);
        memcpy(g->sparx, p->cur.sparx, SPYRO_MP_SPARX);
        memcpy(g->flame, p->cur.flame, SPYRO_MP_FLAME);
        const uint32_t item = (uint32_t)rd32(p->cur.item, 0x28) >> 16;
        g->slot = p->slot;
        g->item_index = p->cur.item_index;
        g->has_item = item && (level == LEVEL_SHORES ? spyro_mp_world_shores_shows(p->slot, p->cur.item_index) : !item_shown(&p->cur));
        if (g->has_item) {
            memset(g->item, 0, 0x0C);
            memcpy(g->item + 0x0C, p->cur.item, SPYRO_MP_ITEM);
        }
        g->effect = now - p->cur_time < 0.18 ? p->cur.effect : 0;
        const uint32_t companion = (uint32_t)rd32(p->cur.sparx, 0x34) >> 16;
        g->character = spyro_mp_character_find(p->cur.look);
        memcpy(g->pose, p->cur.pose, sizeof g->pose);
        if (g->block[0x14] == 15 && getenv("SPYRO_MP_HIT_LOG"))
            fprintf(stdout, "mp peer hurt slot=%d frame=%u clip=%u,%u\n", g->slot, g->block[0x16], g->pose[1], g->pose[3]);
        /* Without that character here, Spyro at least turns round when he spins. */
        if (g->character < 0 && p->cur.attack == MP_ATTACK_SPIN) g->block[0x0E] += (uint8_t)(int64_t)(now * 512);
        g->has_sparx = (companion == 0x78 && !(g->character >= 0 && (g->pose[5] & MP_POSE_NO_SPARX))) || (level == LEVEL_ICY && companion == TYPE_HUNTER);
        memcpy(g->name, p->name, SPYRO_MP_NAME_LEN);
        g->name[SPYRO_MP_NAME_LEN - 1] = 0;
        /* Smooth the position between the last two snapshots. */
        double span = p->cur_time - p->prev_time;
        if (span < 1.0 / 120.0) span = 1.0 / 120.0;
        double a = (now - p->cur_time) / span;
        a = a < 0 ? 0 : (a > 1 ? 1 : a);
        if (!p->prev.visible || p->prev.level != level) a = 1;   /* just arrived */
        for (int k = 0; k < 3; ++k) {
            const int32_t p0 = rd32(p->prev.block, 4 * k), p1 = rd32(p->cur.block, 4 * k);
            wr32(g->block, 4 * k, (int32_t)(p0 + (p1 - p0) * a));
            /* the flame moves with the smoothed Spyro */
            wr32(g->flame, 4 * k, rd32(g->flame, 4 * k) + (rd32(g->block, 4 * k) - p1));
            const int32_t s0 = rd32(p->prev.shadow, 4 + 4 * k), s1 = rd32(p->cur.shadow, 4 + 4 * k);
            wr32(g->shadow, 4 + 4 * k, (int32_t)(s0 + (s1 - s0) * a));
            const int32_t x0 = rd32(p->prev.sparx, 0x0C + 4 * k), x1 = rd32(p->cur.sparx, 0x0C + 4 * k);
            const int32_t i0 = rd32(p->prev.item, 4 * k), i1 = rd32(p->cur.item, 4 * k);
            if (g->has_item && p->prev.item_index == p->cur.item_index && rd32(p->prev.item, 0x28) == rd32(p->cur.item, 0x28))
                wr32(g->item, 0x0C + 4 * k, (int32_t)(i0 + (i1 - i0) * a));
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
        g->slot = -1;
        g->hidden = 0;
        g->character = spyro_mp_character_find(me->look);
        memcpy(g->pose, me->pose, sizeof g->pose);
        memcpy(g->colour, me->colour, sizeof g->colour);
        for (int k = 0; k < SPYRO_MP_COLOURS; k++) g->colour[k][0] = (uint8_t)((g->colour[k][0] + 36) % 72);   /* the opposite hues, to tell them apart */
        g->has_item = rd32(me->item, 0x28) != 0;
        memset(g->item, 0, 0x0C);
        memcpy(g->item + 0x0C, me->item, SPYRO_MP_ITEM);
        wr32(g->item, 0x0C, rd32(me->item, 0) + s_fake_dx);
        g->has_sparx = (me->sparx[0x37] << 8 | me->sparx[0x36]) == 0x78;
        /* debug ghost: its Sparx right above its head, easy to see */
        for (int k = 0; k < 3; ++k) wr32(g->sparx, 0x0C + 4 * k, rd32(g->block, 4 * k) + (k == 2 ? 300 : 0));
        snprintf(g->name, SPYRO_MP_NAME_LEN, "Fake");
    }
}

/* The effects around what an NPC gives, which its own update leaves on the client
 * that receives it: the sparkles of an orb when it appears and on each bounce
 * (0x80071E90 in Summer Forest), the trails and the sparkles of a talisman
 * (0x80016E70, 0x80016FF4), and the burst that ends both (0x80071FD4). */
#define SPARKLES   0x800670FCu  /* function: kind, effect, moby, count */
#define SPAWN_MOBY 0x800670B4u  /* function: type, parent */
#define BURST      0x8003CA00u  /* moby, kind */
#define PLACE_MOBY 0x80041438u  /* model, collision bucket and matrix */
#define ADD_TRAIL  0x800502FCu  /* position, width, length, colour: its handle, 0 = none free */
#define DROP_MOBY  0x8004132Cu

static uint32_t call_with(CPUState* cpu, uint32_t f, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    if (f < 0x80000000u || f >= 0x80200000u) return 0;
    const CPUState saved = *cpu;
    cpu->a0 = a0;
    cpu->a1 = a1;
    cpu->a2 = a2;
    cpu->a3 = a3;
    g_mp_api->call(cpu, f);
    const uint32_t result = cpu->v0;
    *cpu = saved;
    return result;
}

static void gift_trail(CPUState* cpu, const uint8_t* item) {
    const uint32_t m = call_with(cpu, psx_mod_read_word(SPAWN_MOBY), TYPE_TRAIL, psx_mod_read_word(SPYRO_MP_MOBYS_PTR), 0, 0);
    if (m < 0x80000000u || m >= 0x80200000u) return;
    const uint32_t ai = psx_mod_read_word(m);
    const int32_t from[3] = { ((rand() & 0x1FF) + 0x80) * (rand() & 1 ? 1 : -1), ((rand() & 0x7FF) + 0x80) * (rand() & 1 ? 1 : -1), -0x364 };
    for (uint32_t k = 0; k < 3; ++k) {
        psx_mod_write_word(m + 0x0C + 4 * k, (uint32_t)(rd32(item, 0x0C + 4 * (int)k) + from[k]));
        psx_mod_write_word(ai + 8 + 4 * k, (uint32_t)(-from[k] / 16));
    }
    call_with(cpu, PLACE_MOBY, m, 0, 0, 0);
    const uint32_t trail = call_with(cpu, ADD_TRAIL, m + 0x0C, 3, 6, 0x40E0E0);
    psx_mod_write_word(ai + 4, trail);
    psx_mod_write_word(ai, 0x10);
    if (!trail) call_with(cpu, DROP_MOBY, m, 0, 0, 0);
}

static void gift_effects(CPUState* cpu) {
    static struct { uint32_t type; int gift, falling; int32_t z; uint8_t item[SPYRO_MP_SPARX]; } was[SPYRO_MP_MAX_PLAYERS];
    int seen[SPYRO_MP_MAX_PLAYERS] = { 0 };
    const uint32_t sparkles = psx_mod_read_word(SPARKLES);
    if (!s_sparx_array) return;
    for (int i = 0; i < s_draw_count; ++i) {
        const int slot = s_draw[i].slot;
        if (!s_draw[i].has_item || slot < 0 || slot >= SPYRO_MP_MAX_PLAYERS) continue;
        const uint32_t type = (uint32_t)rd32(s_draw[i].item, 0x34) >> 16, before = was[slot].type;
        const int32_t z = rd32(s_draw[i].item, 0x14);
        if (type == TYPE_TRAIL) {
            if (!s_draw[i].item[0x48]) gift_trail(cpu, s_draw[i].item);
            s_draw[i].has_item = 0;
        } else if (type == TYPE_ORB) {
            const int32_t step = before == TYPE_ORB ? z - was[slot].z : 1;
            const int bounce = before != TYPE_ORB || (was[slot].falling && step > 0);
            if (step) was[slot].falling = step < 0;
            if (bounce) {
                write_ram(s_sparx_array, s_draw[i].item, SPYRO_MP_SPARX);
                call_with(cpu, sparkles, 4, 0x0C, s_sparx_array, 3);
            }
        } else if (before == TYPE_TRAIL) {
            write_ram(s_sparx_array, s_draw[i].item, SPYRO_MP_SPARX);
            call_with(cpu, sparkles, 0x0C, 0x0C, s_sparx_array, 3);
        }
        was[slot].gift = type == TYPE_ORB || before == TYPE_TRAIL || (was[slot].gift && type == before);
        was[slot].type = type;
        was[slot].z = z;
        memcpy(was[slot].item, s_draw[i].item, SPYRO_MP_SPARX);
        seen[slot] = 1;
    }
    for (int i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i) {
        if (seen[i]) continue;
        int here = 0;
        for (int k = 0; k < s_draw_count; ++k) here |= s_draw[k].slot == i;
        if (was[i].gift && was[i].type != TYPE_TRAIL && here) {
            write_ram(s_sparx_array, was[i].item, SPYRO_MP_SPARX);
            call_with(cpu, BURST, s_sparx_array, 4, 0, 0);
        }
        was[i].type = 0;
        was[i].gift = 0;
    }
}

static void on_update(CPUState* cpu) {
    tail_restore();
    lang_signs(1);
    spyro_mp_world_update_game(cpu);
    lang_signs(0);
    spyro_mp_net_card_tick(on_title(), spyro_mp_save_active_slot());
    const uint32_t state = psx_mod_read_word(SPYRO_MP_STATE_ADDR);
    const uint32_t level = psx_mod_read_word(SPYRO_MP_LEVEL_ADDR);
    const uint32_t network_state = psx_mod_read_word(SPYRO_MP_DEMO_ADDR)
        ? SPYRO_MP_STATE_TITLE : state;

    colour_tick();
    draw_in(s_colour);
    g_mp_api->player_colour_class(g_self, on_title() ? TITLE_SPYRO_CLASS : -1);
    SpyroMpSnapshot me;
    memset(&me, 0, sizeof(me));
    memcpy(me.colour, s_colour, sizeof me.colour);
    me.level = (uint16_t)level;
    me.game_state = (uint16_t)network_state;
    read_ram(SPYRO_MP_BLOCK_ADDR, me.block, SPYRO_MP_BLOCK);
    read_ram(SPYRO_MP_SHADOW_ADDR, me.shadow, SPYRO_MP_SHADOW);
    read_flame(me.flame);
    const uint32_t sparx = psx_mod_read_word(SPYRO_MP_SPARX_PTR);
    me.visible = network_state != SPYRO_MP_STATE_TITLE && spyro_visible(state);
    if (me.visible && psx_mod_read_word(SPYRO_MP_HIDDEN)) me.visible = 2;
    if (me.visible && sparx >= 0x80000000u && sparx < 0x80200000u && (psx_mod_read_word(sparx + 0x34) >> 16) == 0x78
        && (int8_t)psx_mod_read_byte(sparx + 0x48) >= 0)
        read_ram(sparx, me.sparx, SPYRO_MP_SPARX);
    publish_item(&me);
    spyro_mp_interaction_tick(g_self, &me, cpu);
    s_struck = spyro_mp_interaction_pose(s_hit_pose);
    if (s_struck) memcpy(me.block + 0x14, s_hit_pose, sizeof s_hit_pose);
    spyro_mp_character_tick(s_struck);
    spyro_mp_character_publish(&me.look, me.pose);
    s_local_effect = me.effect;
    if (network_state != 0) spyro_mp_effects_publish(NULL, 0);
    me.block[0x10] += spyro_mp_interaction_roll();
    spyro_mp_net_publish(&me);
    collect_ghosts(&me, network_state, level);
    gift_effects(cpu);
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
    spyro_mp_mods_tick(g_self, s_joined, on_title());
    if (s_joined && !on_title() && spyro_mp_mods_stage() == MODS_FAIL) {
        g_mp_api->notify(g_self, "mods", 8000u, "%s", spyro_mp_tr("The host changed the mods of the room. Join again to use them"));
        spyro_mp_net_leave_game();
    }
    lang_tick();
    {   /* Room Setup's status line, twice a second */
        static unsigned n;
        if ((n++ % 15u) == 0u) {
            char st[128];
            spyro_mp_net_status(st, sizeof st);
            char text[128];
            spyro_mp_net_summary(text, sizeof text);
            g_mp_api->ui_status(g_self, "%s", text);
            /* Each change of the session state is logged with its details. */
            static char last[128];
            if (strcmp(st, last) != 0 && strcmp(st, "starting") != 0 && strcmp(st, "restarting") != 0) {
                snprintf(last, sizeof last, "%s", st);
                g_mp_api->log(g_self, OP_MOD_LOG_INFO, "session: %s", st);
            }
            /* What the player needs to know is shown on screen: a room opened,
             * someone in or out, the host lost. */
            static unsigned slot;
            while ((!spyro_mp_net_is_host() || s_hosting) && spyro_mp_net_notice(text, sizeof text)) {
                char key[16];
                snprintf(key, sizeof key, "session%u", slot++ % 4u);
                g_mp_api->notify(g_self, key, 6000u, "%s", text);
            }
        }
    }
}

/* AddGem(gem): the world sync announces the gems that were spawned (out of
 * a basket, ...) from here; see spyro_mp_world.c. */
static void on_add_gem(CPUState* cpu) {
    if (!spyro_mp_world_add_gem(cpu->a0)) g_mp_api->base(cpu);
}

/* TerrainAnimFlags(id, and, or): a change made by gameplay is sent to the
 * others (spyro_mp_world.c, message 'A'). */
static void on_terrain_anim(CPUState* cpu) {
    const uint32_t id = cpu->a0, and_mask = cpu->a1, or_bits = cpu->a2;
    /* A delayed local hammer strike can follow a peer's opening. */
    if (cpu->ra == 0x8007AD28u && spyro_mp_world_gate_started(id)) return;
    if (spyro_mp_world_door_kept(id, and_mask)) return;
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
    if (!lang_start_dialog(cpu)) g_mp_api->base(cpu);
}

/* s4 or s5 is the moby being updated. Another player's hit shows no scene here. */
static void on_camera_move(CPUState* cpu) {
    if (!spyro_mp_world_quiet_camera(cpu->s4, cpu->s5)) g_mp_api->base(cpu);
}

/* The game is quitting, or the mod reloads after its settings were applied:
 * close the session and hand the player's own card back. */
static void on_shutdown(void) {
    tail_restore();
    spyro_mp_character_stop();
    for (int i = 0; i < OPENPETE_PCOL_PARTS; i++) g_mp_api->player_part_colour(g_self, i, 0, 100, 100);
    g_mp_api->player_colour_class(g_self, -1);
    spyro_mp_net_stop();
    /* Keep the guest image isolated if a live game unloads this mod. */
}

/* The [[config]] rows of mod.toml that make a session, written by the in-game
 * Room Setup page and, for the name, Customize. Returns 0 when they equal the
 * last read, 1 when only the name differs and 2 when the room does. */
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
    static char last[320], last_name[SPYRO_MP_NAME_LEN];
    char sig[320];
    snprintf(sig, sizeof sig, "%s|%s|%s|%d|%d", mode, room, address, port, max_players);
    const int changed = strcmp(sig, last) ? 2 : strcmp(name, last_name) ? 1 : 0;
    if (!changed) return 0;
    snprintf(last, sizeof last, "%s", sig);
    snprintf(last_name, sizeof last_name, "%s", name);
    spyro_mp_net_configure(mode, name, room, address, port, max_players);
    return changed;
}

/* The abilities cheat of a player without a room. A joiner waits for the host's. */
int spyro_mp_solo_abilities(void) {
    return !spyro_mp_net_is_join() && g_mp_api->config_bool(g_self, "developer.abilities", 0);
}

int spyro_mp_movesets_allowed(void) {
    if (spyro_mp_net_my_slot() > 0) return !(spyro_mp_room_cheats() & MP_NO_MOVESETS);
    return g_mp_api->config_bool(g_self, "session.movesets", 1);
}

/* Apply on the Room Setup page rewrites config.toml and the engine re-reads
 * it, but it reloads only mods built from source: this prebuilt mod is not
 * entered again. So the settings are polled here. A guest connects only through
 * Join to Server: here it can only leave. */
static void poll_guest(int changed, int gameplay) {
    if (!spyro_mp_net_is_join()) {
        if (s_joined || changed) spyro_mp_net_close_room();
        s_joined = 0;
        return;
    }
    const int title = on_title();
    if (!s_joined) {
        if (changed) spyro_mp_net_close_room();   /* it may have been hosting */
        if (gameplay && getenv("SPYRO_MP_MODE")) {   /* tests that start in a level */
            s_joined = 1;
            spyro_mp_net_restart();
            spyro_mp_mods_join();
        }
    } else if (title && s_title_view != TITLE_WAIT && s_title_view != TITLE_MODS && s_title_view != TITLE_LAUNCH) {
        leave_server("returned to title");
    } else if (changed && title) {
        leave_server("room settings changed at title");
        s_title_view = TITLE_HOME;
    } else if (changed == 2) {
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "another room was set: back to the title");
        spyro_mp_net_leave_game();
    } else if (changed) {
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "the name changed: restarting the session");
        spyro_mp_net_restart();
    }
}

static void poll_settings(void) {
    static unsigned n;
    const int changed = (n++ % 30u) == 0u ? read_settings(1) : 0;
    const uint32_t state = psx_mod_read_word(SPYRO_MP_STATE_ADDR);
    const int gameplay = state == 0 && psx_mod_read_word(SPYRO_MP_LEVEL_ADDR) &&
                         !psx_mod_read_word(SPYRO_MP_DEMO_ADDR);
    if (!spyro_mp_net_is_host()) {
        s_hosting = 0;
        poll_guest(changed, gameplay);
        return;
    }
    s_joined = 0;
    if (state == SPYRO_MP_STATE_TITLE || spyro_mp_net_guest_card()) {
        if (s_hosting || changed) spyro_mp_net_close_room();
        s_hosting = 0;
    } else if ((gameplay && !s_hosting) || (s_hosting && changed)) {
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "%s",
                      s_hosting ? "room settings changed: restarting the session" : "gameplay ready: opening the host session");
        s_hosting = 1;
        spyro_mp_net_restart();
    } else if (changed) {
        spyro_mp_net_close_room();
    }
}

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_mp_api = api;
    g_self = self;
    if (api->api_version < 19u) {
        api->log(self, OP_MOD_LOG_ERROR, "needs mod api 19; this engine has %u", api->api_version);
        return 1;
    }
    const char* e = getenv("SPYRO_MP_FAKE");
    s_fake_dx = e && *e ? atoi(e) : 0;
    if (api->override_addr(self, SPYRO_MP_UPDATE, on_update) != 0) return 2;
    if (api->override_addr(self, SPYRO_MP_DRAW_SPYRO, on_draw_spyro) != 0) return 3;
    if (api->override_addr(self, SPYRO_MP_OBJECT_PASS, on_object_pass) != 0) return 3;
    if (spyro_mp_interaction_init(self) != 0) return 9;
    if (spyro_mp_character_init(self) != 0) return 15;
    if (api->override_addr(self, SPYRO_MP_READ_PAD, on_read_pad) != 0) return 4;
    if (api->override_addr(self, SPYRO_MP_ADD_GEM, on_add_gem) != 0) return 7;
    if (api->override_addr(self, SPYRO_MP_TERRAIN_ANIM, on_terrain_anim) != 0) return 8;
    if (api->override_addr(self, SPYRO_MP_START_DIALOG, on_start_dialog) != 0) return 9;
    if (api->override_ovl(self, TITLE_OVERLAY, TITLE_CARD_LINE, on_title_native_text) != 0) return 5;
    if (api->override_ovl(self, TITLE_OVERLAY, TITLE_SPRITE, on_title_native_sprite) != 0) return 6;
    if (api->override_ovl(self, TITLE_OVERLAY, TITLE_THUMBNAIL, on_title_native_text) != 0) return 10;
    if (api->override_ovl(self, BREEZE_OVERLAY, BREEZE_HUD, spyro_mp_breeze_hud) != 0) return 11;
    if (api->override_ovl(self, ZEPHYR_OVERLAY, ZEPHYR_HUD, spyro_mp_zephyr_hud) != 0) return 12;
    if (api->override_addr(self, CAMERA_MOVE, on_camera_move) != 0) return 13;
    api->register_shutdown_hook(self, on_shutdown);
    api->register_present_hook(self, on_present);
    void* view = NULL;
    s_sparx_array = api->guest_alloc(self, (MP_CHARACTER_OBJECTS * (SPYRO_MP_MAX_PLAYERS + 1u) + 5u * SPYRO_MP_MAX_PLAYERS + 1u) * SPYRO_MP_SPARX, 8u, 0u, &view);
    if (!s_sparx_array) api->log(self, OP_MOD_LOG_WARN, "no guest memory for the remote Sparx; they are not drawn");
    s_prims = api->guest_alloc(self, 2u * PRIM_HALF, 8u, 0u, &view);
    if (!s_prims) api->log(self, OP_MOD_LOG_WARN, "no guest memory to draw the others apart; a crowded scene may overflow");
    s_title_frame_data = api->guest_alloc(self, sizeof kTitleFrameRects + sizeof kTitleFrame, 4u, 0u, &view);
    if (s_title_frame_data && view) {
        memcpy(view, kTitleFrameRects, sizeof kTitleFrameRects);
        memcpy((uint8_t*)view + sizeof kTitleFrameRects, kTitleFrame, sizeof kTitleFrame);
    } else {
        s_title_frame_data = 0;
        api->log(self, OP_MOD_LOG_WARN, "no guest memory for the edited title frame");
    }
    if (lang_init() != 0) return 14;
    if (spyro_mp_save_init(self) != 0) return 11;
    if (spyro_mp_world_init(self) != 0) return 12;
    read_settings(0);
    /* Install the guest cards before the game's initial card probe. */
    spyro_mp_net_card_tick(0, -1);
    return 0;
}
