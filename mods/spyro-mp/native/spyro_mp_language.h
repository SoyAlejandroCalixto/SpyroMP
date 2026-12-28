/* mods/spyro-mp/native/spyro_mp_language.h - the game in Spanish, with the text
 * and the voices of the player's own European disc (SCES-02104).
 *
 * The engine maps that disc past the end of the booted one (disc_image.h). Both
 * discs hold the same levels, characters and dialogues in the same order, so
 * nothing is translated here: a dialogue is looked up by its character and
 * number. The object data of the level stays as the USA disc has it, because
 * the other players receive parts of it. The text and the voice are lent to
 * StartDialog for one call and the originals put back, so every player can
 * choose a language. See "Language" in games/spyro-2/RAM_MAP.md. */
#ifndef SPYRO_MP_LANGUAGE_H
#define SPYRO_MP_LANGUAGE_H

#include <math.h>
#include <stdlib.h>

#define LANG_VOICE_LBA   250000u   /* DISC_LANGUAGE_VOICE_LBA */
#define LANG_DISC_LBA    500000u   /* DISC_LANGUAGE_DISC_LBA */
#define LANG_EXE_LBA     24u       /* SCES_021.04 */
#define LANG_EXE_SIZE    380928u
#define LANG_WAD_LBA     500u
#define LANG_BLOCK_MAX   0x60000u
#define LANG_LEVELS      29u
#define LANG_EN          3u        /* sub-blocks of a level: 3 + language */
#define LANG_ES          6u

#define LANG_LEVEL_N     0x80066F54u
#define LANG_MOBYS       0x80066F14u
#define LANG_MOBYS_END   0x800670BCu
#define LANG_TALKER      0x80066F78u
#define LANG_VOICES      0x80066F20u   /* {s16 channel, s16 sectors, u32 sector} */
#define LANG_SPEECH_BASE 0x80066D44u   /* first sector of SPEECH.STR */
#define LANG_DRAW_DIALOG 0x80013BC4u
#define LANG_MOBY        0x58u

/* Story scenes: the overlay that plays them gets a piece of two seconds at a
 * time, {offset of its sound, size, ...}, and sends the sound to the SPU. */
#define LANG_SCENE_OVERLAY 34u
#define LANG_SCENE_PIECE   0x80073C64u   /* (piece, number, two buffers) */
#define LANG_SCENE_INDEX   0x80068C3Cu   /* WAD entry - 96 */
#define LANG_SCENE_PIECES  0x80068C58u
#define LANG_SCENE_FIRST   132u          /* five entries per scene, one per language */
#define LANG_SCENE_COUNT   11u
#define LANG_SOUND_SIZE    0x6270u

#define LANG_SCRIPTS_CAP 8192u     /* the longest character needs about 5 KB */
#define LANG_LINES       64u
#define LANG_VOICES_MAX  64u
#define LANG_NAME_CAP    96u
#define LANG_FIXED_CAP   6144u

#define LANG_LEVEL_NAMES 0x800649B4u
#define LANG_SIGNS       32u
#define LANG_HEADINGS    0x80061AF8u   /* empty on the USA disc: it draws pictures */
#define LANG_SPRITE      0x800520CCu   /* (sprite, x, y, width) */
#define LANG_TITLE_TEXT  0x8004D984u   /* (text, middle, y, palette) */

/* String pointers of SCUS_944.25 and the ones in SCES_021.04 with the same
 * meaning in Spanish: pointer i of the first is pointer first + step * i of the
 * second, which keeps its five languages together or in one table each. */
