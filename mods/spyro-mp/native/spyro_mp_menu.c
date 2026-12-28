/* mods/spyro-mp/native/spyro_mp_menu.c - the pause menu, as an overlay.
 *
 * The game's own pause (game state 4, 0x800175A4 opens it, 0x800176A4 runs
 * it) stops the game: Spyro leaves the shared world for everyone else (the
 * others see no ghost while our state is not 0), and an enemy about to hit
 * him misses because the world stands still. In multiplayer Start therefore
 * never reaches the game during gameplay. It opens this menu instead, drawn
 * with ImGui over a game that keeps running: Spyro stands still (every
 * button is held up from the game while the menu is open) but stays in the
 * world.
 *
 *   Continue      closes the menu.
 *   Guidebook     our own guidebook page (below), the game keeps running.
 *   Character     who to play as: Spyro or a character of a mod that is on.
 *                 The one under the cursor is worn at once and faces the
 *                 camera. Confirm keeps it, going back undoes it.
 *   Save Game     choose a file and confirm any overwrite in the PC menu.
 *   Exit Level    only where the game's pause offers it (not in a
 *                 homeworld, not in Glimmer before Summer Forest was seen).
 *                 Calls the native level transition directly.
 *   Exit Game     after a Yes: back to the title screen, the way the game's
 *                 Quit Game does (0x8001A6F8).
 *
 * Save Game uses the native format through the PC save controller.
 * Exit Level uses the same transition as the game's row 5.
 *
 * Guidebook: the game's guidebook lists the levels by world (three pages,
 * counts at 0x80066E60, first entry at 0x80066E64, level indices in
 * guidebook order at 0x80063EA0). A level shows its name (0x800649B4 + 4 *
 * (32 * language + index)) once visited (0x8006B084 + index) and its
 * percentage from 0x8003CCB4(index); a speedway or boss level (id % 10 >= 5)
 * that was not visited is not listed at all. Gems: 0x8006AC04 + 4 * index of
 * 100 * byte 0x800647F4 + index; orbs: bits of 0x80069FD0 + index, of byte
 * 0x80064834 + index; talisman: 0x8006B264 + index, for ids % 10 of 1 to 4.
 * Left and right change the world.
 *
 * Threads: the tick (sim thread) reads the pad, runs the menu and writes a
 * snapshot of what to draw; the UI section (compose thread) only reads the
 * last finished snapshot.
 */
#include "mod_plugins.h"
#include "spyro_mp_character.h"
#include "spyro_mp_effects.h"
#include "spyro_mp_net.h"
#include "spyro_mp_save.h"
#include "spyro_mp_text.h"
#include <psx_runtime.h>
#include <openpete_mod_ui.h>
#include <openpete_imgui.h>

#include <math.h>
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>

OPENPETE_MOD_IMGUI()

/* PSX pad word bits, 1 = pressed (spyro_mp.c gives ~pad_unfiltered) */
#define P_START    0x0008u
#define P_UP       0x0010u
#define P_RIGHT    0x0020u
#define P_DOWN     0x0040u
#define P_LEFT     0x0080u
#define P_TRIANGLE 0x1000u
#define P_CIRCLE   0x2000u
#define P_CROSS    0x4000u
#define P_ALL      0xFFFFu

#define G_STATE        0x800681C8u
#define G_LEVEL        0x80066F90u
#define G_EXIT_LEVEL   0x80019928u
#define G_EXIT_BOSS    0x80019230u
#define G_BOSS_EXIT_A  0x8006991Cu
#define G_BOSS_EXIT_B  0x800698FCu
#define G_BOSS_EXIT_C  0x80066EECu
#define G_QUIT_GAME    0x8001A6F8u
#define G_HOMEWORLD    0x80066EE4u   /* nonzero: the pause offers Quit Game, not Exit Level */
#define G_VISITED      0x8006B084u
#define G_LANGUAGE     0x80067118u
#define G_NAMES        0x800649B4u
#define G_LEVEL_IDS    0x80064994u
#define G_GUIDE_ORDER  0x80063EA0u
#define G_GUIDE_COUNT  0x80066E60u
#define G_GUIDE_FIRST  0x80066E64u
#define G_PERCENT      0x8003CCB4u
#define G_LEVEL_GEMS   0x8006AC04u
#define G_GEM_TARGET   0x800647F4u
#define G_LEVEL_ORBS   0x80069FD0u
#define G_ORB_COUNT    0x80064834u
#define G_TALISMANS    0x8006B264u
#define G_TALISMAN_LEVEL 0x800648F4u   /* + index: nonzero = the level has a talisman */
#define G_TOTAL_GEMS   0x800670CCu
#define G_TOTAL_ORBS   0x8006702Cu
#define GUIDE_PAGES    3
#define GUIDE_ROWS     16
#define CHARACTERS     33
#define CHARACTER_ROWS 9     /* on screen at once */

enum { V_CLOSED, V_MAIN, V_GUIDE, V_QUIT, V_CHARACTER, V_SAVE, V_OVERWRITE, V_SAVING, V_SAVED, V_SAVE_ERROR };
enum { I_CONTINUE, I_GUIDE, I_CHARACTER, I_SAVE, I_EXIT_LEVEL, I_EXIT_GAME, I_COUNT };
enum { A_NONE, A_SAVE, A_EXIT_LEVEL, A_EXIT_GAME };

static const char* const kItemLabel[I_COUNT] = { "Continue", "Guidebook", "Character", "Save Game", "Exit Level", "Exit Game" };

typedef struct {
    char name[32];
    int listed_name;   /* visited: the name, else dashes */
    int pct, gems, gems_max, orbs, orbs_max, talisman;   /* talisman -1: the level has none */
} Row;

typedef struct {
    int view, cursor;
    int n_items, items[I_COUNT];
    int page;
    char world[32];
    int n_rows;
    Row rows[GUIDE_ROWS];
    int total_gems, total_orbs, talismans;
    int save_slot, save_confirm;
    SpyroMpSaveSlot save_slots[MP_SAVE_SLOTS];
    char save_level[MP_SAVE_SLOTS][32];
    int n_characters, chosen, moves_off, others;
    SpyroMpCharacter characters[CHARACTERS];
} Ui;

static Ui s_ui[2];
static volatile int s_ui_ready = -1;   /* the snapshot the section may read */

static int s_view = V_CLOSED, s_cursor, s_page, s_quit_yes;
static int s_items[I_COUNT], s_n_items;
static int s_action, s_save_slot, s_save_confirm, s_saving_frames;
static SpyroMpSaveSlot s_save_slots[MP_SAVE_SLOTS];
static SpyroMpCharacter s_characters[CHARACTERS];
static int s_n_characters, s_character;
static uint32_t s_hold;   /* buttons held when the menu closed: kept from the game until released */

static int in_gameplay(void) { return psx_mod_read_word(G_STATE) == 0; }

/* Every state but the native pause, the fade to the title and the title. */
static int chat_allowed(void) {
    const uint32_t state = psx_mod_read_word(G_STATE);
    return state != 4 && state != 9 && state != 0x0B;
}

static void build_items(void) {
    const uint32_t level = psx_mod_read_word(G_LEVEL);
    s_n_items = 0;
    s_items[s_n_items++] = I_CONTINUE;
    s_items[s_n_items++] = I_GUIDE;
    s_items[s_n_items++] = I_CHARACTER;
    if (spyro_mp_save_can_write()) s_items[s_n_items++] = I_SAVE;
    const int glimmer_first = level == 11 && !psx_mod_read_byte(G_VISITED);
    if (!psx_mod_read_word(G_HOMEWORLD) && !glimmer_first) s_items[s_n_items++] = I_EXIT_LEVEL;
    s_items[s_n_items++] = I_EXIT_GAME;
}

static void read_string(uint32_t a, char* out, int cap) {
    int n = 0;
    if (a >= 0x80000000u && a < 0x9F000000u)   /* the Spanish names are in memory of ours, past the 2 MB */
        for (; n < cap - 1; ++n) {
            const char c = (char)psx_mod_read_byte(a + (uint32_t)n);
            if (!c) break;
            out[n] = c;
        }
    out[n] = 0;
    spyro_mp_disc_text(out);
}

