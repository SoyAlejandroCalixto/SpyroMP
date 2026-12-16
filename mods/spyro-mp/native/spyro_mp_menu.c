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
 *   Save Game     the host only (the joiner plays on the host's save). Opens
 *                 the game's pause on its Save Game page.
 *   Exit Level    only where the game's pause offers it (not in a
 *                 homeworld, not in Glimmer before Summer Forest was seen).
 *                 Opens the game's pause and takes its Exit Level.
 *   Exit Game     after a Yes: back to the title screen, the way the game's
 *                 Quit Game does (0x8001A6F8).
 *
 * Save Game and Exit Level go through the game's own pause so its code does
 * the work: the pause is opened (0x800175A4) and, once its main page is up
 * (substate 0x800698F0 = 1), what its cross handler does for that row is
 * written: the cursor 0x800698F4, the page 0x800698F8 (1 = Save Game) or
 * the closing substate 2 (Exit Level, row 5, then run by the closing code at
 * 0x80018360). Rows of the game's pause: 0 Continue, 1 Guidebook, 2 Save
 * Game, 3 Options, 4 Sound, 5 Exit Level (Quit Game in a homeworld, where
 * 0x80066EE4 is set).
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
#include "spyro_mp_effects.h"
#include "spyro_mp_net.h"
#include <psx_runtime.h>
#include <openpete_mod_ui.h>
#include <openpete_imgui.h>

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
#define G_PAUSE_OPEN   0x800175A4u
#define G_QUIT_GAME    0x8001A6F8u
#define G_PAUSE_SUB    0x800698F0u   /* substate: 0 opening, 1 main page, 2 closing */
#define G_PAUSE_ROW    0x800698F4u
#define G_PAUSE_PAGE   0x800698F8u   /* 0 main, 1 Save Game, 2 Options, 3 Sound, 4 Quit Game? */
#define G_PAUSE_TIMER  0x800698ECu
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
#define G_TOTAL_GEMS   0x800670CCu
#define G_TOTAL_ORBS   0x8006702Cu
#define GUIDE_PAGES    3
#define GUIDE_ROWS     16

enum { V_CLOSED, V_MAIN, V_GUIDE, V_QUIT };
enum { I_CONTINUE, I_GUIDE, I_SAVE, I_EXIT_LEVEL, I_EXIT_GAME, I_COUNT };
enum { A_NONE, A_SAVE, A_EXIT_LEVEL, A_EXIT_GAME };

static const char* const kItemLabel[I_COUNT] = { "Continue", "Guidebook", "Save Game", "Exit Level", "Exit Game" };

typedef struct {
    char name[24];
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
} Ui;

static Ui s_ui[2];
static volatile int s_ui_ready = -1;   /* the snapshot the section may read */

static int s_view = V_CLOSED, s_cursor, s_page, s_quit_yes;
static int s_items[I_COUNT], s_n_items;
static int s_action, s_action_step;
static uint32_t s_hold;   /* buttons held when the menu closed: kept from the game until released */

static int in_gameplay(void) { return psx_mod_read_word(G_STATE) == 0; }

static void build_items(void) {
    const int slot = spyro_mp_net_my_slot();
    const uint32_t level = psx_mod_read_word(G_LEVEL);
    s_n_items = 0;
    s_items[s_n_items++] = I_CONTINUE;
    s_items[s_n_items++] = I_GUIDE;
    if (slot <= 0) s_items[s_n_items++] = I_SAVE;   /* the host, or no session */
    const int glimmer_first = level == 11 && !psx_mod_read_byte(G_VISITED);
    if (!psx_mod_read_word(G_HOMEWORLD) && !glimmer_first) s_items[s_n_items++] = I_EXIT_LEVEL;
    s_items[s_n_items++] = I_EXIT_GAME;
}

static void read_string(uint32_t a, char* out, int cap) {
    int n = 0;
    if (a >= 0x80000000u && a < 0x80200000u)
        for (; n < cap - 1; ++n) {
            const char c = (char)psx_mod_read_byte(a + (uint32_t)n);
            if (!c) break;
            out[n] = c;
        }
    out[n] = 0;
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
    for (uint32_t i = 0; i < 32; ++i) u->talismans += psx_mod_read_byte(G_TALISMANS + i) != 0;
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
    s_ui_ready = w;
}

