#include "spyro_mp_save.h"
#include "spyro_mp_net.h"
#include "spyro_mp_text.h"
#include <psx_runtime.h>
#include <string.h>

/* Use the original save codecs with the host's card API. The PC UI owns
 * selection, confirmation and errors while the original save stays portable. */
#define GAME_STATE          0x800681C8u
#define PAUSE_DRAW          0x800145ACu
#define PAUSE_SUBSTATE      0x800698F0u
#define PAUSE_ROW           0x800698F4u
#define PAUSE_PAGE          0x800698F8u
#define TITLE_OVERLAY       34u
#define NATIVE_SAVE_MENU    0x80077E70u
#define RESET_GAME          0x8007644Cu
#define PERMANENT_SUPERFLAME 0x800698BBu
#define ENCODE_EMPTY        0x800766A0u
#define ENCODE_SAVE         0x8007677Cu
#define DECODE_SAVE         0x800769BCu
#define START_GAME          0x800771FCu
#define SAVE_HEADER         0x8006410Cu
#define SAVE_SELECTED       0x80067E20u
#define SAVE_SELECTED_SLOT  0x80067E24u
#define SAVE_SELECTED_PORT  0x80067E28u
#define SAVE_CARD_PORT      0x80067E30u
#define SAVE_TIMESTAMPS     0x80067E54u
#define LEVEL_IDS           0x80064994u
#define LEVEL_NAMES         0x800649B4u
#define LANGUAGE            0x80067118u
#define HEADER_BYTES        0x200u
#define RECORD_BYTES        0x600u
#define CHECKSUM_OFFSET     0x5A8u
#define FILE_BYTES          (HEADER_BYTES + MP_SAVE_SLOTS * RECORD_BYTES)
#define CARD_FRAME_BYTES    128u
#define CARD_BLOCK_BYTES    8192u
#define CARD_BYTES          (16u * CARD_BLOCK_BYTES)

#include "spyro_mp_complete_record.h"

static const char kFilename[] = "BASCUS-94425SP2RR";
extern const openpete_mod_api_t* g_mp_api;
static openpete_mod_t* s_mod;
static uint32_t s_guest_record;
static uint8_t* s_record_view;
static uint8_t s_file[FILE_BYTES], s_before[FILE_BYTES];
static uint8_t s_complete_header[HEADER_BYTES];
static int s_scan;
static int s_active_slot = -1;
static int s_pending_slot = -1;
static int s_save_ticks, s_save_result;

static uint32_t game_call(CPUState* cpu, uint32_t addr, uint32_t arg) {
    const uint32_t a0 = cpu->a0, a1 = cpu->a1, a2 = cpu->a2, a3 = cpu->a3;
    const uint32_t v0 = cpu->v0, v1 = cpu->v1;
    cpu->a0 = arg;
    g_mp_api->call(cpu, addr);
    const uint32_t ret = cpu->v0;
    cpu->a0 = a0; cpu->a1 = a1; cpu->a2 = a2; cpu->a3 = a3;
    cpu->v0 = v0; cpu->v1 = v1;
    return ret;
}

static unsigned record_offset(int slot) {
    return HEADER_BYTES + (unsigned)slot * RECORD_BYTES;
}

static int record_state(const uint8_t* record) {
    uint32_t sum = 0;
    for (unsigned i = 0; i < CHECKSUM_OFFSET; ++i) sum += record[i];
    uint32_t expected;
    memcpy(&expected, record + CHECKSUM_OFFSET, sizeof expected);
    if (sum != expected) return MP_SAVE_INVALID;
    if (!record[0x11]) return MP_SAVE_EMPTY;
    for (unsigned i = 0; i < 29; ++i)
        if (record[0] == psx_mod_read_byte(LEVEL_IDS + i)) return MP_SAVE_VALID;
    return MP_SAVE_INVALID;
}

/* A host with an unsaved 100% game exports only the template. The guest
 * mounts it through the ordinary read-only session card path. */
void spyro_mp_save_complete_card(uint8_t* card) {
    memset(card, 0, CARD_BYTES);
    card[0] = 'M';
    card[1] = 'C';
    card[CARD_FRAME_BYTES - 1] = 'M' ^ 'C';
    for (unsigned i = 1; i < 16; ++i) {
        uint8_t* dir = card + i * CARD_FRAME_BYTES;
        dir[0] = i == 1 ? 0x51 : 0xA0;
        dir[8] = dir[9] = 0xFF;
        if (i == 1) {
            dir[5] = CARD_BLOCK_BYTES >> 8;
            memcpy(dir + 10, kFilename, sizeof kFilename);
        }
        for (unsigned j = 0; j < CARD_FRAME_BYTES - 1; ++j)
            dir[CARD_FRAME_BYTES - 1] ^= dir[j];
    }
    memcpy(card + CARD_BLOCK_BYTES, s_complete_header, sizeof s_complete_header);
    memcpy(card + CARD_BLOCK_BYTES + HEADER_BYTES, kCompleteRecord, sizeof kCompleteRecord);
}