static int popcount(unsigned v) { int c = 0; for (; v; v &= v - 1) ++c; return c; }

static void fill_guide(CPUState* cpu, Ui* u) {
    const uint32_t lang = psx_mod_read_word(G_LANGUAGE) & 7u;
    const int page = s_page;
    const int count = psx_mod_read_byte(G_GUIDE_COUNT + (uint32_t)page);
    const int first = psx_mod_read_byte(G_GUIDE_FIRST + (uint32_t)page);
    u->page = page;
    u->n_rows = 0;
    u->world[0] = 0;
    for (int k = 0; k < count && u->n_rows < GUIDE_ROWS; ++k) {
        const uint32_t idx = psx_mod_read_byte(G_GUIDE_ORDER + (uint32_t)(first + k));
        if (idx >= 32) continue;
        const uint32_t id = psx_mod_read_byte(G_LEVEL_IDS + idx);
        const int visited = psx_mod_read_byte(G_VISITED + idx) != 0;
        if (!visited && id % 10 >= 5) continue;
        Row* r = &u->rows[u->n_rows++];
        read_string(psx_mod_read_word(G_NAMES + 4u * (32u * lang + idx)), r->name, sizeof r->name);
        if (k == 0) snprintf(u->world, sizeof u->world, "%s", r->name);
        r->listed_name = visited;
        const uint32_t a0 = cpu->a0, v0 = cpu->v0, v1 = cpu->v1, a1 = cpu->a1, a2 = cpu->a2, a3 = cpu->a3;
        cpu->a0 = idx;
        g_mp_api->call(cpu, G_PERCENT);
        r->pct = (int)cpu->v0;
        cpu->a0 = a0; cpu->v0 = v0; cpu->v1 = v1; cpu->a1 = a1; cpu->a2 = a2; cpu->a3 = a3;
        r->gems = (int)psx_mod_read_word(G_LEVEL_GEMS + 4u * idx);
        r->gems_max = 100 * psx_mod_read_byte(G_GEM_TARGET + idx);
        r->orbs_max = psx_mod_read_byte(G_ORB_COUNT + idx);
        r->orbs = popcount(psx_mod_read_byte(G_LEVEL_ORBS + idx) & ((1u << r->orbs_max) - 1u));
        r->talisman = (id % 10 >= 1 && id % 10 <= 4) ? psx_mod_read_byte(G_TALISMANS + idx) != 0 : -1;
    }
    u->total_gems = (int)psx_mod_read_word(G_TOTAL_GEMS);
    u->total_orbs = psx_mod_read_byte(G_TOTAL_ORBS);
    u->talismans = 0;
    /* Bosses set a flag here too when beaten. */
    for (uint32_t i = 0; i < 32; ++i)
        if (psx_mod_read_byte(G_TALISMAN_LEVEL + i)) u->talismans += psx_mod_read_byte(G_TALISMANS + i) != 0;
}

/* The list's row of an id. A character whose mod is off now, or needs a disc, is Spyro. */
static int character_row(const char* id) {
    for (int i = 1; i < s_n_characters; ++i) if (!strcmp(s_characters[i].id, id) && !s_characters[i].needs[0][0]) return i;
    return 0;
}

static void publish(CPUState* cpu) {
    const int w = s_ui_ready == 0 ? 1 : 0;
    Ui* u = &s_ui[w];
    u->view = s_view;
    u->cursor = s_cursor;
    u->n_items = s_n_items;
    memcpy(u->items, s_items, sizeof s_items);
    if (s_view == V_GUIDE) fill_guide(cpu, u);
    if (s_view == V_QUIT) u->cursor = s_quit_yes;
    if (s_view == V_CHARACTER) {
        u->cursor = s_character;
        u->n_characters = s_n_characters;
        u->chosen = character_row(spyro_mp_character_chosen());
        u->moves_off = !spyro_mp_movesets_allowed();
        u->others = spyro_mp_net_is_host() || spyro_mp_net_is_join();
        memcpy(u->characters, s_characters, sizeof u->characters);
    }
    if (s_view >= V_SAVE) {
        u->save_slot = s_save_slot;
        u->save_confirm = s_save_confirm;
        memcpy(u->save_slots, s_save_slots, sizeof u->save_slots);
        for (int i = 0; i < MP_SAVE_SLOTS; ++i) {
            u->save_level[i][0] = 0;
            if (s_save_slots[i].state == MP_SAVE_VALID)
                spyro_mp_save_level_name(s_save_slots[i].level, u->save_level[i], sizeof u->save_level[i]);
        }
    }
    s_ui_ready = w;
}

static void close_menu(uint32_t raw) {
    if (s_view == V_CHARACTER) spyro_mp_character_try(NULL);
    s_view = V_CLOSED;
    s_hold = raw;
}

static void open_save_list(int initial) {
    if (spyro_mp_save_scan(s_save_slots) != 0) {
        s_view = V_SAVE_ERROR;
        return;
    }
    if (initial) {
        s_save_slot = spyro_mp_save_active_slot();
        if (s_save_slot < 0 || s_save_slot >= MP_SAVE_SLOTS) {
            s_save_slot = 0;
            for (int i = 0; i < MP_SAVE_SLOTS; ++i)
                if (s_save_slots[i].state == MP_SAVE_EMPTY) { s_save_slot = i; break; }
        }
    }
    s_view = V_SAVE;
}

static void queue_save(void) {
    s_action = A_SAVE;
    s_view = V_SAVING;
    s_saving_frames = 10;
}

/* Once a tick from the pad read (after the game read the pad): runs the
 * menu on the player's own buttons and says what to keep from the game
 * from the next tick on. Returns 1 when it set *block. */