static const struct { uint32_t us, eu; uint8_t count, first, step; } kLangFixed[] = {
    { 0x80061930u, 0x80065D7Cu,  4, 12, 1 },   /* speedway targets */
    { 0x80061988u, 0x80065E14u,  4, 12, 1 },
    { 0x800619E0u, 0x80065EACu,  4, 12, 1 },
    { 0x80061A38u, 0x80065F44u,  4, 12, 1 },
    { 0x80061AF0u, 0x8006603Cu,  2,  6, 1 },   /* two icebuilders */
    { LANG_HEADINGS, 0x8006603Cu, 3, 13, 5 },  /* headings of a speedway: won, crashed, out of time */
    { 0x80061B04u, 0x8006603Cu, 43, 28, 5 },   /* results, saving, notices */
    { 0x80063A9Cu, 0x80068360u, 27, 81, 1 },   /* pause menu */
    { 0x80064720u, 0x800693F4u, 20, 60, 1 },   /* skill points */
    { LANG_LEVEL_NAMES, 0x800697C8u, 32, 96, 1 },   /* level names */
};
#define LANG_FIXED_MAX    143u
#define LANG_TALISMAN_PTR 0x80061B40u   /* " Talisman", written after the level's name */

typedef struct {
    uint8_t* data;
    uint32_t size;
    uint32_t voices, voice_count;   /* offsets in data */
    uint32_t mobys, moby_count;
} lang_block_t;

static int          s_lang_want;               /* the setting */
static int          s_lang_ready;              /* 1 found, -1 no European disc */
static uint32_t     s_lang_scripts, s_lang_voices, s_lang_name, s_lang_fixed;   /* guest memory */
static uint8_t*     s_lang_exe;
static lang_block_t s_lang_en, s_lang_es;
static int          s_lang_level = -1;
static uint32_t     s_lang_talker;             /* the moby whose name is in s_lang_name */
static uint32_t     s_lang_original[LANG_FIXED_MAX], s_lang_spanish[LANG_FIXED_MAX];
static uint32_t     s_lang_plain[LANG_SIGNS], s_lang_sign[LANG_SIGNS];   /* the level names, and as a portal's sign has them */
static int          s_lang_applied;

static uint32_t lang_u32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }

static uint16_t lang_moby_type(const uint8_t* moby) { uint16_t v; memcpy(&v, moby + 0x36, 2); return v; }

/* Read bytes of a file of the European disc. */
static int lang_read(uint32_t file_lba, uint32_t offset, void* dst, uint32_t len) {
    uint8_t raw[2352];
    uint8_t* out = (uint8_t*)dst;
    while (len) {
        const uint32_t at = offset % 2048u, n = len < 2048u - at ? len : 2048u - at;
        if (g_mp_api->read_sector(g_self, "spyro-2", LANG_DISC_LBA + file_lba + offset / 2048u, raw) != 0) return 0;
        memcpy(out, raw + 24 + at, n);
        out += n;
        offset += n;
        len -= n;
    }
    return 1;
}

/* Find the voice table and the objects of a level's block, the way the loader
 * (0x8001CE88) walks it: {size, voices}, {size, count, mobys}, {size, count,
 * pointers}, {count, relocations}. */
static int lang_parse(lang_block_t* b) {
    const uint8_t* d = b->data;
    for (uint32_t v = 0; v + 16u < b->size; v += 4u) {
        const uint32_t vn = lang_u32(d + v);
        if (vn < 4u || vn >= 0x1000u || vn % 8u != 4u || v + vn + 8u > b->size) continue;
        const uint32_t m = v + vn, mn = lang_u32(d + m), count = lang_u32(d + m + 4u);
        if (!count || count > 600u || mn < count * LANG_MOBY + 8u || mn >= 0x20000u || m + mn + 4u > b->size) continue;
        const uint32_t a = m + mn, an = lang_u32(d + a);
        if (an < 4u || an > b->size || a + an + 8u > b->size) continue;
        const uint32_t c = a + an, cn = lang_u32(d + c), cc = lang_u32(d + c + 4u);
        if (cn < 8u || cn > b->size || cc > cn / 4u || cc * 4u + 8u > cn || c + cn + 4u > b->size) continue;
        const uint32_t r = c + cn, rc = lang_u32(d + r);
        if (!rc || rc >= 8000u || r + 4u + 4u * rc > b->size) continue;
        uint32_t i = 0;
        for (; i < rc; i++) {
            const uint32_t at = lang_u32(d + r + 4u + 4u * i);
            if (at % 4u || at + 4u > b->size || lang_u32(d + at) >= b->size) break;
        }
        if (i < rc) continue;
        b->voices = v + 4u;
        b->voice_count = (vn - 4u) / 8u;
        b->mobys = m + 8u;
        b->moby_count = count;
        return 1;
    }
    return 0;
}