static int read_file(void) {
    const int status = g_mp_api->card_block_read(s_mod, 0, kFilename, s_file, sizeof s_file);
    if (status > 0) memset(s_file, 0, sizeof s_file);
    if (status == 0 && (s_file[0] != 'S' || s_file[1] != 'C')) return -1;
    return status;
}

int spyro_mp_save_scan(SpyroMpSaveSlot slots[MP_SAVE_SLOTS]) {
    const int status = read_file();
    s_scan = status;
    memcpy(s_before, s_file, sizeof s_before);
    for (int i = 0; i < MP_SAVE_SLOTS; ++i) {
        const uint8_t* record = s_file + record_offset(i);
        slots[i] = (SpyroMpSaveSlot){
            status < 0 ? MP_SAVE_INVALID : record_state(record),
            status == 0 ? record[0] : 0
        };
    }
    return status < 0 ? -1 : 0;
}

void spyro_mp_save_level_name(unsigned level, char* out, unsigned cap) {
    if (!cap) return;
    out[0] = 0;
    for (unsigned index = 0; index < 29; ++index) {
        if (level != psx_mod_read_byte(LEVEL_IDS + index)) continue;
        const unsigned lang = psx_mod_read_word(LANGUAGE) & 7u;
        uint32_t src = psx_mod_read_word(LEVEL_NAMES + 4u * (32u * lang + index));
        if (src < 0x80010000u || src >= 0x9F000000u - cap) return;   /* the Spanish names are past the 2 MB */
        for (unsigned n = 0; n + 1 < cap; ++n) {
            out[n] = (char)psx_mod_read_byte(src + n);
            if (!out[n]) break;
        }
        out[cap - 1] = 0;
        spyro_mp_disc_text(out);
        return;
    }
}

static void select_slot(int slot) {
    const int persist = slot >= 0 && spyro_mp_save_can_write();
    psx_mod_write_word(SAVE_SELECTED, persist);
    psx_mod_write_word(SAVE_SELECTED_SLOT, persist ? (uint32_t)slot : 0);
    psx_mod_write_word(SAVE_SELECTED_PORT, persist ? 0u : UINT32_MAX);
    psx_mod_write_word(SAVE_CARD_PORT, 0);
    s_active_slot = persist || slot == SPYRO_MP_CARD_NEW_GAME || slot == SPYRO_MP_CARD_COMPLETE_GAME ? slot : -1;
}

static void publish_timestamps(void) {
    for (int i = 0; i < MP_SAVE_SLOTS; ++i) {
        const uint8_t* record = s_file + record_offset(i);
        uint32_t timestamp = UINT32_MAX;
        if (record_state(record) == MP_SAVE_VALID)
            memcpy(&timestamp, record + 0x0C, sizeof timestamp);
        psx_mod_write_word(SAVE_TIMESTAMPS + 4u * (unsigned)i, timestamp);
    }
}

int spyro_mp_save_load(CPUState* cpu, int slot) {
    if (slot >= MP_SAVE_SLOTS || slot < -1) return -1;
    const int new_local = slot < 0 && spyro_mp_save_can_write();
    const int complete = new_local && g_mp_api->config_bool(s_mod, "developer.complete_new_game", 0);
    if (slot >= 0) {
        if (read_file() != 0 || record_state(s_file + record_offset(slot)) != MP_SAVE_VALID)
            return -1;
        memcpy(s_record_view, s_file + record_offset(slot), RECORD_BYTES);
    } else if (complete) {
        if (record_state(kCompleteRecord) != MP_SAVE_VALID) return -1;
        for (unsigned i = 0; i < HEADER_BYTES; ++i)
            s_complete_header[i] = psx_mod_read_byte(SAVE_HEADER + i);
        if (s_complete_header[0] != 'S' || s_complete_header[1] != 'C') return -1;
        memcpy(s_record_view, kCompleteRecord, RECORD_BYTES);
    }
    game_call(cpu, RESET_GAME, 0);
    if (slot >= 0) {
        game_call(cpu, DECODE_SAVE, s_guest_record);
        publish_timestamps();
        g_mp_api->log(s_mod, OP_MOD_LOG_INFO, "loaded save file %d", slot + 1);
    } else if (complete) {
        game_call(cpu, DECODE_SAVE, s_guest_record);
        g_mp_api->log(s_mod, OP_MOD_LOG_INFO, "started a new game with 100%% completion");
    } else {
        /* The native reset leaves the previous game's permanent flame flag. */
        psx_mod_write_byte(PERMANENT_SUPERFLAME, 0);
    }
    if (new_local) slot = complete ? SPYRO_MP_CARD_COMPLETE_GAME : SPYRO_MP_CARD_NEW_GAME;
    select_slot(slot);
    game_call(cpu, START_GAME, slot >= 0 || complete ? 0u : 1u);
    return 0;
}