int spyro_mp_menu_pad(uint32_t raw, uint32_t* block) {
    static uint32_t prev;
    const uint32_t edge = raw & ~prev;
    prev = raw;
    s_hold &= raw;
    *block = 0;
    if (s_action || spyro_mp_save_busy()) { *block = P_ALL; return 1; }
    if (!in_gameplay()) {
        if (s_view != V_CLOSED) close_menu(raw);
        return 0;
    }
    *block = P_START | s_hold;   /* the game's pause never opens */
    if (s_view == V_CLOSED) {
        if (edge & P_START) { build_items(); s_view = V_MAIN; s_cursor = 0; *block = P_ALL; }
        return 1;
    }
    *block = P_ALL;
    if (s_view == V_MAIN) {
        if (edge & P_DOWN) s_cursor = (s_cursor + 1) % s_n_items;
        if (edge & P_UP) s_cursor = (s_cursor + s_n_items - 1) % s_n_items;
        if (edge & (P_START | P_TRIANGLE)) { close_menu(raw); return 1; }
        if (edge & P_CROSS) {
            switch (s_items[s_cursor]) {
            case I_CONTINUE:   close_menu(raw); break;
            case I_GUIDE:      s_view = V_GUIDE; s_page = 0; break;
            case I_CHARACTER:
                s_view = V_CHARACTER;
                s_n_characters = spyro_mp_character_list(s_characters, CHARACTERS);
                s_character = character_row(spyro_mp_character_chosen());
                break;
            case I_SAVE:       open_save_list(1); break;
            case I_EXIT_LEVEL: s_action = A_EXIT_LEVEL; close_menu(raw); break;
            case I_EXIT_GAME:  s_view = V_QUIT; s_quit_yes = 0; break;
            }
        }
    } else if (s_view == V_GUIDE) {
        if (edge & P_RIGHT) s_page = (s_page + 1) % GUIDE_PAGES;
        if (edge & P_LEFT) s_page = (s_page + GUIDE_PAGES - 1) % GUIDE_PAGES;
        if (edge & (P_TRIANGLE | P_CIRCLE | P_CROSS)) s_view = V_MAIN;
        if (edge & P_START) close_menu(raw);
    } else if (s_view == V_CHARACTER) {
        const int step = (edge & (P_DOWN | P_RIGHT) ? 1 : 0) - (edge & (P_UP | P_LEFT) ? 1 : 0);
        s_character = (s_character + step + s_n_characters) % s_n_characters;
        if ((edge & P_CROSS) && !s_characters[s_character].needs[0][0]) {
            spyro_mp_character_choose(s_characters[s_character].id);
            s_view = V_MAIN;
        } else if (edge & (P_TRIANGLE | P_CIRCLE)) {
            spyro_mp_character_try(NULL);
            s_view = V_MAIN;
        } else if (edge & P_START) {
            close_menu(raw);
        } else {
            spyro_mp_character_try(s_characters[s_character].id);
        }
    } else if (s_view == V_QUIT) {
        if (edge & (P_LEFT | P_RIGHT | P_UP | P_DOWN)) s_quit_yes = !s_quit_yes;
        if (edge & (P_TRIANGLE | P_CIRCLE)) s_view = V_MAIN;
        if (edge & P_CROSS) {
            if (s_quit_yes) { s_action = A_EXIT_GAME; close_menu(raw); }
            else s_view = V_MAIN;
        }
    } else if (s_view == V_SAVE) {
        if (edge & (P_UP | P_LEFT)) s_save_slot = (s_save_slot + MP_SAVE_SLOTS - 1) % MP_SAVE_SLOTS;
        if (edge & (P_DOWN | P_RIGHT)) s_save_slot = (s_save_slot + 1) % MP_SAVE_SLOTS;
        if (edge & (P_TRIANGLE | P_CIRCLE)) s_view = V_MAIN;
        else if (edge & (P_START | P_CROSS)) {
            if (s_save_slots[s_save_slot].state == MP_SAVE_EMPTY) queue_save();
            else { s_save_confirm = 0; s_view = V_OVERWRITE; }
        }
    } else if (s_view == V_OVERWRITE) {
        if (edge & (P_LEFT | P_RIGHT | P_UP | P_DOWN)) s_save_confirm = !s_save_confirm;
        if (edge & (P_TRIANGLE | P_CIRCLE)) s_view = V_SAVE;
        else if (edge & (P_START | P_CROSS)) {
            if (s_save_confirm) queue_save();
            else s_view = V_SAVE;
        }
    } else if (s_view == V_SAVE_ERROR) {
        if (edge & (P_TRIANGLE | P_CIRCLE)) s_view = V_MAIN;
        else if (edge & (P_START | P_CROSS)) open_save_list(0);
    } else if (s_view == V_SAVED && (edge & (P_START | P_TRIANGLE | P_CIRCLE | P_CROSS))) {
        s_view = V_MAIN;
    }
    return 1;
}

/* Once a tick after the game's update: runs a chosen action and publishes
 * what the UI section draws. */
static void exit_level(CPUState* cpu) {
    const uint32_t level = psx_mod_read_word(G_LEVEL);
    const uint32_t a0 = cpu->a0, a1 = cpu->a1, a2 = cpu->a2, a3 = cpu->a3;
    const uint32_t v0 = cpu->v0, v1 = cpu->v1;
    if (level % 10 == 6) {
        cpu->a0 = level == 26 ? 5 : level == 46 ? 9 : 13;
        g_mp_api->call(cpu, G_EXIT_BOSS);
        psx_mod_write_word(G_BOSS_EXIT_A, 1);
        psx_mod_write_word(G_BOSS_EXIT_B, 1);
        psx_mod_write_word(G_BOSS_EXIT_C, 0);
    } else {
        cpu->a0 = UINT32_MAX;
        g_mp_api->call(cpu, G_EXIT_LEVEL);
    }
    cpu->a0 = a0; cpu->a1 = a1; cpu->a2 = a2; cpu->a3 = a3;
    cpu->v0 = v0; cpu->v1 = v1;
}

extern void spyro_mp_host_exit_game(void);

static void exit_game(CPUState* cpu) {
    s_view = V_CLOSED;
    s_action = A_NONE;
    spyro_mp_host_exit_game();
    g_mp_api->call(cpu, G_QUIT_GAME);
}

void spyro_mp_menu_tick(CPUState* cpu) {
    const uint32_t state = psx_mod_read_word(G_STATE);
    if (spyro_mp_net_is_join() && spyro_mp_net_guest_exit_requested() &&
        (state == 0 || state == 1 || state == 4)) {
        exit_game(cpu);
    } else if (spyro_mp_save_busy()) {
        const int result = spyro_mp_save_tick();
        if (result != 0) s_view = result > 0 ? V_SAVED : V_SAVE_ERROR;
    } else if (s_action == A_SAVE) {
        if (--s_saving_frames <= 0) {
            s_action = A_NONE;
            if (spyro_mp_save_begin(s_save_slot) != 0) s_view = V_SAVE_ERROR;
        }
    } else if (s_action) {
        if (in_gameplay()) {
            if (s_action == A_EXIT_GAME) exit_game(cpu);
            else if (s_action == A_EXIT_LEVEL) exit_level(cpu);
        }
        s_action = A_NONE;
    }
    spyro_mp_character_face_camera(s_view == V_CHARACTER);
    publish(cpu);
}

/* ---- drawing (compose thread) ------------------------------------------ */

#define GOLD  IM_COL32(242, 200, 64, 255)
#define WHITE IM_COL32(255, 255, 255, 255)
#define DIM   IM_COL32(170, 150, 110, 255)

static atomic_int s_chat_open, s_roster_open;
static atomic_flag s_level_names_lock = ATOMIC_FLAG_INIT;
static char s_level_names[256][32];
static atomic_flag s_effect_lock = ATOMIC_FLAG_INIT;
static SpyroMpEffect s_effects[SPYRO_MP_MAX_PLAYERS + 1];
static int s_n_effects;

void spyro_mp_effects_publish(const SpyroMpEffect* effects, int n) {
    if (atomic_flag_test_and_set(&s_effect_lock)) return;
    if (n) memcpy(s_effects, effects, (size_t)n * sizeof *effects);
    s_n_effects = n;
    atomic_flag_clear(&s_effect_lock);
}

static void draw_effects(float width, float height) {
    SpyroMpEffect effects[SPYRO_MP_MAX_PLAYERS + 1];
    if (atomic_flag_test_and_set(&s_effect_lock)) return;
    const int n = s_n_effects;
    memcpy(effects, s_effects, (size_t)n * sizeof *effects);
    atomic_flag_clear(&s_effect_lock);
    ImDrawList* dl = ImGui_GetBackgroundDrawList();
    for (int i = 0; i < n; ++i) {
        const SpyroMpEffect e = effects[i];
        const int age = e.effect & 15, kind = e.effect >> 4;
        if (age >= 10 || e.depth < 250) continue;
        const int alpha = 220 - 22 * age;
        const float unit = height * 85.0f / e.depth;
        const ImVec2 p = {width * 0.5f + (e.u - 0.5f) * height * 4.0f / 3.0f, e.v * height};
        if (kind == MP_FX_WAVE) {
            const float radius = unit * (0.8f + 0.23f * age);
            ImDrawList_AddEllipseEx(dl, p, (ImVec2){radius, radius * 0.38f},
                                    IM_COL32(255, 220, 125, alpha), 0, 24, 2.0f);
        } else if (kind == MP_FX_BUBBLES) {
            for (int k = 0; k < 4; ++k)
                ImDrawList_AddCircleEx(dl, (ImVec2){p.x + unit * (0.45f * k - 0.65f),
                                       p.y - unit * (0.12f * age + 0.18f * k)},
                                       unit * (0.10f + 0.045f * k), IM_COL32(150, 229, 255, alpha), 8, 1.4f);
        } else if (kind == MP_FX_SPARK) {
            static const float d[4][2] = {{-.85f,-.35f},{-.45f,-.85f},{.70f,-.70f},{.90f,-.20f}};
            for (int k = 0; k < 4; ++k) {
                const float start = unit * (0.43f + 0.12f * age), end = start + unit * 0.25f;
                ImDrawList_AddLineEx(dl, (ImVec2){p.x + start*d[k][0], p.y + start*d[k][1]},
                    (ImVec2){p.x + end*d[k][0], p.y + end*d[k][1]}, IM_COL32(255, 220, 110, alpha), 2.0f);
            }
        }
    }
}