static int lang_load_block(lang_block_t* b, uint32_t level, uint32_t sub) {
    uint32_t entry[2], part[2];
    free(b->data);
    memset(b, 0, sizeof *b);
    if (!lang_read(LANG_WAD_LBA, (14u + 2u * level) * 8u, entry, sizeof entry) ||
        !lang_read(LANG_WAD_LBA, entry[0] + sub * 8u, part, sizeof part) || !part[1] || part[1] > LANG_BLOCK_MAX)
        return 0;
    b->data = (uint8_t*)malloc(part[1]);
    if (!b->data) return 0;
    b->size = part[1];
    return lang_read(LANG_WAD_LBA, entry[0] + part[0], b->data, b->size) && lang_parse(b);
}

/* The Spanish and English dialogues of the current level. */
static int lang_level(void) {
    const uint32_t n = psx_mod_read_word(LANG_LEVEL_N);
    if (n >= LANG_LEVELS) return 0;
    if (s_lang_level == (int)n) return s_lang_es.moby_count != 0;
    s_lang_level = (int)n;
    if (lang_load_block(&s_lang_en, n, LANG_EN) && lang_load_block(&s_lang_es, n, LANG_ES) &&
        s_lang_en.moby_count == s_lang_es.moby_count) {
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "language: level %u, %u objects, %u voices", n, s_lang_es.moby_count, s_lang_es.voice_count);
        return 1;
    }
    s_lang_es.moby_count = 0;
    g_mp_api->log(g_self, OP_MOD_LOG_WARN, "language: the dialogues of level %u cannot be read; they stay in English", n);
    return 0;
}

/* A character's AI block in a block, or NULL. AI +3 is the number of its last
 * line, so it has one more than that. */
static const uint8_t* lang_ai(const lang_block_t* b, uint32_t k) {
    const uint32_t at = lang_u32(b->data + b->mobys + k * LANG_MOBY);
    if (at + 0x14u > b->size || at + 0x14u + 4u * b->data[at + 3u] > b->size) return NULL;
    return b->data + at;
}

/* A script's text, after its header, or NULL. */
static const char* lang_text(const lang_block_t* b, const uint8_t* ai, uint32_t i) {
    const uint32_t at = lang_u32(ai + 0x10u + 4u * i);
    if (at >= b->size || at + b->data[at] >= b->size) return NULL;
    const char* text = (const char*)b->data + at + b->data[at];
    return memchr(text, 0, b->size - at - b->data[at]) ? text : NULL;
}

/* The European disc has some more objects in two levels, so its copy of a
 * character is the one of the same type that says the same in English. */
static int lang_find(const uint8_t* moby, const uint8_t* ai, uint32_t index) {
    int best = 0, found = -1;
    const uint32_t count = ai[3] + 1u;
    for (uint32_t k = 0; k < s_lang_en.moby_count; k++) {
        if (lang_moby_type(s_lang_en.data + s_lang_en.mobys + k * LANG_MOBY) != lang_moby_type(moby)) continue;
        const uint8_t* other = lang_ai(&s_lang_en, k);
        const uint8_t* spanish = lang_ai(&s_lang_es, k);
        if (!other || !spanish || other[3] != ai[3] || spanish[3] != ai[3]) continue;
        int score = k == index;
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t* script = (const uint8_t*)g_mp_api->guest(lang_u32(ai + 0x10u + 4u * i));
            const char* text = lang_text(&s_lang_en, other, i);
            if (script && text && strncmp((const char*)script + script[0], text, 32) == 0) score += 2;
        }
        if (score > best) { best = score; found = (int)k; }
    }
    return found;
}

/* StartDialog in Spanish. Returns 0 when the dialogue has to stay in English.
 * The call can move AI +2 to another line before it reads the text, so every
 * line of the character is lent. */