static void close_menu(uint32_t raw) {
    s_view = V_CLOSED;
    s_hold = raw;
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
    if (s_action) { *block = s_action_step < 2 ? P_ALL : 0; return 1; }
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
            case I_SAVE:       s_action = A_SAVE; s_action_step = 0; close_menu(raw); break;
            case I_EXIT_LEVEL: s_action = A_EXIT_LEVEL; s_action_step = 0; close_menu(raw); break;
            case I_EXIT_GAME:  s_view = V_QUIT; s_quit_yes = 0; break;
            }
        }
    } else if (s_view == V_GUIDE) {
        if (edge & P_RIGHT) s_page = (s_page + 1) % GUIDE_PAGES;
        if (edge & P_LEFT) s_page = (s_page + GUIDE_PAGES - 1) % GUIDE_PAGES;
        if (edge & (P_TRIANGLE | P_CIRCLE | P_CROSS)) s_view = V_MAIN;
        if (edge & P_START) close_menu(raw);
    } else if (s_view == V_QUIT) {
        if (edge & (P_LEFT | P_RIGHT | P_UP | P_DOWN)) s_quit_yes = !s_quit_yes;
        if (edge & (P_TRIANGLE | P_CIRCLE)) s_view = V_MAIN;
        if (edge & P_CROSS) {
            if (s_quit_yes) { s_action = A_EXIT_GAME; s_action_step = 0; close_menu(raw); }
            else s_view = V_MAIN;
        }
    }
    return 1;
}

/* Once a tick after the game's update: runs a chosen action and publishes
 * what the UI section draws. */
void spyro_mp_menu_tick(CPUState* cpu) {
    if (s_action) {
        const uint32_t state = psx_mod_read_word(G_STATE);
        if (s_action_step == 0) {
            if (state != 0) { s_action = A_NONE; }
            else if (s_action == A_EXIT_GAME) {
                g_mp_api->call(cpu, G_QUIT_GAME);
                s_action = A_NONE;
            } else {
                g_mp_api->call(cpu, G_PAUSE_OPEN);
                s_action_step = 1;
            }
        } else if (s_action_step == 1) {
            if (state != 4) s_action = A_NONE;
            else if (psx_mod_read_word(G_PAUSE_SUB) == 1) {
                psx_mod_write_word(G_PAUSE_TIMER, 0);
                if (s_action == A_SAVE) {
                    psx_mod_write_word(G_PAUSE_ROW, 0);
                    psx_mod_write_word(G_PAUSE_PAGE, 1);
                    s_action_step = 2;   /* the player answers the save pages */
                } else {
                    psx_mod_write_word(G_PAUSE_ROW, 5);
                    psx_mod_write_word(G_PAUSE_PAGE, 0);
                    psx_mod_write_word(G_PAUSE_SUB, 2);
                    s_action_step = 3;
                }
            }
        } else if (state != 4) {
            s_action = A_NONE;   /* the pause is over */
        } else if (s_action_step == 2 && psx_mod_read_word(G_PAUSE_PAGE) == 0 && psx_mod_read_word(G_PAUSE_SUB) == 1) {
            /* back on the main page after saving: close the pause */
            psx_mod_write_word(G_PAUSE_ROW, 0);
            psx_mod_write_word(G_PAUSE_TIMER, 0);
            psx_mod_write_word(G_PAUSE_SUB, 2);
            s_action_step = 3;
        }
    }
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
    static int chat_was_down;
    const int chat_down = g_mp_api->binding_down(self, "chat");
    const int active = in_gameplay() && spyro_mp_net_my_slot() >= 0;
    if (!active) atomic_store(&s_chat_open, 0);
    if (active && s_view == V_CLOSED && chat_down && !chat_was_down)
        atomic_store(&s_chat_open, 1);
    chat_was_down = chat_down;
    atomic_store(&s_roster_open, active && s_view == V_CLOSED &&
                 !atomic_load(&s_chat_open) && g_mp_api->binding_down(self, "players"));
    if (atomic_load(&s_chat_open)) *block |= P_ALL;
    else if (atomic_load(&s_roster_open)) *block |= 1u; /* Select */
}

void spyro_mp_room_names(void) {
    static uint32_t prev_lang = UINT32_MAX;
    if (!in_gameplay()) return;
    const uint32_t lang = psx_mod_read_word(G_LANGUAGE) & 7u;
    if (lang == prev_lang) return;
    char names[256][32] = {{0}};
    for (uint32_t i = 0; i < 29; ++i) {
        const uint8_t level = psx_mod_read_byte(G_LEVEL_IDS + i);
        read_string(psx_mod_read_word(G_NAMES + 4u * (32u * lang + i)), names[level], sizeof names[level]);
    }
    if (atomic_flag_test_and_set(&s_level_names_lock)) return;
    memcpy(s_level_names, names, sizeof s_level_names);
    atomic_flag_clear(&s_level_names_lock);
    prev_lang = lang;
}