void spyro_mp_room_input(openpete_mod_t* self, uint32_t* block) {
    static int chat_was_down, was_open, settle;
    static uint32_t held;
    const int chat_down = g_mp_api->binding_down(self, "chat");
    const uint32_t raw = ~g_mp_api->pad_unfiltered(self) & 0xFFFFu;
    /* Chat also works in scenes, deaths, portals and loads. */
    const int chat = chat_allowed() && spyro_mp_net_my_slot() >= 0;
    const int active = chat && in_gameplay();
    if (!chat) atomic_store(&s_chat_open, 0);
    if (chat && s_view == V_CLOSED && chat_down && !chat_was_down)
        atomic_store(&s_chat_open, 1);
    /* The key that sent or closed the chat may be the one that opens it, or a
     * game button. The keyboard reads as released while the chat has it, so
     * wait a few ticks before trusting it, then ignore what is still held. */
    const int open = atomic_load(&s_chat_open);
    if (was_open && !open) settle = 6;
    was_open = open;
    chat_was_down = chat_down || settle;
    if (settle) { settle--; held = P_ALL; }
    held &= settle ? P_ALL : raw;
    *block |= held;
    atomic_store(&s_roster_open, active && s_view == V_CLOSED &&
                 !atomic_load(&s_chat_open) && g_mp_api->binding_down(self, "players"));
    if (atomic_load(&s_chat_open)) *block |= P_ALL;
    else if (atomic_load(&s_roster_open)) *block |= 1u; /* Select */
}

void spyro_mp_room_names(void) {
    static uint32_t prev_lang = UINT32_MAX;
    if (!in_gameplay()) return;
    const uint32_t lang = psx_mod_read_word(G_LANGUAGE) & 7u, shown = lang | (uint32_t)spyro_mp_spanish() << 8;
    if (shown == prev_lang) return;
    char names[256][32] = {{0}};
    for (uint32_t i = 0; i < 29; ++i) {
        const uint8_t level = psx_mod_read_byte(G_LEVEL_IDS + i);
        read_string(psx_mod_read_word(G_NAMES + 4u * (32u * lang + i)), names[level], sizeof names[level]);
    }
    if (atomic_flag_test_and_set(&s_level_names_lock)) return;
    memcpy(s_level_names, names, sizeof s_level_names);
    atomic_flag_clear(&s_level_names_lock);
    prev_lang = shown;
}

static ImFont* body_font(void) {
    const ImVector_ImFontPtr* fonts = &ImGui_GetIO()->Fonts->Fonts;
    for (int i = 0; i < fonts->Size; ++i)
        if (strcmp(ImFont_GetDebugName(fonts->Data[i]), "Spyro MP Body") == 0)
            return fonts->Data[i];
    return NULL;
}

static void diamond(ImDrawList* dl, ImVec2 pos, float r, ImU32 color) {
    const ImVec2 top = {pos.x, pos.y - r}, bottom = {pos.x, pos.y + r};
    ImDrawList_AddTriangleFilled(dl, top, (ImVec2){pos.x - r, pos.y}, bottom, color);
    ImDrawList_AddTriangleFilled(dl, top, bottom, (ImVec2){pos.x + r, pos.y}, color);
}

static void panel_rules(float unit, ImU32 color) {
    const ImVec2 pos = ImGui_GetWindowPos(), size = ImGui_GetWindowSize();
    ImDrawList* dl = ImGui_GetWindowDrawList();
    const float inset = unit * .24f;
    const float y[2] = {pos.y + inset, pos.y + size.y - inset};
    for (int i = 0; i < 2; ++i) {
        ImDrawList_AddLine(dl, (ImVec2){pos.x + inset, y[i]},
                          (ImVec2){pos.x + size.x - inset, y[i]}, color);
        diamond(dl, (ImVec2){pos.x + inset, y[i]}, inset * .38f, color);
        diamond(dl, (ImVec2){pos.x + size.x - inset, y[i]}, inset * .38f, color);
    }
}

static void colored(ImU32 col, const char* text);
static void centered(const char* text, ImU32 col);

