/* Spyro 2 title menu changes (NTSC-U, SCUS-94425).
 *
 *   - After "Press Start" the memory card choice is skipped: card 1 is taken
 *     and the choice screen is never seen; the card messages read "Loading...".
 *   - The "Memory Card 1  (triangle) to Return" line is gone, and so is
 *     triangle on the New Game / Load Game row (it led back to the card choice).
 *   - "Room Setup" and "Settings" entries under that row open the in-game
 *     menu (spyro_menu_ui.cpp): the Multiplayer page on its own, or the
 *     Settings list. Their labels are drawn by spyro_pixel_ui.cpp (the title
 *     has no text font).
 *
 * Input goes through a pad transform (player 1, offline only): on the title
 * screen it presses cross for the card choice and takes the buttons that move
 * to and pick those entries. Drawing goes through function-filter hooks on the
 * title overlay; overlay code is compiled in shards, and a hooked function is
 * seen only when called from another shard (both hooks below are). Every hook
 * checks the game state and the overlay's first instruction, so another
 * overlay at the same address is left alone.
 *
 * Title overlay facts (from RAM dumps of the running game):
 *   game state [0x800681C8] = 0x0B on the title screen
 *   phase [0x80067E08] and substate [0x80067E0C]: see card_steps() / on_row()
 *   [0x80067E10] = frames in this substate
 *   0x80077E3C draws the card line (sprite 60 + card), called by the row's
 *   drawing code; 0x80079878 draws a menu sprite (x, y, id, highlight): New
 *   Game returns to 0x8007C9C0, Load Game to 0x8007CB60.
 */
#include "mod_plugins.h"
#include "cpu_state.h"

#include <stdint.h>
#include <stdio.h>

void spyro_menu_open_page(const char* section);  /* spyro_menu_ui.cpp; NULL: Settings */
void spyro_title_activate(void);     /* called from spyro_mp.c's activation */
int spyro_mp_net_card_wait(void);    /* spyro_mp_net.cpp */

#define T_GAME_STATE    0x800681C8u
#define T_STATE_TITLE   0x0Bu
#define T_SUBSTATE      0x80067E0Cu
#define T_FRAMES        0x80067E10u

#define T_PHASE         0x80067E08u

/* (phase, substate) pairs of the stock flow after Press Start:
 * (0,2) card choice -> (0,3) -> (2,4) card read, waits for cross -> (1,1) row. */
static int card_steps(uint32_t phase, uint32_t sub) {
    return (phase == 0 && (sub == 2 || sub == 3)) || (phase == 2 && sub == 4);
}
static int on_row(uint32_t phase, uint32_t sub) { return phase == 1 && sub == 1; }

#define T_FN_CARD_LINE  0x80077E3Cu
#define T_FN_SPRITE     0x80079878u

#define T_RA_NEW_GAME   0x8007C9C0u
#define T_RA_LOAD_GAME  0x8007CB60u

/* First instruction of each overlay function (addiu sp,sp,-N). */
#define T_OP_CARD_LINE  0x27BDFFE8u
#define T_OP_SPRITE     0x27BDFFC0u


/* PSX pad bits (active-low on the wire). */
#define PAD_START    0x0008u
#define PAD_UP       0x0010u
#define PAD_RIGHT    0x0020u
#define PAD_DOWN     0x0040u
#define PAD_LEFT     0x0080u
#define PAD_TRIANGLE 0x1000u
#define PAD_CROSS    0x4000u

/* Title entries under the New Game / Load Game row. */
enum { T_ROW = 0, T_MULTIPLAYER = 1, T_SETTINGS = 2, T_ENTRIES = 3 };
static volatile int s_cursor;      /* T_ROW, or the entry it is on */
#define s_on_options (s_cursor != T_ROW)
static uint32_t s_prev_held;       /* host buttons of the last transform */
static unsigned s_n_pad, s_n_card, s_n_open;
static int s_auto_card = 1;  /* debug: "auto 0" turns the card skip off, "auto 2" only its pressing */
static volatile uint32_t s_test_mask, s_test_calls;  /* debug: "press <mask> <n>" */

