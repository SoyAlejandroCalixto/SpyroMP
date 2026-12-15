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
#define SPYRO_MP_SPARX_ARRAY 0x8000F000u  /* (MAX + 1) * 0x58 bytes of unused kernel RAM */
#define SPYRO_MP_MOBYS_PTR   0x80066F14u  /* the level's moby array */
#define SPYRO_MP_SPARX_PTR   0x80067028u  /* our Sparx moby (type 0x78) */
#define SPYRO_MP_LIST_MOBYS  0x80043858u  /* moby pass: lists the visible mobys */
#define SPYRO_MP_DRAW_MOBYS  0x80044504u  /* draws the listed mobys */

const openpete_mod_api_t* g_mp_api;
static openpete_mod_t* g_self;

void spyro_mp_world_tick(void);   /* spyro_mp_world.c */

typedef struct {
    uint8_t block[SPYRO_MP_BLOCK], shadow[SPYRO_MP_SHADOW], sparx[SPYRO_MP_SPARX], flame[SPYRO_MP_FLAME];
    int has_sparx;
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

static int32_t rd32(const uint8_t* b, int off) { int32_t v; memcpy(&v, b + off, 4); return v; }
static void wr32(uint8_t* b, int off, int32_t v) { memcpy(b + off, &v, 4); }

/* ---- card access for the network layer (tick context) ------------------ */

int spyro_mp_card_copy(uint8_t* dst) {
    return g_mp_api->card_image_copy(g_self, 0, dst, 131072u);
}

int spyro_mp_card_bind(const char* path, const uint8_t* image) {
    return g_mp_api->card_bind(g_self, 0, path, image);
}

/* ---- drawing ------------------------------------------------------------- */

/* Shows a ghost's name above it: the GTE holds the ghost's model transform
 * right after DrawSpyro. Overlay space is window heights, x in [0, aspect];
 * the PS1 screen (2 * OFX by 2 * OFY) fills the height at 4:3, centred. */
static void draw_tag(CPUState* cpu, const char* name) {
    const int32_t trz = (int32_t)cpu->gte_ctrl[7];
    if (trz <= 0 || !name[0]) return;
    const float h = (float)(uint16_t)cpu->gte_ctrl[26];
    const float ofx = (float)(int32_t)cpu->gte_ctrl[24] / 65536.0f;
    const float ofy = (float)(int32_t)cpu->gte_ctrl[25] / 65536.0f;
    if (ofx <= 0 || ofy <= 0) return;
    const float sx = ofx + h * (float)(int32_t)cpu->gte_ctrl[5] / (float)trz;
    const float sy = ofy + h * (float)(int32_t)cpu->gte_ctrl[6] / (float)trz;
    const float aspect = 4.0f / 3.0f;   /* TODO: the window's aspect under Hor+ widescreen */
    float cap = 0.03f * 2500.0f / (float)trz;
    if (cap > 0.035f) cap = 0.035f;
    if (cap < 0.015f) cap = 0.015f;
    const float y = sy / (2.0f * ofy) - 0.09f * 2500.0f / (float)trz;
    const float x = aspect * 0.5f + (sx - ofx) * aspect / (2.0f * ofx) - 0.3f * cap * (float)strlen(name);
    g_mp_api->draw_text(x, y, cap, 0xFFFFFFu, name);
}

static void draw_sparx(CPUState* cpu) {
    uint32_t at = SPYRO_MP_SPARX_ARRAY;
    for (int i = 0; i < s_draw_count; ++i) {
        if (!s_draw[i].has_sparx) continue;
        write_ram(at, s_draw[i].sparx, SPYRO_MP_SPARX);
        at += SPYRO_MP_SPARX;
    }
    static unsigned dbg;
    if ((++dbg % 300u) == 1u && getenv("SPYRO_MP_DEBUG"))
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "sparx pass: %u mobys, first type %04x", (at - SPYRO_MP_SPARX_ARRAY) / SPYRO_MP_SPARX,
                      s_draw_count ? (unsigned)(s_draw[0].sparx[0x37] << 8 | s_draw[0].sparx[0x36]) : 0u);
    if (at == SPYRO_MP_SPARX_ARRAY) return;
    static const uint8_t end[SPYRO_MP_SPARX] = { [0x48] = 0xFF };
    write_ram(at, end, SPYRO_MP_SPARX);
    const uint32_t saved = psx_mod_read_word(SPYRO_MP_MOBYS_PTR);
    psx_mod_write_word(SPYRO_MP_MOBYS_PTR, SPYRO_MP_SPARX_ARRAY);
    g_mp_api->call(cpu, SPYRO_MP_LIST_MOBYS);
    g_mp_api->call(cpu, SPYRO_MP_DRAW_MOBYS);
    psx_mod_write_word(SPYRO_MP_MOBYS_PTR, saved);
}