static void draw_roster(float width, float height, float unit) {
    if (!atomic_load(&s_roster_open)) return;
    SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int count = spyro_mp_net_roster(peers, SPYRO_MP_MAX_PLAYERS);
    if (!count) return;
    ImGui_SetNextWindowPosEx((ImVec2){ width * 0.5f, height * 0.16f }, ImGuiCond_Always,
                             (ImVec2){ 0.5f, 0 });
    ImGui_SetNextWindowSize((ImVec2){ unit * 10, 0 }, ImGuiCond_Always);
    ImGui_SetNextWindowBgAlpha(0.94f);
    ImGui_PushStyleColor(ImGuiCol_WindowBg, IM_COL32(44, 24, 69, 255));
    ImGui_PushStyleColor(ImGuiCol_Border, IM_COL32(197, 140, 70, 220));
    ImGui_PushStyleVarImVec2(ImGuiStyleVar_WindowPadding, (ImVec2){unit * .56f, unit * .44f});
    if (ImGui_Begin("##spyro-mp-players", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                    ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui_PushFontFloat(body_font(), unit * .65f);
        panel_rules(unit, IM_COL32(211, 159, 83, 200));
        const double now = spyro_mp_net_now();
        if (ImGui_BeginTable("players", 2, ImGuiTableFlags_SizingStretchSame)) {
            for (int i = 0; i < count; ++i) {
                const SpyroMpPeer* peer = &peers[i];
                char level[32] = "";
                if (peer->cur.level < 256 && !atomic_flag_test_and_set(&s_level_names_lock)) {
                    memcpy(level, s_level_names[peer->cur.level], sizeof level);
                    atomic_flag_clear(&s_level_names_lock);
                }
                ImGui_TableNextRow();
                ImGui_TableNextColumn();
                const ImVec2 marker = ImGui_GetCursorScreenPos();
                const ImU32 status = peer->slot == spyro_mp_net_my_slot() || now - peer->cur_time < .5
                    ? IM_COL32(133, 214, 162, 255) : IM_COL32(235, 177, 108, 255);
                diamond(ImGui_GetWindowDrawList(), (ImVec2){marker.x + unit*.11f, marker.y + unit*.33f},
                        unit * .08f, status);
                ImGui_SetCursorPosX(ImGui_GetCursorPosX() + unit*.33f);
                colored(WHITE, peer->name[0] ? peer->name : "Spyro");
                if (peer->slot == 0) {
                    ImGui_SameLine();
                    colored(GOLD, spyro_mp_tr("Host"));
                }
                ImGui_TableNextColumn();
                colored(IM_COL32(218, 196, 228, 255), peer->cur.game_state == 0x0B ? spyro_mp_tr("Title screen") :
                        level[0] ? level : spyro_mp_tr("Loading"));
            }
            ImGui_EndTable();
        }
        ImGui_PopFont();
    }
    ImGui_End();
    ImGui_PopStyleVar();
    ImGui_PopStyleColorEx(2);
}

/* The messages this player sent, oldest first. `back` counts how far the
 * arrows have gone into the past; at 0 the box holds the text being written,
 * which `unsent` keeps meanwhile. */
#define SENT_MAX 20
static struct {
    char text[SENT_MAX][SPYRO_MP_CHAT_CAP], unsent[SPYRO_MP_CHAT_CAP];
    int  count, back;
} s_sent;

static void remember_message(const char* text) {
    if (s_sent.count && strcmp(s_sent.text[s_sent.count - 1], text) == 0) return;
    if (s_sent.count == SENT_MAX)
        memmove(s_sent.text[0], s_sent.text[1], sizeof s_sent.text[0] * (size_t)--s_sent.count);
    snprintf(s_sent.text[s_sent.count++], sizeof s_sent.text[0], "%s", text);
}

static int recall_message(ImGuiInputTextCallbackData* data) {
    const int back = s_sent.back + (data->EventKey == ImGuiKey_UpArrow ? 1 : -1);
    if (back < 0 || back > s_sent.count) return 0;
    if (!s_sent.back) snprintf(s_sent.unsent, sizeof s_sent.unsent, "%s", data->Buf);
    s_sent.back = back;
    ImGuiInputTextCallbackData_DeleteChars(data, 0, data->BufTextLen);
    ImGuiInputTextCallbackData_InsertChars(data, 0, back ? s_sent.text[s_sent.count - back] : s_sent.unsent, NULL);
    return 0;
}

static void draw_chat(const openpete_mod_ui_t* ui, float width, float height, float unit) {
    static char draft[SPYRO_MP_CHAT_CAP];
    static int focused, send_failed, enter_up, idle;
    int editing = atomic_load(&s_chat_open);
    if (editing && (ui->overlay_open() || !ui->keyboard_focus)) {
        atomic_store(&s_chat_open, 0);
        editing = 0;
    }
    if (!editing) {
        draft[0] = 0;
        focused = send_failed = enter_up = idle = s_sent.back = 0;
    }
    const int has_input = editing && ui->keyboard_focus();
    static SpyroMpChatLine lines[SPYRO_MP_CHAT_LINES];
    const int count = spyro_mp_net_chat_lines(lines, editing ? SPYRO_MP_CHAT_LINES : 5);
    const double now = spyro_mp_net_now();
    if (!editing && (!count || now - lines[count - 1].time >= 9.0)) return;

    ImGui_SetNextWindowPosEx((ImVec2){ unit * 0.35f, height - unit * 0.45f }, ImGuiCond_Always,
                             (ImVec2){ 0, 1 });
    ImGui_SetNextWindowSize((ImVec2){ width * 0.44f, 0 }, ImGuiCond_Always);
    const double newest = count ? now - lines[count - 1].time : 0.0;
    const float opacity = editing || newest < 7.0 ? 1.0f : (float)((9.0 - newest) / 2.0);
    ImGui_PushStyleColor(ImGuiCol_WindowBg, IM_COL32(37, 22, 58, 255));
    ImGui_PushStyleColor(ImGuiCol_FrameBg, IM_COL32(75, 43, 102, 255));
    ImGui_PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(94, 58, 118, 255));
    ImGui_PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(94, 58, 118, 255));
    ImGui_PushStyleColor(ImGuiCol_NavCursor, IM_COL32(222, 164, 83, 255));
    ImGui_PushStyleColor(ImGuiCol_Border, IM_COL32(202, 145, 71, (int)(opacity * 215.0f)));
    ImGui_PushStyleVarImVec2(ImGuiStyleVar_WindowPadding, (ImVec2){unit * .42f, unit * .36f});
    ImGui_SetNextWindowBgAlpha(opacity * (editing ? .95f : .79f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui_Begin("##spyro-mp-chat", NULL, flags | (editing ? 0 : ImGuiWindowFlags_NoInputs))) {
        ImGui_PushFontFloat(body_font(), unit * 0.65f);
        panel_rules(unit, IM_COL32(217, 153, 77, (int)(opacity * 180.0f)));
        if (editing) ImGui_BeginChild("history", (ImVec2){ 0, unit * 4.5f }, 0, 0);
        for (int i = 0; i < count; ++i) {
            const double age = now - lines[i].time;
            if (!editing && age >= 9.0) continue;
            const float alpha = editing || age < 7.0 ? 1.0f : (float)((9.0 - age) / 2.0);
            ImGui_PushStyleVar(ImGuiStyleVar_Alpha, alpha);
            static const ImU32 speaker[] = {IM_COL32(255,201,112,255), IM_COL32(236,161,205,255),
                                          IM_COL32(168,222,184,255), IM_COL32(170,207,249,255)};
            unsigned hash = 0;
            for (const unsigned char* c = (const unsigned char*)lines[i].name; *c; ++c)
                hash = hash * 31 + *c;
            colored(speaker[hash % 4], lines[i].name);
            ImGui_SameLine();
            ImGui_TextWrapped("%s", lines[i].text);
            ImGui_PopStyleVar();
        }
        if (editing) {
            if (!focused) ImGui_SetScrollHereY(1.0f);
            ImGui_EndChild();
            if (has_input && !focused) {
                ImGui_SetKeyboardFocusHere();
                focused = 1;
            }
            ImGui_SetNextItemWidth(-1);
            const int sent = ImGui_InputTextWithHintEx("##message", spyro_mp_tr("Room chat"), draft, sizeof draft,
                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory, recall_message, NULL);
            /* The field can lose the focus, for example to another window.
             * The chat blocks the pad, so it must not stay deaf. */
            idle = has_input && focused && !ImGui_IsItemActive() ? idle + 1 : 0;
            if (idle > 10) focused = idle = 0;
            /* The Enter that opened the chat still repeats while held. */
            if (!ImGui_IsKeyDown(ImGuiKey_Enter) && !ImGui_IsKeyDown(ImGuiKey_KeypadEnter)) enter_up = 1;
            const int accepted = sent && draft[0] && spyro_mp_net_chat_send(draft);
            if (accepted) remember_message(draft);
            if ((has_input && ImGui_IsKeyPressed(ImGuiKey_Escape)) || accepted || (sent && !draft[0] && enter_up))
                atomic_store(&s_chat_open, 0);
            else if (sent) {
                send_failed = draft[0] != 0;
                focused = 0;
            }
            if (send_failed) ImGui_TextWrapped("%s", spyro_mp_tr("Check the 200-character limit or wait before sending again."));
        }
        ImGui_PopFont();
    }
    ImGui_End();
    ImGui_PopStyleVar();
    ImGui_PopStyleColorEx(6);
}

static void centered(const char* s, ImU32 col) {
    s = spyro_mp_tr(s);
    const float w = ImGui_CalcTextSize(s).x;
    const float avail = ImGui_GetContentRegionAvail().x;
    if (avail > w) ImGui_SetCursorPosX(ImGui_GetCursorPosX() + (avail - w) * 0.5f);
    ImGui_PushStyleColor(ImGuiCol_Text, col);
    ImGui_TextUnformatted(s);
    ImGui_PopStyleColorEx(1);
}

/* s as it is: it can be a player's or a level's name. */
static void colored(ImU32 col, const char* s) {
    ImGui_PushStyleColor(ImGuiCol_Text, col);
    ImGui_TextUnformatted(s);
    ImGui_PopStyleColorEx(1);
}

static void draw_main(const Ui* u, float unit) {
    centered("PAUSE", DIM);
    ImGui_Dummy((ImVec2){ 0, unit * 0.3f });
    for (int i = 0; i < u->n_items; ++i) {
        char line[48];
        const int on = i == u->cursor;
        snprintf(line, sizeof line, on ? "> %s <" : "%s", spyro_mp_tr(kItemLabel[u->items[i]]));
        centered(line, on ? WHITE : GOLD);
    }
}

static void draw_quit(const Ui* u, float unit) {
    centered("Exit the game?", GOLD);
    centered("Progress since the last save is lost.", DIM);
    ImGui_Dummy((ImVec2){ 0, unit * 0.3f });
    centered(u->cursor ? "> Yes <      No  " : "  Yes      > No <", WHITE);
}

/* A panel at one side of the screen, so the character is seen between the two. */
static void side_begin(const char* id, float x, float width, float unit) {
    const ImVec2 screen = ImGui_GetIO()->DisplaySize;
    ImGui_SetNextWindowPosEx((ImVec2){ x, screen.y * .5f }, ImGuiCond_Always, (ImVec2){ 0, .5f });
    ImGui_SetNextWindowSize((ImVec2){ width, unit * 14 }, ImGuiCond_Always);
    ImGui_SetNextWindowBgAlpha(.88f);
    ImGui_PushStyleVar(ImGuiStyleVar_WindowRounding, unit * .3f);
    ImGui_PushStyleVarImVec2(ImGuiStyleVar_WindowPadding, (ImVec2){ unit * .7f, unit * .7f });
    ImGui_PushStyleVarImVec2(ImGuiStyleVar_ItemSpacing, (ImVec2){ unit * .15f, unit * .2f });
    ImGui_PushStyleColor(ImGuiCol_WindowBg, IM_COL32(43, 23, 67, 255));
    ImGui_PushStyleColor(ImGuiCol_Border, IM_COL32(200, 160, 60, 200));
    ImGui_Begin(id, NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                              ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                              ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar);
    panel_rules(unit, IM_COL32(200, 160, 60, 200));
}