static int on_title(void) { return psx_mod_read_word(T_GAME_STATE) == T_STATE_TITLE; }

static int title_overlay(uint32_t fn, uint32_t first_op) {
    return on_title() && psx_mod_read_word(fn) == first_op;
}

/* Main thread, possibly several times a guest frame: depends only on the
 * host buttons and game state (edges come from the host buttons). */
static int title_pad(const PSXModPadFrame* in, PSXModPadOutput* out) {
    /* Only pad 1: the other pad's call must not reset the held buttons, or
     * a held direction counts as a new press on every frame. */
    if (in->player != 0) return 0;
    uint32_t raw = ~in->buttons & 0xFFFFu;
    if (s_test_calls) { --s_test_calls; raw |= s_test_mask; }
    const uint32_t edge = raw & ~s_prev_held;
    s_prev_held = raw;
    if (!on_title()) {
        s_cursor = T_ROW;
        if (!(raw & ~(~in->buttons & 0xFFFFu))) return 0;
        out->buttons = ~raw & 0xFFFFu;  /* debug presses outside the title */
        return 1;
    }
    ++s_n_pad;
    uint32_t held = raw;
    const uint32_t sub = psx_mod_read_word(T_SUBSTATE);
    const uint32_t phase = psx_mod_read_word(T_PHASE);
    if (card_steps(phase, sub)) {
        /* Card choice and read: keep card 1 and tap cross through them. */
        s_cursor = T_ROW;
        held &= ~(uint32_t)(PAD_TRIANGLE | PAD_LEFT | PAD_RIGHT | PAD_CROSS);
        const uint32_t frames = psx_mod_read_word(T_FRAMES);
        if (phase == 0 && sub == 2 && spyro_mp_net_card_wait()) {
            /* Joining: the card is read only once the host's save is in. */
        } else if (s_auto_card != 1) held |= raw & (PAD_CROSS | PAD_LEFT | PAD_RIGHT | PAD_TRIANGLE);
        else if (frames >= 2 && (frames & 2)) held |= PAD_CROSS;  /* press, release, press... */
    } else if (on_row(phase, sub)) {
        held &= ~(uint32_t)PAD_TRIANGLE;
        if (edge & PAD_DOWN) s_cursor = (s_cursor + 1) % T_ENTRIES;
        if (edge & PAD_UP) s_cursor = (s_cursor + T_ENTRIES - 1) % T_ENTRIES;
        if (s_on_options) {
            if (edge & (PAD_CROSS | PAD_START)) {
                ++s_n_open;
                spyro_menu_open_page(s_cursor == T_MULTIPLAYER ? "Multiplayer" : 0);
            }
            held &= ~(uint32_t)(PAD_CROSS | PAD_START | PAD_LEFT | PAD_RIGHT);
        }
    } else {
        s_cursor = T_ROW;
        if (held == (~in->buttons & 0xFFFFu)) return 0;
    }
    out->buttons = ~held & 0xFFFFu;
    return 1;
}

/* The card line is not drawn. The entries take its place, drawn by
 * spyro_pixel_ui.cpp over the game's picture (see spyro_title_options_label). */
static int card_line_filter(CPUState* cpu, uint32_t address) {
    (void)address;
    if (!title_overlay(T_FN_CARD_LINE, T_OP_CARD_LINE)) return 0;
    ++s_n_card;
    cpu->gpr[2] = 0;
    return 1;
}

/* For the labels: -1 hidden, else which entry is lit (0 none, T_MULTIPLAYER
 * or T_SETTINGS; the game's own highlight blink, lit for 11 of 16 frames).
 * Any thread. */
int spyro_title_options_label(void) {
    if (!title_overlay(T_FN_CARD_LINE, T_OP_CARD_LINE)) return -1;
    if (!on_row(psx_mod_read_word(T_PHASE), psx_mod_read_word(T_SUBSTATE))) return -1;
    return (psx_mod_read_word(T_FRAMES) & 0xF) < 11 ? s_cursor : 0;
}