static int lang_start_dialog(CPUState* cpu) {
    s_lang_talker = 0;
    if (!s_lang_want || s_lang_ready <= 0 || !s_lang_scripts || !s_lang_voices || !s_lang_name || !lang_level()) return 0;
    const uint32_t moby = cpu->a0, first = psx_mod_read_word(LANG_MOBYS);
    if (moby < first || moby >= psx_mod_read_word(LANG_MOBYS_END)) return 0;
    const uint32_t index = (moby - first) / LANG_MOBY;
    const uint8_t* m = (const uint8_t*)g_mp_api->guest(moby);
    const uint32_t ai_at = m ? lang_u32(m) : 0;
    const uint8_t* ai = ai_at ? (const uint8_t*)g_mp_api->guest(ai_at) : NULL;
    const uint32_t count = ai ? ai[3] + 1u : 0;
    if (!count || count > LANG_LINES) return 0;
    const int k = lang_find(m, ai, index);
    const uint8_t* spanish = k >= 0 ? lang_ai(&s_lang_es, (uint32_t)k) : NULL;
    if (!spanish) {
        g_mp_api->log(g_self, OP_MOD_LOG_WARN, "language: no Spanish for moby %u of level %d", index, s_lang_level);
        return 0;
    }

    uint32_t original[LANG_LINES], lent[LANG_LINES], used = 0;
    uint8_t* out = (uint8_t*)g_mp_api->guest(s_lang_scripts);
    for (uint32_t i = 0; i < count; i++) {
        original[i] = lent[i] = lang_u32(ai + 0x10u + 4u * i);
        const uint8_t* script = (const uint8_t*)g_mp_api->guest(original[i]);
        const char* text = lang_text(&s_lang_es, spanish, i);
        const uint32_t len = text ? (uint32_t)strlen(text) : 0;
        if (!script || !text || used + script[0] + len + 8u > LANG_SCRIPTS_CAP) continue;
        /* The header holds the choices, prizes and voice number: the USA one stays. */
        memcpy(out + used, script, script[0]);
        memcpy(out + used + script[0], text, len);
        /* One Spanish line has a blank for its price where the USA line has the number. */
        const char* number = (const char*)script + script[0];
        char* blank = (char*)memchr(out + used + script[0], '^', len);
        if (blank && !strchr(number, '^') && *(number += strcspn(number, "0123456789")))
            for (; *blank == '^' && blank < (char*)out + used + script[0] + len; blank++)
                *blank = *number >= '0' && *number <= '9' ? *number++ : ' ';
        memset(out + used + script[0] + len, 0, 4u);
        lent[i] = s_lang_scripts + used;
        used = (used + script[0] + len + 7u) & ~3u;
    }

    const uint32_t voices = psx_mod_read_word(LANG_VOICES), speech = psx_mod_read_word(LANG_SPEECH_BASE);
    uint8_t* table = (uint8_t*)g_mp_api->guest(s_lang_voices);
    const uint32_t n = s_lang_es.voice_count < LANG_VOICES_MAX ? s_lang_es.voice_count : LANG_VOICES_MAX;
    memcpy(table, s_lang_es.data + s_lang_es.voices, 8u * n);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t sector = LANG_VOICE_LBA + lang_u32(table + 8u * i + 4u) - speech;
        memcpy(table + 8u * i + 4u, &sector, 4);
    }

    for (uint32_t i = 0; i < count; i++) psx_mod_write_word(ai_at + 0x10u + 4u * i, lent[i]);
    if (voices) psx_mod_write_word(LANG_VOICES, s_lang_voices);
    g_mp_api->base(cpu);
    for (uint32_t i = 0; i < count; i++) psx_mod_write_word(ai_at + 0x10u + 4u * i, original[i]);
    if (voices) psx_mod_write_word(LANG_VOICES, voices);

    const uint32_t name = lang_u32(spanish + 0xCu);
    const uint8_t* text = s_lang_es.data + name;
    const uint8_t* end = name && name < s_lang_es.size ? (const uint8_t*)memchr(text, 0, s_lang_es.size - name) : NULL;
    if (end && end - text < (ptrdiff_t)LANG_NAME_CAP) {
        memcpy(g_mp_api->guest(s_lang_name), text, (size_t)(end - text) + 1u);
        s_lang_talker = moby;
    }
    g_mp_api->log(g_self, OP_MOD_LOG_INFO, "language: moby %u (%d) of level %d speaks Spanish, line %u of %u",
                  index, k, s_lang_level, psx_mod_read_byte(ai_at + 4u), count);
    return 1;
}