static void side_end(void) {
    ImGui_End();
    ImGui_PopStyleColorEx(2);
    ImGui_PopStyleVarEx(3);
}

/* A mod's name can be wider than the panel: it is drawn smaller then. */
static void fitted(const char* s, float size, ImU32 col) {
    ImGui_PushFontFloat(body_font(), size);
    const float width = ImGui_CalcTextSize(s).x, room = ImGui_GetContentRegionAvail().x;
    ImGui_PopFont();
    ImGui_PushFontFloat(body_font(), width > room && room > 0 ? size * room / width : size);
    const float now = ImGui_CalcTextSize(s).x;
    if (room > now) ImGui_SetCursorPosX(ImGui_GetCursorPosX() + (room - now) * .5f);
    colored(col, s);
    ImGui_PopFont();
}

static void wrapped(const char* s, ImU32 col) {
    ImGui_PushTextWrapPos(0);
    colored(col, s);
    ImGui_PopTextWrapPos();
}

static void draw_character(const Ui* u, float unit, float screen) {
    const float width = fminf(unit * 8.5f, screen * .29f), edge = screen * .025f, text = unit * .72f;
    const SpyroMpCharacter* c = &u->characters[u->cursor];
    side_begin("##spyro-mp-characters", edge, width, unit);
    fitted(spyro_mp_tr("CHARACTER"), unit * .8f, DIM);
    ImGui_Dummy((ImVec2){ 0, unit * .2f });
    int first = u->cursor - CHARACTER_ROWS / 2;
    if (first > u->n_characters - CHARACTER_ROWS) first = u->n_characters - CHARACTER_ROWS;
    if (first < 0) first = 0;
    for (int i = first; i < u->n_characters && i < first + CHARACTER_ROWS; ++i) {
        const ImVec2 at = ImGui_GetCursorScreenPos();
        ImDrawList* dl = ImGui_GetWindowDrawList();
        const float room = ImGui_GetContentRegionAvail().x, high = unit * 1.05f;
        if (i == u->cursor) ImDrawList_AddRectFilledEx(dl, at, (ImVec2){ at.x + room, at.y + high }, IM_COL32(120, 72, 160, 255), unit * .2f, 0);
        if (i == u->chosen) diamond(dl, (ImVec2){ at.x + unit * .3f, at.y + high * .5f }, unit * .15f, GOLD);
        ImGui_SetCursorScreenPos((ImVec2){ at.x, at.y + unit * .12f });
        fitted(u->characters[i].name, text, u->characters[i].needs[0][0] ? DIM : i == u->cursor ? WHITE : GOLD);
        ImGui_SetCursorScreenPos((ImVec2){ at.x, at.y + high + unit * .12f });
    }
    ImGui_Dummy((ImVec2){ 0, 0 });
    if (u->n_characters == 1) {
        ImGui_PushFontFloat(body_font(), unit * .58f);
        wrapped(spyro_mp_tr("Turn on a character's mod in Room Setup, under Mods, to find it here."), DIM);
        ImGui_PopFont();
    }
    side_end();
    side_begin("##spyro-mp-character", screen - edge - width, width, unit);
    fitted(c->name, unit * 1.1f, WHITE);
    ImGui_Dummy((ImVec2){ 0, unit * .2f });
    ImGui_PushFontFloat(body_font(), unit * .66f);
    wrapped(c->about[spyro_mp_spanish() != 0], IM_COL32(236, 222, 196, 255));
    ImGui_Dummy((ImVec2){ 0, unit * .2f });
    if (c->needs[0][0]) wrapped(c->needs[spyro_mp_spanish() != 0], GOLD);
    else if (u->cursor) wrapped(spyro_mp_tr(!c->moves ? "It only changes how you look." : u->moves_off ? "The host has turned off its own moves." : "It has its own moves."), GOLD);
    if (u->cursor && u->others && !c->needs[0][0]) wrapped(spyro_mp_tr("Whoever does not have this character sees you as Spyro."), DIM);
    const char* keys = spyro_mp_tr(c->needs[0][0] ? "Back to return" : "Confirm to choose\nBack to return");
    const float footer = ImGui_GetContentRegionAvail().y - ImGui_CalcTextSize(keys).y;
    if (footer > 0) ImGui_SetCursorPosY(ImGui_GetCursorPosY() + footer);
    wrapped(keys, DIM);
    ImGui_PopFont();
    side_end();
}

static void draw_guide_controls(float unit, ImU32 ink) {
    const float line = ImGui_GetTextLineHeight();
    const float gap = unit * .15f, group_gap = unit * .55f;
    const float arrows = unit * .64f, triangle = unit * .36f;
    const char* change = spyro_mp_tr("Change world");
    const char* back = spyro_mp_tr("Back");
    const float width = arrows + gap + ImGui_CalcTextSize(change).x + group_gap
                      + triangle + gap + ImGui_CalcTextSize(back).x;
    const float available = ImGui_GetContentRegionAvail().x;
    ImGui_SetCursorPosX(ImGui_GetCursorPosX() + (available - width) * .5f);
    ImDrawList* dl = ImGui_GetWindowDrawList();
    ImVec2 p = ImGui_GetCursorScreenPos();
    p.y += line * .5f;
    const float half = unit * .13f, inset = unit * .21f;
    ImDrawList_AddTriangleFilled(dl, p, (ImVec2){p.x + inset, p.y - half},
                                (ImVec2){p.x + inset, p.y + half}, ink);
    ImDrawList_AddTriangleFilled(dl, (ImVec2){p.x + arrows, p.y},
                                (ImVec2){p.x + arrows - inset, p.y + half},
                                (ImVec2){p.x + arrows - inset, p.y - half}, ink);
    ImGui_Dummy((ImVec2){arrows, line});
    ImGui_SameLineEx(0, gap);
    colored(ink, change);
    ImGui_SameLineEx(0, group_gap);
    p = ImGui_GetCursorScreenPos();
    p.y += line * .5f;
    ImDrawList_AddTriangleEx(dl, (ImVec2){p.x + triangle * .5f, p.y - triangle * .46f},
                            (ImVec2){p.x, p.y + triangle * .40f},
                            (ImVec2){p.x + triangle, p.y + triangle * .40f},
                            IM_COL32(0, 121, 79, 255), unit * .045f);
    ImGui_Dummy((ImVec2){triangle, line});
    ImGui_SameLineEx(0, gap);
    colored(ink, back);
}