static void draw_roster(float width, float height, float unit) {
    if (!atomic_load(&s_roster_open)) return;
    SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int count = spyro_mp_net_roster(peers, SPYRO_MP_MAX_PLAYERS);
    if (!count) return;
    ImGui_SetNextWindowPosEx((ImVec2){ width * 0.5f, height * 0.16f }, ImGuiCond_Always,
                             (ImVec2){ 0.5f, 0 });
    ImGui_SetNextWindowSize((ImVec2){ unit * 10, 0 }, ImGuiCond_Always);
    ImGui_SetNextWindowBgAlpha(0.90f);
    if (ImGui_Begin("##spyro-mp-players", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                    ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui_PushFontFloat(NULL, unit * 0.56f);
        if (ImGui_BeginTable("players", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_RowBg)) {
            for (int i = 0; i < count; ++i) {
                const SpyroMpPeer* peer = &peers[i];
                char level[32] = "";
                if (peer->cur.level < 256 && !atomic_flag_test_and_set(&s_level_names_lock)) {
                    memcpy(level, s_level_names[peer->cur.level], sizeof level);
                    atomic_flag_clear(&s_level_names_lock);
                }
                ImGui_TableNextRow();
                ImGui_TableNextColumn();
                ImGui_TextUnformatted(peer->name[0] ? peer->name : "Spyro");
                ImGui_TableNextColumn();
                ImGui_TextUnformatted(peer->cur.game_state == 0x0B ? "Title screen" :
                                      level[0] ? level : "Loading");
            }
            ImGui_EndTable();
        }
        ImGui_PopFont();
    }
    ImGui_End();
}

static void draw_chat(const openpete_mod_ui_t* ui, float width, float height, float unit) {
    static char draft[SPYRO_MP_CHAT_CAP];
    static int focused, send_failed;
    int editing = atomic_load(&s_chat_open);
    if (editing && (ui->overlay_open() || !ui->keyboard_focus)) {
        atomic_store(&s_chat_open, 0);
        editing = 0;
    }
    if (!editing) {
        draft[0] = 0;
        focused = send_failed = 0;
    }
    const int has_input = editing && ui->keyboard_focus();
    static SpyroMpChatLine lines[SPYRO_MP_CHAT_LINES];
    const int count = spyro_mp_net_chat_lines(lines, editing ? SPYRO_MP_CHAT_LINES : 5);
    const double now = spyro_mp_net_now();
    if (!editing && (!count || now - lines[count - 1].time >= 9.0)) return;

    ImGui_SetNextWindowPosEx((ImVec2){ unit * 0.35f, height - unit * 0.45f }, ImGuiCond_Always,
                             (ImVec2){ 0, 1 });
    ImGui_SetNextWindowSize((ImVec2){ width * 0.44f, 0 }, ImGuiCond_Always);
    ImGui_SetNextWindowBgAlpha(editing ? 0.90f : 0.0f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui_Begin("##spyro-mp-chat", NULL, flags | (editing ? 0 : ImGuiWindowFlags_NoInputs))) {
        ImGui_PushFontFloat(NULL, unit * 0.55f);
        if (editing) ImGui_BeginChild("history", (ImVec2){ 0, unit * 4.5f }, 0, 0);
        for (int i = 0; i < count; ++i) {
            const double age = now - lines[i].time;
            if (!editing && age >= 9.0) continue;
            const float alpha = editing || age < 7.0 ? 1.0f : (float)((9.0 - age) / 2.0);
            ImGui_PushStyleVar(ImGuiStyleVar_Alpha, alpha);
            ImGui_TextWrapped("%s  %s", lines[i].name, lines[i].text);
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
            const int sent = ImGui_InputTextWithHint("##message", "Room chat", draft, sizeof draft,
                                                       ImGuiInputTextFlags_EnterReturnsTrue);
            if ((has_input && ImGui_IsKeyPressed(ImGuiKey_Escape)) ||
                (sent && (!draft[0] || spyro_mp_net_chat_send(draft))))
                atomic_store(&s_chat_open, 0);
            else if (sent) {
                send_failed = 1;
                focused = 0;
            }
            if (send_failed) ImGui_TextUnformatted("Check the 200-character limit or wait before sending again.");
        }
        ImGui_PopFont();
    }
    ImGui_End();
}

static void centered(const char* s, ImU32 col) {
    const float w = ImGui_CalcTextSize(s).x;
    const float avail = ImGui_GetContentRegionAvail().x;
    if (avail > w) ImGui_SetCursorPosX(ImGui_GetCursorPosX() + (avail - w) * 0.5f);
    ImGui_PushStyleColor(ImGuiCol_Text, col);
    ImGui_TextUnformatted(s);
    ImGui_PopStyleColorEx(1);
}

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
        snprintf(line, sizeof line, on ? "> %s <" : "%s", kItemLabel[u->items[i]]);
        centered(line, on ? WHITE : GOLD);
    }
}