/* The dialogue's drawing reads the name from AI +0xC. */
static void on_lang_draw_dialog(CPUState* cpu) {
    const uint32_t moby = psx_mod_read_word(LANG_TALKER);
    const uint32_t ai = s_lang_talker && moby == s_lang_talker ? psx_mod_read_word(moby) : 0;
    if (!ai) { g_mp_api->base(cpu); return; }
    const uint32_t name = psx_mod_read_word(ai + 0xCu);
    if (name) psx_mod_write_word(ai + 0xCu, s_lang_name);
    g_mp_api->base(cpu);
    if (name) psx_mod_write_word(ai + 0xCu, name);
}

/* The voices of a story scene are mixed with its music. Both discs cut a scene
 * into the same pieces with sound of the same length, although the pictures run
 * at 60 and 50 Hz, so only the sound of each piece is replaced as it arrives. */
static int lang_scene_piece(uint32_t piece, uint32_t number) {
    static uint32_t scene_entry, scene_at, pieces, offset[128];
    const uint32_t entry = psx_mod_read_word(LANG_SCENE_INDEX) + 96u;
    if (!s_lang_want || s_lang_ready <= 0 || entry < LANG_SCENE_FIRST ||
        (entry - LANG_SCENE_FIRST) / 5u >= LANG_SCENE_COUNT || (entry - LANG_SCENE_FIRST) % 5u) return 0;
    if (scene_entry != entry) {
        uint32_t at[2], head[5];
        scene_entry = 0;
        /* The European WAD has one entry less before the scenes, and Spanish is the fourth language. */
        if (!lang_read(LANG_WAD_LBA, (entry + 2u) * 8u, at, sizeof at) || !lang_read(LANG_WAD_LBA, at[0], head, sizeof head) ||
            !head[1] || head[1] > 128u || !lang_read(LANG_WAD_LBA, at[0] + 20u, offset, head[1] * 4u)) return -1;
        scene_entry = entry;
        scene_at = at[0];
        pieces = head[1];
    }
    uint32_t sound[2];
    const uint32_t to = psx_mod_read_word(piece);
    uint8_t* out = to >= 8u && to < 0x800u ? (uint8_t*)g_mp_api->guest(piece + to) : NULL;
    if (!out || !g_mp_api->guest(piece + to + LANG_SOUND_SIZE) || psx_mod_read_word(piece + 4u) != LANG_SOUND_SIZE ||
        pieces != psx_mod_read_word(LANG_SCENE_PIECES) || number >= pieces ||
        !lang_read(LANG_WAD_LBA, scene_at + offset[number], sound, sizeof sound) ||
        sound[0] < 8u || sound[0] >= 0x800u || sound[1] != LANG_SOUND_SIZE) return -1;
    static uint8_t spanish[LANG_SOUND_SIZE];
    if (!lang_read(LANG_WAD_LBA, scene_at + offset[number] + sound[0], spanish, sizeof spanish)) return -1;
    memcpy(out, spanish, sizeof spanish);
    return 1;
}

static void on_lang_scene_piece(CPUState* cpu) {
    const uint32_t number = cpu->a1;
    const int done = lang_scene_piece(cpu->a0, number);
    if (done < 0 || (done > 0 && number == 0u))
        g_mp_api->log(g_self, done < 0 ? OP_MOD_LOG_WARN : OP_MOD_LOG_INFO, "language: scene %u, piece %u: %s",
                      psx_mod_read_word(LANG_SCENE_INDEX) + 96u, number, done < 0 ? "stays in English" : "speaks Spanish");
    g_mp_api->base(cpu);
}