int spyro_mp_save_can_write(void) {
    return !spyro_mp_net_is_join() && !spyro_mp_net_guest_card();
}

int spyro_mp_save_begin(int slot) {
    if (!spyro_mp_save_can_write() || slot < 0 || slot >= MP_SAVE_SLOTS ||
        s_pending_slot >= 0 || psx_mod_read_word(GAME_STATE) != 0) return -1;
    if (s_scan < 0) return -1;
    s_pending_slot = slot;
    s_save_ticks = 0;
    s_save_result = 0;
    /* Enter the save page's internal loader. Its draw stays hidden, and the
     * only callable menu body is our overlay-bound replacement below. */
    psx_mod_write_word(PAUSE_SUBSTATE, 1);
    psx_mod_write_word(PAUSE_ROW, 0);
    psx_mod_write_word(PAUSE_PAGE, 1);
    psx_mod_write_word(GAME_STATE, 4);
    return 0;
}

static void on_save_overlay(CPUState* cpu) {
    if (s_pending_slot < 0) {
        g_mp_api->base(cpu);
        return;
    }
    int result = -1;
    if (s_save_ticks < 120 && spyro_mp_save_can_write()) {
        if (s_scan > 0) {
            for (unsigned i = 0; i < HEADER_BYTES; ++i)
                s_file[i] = psx_mod_read_byte(SAVE_HEADER + i);
            for (int i = 0; i < MP_SAVE_SLOTS; ++i) {
                if (i == s_pending_slot) continue;
                game_call(cpu, ENCODE_EMPTY, s_guest_record);
                memcpy(s_file + record_offset(i), s_record_view, RECORD_BYTES);
            }
        }
        game_call(cpu, ENCODE_SAVE, s_guest_record);
        memcpy(s_file + record_offset(s_pending_slot), s_record_view, RECORD_BYTES);
        if (s_file[0] == 'S' && s_file[1] == 'C' &&
            record_state(s_file + record_offset(s_pending_slot)) == MP_SAVE_VALID) {
            const int previous = s_active_slot;
            select_slot(s_pending_slot);
            if (g_mp_api->card_block_store(s_mod, 0, kFilename, s_file,
                                           s_scan == 0 ? s_before : NULL, sizeof s_file) == 0) {
                publish_timestamps();
                g_mp_api->log(s_mod, OP_MOD_LOG_INFO, "saved file %d", s_pending_slot + 1);
                result = 1;
            } else select_slot(previous);
        }
    }
    /* The native pause loader owns overlay/VRAM cleanup after row 2. */
    s_save_result = result;
    psx_mod_write_word(PAUSE_ROW, 3);
}

int spyro_mp_save_tick(void) {
    if (s_pending_slot < 0) return 0;
    ++s_save_ticks;
    if (s_save_result && psx_mod_read_word(PAUSE_PAGE) == 0 &&
        psx_mod_read_word(PAUSE_SUBSTATE) == 1) {
        psx_mod_write_word(GAME_STATE, 0);
        s_pending_slot = -1;
        return s_save_result;
    }
    if (psx_mod_read_word(GAME_STATE) != 4) {
        s_pending_slot = -1;
        return -1;
    }
    return 0;
}

int spyro_mp_save_busy(void) { return s_pending_slot >= 0; }
int spyro_mp_save_active_slot(void) { return s_active_slot; }
void spyro_mp_save_forget_slot(void) { s_active_slot = -1; }

static void pause_if_native(CPUState* cpu) {
    if (!spyro_mp_save_busy()) g_mp_api->base(cpu);
}

int spyro_mp_save_init(openpete_mod_t* self) {
    s_mod = self;
    void* guest_view = NULL;
    s_guest_record = g_mp_api->guest_alloc(self, RECORD_BYTES, 4, 0, &guest_view);
    s_record_view = guest_view;
    if (!s_guest_record || !s_record_view) return -1;
    if (g_mp_api->override_addr(self, PAUSE_DRAW, pause_if_native) != 0) return -1;
    return g_mp_api->override_ovl(self, TITLE_OVERLAY, NATIVE_SAVE_MENU, on_save_overlay);
}