static void on_draw_spyro(CPUState* cpu) {
    const uint32_t ra = cpu->ra;
    g_mp_api->base(cpu);
    if (s_inside || ra != SPYRO_MP_DRAW_RA || s_draw_count == 0) return;
    s_inside = 1;
    uint8_t saved[SPYRO_MP_BLOCK], saved_shadow[SPYRO_MP_SHADOW], saved_flame[SPYRO_MP_FLAME];
    read_ram(SPYRO_MP_BLOCK_ADDR, saved, SPYRO_MP_BLOCK);
    read_ram(SPYRO_MP_SHADOW_ADDR, saved_shadow, SPYRO_MP_SHADOW);
    read_flame(saved_flame);
    for (int i = 0; i < s_draw_count; ++i) {
        write_ram(SPYRO_MP_BLOCK_ADDR, s_draw[i].block, SPYRO_MP_BLOCK);
        write_ram(SPYRO_MP_SHADOW_ADDR, s_draw[i].shadow, SPYRO_MP_SHADOW);
        write_flame(s_draw[i].flame);
        g_mp_api->call(cpu, SPYRO_MP_DRAW_SPYRO);
        draw_tag(cpu, s_draw[i].name);
        g_mp_api->call(cpu, SPYRO_MP_DRAW_SHADOW);
        g_mp_api->call(cpu, SPYRO_MP_DRAW_FLAME);
    }
    write_ram(SPYRO_MP_BLOCK_ADDR, saved, SPYRO_MP_BLOCK);
    write_ram(SPYRO_MP_SHADOW_ADDR, saved_shadow, SPYRO_MP_SHADOW);
    write_flame(saved_flame);
    draw_sparx(cpu);
    s_inside = 0;
}

/* ---- once a tick --------------------------------------------------------- */

static void collect_ghosts(const SpyroMpSnapshot* me, uint32_t state, uint32_t level) {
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
        memcpy(g->shadow, p->cur.shadow, SPYRO_MP_SHADOW);
        memcpy(g->sparx, p->cur.sparx, SPYRO_MP_SPARX);
        memcpy(g->flame, p->cur.flame, SPYRO_MP_FLAME);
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
    spyro_mp_net_card_tick();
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
    collect_ghosts(&me, state, level);
    spyro_mp_world_tick();
}

/* The game is quitting, or the mod reloads after its settings were applied:
 * close the session and hand the player's own card back. */
static void on_shutdown(void) {
    spyro_mp_net_stop();
    spyro_mp_net_card_tick();
}

/* Room Setup: the [[config]] rows of mod.toml, edited in the Mods tab. */
static void read_settings(void) {
    char mode[16], name[SPYRO_MP_NAME_LEN], room[64], address[128];
    g_mp_api->config_str(g_self, "session.mode", "off", mode, sizeof mode);
    g_mp_api->config_str(g_self, "session.name", "Spyro", name, sizeof name);
    g_mp_api->config_str(g_self, "session.room", "", room, sizeof room);
    g_mp_api->config_str(g_self, "direct.address", "127.0.0.1", address, sizeof address);
    const int port = (int)g_mp_api->config_int(g_self, "direct.port", 27542);
    const int max_players = (int)g_mp_api->config_int(g_self, "session.max_players", 8);
    spyro_mp_net_configure(mode, name, room, address, port, max_players);
}

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_mp_api = api;
    g_self = self;
    if (api->api_version < 14u) {
        api->log(self, OP_MOD_LOG_ERROR, "needs mod api 14 (memory cards); this engine has %u", api->api_version);
        return 1;
    }
    const char* e = getenv("SPYRO_MP_FAKE");
    s_fake_dx = e && *e ? atoi(e) : 0;
    if (api->override_addr(self, SPYRO_MP_UPDATE, on_update) != 0) return 2;
    if (api->override_addr(self, SPYRO_MP_DRAW_SPYRO, on_draw_spyro) != 0) return 3;
    api->register_shutdown_hook(self, on_shutdown);
    read_settings();
    spyro_mp_net_start();
    return 0;
}