/* The sign over a portal is made of 3D letters. The USA disc has 27 of them, A to Z
 * and the apostrophe. An accent, a full stop or a hyphen takes one past the end, and
 * the game can hang drawing it. So a sign has its own name: no accents, and in full
 * where the European disc shortens it. */
static void lang_sign_name(const char* name, char* out, size_t cap) {
    static const char* const FULL[][2] = { { "Baln.", "Balneario" }, { "Aut. del", "Autopista" }, { "Autop.", "Autopista" },
                                           { "Llan.", "Llanuras" }, { "Colin.", "Colinas" }, { "Granj.", "Granjas" } };
    size_t n = 0;
    out[0] = 0;
    for (size_t i = 0; i < sizeof FULL / sizeof FULL[0]; i++)
        if (strncmp(name, FULL[i][0], strlen(FULL[i][0])) == 0) {
            n = (size_t)snprintf(out, cap, "%s", FULL[i][1]);
            name += strlen(FULL[i][0]);
            break;
        }
    for (; *name && n + 1u < cap; name++) {
        if (*name == '@') { if (!name[1]) break; name++; continue; }
        const char c = *name;
        out[n++] = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '\'' ? c : ' ';
    }
    out[n] = 0;
}

/* The game writes the signs in the objects' update and the plain texts while drawing. */
static void lang_signs(int on) {
    if (!s_lang_applied) return;
    for (uint32_t i = 0; i < LANG_SIGNS; i++) {
        const uint32_t at = LANG_LEVEL_NAMES + 4u * i, now = psx_mod_read_word(at);
        if (now == (on ? s_lang_plain[i] : s_lang_sign[i])) psx_mod_write_word(at, on ? s_lang_sign[i] : s_lang_plain[i]);
    }
}

/* The European disc cuts "Reintentar" short, and has a few slips and a heading that is too long. */
static const char* lang_better(const char* text) {
    static const char* const BETTER[][2] = {
        { "Reintent", "Reintentar" }, { "Reintent.", "Reintentar" }, { "Vibraci@bon", "Vibracio@an" },
        { "Todos las algas", "Todas las algas" }, { "Tierras del Dragon", "Tierras del Drago@an" },
        { "@!SE HA ACABADO EL TIEMPO!", "@!TIEMPO AGOTADO!" },   /* the long one runs under the gem */
    };
    for (size_t i = 0; i < sizeof BETTER / sizeof BETTER[0]; i++) if (strcmp(text, BETTER[i][0]) == 0) return BETTER[i][1];
    return text;
}

/* Copy the Spanish fixed texts to guest memory, once. */
static int lang_load_fixed(void) {
    const char* exe = (const char*)s_lang_exe;
    uint8_t* out = (uint8_t*)g_mp_api->guest(s_lang_fixed);
    uint32_t used = 0, n = 0;
    for (uint32_t t = 0; t < sizeof kLangFixed / sizeof kLangFixed[0]; t++)
        for (uint32_t i = 0; i < kLangFixed[t].count; i++, n++) {
            const uint32_t slot = kLangFixed[t].eu - 0x80010000u + 0x800u + 4u * (kLangFixed[t].first + kLangFixed[t].step * i);
            const uint32_t at = lang_u32(s_lang_exe + slot) - 0x80010000u + 0x800u;
            if (n >= LANG_FIXED_MAX || at >= LANG_EXE_SIZE || !memchr(exe + at, 0, LANG_EXE_SIZE - at)) return 0;
            char text[128];
            if (kLangFixed[t].us + 4u * i == LANG_TALISMAN_PTR)   /* "Talisman de " would follow the level's name */
                snprintf(text, sizeof text, ": %.*s", (int)strcspn(exe + at, " "), exe + at);
            else
                snprintf(text, sizeof text, "%s", lang_better(exe + at));
            const uint32_t len = (uint32_t)strlen(text) + 1u;
            if (used + len > LANG_FIXED_CAP) return 0;
            memcpy(out + used, text, len);
            s_lang_spanish[n] = s_lang_fixed + used;
            used += len;
            if (kLangFixed[t].us == LANG_LEVEL_NAMES) {
                char sign[64];
                lang_sign_name(text, sign, sizeof sign);
                const uint32_t size = (uint32_t)strlen(sign) + 1u;
                if (used + size > LANG_FIXED_CAP) return 0;
                memcpy(out + used, sign, size);
                s_lang_plain[i] = s_lang_spanish[n];
                s_lang_sign[i] = s_lang_fixed + used;
                used += size;
            }
        }
    return 1;
}