static void draw_guide(const Ui* u, float unit) {
    const ImU32 ink = IM_COL32(58, 31, 51, 255);
    const ImU32 muted = IM_COL32(112, 78, 70, 255);
    const ImU32 accent = IM_COL32(111, 42, 91, 255);
    char line[96];
    panel_rules(unit, IM_COL32(154, 90, 51, 185));
    if (ImGui_BeginTable("world-tabs", 3, ImGuiTableFlags_SizingStretchSame)) {
        const char* worlds[] = {"Summer Forest", "Autumn Plains", "Winter Tundra"};
        ImGui_TableNextRow();
        for (int world = 0; world < 3; ++world) {
            ImGui_TableNextColumn();
            if (world == u->page)
                ImGui_TableSetBgColor(ImGuiTableBgTarget_CellBg, IM_COL32(224, 172, 125, 255), -1);
            centered(worlds[world], world == u->page ? accent : muted);
        }
        ImGui_EndTable();
    }
    snprintf(line, sizeof line, spyro_mp_tr("Gems %d      Orbs %d      Talismans %d"),
             u->total_gems, u->total_orbs, u->talismans);
    centered(line, accent);
    ImGui_Separator();
    if (ImGui_BeginTable("spyro-mp-guide", 5, ImGuiTableFlags_SizingStretchSame)) {
        const char* headers[] = {"Level", "Done", "Gems", "Orbs", "Talisman"};
        /* "Esferas" is wider than "Orbs". */
        const float english[] = {34, 13, 19, 13, 21}, spanish[] = {34, 12, 20, 17, 17};
        const float* weights = spyro_mp_spanish() ? spanish : english;
        for (int i = 0; i < 5; ++i)
            ImGui_TableSetupColumnEx(headers[i], ImGuiTableColumnFlags_WidthStretch, weights[i], 0);
        ImGui_TableNextRow();
        for (int i = 0; i < 5; ++i) {
            ImGui_TableNextColumn();
            const ImVec2 pos = ImGui_GetCursorScreenPos();
            if (i == 2 || i == 3) {
                const ImVec2 icon = {pos.x + unit*.1f, pos.y + unit*.31f};
                if (i == 2) diamond(ImGui_GetWindowDrawList(), icon, unit*.11f, IM_COL32(51, 125, 86, 255));
                else ImDrawList_AddCircleFilled(ImGui_GetWindowDrawList(), icon, unit*.09f,
                                                IM_COL32(149, 75, 147, 255), 0);
                ImGui_SetCursorPosX(ImGui_GetCursorPosX() + unit*.28f);
            }
            colored(accent, spyro_mp_tr(headers[i]));
        }
        for (int i = 0; i < u->n_rows; ++i) {
            const Row* r = &u->rows[i];
            ImGui_TableNextRow();
            if (i & 1) ImGui_TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(169, 99, 65, 20), -1);
            ImGui_TableNextColumn();
            /* A name wider than its column is drawn smaller. */
            const float room = ImGui_GetContentRegionAvail().x, width = ImGui_CalcTextSize(r->name).x;
            const int shrink = r->listed_name && width > room && room > 0;
            if (shrink) ImGui_PushFontFloat(body_font(), ImGui_GetFontSize() * room / width);
            colored(r->listed_name ? ink : muted, r->listed_name ? r->name : "----------");
            if (shrink) ImGui_PopFont();
            ImGui_TableNextColumn();
            snprintf(line, sizeof line, "%d%%", r->pct);
            colored(r->pct >= 100 ? accent : ink, line);
            ImGui_TableNextColumn();
            snprintf(line, sizeof line, "%d/%d", r->gems, r->gems_max);
            colored(ink, line);
            ImGui_TableNextColumn();
            if (r->orbs_max) {
                snprintf(line, sizeof line, "%d/%d", r->orbs, r->orbs_max);
                colored(ink, line);
            }
            ImGui_TableNextColumn();
            if (r->talisman >= 0) {
                const ImVec2 pos = ImGui_GetCursorScreenPos();
                diamond(ImGui_GetWindowDrawList(), (ImVec2){pos.x + unit*.26f, pos.y + unit*.3f},
                        unit*.11f, r->talisman ? IM_COL32(144, 71, 151, 255) : IM_COL32(177, 141, 119, 255));
            }
        }
        ImGui_EndTable();
    }
    const float footer = ImGui_GetContentRegionAvail().y - ImGui_GetTextLineHeight() - unit * .25f;
    if (footer > 0) ImGui_SetCursorPosY(ImGui_GetCursorPosY() + footer);
    ImGui_Separator();
    draw_guide_controls(unit, muted);
}

static void draw_save(const Ui* u, float unit) {
    if (u->view == V_SAVING) { centered("SAVING...", GOLD); return; }
    if (u->view == V_SAVED) {
        centered("GAME SAVED", GOLD);
        centered("Confirm to continue", DIM);
        return;
    }
    if (u->view == V_SAVE_ERROR) {
        centered("UNABLE TO SAVE GAME", GOLD);
        centered("Confirm to retry   Back to return", DIM);
        return;
    }
    if (u->view == V_OVERWRITE) {
        char line[48];
        snprintf(line, sizeof line, spyro_mp_tr("Overwrite file %d?"), u->save_slot + 1);
        centered(line, GOLD);
        centered(u->save_confirm ? "> Yes <      No  " : "  Yes      > No <", WHITE);
        return;
    }
    centered("SAVE GAME", GOLD);
    ImGui_Dummy((ImVec2){ 0, unit * .12f });
    for (int i = 0; i < MP_SAVE_SLOTS; ++i) {
        char line[80];
        const char* detail = u->save_slots[i].state == MP_SAVE_EMPTY ? spyro_mp_tr("Empty") :
                             u->save_slots[i].state == MP_SAVE_INVALID ? spyro_mp_tr("Unreadable") :
                             u->save_level[i][0] ? u->save_level[i] : spyro_mp_tr("Saved game");
        snprintf(line, sizeof line, spyro_mp_tr("%s File %d    %s"), i == u->save_slot ? ">" : " ", i + 1, detail);
        colored(i == u->save_slot ? WHITE : DIM, line);
    }
    ImGui_Dummy((ImVec2){ 0, unit * .12f });
    centered("Confirm to select   Back to return", DIM);
}

void spyro_mp_menu_headings(const openpete_present_ctx_t* ctx) {
    if (atomic_load(&s_roster_open))
        g_mp_api->draw_text_centered(ctx->aspect*.5f, .103f, .044f, 0xA09020u, spyro_mp_tr("PLAYERS"));
    const int r = s_ui_ready;
    if (r >= 0 && s_ui[r].view == V_GUIDE)
        g_mp_api->draw_text_centered(ctx->aspect*.5f, .102f, .047f, 0xA09020u, spyro_mp_tr("GUIDEBOOK"));
}

extern int spyro_mp_title_prompt(float* y, float* cap, float icons[2]);

static void draw_title_buttons(const ImGuiIO* io) {
    float y, cap, icons[2];
    const int count = spyro_mp_title_prompt(&y, &cap, icons);
    if (!count) return;
    ImDrawList* dl = ImGui_GetForegroundDrawList();
    const float h = io->DisplaySize.y;
    const float radius = cap * h * .37f;
    const float stroke = fmaxf(1.0f, radius * .25f);
    for (int i = 0; i < count; ++i) {
        const ImVec2 p = { io->DisplaySize.x * .5f + icons[i] * h, (y + cap * .5f) * h };
        if (count == 2 && i == 0) {
            const ImU32 blue = IM_COL32(133, 171, 254, 255);
            ImDrawList_AddLineEx(dl, (ImVec2){p.x - radius, p.y - radius},
                                 (ImVec2){p.x + radius, p.y + radius}, blue, stroke);
            ImDrawList_AddLineEx(dl, (ImVec2){p.x + radius, p.y - radius},
                                 (ImVec2){p.x - radius, p.y + radius}, blue, stroke);
        } else {
            ImDrawList_AddCircleEx(dl, p, radius, IM_COL32(250, 121, 144, 255), 0, stroke);
        }
    }
}

extern int spyro_mp_title_options(void);

static void draw_title_options(const ImGuiIO* io) {
    const char* const kLabel[2] = { spyro_mp_tr("Room Setup"), spyro_mp_tr("Settings") };
    const int lit = spyro_mp_title_options() - 1;
    if (lit < 0) return;
    /* Two buttons side by side under Spyro, in the colours of the menus. */
    const float h = io->DisplaySize.y, shadow = fmaxf(1.f, roundf(h / 360.f)), size = h * .086f;
    const float w = h * .450f, tall = h * .088f, gap = h * .022f, y = h * .928f;
    ImDrawList* dl = ImGui_GetBackgroundDrawList();
    ImGui_PushFontFloat(body_font(), size);
    for (int i = 0; i < 2; ++i) {
        const int on = i == lit;
        const float x = io->DisplaySize.x * .5f + (i ? gap * .5f : -gap * .5f - w);
        const ImVec2 p0 = { roundf(x), roundf(y - tall * .5f) }, p1 = { roundf(x + w), roundf(y + tall * .5f) };
        const ImVec2 text = ImGui_CalcTextSize(kLabel[i]);
        /* The font's capitals sit below the middle of its line. */
        const ImVec2 pos = { roundf(x + (w - text.x) * .5f), roundf(y - text.y * .5f - size * .13f) };
        ImDrawList_AddRectFilledEx(dl, p0, p1, on ? IM_COL32(104, 58, 146, 235) : IM_COL32(24, 12, 40, 190), h * .014f, 0);
        ImDrawList_AddRectEx(dl, p0, p1, on ? IM_COL32(255, 222, 96, 255) : IM_COL32(200, 160, 60, 170),
                             h * .014f, fmaxf(1.f, h * (on ? .0040f : .0025f)), 0);
        ImDrawList_AddText(dl, (ImVec2){pos.x + shadow, pos.y + shadow}, IM_COL32(20, 10, 32, 230), kLabel[i]);
        ImDrawList_AddText(dl, pos, on ? IM_COL32(255, 255, 255, 255) : IM_COL32(232, 220, 200, 255), kLabel[i]);
    }
    ImGui_PopFont();
}