/* While an entry has the cursor, neither New Game nor Load Game is lit. */
/* The memory card messages: "Accessing MEMORY CARDS..." while the game
 * reads the card, and the card choice (phase 2, substate 4: "Select MEMORY
 * CARD:" and the two slots; the pad transform makes the choice). None is
 * drawn: spyro_pixel_ui.cpp writes "Loading..." where the message was, so
 * nothing on screen speaks of memory cards. */
#define T_SPR_ACCESSING 0x20u
#define T_SPR_SELECT    0x29u
#define T_SPR_SLOT1     0x42u
#define T_SPR_SLOT2     0x43u

static volatile uint32_t s_loading_seq;          /* +1 per hidden message drawn */
static volatile uint32_t s_loading_x, s_loading_y;

/* For the overlay: on the title screen, the count of hidden messages so far
 * (it moves while the message would be on screen) and where it was drawn
 * (PS1 coordinates: left of its 128-wide cell, top). 0 elsewhere. */
int spyro_title_loading(uint32_t* seq, uint32_t* x, uint32_t* y) {
    if (!title_overlay(T_FN_SPRITE, T_OP_SPRITE)) return 0;
    *seq = s_loading_seq;
    *x = s_loading_x;
    *y = s_loading_y;
    return 1;
}

static int sprite_filter(CPUState* cpu, uint32_t address) {
    (void)address;
    if (!title_overlay(T_FN_SPRITE, T_OP_SPRITE)) return 0;
    if (s_auto_card) {
        const uint32_t id = cpu->gpr[6] & 0xFFu;
        const int choice = psx_mod_read_word(T_PHASE) == 2 && psx_mod_read_word(T_SUBSTATE) == 4;
        if (id == T_SPR_ACCESSING || (choice && id == T_SPR_SELECT)) {
            s_loading_x = cpu->gpr[4];
            s_loading_y = cpu->gpr[5];
            ++s_loading_seq;
            cpu->gpr[2] = 0;
            return 1;
        }
        if (choice && (id == T_SPR_SLOT1 || id == T_SPR_SLOT2)) { cpu->gpr[2] = 0; return 1; }
    }
    if (!s_on_options) return 0;
    const uint32_t ra = cpu->gpr[31];
    if (ra == T_RA_NEW_GAME || ra == T_RA_LOAD_GAME) cpu->gpr[7] = 0;
    return 0;
}

void spyro_title_activate(void) {
    static const PSXModPadTransform k_transform = {
        sizeof(PSXModPadTransform),
        PSX_MOD_PAD_TYPE_BIT(PSX_MOD_PAD_DIGITAL) | PSX_MOD_PAD_TYPE_BIT(PSX_MOD_PAD_DUALSHOCK),
        PSX_MOD_PAD_DIGITAL,
        title_pad,
    };
    (void)psx_mod_set_pad_transform(0, &k_transform);
}

/* Debug server: {"cmd":"mod_cmd","name":"title","args":""} reports activity;
 * "auto 0|1|2" turns the card skip off/on/hiding only, "press <hex mask> <n>" holds pad bits
 * for n pad reads (debug-server presses bypass the pad transform). */
static int title_command(const char* args, char* reply, int cap) {
    unsigned a, b;
    if (args && sscanf(args, "auto %u", &a) == 1) s_auto_card = (int)a;
    if (args && sscanf(args, "press %x %u", &a, &b) == 2) { s_test_mask = a; s_test_calls = b; }
    snprintf(reply, (size_t)cap, "pad=%u card_line=%u opened=%u options=%d auto=%d",
             s_n_pad, s_n_card, s_n_open, s_on_options, s_auto_card);
    return 0;
}

PSX_MOD_CONSTRUCTOR(spyro_register_title) {
    (void)psx_mod_register_command("title", title_command);
    (void)psx_mod_register_function_filter_plugin("spyro.multiplayer", T_FN_CARD_LINE, card_line_filter);
    (void)psx_mod_register_function_filter_plugin("spyro.multiplayer", T_FN_SPRITE, sprite_filter);
}