/* Point the game's tables at one language or the other. */
static void lang_apply_fixed(int spanish) {
    uint32_t n = 0;
    for (uint32_t t = 0; t < sizeof kLangFixed / sizeof kLangFixed[0]; t++)
        for (uint32_t i = 0; i < kLangFixed[t].count; i++, n++) {
            const uint32_t at = kLangFixed[t].us + 4u * i, now = psx_mod_read_word(at);
            if (now != s_lang_spanish[n]) s_lang_original[n] = now;
            if (spanish) psx_mod_write_word(at, s_lang_spanish[n]);
            else if (now == s_lang_spanish[n] && s_lang_original[n]) psx_mod_write_word(at, s_lang_original[n]);
        }
    s_lang_applied = spanish;
}

/* Test only, SPYRO_MP_TEST_TALK=<moby>[,<moby>...]: 300 ticks into a level, and
 * then every 300 ticks, stand before the next character, facing it, and queue
 * its automatic talk (AI +5 = 2). The game checks distance, both angles and
 * height itself (0x8003A98C) and opens the dialogue. */
static void lang_test_talk(void) {
    static const char* list = "";
    static int started, ticks;
    if (!started) { started = 1; const char* e = getenv("SPYRO_MP_TEST_TALK"); if (e) list = e; }
    if (!*list || psx_mod_read_word(0x800681C8u) != 0 || !psx_mod_read_word(LANG_MOBYS)) return;
    if (++ticks < 300) return;
    const int moby = atoi(list);
    const uint32_t at = psx_mod_read_word(LANG_MOBYS) + (uint32_t)moby * LANG_MOBY, ai = psx_mod_read_word(at);
    const uint8_t turn = psx_mod_read_byte(at + 0x46u);
    if (ticks < 330) {
        const double angle = turn * 6.283185307 / 256.0;
        const int16_t radius = (int16_t)psx_mod_read_word(at + 0x38u);
        psx_mod_write_word(0x80069FF0u, psx_mod_read_word(at + 0xCu) + (uint32_t)(int32_t)(cos(angle) * 1000.0));
        psx_mod_write_word(0x80069FF4u, psx_mod_read_word(at + 0x10u) + (uint32_t)(int32_t)(sin(angle) * 1000.0));
        if (ticks == 300) psx_mod_write_word(0x80069FF8u, psx_mod_read_word(at + 0x14u) - (uint32_t)(int32_t)radius + 0x180u);
        psx_mod_write_word(0x80069FF0u + 0x6Cu, ((uint32_t)turn * 16u + 0x800u) & 0xFFFu);
        return;
    }
    psx_mod_write_byte(ai + 5u, 2u);
    if (ticks % 30 == 0)
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "test: moby at %d,%d,%d r%d turn %u active %u; Spyro at %d,%d,%d state %u air %u yaw %02x",
                      (int)psx_mod_read_word(at + 0xCu), (int)psx_mod_read_word(at + 0x10u), (int)psx_mod_read_word(at + 0x14u),
                      (int16_t)psx_mod_read_word(at + 0x38u), turn, psx_mod_read_byte(at + 0x4Du), (int)psx_mod_read_word(0x80069FF0u),
                      (int)psx_mod_read_word(0x80069FF4u), (int)psx_mod_read_word(0x80069FF8u), psx_mod_read_word(0x8006A048u),
                      psx_mod_read_word(0x8006A0B0u), psx_mod_read_byte(0x80069FFEu));
    if (ticks == 330)
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "test: moby %d asked to talk", moby);
    if (ticks < 420) return;
    ticks = 0;
    list += strcspn(list, ",");
    if (*list == ',') list++;
}