extern int spyro_mp_retry_hint(unsigned* grey);

static void draw_retry_hint(const ImGuiIO* io) {
    unsigned grey;
    const int y = spyro_mp_retry_hint(&grey);
    if (!y) return;
    const char* text = spyro_mp_tr("Waiting for teammates");
    const float h = io->DisplaySize.y;
    /* The 512-wide picture retains its full width when cropped to 216 rows. */
    const float width = h * (4.f / 3.f) * (240.f / 216.f);
    const float x = io->DisplaySize.x * .5f + (176.f - 256.f) * width / 512.f;
    ImGui_PushFontFloat(body_font(), h * .031f);
    const ImVec2 size = ImGui_CalcTextSize(text);
    /* Skip the 12 cropped rows, then leave 11 rows below the label centre. */
    const ImVec2 pos = {roundf(x - size.x * .5f), roundf((y - 12.f + 11.f) * h / 216.f)};
    const float shadow = fmaxf(1.f, roundf(h / 540.f));
    ImDrawList* dl = ImGui_GetBackgroundDrawList();
    ImDrawList_AddText(dl, (ImVec2){pos.x + shadow, pos.y + shadow}, IM_COL32(29, 13, 43, 255), text);
    ImDrawList_AddText(dl, pos, IM_COL32(grey, grey, grey, 255), text);
    ImGui_PopFont();
}

static atomic_flag s_tag_lock = ATOMIC_FLAG_INIT;
static SpyroMpTag s_tags[SPYRO_MP_MAX_PLAYERS];
static int s_n_tags;

/* Both sides hold the lock for one short copy, so they wait for it: a skipped
 * frame would make the names blink. */
void spyro_mp_tags_publish(const SpyroMpTag* tags, int n) {
    while (atomic_flag_test_and_set(&s_tag_lock)) {}
    memcpy(s_tags, tags, (size_t)n * sizeof *tags);
    s_n_tags = n;
    atomic_flag_clear(&s_tag_lock);
}

/* The game's 4:3 picture fills the height, centred; a wider window shows more
 * to the sides (Hor+), so a point keeps its 4:3 offset from the centre. */
static void draw_tags(float width, float height) {
    SpyroMpTag tags[SPYRO_MP_MAX_PLAYERS];
    while (atomic_flag_test_and_set(&s_tag_lock)) {}
    const int n = s_n_tags;
    memcpy(tags, s_tags, (size_t)n * sizeof *tags);
    atomic_flag_clear(&s_tag_lock);
    ImDrawList* dl = ImGui_GetBackgroundDrawList();
    for (int i = 0; i < n; ++i) {
        const SpyroMpTag* t = &tags[i];
        const float near = 2500.0f / t->depth;
        const float size = roundf(height * fminf(fmaxf(0.066f * near, 0.036f), 0.077f));
        ImGui_PushFontFloat(body_font(), size);
        const ImVec2 box = ImGui_CalcTextSize(t->name);
        const ImVec2 pos = {roundf(width * 0.5f + (t->u - 0.5f) * height * 4.0f / 3.0f - box.x * 0.5f),
                            roundf((t->v - 0.09f * near) * height - size * 0.64f)};   /* the middle of the capitals */
        const float edge = fmaxf(1.0f, roundf(size / 20.0f));
        for (int k = 0; k < 9; ++k)   /* a dark outline: the name may match what is behind it */
            if (k != 4) ImDrawList_AddText(dl, (ImVec2){pos.x + edge * (float)(k % 3 - 1), pos.y + edge * (float)(k / 3 - 1)},
                                           IM_COL32(20, 10, 32, 200), t->name);
        ImDrawList_AddText(dl, pos, IM_COL32(t->rgb >> 16 & 255, t->rgb >> 8 & 255, t->rgb & 255, 255), t->name);
        ImGui_PopFont();
    }
}

static void ui_draw(const openpete_mod_ui_t* ui) {
    ImGuiIO* io = ImGui_GetIO();
    const float unit = io->DisplaySize.y / 18.0f;   /* one text line */
    draw_title_buttons(io);
    draw_title_options(io);
    draw_retry_hint(io);
    draw_effects(io->DisplaySize.x, io->DisplaySize.y);
    draw_tags(io->DisplaySize.x, io->DisplaySize.y);
    draw_roster(io->DisplaySize.x, io->DisplaySize.y, unit);
    draw_chat(ui, io->DisplaySize.x, io->DisplaySize.y, unit);
    const int r = s_ui_ready;
    if (r < 0) return;
    const Ui* u = &s_ui[r];
    if (u->view == V_CLOSED) return;
    if (u->view == V_CHARACTER) { draw_character(u, unit, io->DisplaySize.x); return; }
    const int guide = u->view == V_GUIDE;
    const int main = u->view == V_MAIN;
    const float panel_unit = guide ? fminf(unit, io->DisplaySize.x * .93f / 16.0f) : unit;
    ImGui_SetNextWindowPosEx((ImVec2){ io->DisplaySize.x * .5f, io->DisplaySize.y * (guide ? .16f : .5f) },
                             ImGuiCond_Always, (ImVec2){ .5f, guide ? 0 : .5f });
    if (guide)
        ImGui_SetNextWindowSize((ImVec2){panel_unit * 16.0f, panel_unit * 14.75f}, ImGuiCond_Always);
    else if (main)
        ImGui_SetNextWindowSize((ImVec2){fminf(io->DisplaySize.x * .93f, unit * 9.0f), unit * 9.0f}, ImGuiCond_Always);
    ImGui_SetNextWindowBgAlpha(guide ? .98f : .91f);
    ImGui_PushStyleVar(ImGuiStyleVar_WindowRounding, panel_unit * 0.3f);
    ImGui_PushStyleVarImVec2(ImGuiStyleVar_WindowPadding, (ImVec2){ panel_unit * 0.8f, panel_unit * 0.5f });
    ImGui_PushStyleVarImVec2(ImGuiStyleVar_CellPadding, (ImVec2){ panel_unit * 0.16f, panel_unit * 0.05f });
    if (guide || main)
        ImGui_PushStyleVarImVec2(ImGuiStyleVar_ItemSpacing, (ImVec2){ panel_unit * .15f, panel_unit * .16f });
    ImGui_PushStyleColor(ImGuiCol_WindowBg, guide ? IM_COL32(242, 211, 163, 255) : IM_COL32(43, 23, 67, 255));
    ImGui_PushStyleColor(ImGuiCol_Border, IM_COL32(200, 160, 60, 200));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    const char* window = guide ? "##spyro-mp-guidebook" : main ? "##spyro-mp-pause" : "##spyro-mp-pause-dialog";
    if (ImGui_Begin(window, NULL, flags | (guide || main ? ImGuiWindowFlags_NoScrollbar : ImGuiWindowFlags_AlwaysAutoResize))) {
        ImGui_PushFontFloat(body_font(), panel_unit * (guide ? .70f : .78f));
        if (u->view == V_MAIN) draw_main(u, unit);
        else if (u->view == V_GUIDE) draw_guide(u, panel_unit);
        else if (u->view == V_QUIT) draw_quit(u, unit);
        else if (u->view >= V_SAVE) draw_save(u, unit);
        ImGui_PopFont();
    }
    ImGui_End();
    ImGui_PopStyleColorEx(2);
    ImGui_PopStyleVarEx(guide || main ? 4 : 3);
}
OPENPETE_MOD_UI_SECTION_FLAGS(ui_draw, OPENPETE_MOD_UI_ALWAYS)