static void draw_quit(const Ui* u, float unit) {
    centered("Exit the game?", GOLD);
    centered("Progress since the last save is lost.", DIM);
    ImGui_Dummy((ImVec2){ 0, unit * 0.3f });
    centered(u->cursor ? "> Yes <      No  " : "  Yes      > No <", WHITE);
}

static void draw_guide(const Ui* u, float unit) {
    char line[96];
    snprintf(line, sizeof line, "< World %d: %s >", u->page + 1, u->world);
    centered(line, WHITE);
    snprintf(line, sizeof line, "Gems %d    Orbs %d    Talismans %d", u->total_gems, u->total_orbs, u->talismans);
    centered(line, DIM);
    ImGui_Dummy((ImVec2){ 0, unit * 0.2f });
    if (ImGui_BeginTable("spyro-mp-guide", 5, ImGuiTableFlags_SizingFixedFit)) {
        for (int i = 0; i < u->n_rows; ++i) {
            const Row* r = &u->rows[i];
            ImGui_TableNextRow();
            ImGui_TableNextColumn();
            colored(r->listed_name ? GOLD : DIM, r->listed_name ? r->name : "----------");
            ImGui_TableNextColumn();
            snprintf(line, sizeof line, "%3d%%", r->pct);
            colored(GOLD, line);
            ImGui_TableNextColumn();
            snprintf(line, sizeof line, "Gems %d/%d", r->gems, r->gems_max);
            colored(r->gems_max && r->gems >= r->gems_max ? WHITE : GOLD, line);
            ImGui_TableNextColumn();
            if (r->orbs_max) {
                snprintf(line, sizeof line, "Orbs %d/%d", r->orbs, r->orbs_max);
                colored(r->orbs >= r->orbs_max ? WHITE : GOLD, line);
            }
            ImGui_TableNextColumn();
            if (r->talisman >= 0) colored(r->talisman ? WHITE : DIM, r->talisman ? "Talisman" : "No talisman");
        }
        ImGui_EndTable();
    }
    ImGui_Dummy((ImVec2){ 0, unit * 0.2f });
    centered("Left/Right: world    Triangle: back", DIM);
}

static void ui_draw(const openpete_mod_ui_t* ui) {
    ImGuiIO* io = ImGui_GetIO();
    const float unit = io->DisplaySize.y / 18.0f;   /* one text line */
    draw_effects(io->DisplaySize.x, io->DisplaySize.y);
    draw_roster(io->DisplaySize.x, io->DisplaySize.y, unit);
    draw_chat(ui, io->DisplaySize.x, io->DisplaySize.y, unit);
    const int r = s_ui_ready;
    if (r < 0) return;
    const Ui* u = &s_ui[r];
    if (u->view == V_CLOSED) return;
    ImGui_SetNextWindowPosEx((ImVec2){ io->DisplaySize.x * 0.5f, io->DisplaySize.y * 0.5f }, ImGuiCond_Always,
                             (ImVec2){ 0.5f, 0.5f });
    ImGui_SetNextWindowBgAlpha(0.78f);
    ImGui_PushStyleVar(ImGuiStyleVar_WindowRounding, unit * 0.3f);
    ImGui_PushStyleVarImVec2(ImGuiStyleVar_WindowPadding, (ImVec2){ unit * 0.8f, unit * 0.5f });
    ImGui_PushStyleVarImVec2(ImGuiStyleVar_CellPadding, (ImVec2){ unit * 0.35f, unit * 0.05f });
    ImGui_PushStyleColor(ImGuiCol_WindowBg, IM_COL32(20, 24, 40, 255));
    ImGui_PushStyleColor(ImGuiCol_Border, IM_COL32(200, 160, 60, 200));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (ImGui_Begin("##spyro-mp-pause", NULL, flags)) {
        ImGui_PushFontFloat(NULL, u->view == V_GUIDE ? unit * 0.62f : unit * 0.8f);
        if (u->view == V_MAIN) draw_main(u, unit);
        else if (u->view == V_GUIDE) draw_guide(u, unit);
        else if (u->view == V_QUIT) draw_quit(u, unit);
        ImGui_PopFont();
    }
    ImGui_End();
    ImGui_PopStyleColorEx(2);
    ImGui_PopStyleVarEx(3);
}
OPENPETE_MOD_UI_SECTION_FLAGS(ui_draw, OPENPETE_MOD_UI_ALWAYS)