/* Once per tick: follow the setting, also from the title. */
static void lang_tick(void) {
    static unsigned n;
    lang_test_talk();
    if ((n++ % 15u) == 0u) {
        char value[16];
        const char* e = getenv("SPYRO_MP_LANGUAGE");   /* tests */
        g_mp_api->config_str(g_self, "game.language", "english", value, sizeof value);
        s_lang_want = strcmp(e && *e ? e : value, "spanish") == 0;
    }
    if (s_lang_want && !s_lang_ready) {
        s_lang_ready = -1;
        s_lang_exe = (uint8_t*)malloc(LANG_EXE_SIZE);
        if (s_lang_exe && s_lang_fixed && lang_read(LANG_EXE_LBA, 0, s_lang_exe, LANG_EXE_SIZE) &&
            memcmp(s_lang_exe, "PS-X EXE", 8) == 0 && lang_load_fixed())
            s_lang_ready = 1;
        free(s_lang_exe);
        s_lang_exe = NULL;
        g_mp_api->log(g_self, s_lang_ready > 0 ? OP_MOD_LOG_INFO : OP_MOD_LOG_WARN, "language: %s",
                      s_lang_ready > 0 ? "Spanish ready" : "no European disc: the game stays in English");
    }
    if (s_lang_ready <= 0) return;
    /* A loaded state brings back the pointers it was saved with. */
    if (s_lang_want != s_lang_applied || (s_lang_want && psx_mod_read_word(kLangFixed[0].us) != s_lang_spanish[0]))
        lang_apply_fixed(s_lang_want);
    spyro_mp_set_spanish(s_lang_want);
}

/* The heading of a speedway's results is a picture in English. In the other languages the
 * game writes a text in its place, at the same height. */
static void on_lang_sprite(CPUState* cpu) {
    const uint32_t which = cpu->a0 == 0x80063684u ? 0u : cpu->a0 == 0x8006367Cu ? 1u : cpu->a0 == 0x80063680u ? 2u : 3u;
    if (!s_lang_applied || which > 2u || cpu->a1 != 200u || cpu->a2 != 30u) { g_mp_api->base(cpu); return; }
    const CPUState saved = *cpu;
    cpu->a0 = psx_mod_read_word(LANG_HEADINGS + 4u * which);
    cpu->a1 = 256u;
    cpu->a2 = 37u;
    cpu->a3 = 0;
    g_mp_api->call(cpu, LANG_TITLE_TEXT);
    *cpu = saved;
}

static int lang_init(void) {
    void* view = NULL;
    s_lang_scripts = g_mp_api->guest_alloc(g_self, LANG_SCRIPTS_CAP, 4u, 0u, &view);
    s_lang_voices = g_mp_api->guest_alloc(g_self, 8u * LANG_VOICES_MAX, 4u, 0u, &view);
    s_lang_name = g_mp_api->guest_alloc(g_self, LANG_NAME_CAP, 4u, 0u, &view);
    s_lang_fixed = g_mp_api->guest_alloc(g_self, LANG_FIXED_CAP, 4u, 0u, &view);
    if (!s_lang_scripts || !s_lang_voices || !s_lang_name || !s_lang_fixed)
        g_mp_api->log(g_self, OP_MOD_LOG_WARN, "no guest memory for the Spanish texts");
    if (g_mp_api->override_ovl(g_self, LANG_SCENE_OVERLAY, LANG_SCENE_PIECE, on_lang_scene_piece) != 0) return -1;
    if (g_mp_api->override_addr(g_self, LANG_SPRITE, on_lang_sprite) != 0) return -1;
    return g_mp_api->override_addr(g_self, LANG_DRAW_DIALOG, on_lang_draw_dialog);
}

#endif
