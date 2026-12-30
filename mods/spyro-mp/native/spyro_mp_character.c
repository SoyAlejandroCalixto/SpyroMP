/* Characters from other mods (openpete_character.h): the skin and the moveset.
 *
 * Any enabled mod that exports the character service is a candidate; the player chooses
 * one in the pause menu. The others send which one they wear and its pose, and are
 * drawn the same way here: the mod itself comes from the host (spyro_mp_mods.c). Its mesh is written to guest memory in Spyro 2's own format for
 * animated objects and drawn with the game's object pass, so lighting, fog, depth
 * and smoothing between ticks are the game's. Spyro runs underneath, not drawn.
 *
 * Format (0x80044504, mobydraw.s). Model: +0x3C one animation header per clip.
 * Header: +0 frames, +1 colours, +2 unit shift, +3 depth shift, +4/+5 vertices
 * near/far, +7 radius / 64, +0xC base vertices, +0x10/+0x18 faces near/far,
 * +0x14/+0x1C colours near/far, +0x20 frame data, +0x24 8 bytes per frame: offset
 * in halfwords, 0x02000000 = the first vertex is a halfword form, 0x80000000 = no
 * face patches. Each vertex is two halfwords, absolute. An index is one byte and
 * a colour seven bits, so a larger mesh is split into parts, one object each.
 * A vertex has steps of 2 units, 4 in height, which show as a tremble on a sharp
 * screen. So the mesh is stored as large as its clips allow and the object's size
 * byte (+0x4F, 32 = as stored, 64 = half) draws it at its own size.
 *
 * Tests: SPYRO_MP_CHAR_LOG=1 prints each tick of Spyro's movement.
 * SPYRO_MP_CHAR_OFF=<tick> takes the character away for 60 ticks from there. */
#include "mod_plugins.h"
#include "spyro_mp_character.h"
#include <openpete_character.h>
#include <psx_runtime.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPYRO        0x80069FF0u
#define GAME_STATE   0x800681C8u
#define STATE_PORTAL 7u
#define STATE_RESPAWN 3u
#define LEVEL        0x80066F90u
#define DEMO         0x80067024u
#define HIDDEN       0x8006A250u
#define FLAME        0x8006AA1Cu
#define FLAME_ON     0x8006AAB4u
#define SPARX_PTR    0x80067028u
#define MODEL_TABLE  0x80068C94u  /* one model per object type, 0x300 types */
#define FRAME_DELTA  0x80067018u  /* sixtieths of a second in this tick */
#define SWIM_TAUGHT  0x80064682u
#define CLIMB_TAUGHT 0x80064686u
#define BASH_TAUGHT  0x8006468Au
#define SET_ACTION   0x800351D8u
#define HIT_NEAR     0x8004055Cu  /* sphere against the spawned objects */
#define HIT_LEVEL    0x8003DC64u  /* sphere against the level's own */
#define BASH_LANDING 0x80032AB4u
#define CAMERA       0x80067E84u
#define CAMERA_SIZE  0x1F4u
#define CAMERA_YAW   0x80067ECCu
#define PAD_SAMPLE   0x80066F38u  /* pointer to the pad's current sample */
#define PAD_ANALOG   0x8006839Eu
#define MOBYS        0x80066F14u  /* the level's objects, 0x58 bytes each, 0xFF at +0x48 after the last */
#define MOUTH_STATE  0x8006A15Cu  /* 1 breathes fire, 2 grabs, 3 holds, 4 spits, 6 shoots the superflame */
#define MOUTH_UPDATE 0x8002FC20u
#define FLAME_UPDATE 0x8002F08Cu  /* the flame itself, after the mouth */
#define ADD_PARTICLE 0x800670FCu  /* the level's function for it, or 0 */
#define SUPERFLAME   0x800698BBu  /* the permanent one */

#define ON_ICE       0x10u        /* mode, with action 9 */
#define FEET         0x164        /* the game keeps Spyro's position this far above the ground */
#define MAX_CHARACTERS 32
#define MAX_PARTS    16
#define MAX_SHOWN    8            /* parts on screen at once */
#define MAX_BUILT    8            /* different characters in memory at once */
#define PART_VERTS   255
#define PART_COLOURS 128
#define TEXTURE_ID   0xCA00u     /* OP_CHAR_MAX_TEXTURES for each one in memory */
#define BLEND_TICKS  4

extern const openpete_mod_api_t* g_mp_api;
int spyro_mp_flight_active(void);
int spyro_mp_movesets_allowed(void);

static openpete_mod_t* s_self;
/* A character whose mesh is in guest memory. */
typedef struct {
    op_character_t c;
    uint32_t key;                       /* the mod it comes from, 0 = nothing here */
    uint32_t look;                      /* how the others know it */
    uint32_t used, checked;             /* ticks */
    int parts;
    uint32_t model[MAX_PARTS];
    uint16_t shape[OP_CHAR_MAX_CLIPS];  /* the parts each clip shows */
    uint8_t size[OP_CHAR_MAX_CLIPS];    /* its size byte; the same for clips that show the same parts */
    uint8_t frames[OP_CHAR_MAX_CLIPS];
    uint8_t* block;                     /* guest memory is never given back, so it is used again when it is large enough */
    uint32_t at, room;
} Built;
static Built s_built[MAX_BUILT];
static const Built s_nobody;
static const Built* s_me = &s_nobody;   /* the one the player wears */
static uint32_t s_key;                  /* the mod it comes from, 0 = Spyro */
static uint32_t s_refused[8];           /* mods whose table was not valid: said once */
static uint32_t s_ticks;
static uint32_t s_scratch;              /* guest: a position, for the damage functions */

static uint32_t rd(uint32_t a) { return psx_mod_read_word(a); }
static uint16_t rd16(uint32_t a) { return (uint16_t)(rd(a & ~3u) >> (a & 2 ? 16 : 0)); }
static uint32_t player(uint32_t off) { return rd(SPYRO + off); }

/* ---- the mesh ------------------------------------------------------------ */

typedef struct {
    int n_verts, n_colours, n_faces;
    uint16_t vert[PART_VERTS];
    uint32_t colour[PART_COLOURS];
    uint32_t bytes;                     /* of its face list */
} Part;
static Part s_part[MAX_PARTS];
static uint8_t* s_face_part;

static int vert_in(Part* p, int v, int add) {
    for (int i = 0; i < p->n_verts; ++i) if (p->vert[i] == v) return i;
    if (!add || p->n_verts == PART_VERTS) return -1;
    p->vert[p->n_verts] = (uint16_t)v;
    return p->n_verts++;
}

static uint32_t rgb(const op_char_corner_t* c) { return (uint32_t)c->r | (uint32_t)c->g << 8 | (uint32_t)c->b << 16; }

static int colour_in(Part* p, uint32_t c, int add) {
    for (int i = 0; i < p->n_colours; ++i) if (p->colour[i] == c) return i;
    if (!add || p->n_colours == PART_COLOURS) return -1;
    p->colour[p->n_colours] = c;
    return p->n_colours++;
}

static int split_mesh(const op_character_t* c) {
    int n = 0;
    for (uint32_t f = 0; f < c->n_faces; ++f) {
        const op_char_face_t* face = &c->faces[f];
        Part* p = n ? &s_part[n - 1] : NULL;
        for (;;) {
            if (p) {
                const int verts = p->n_verts, colours = p->n_colours;
                int ok = 1;
                for (int k = 0; k < 3; ++k)
                    ok = ok && vert_in(p, face->corner[k].vertex, 1) >= 0 && colour_in(p, rgb(&face->corner[k]), 1) >= 0;
                if (ok) break;
                p->n_verts = verts;
                p->n_colours = colours;
            }
            if (n == MAX_PARTS) return 0;
            p = &s_part[n++];
            memset(p, 0, sizeof *p);
        }
        p->n_faces++;
        p->bytes += face->texture >= 0 ? 0x14u : 0x08u;
        s_face_part[f] = (uint8_t)(n - 1);
    }
    return n;
}

static void put32(uint8_t* at, uint32_t v) { memcpy(at, &v, 4); }

static int clamp(float v, int lo, int hi) {
    const long n = lroundf(v);
    return n < lo ? lo : n > hi ? hi : (int)n;
}

static uint32_t vertex_word(const float v[3], float scale, float feet) {
    const int x = clamp(-v[1] * scale / 2, -512, 511) * 2;          /* right */
    /* Forward. Its lowest bit is also the sign of x, so it has to be the same. */
    const int z = clamp((v[0] * scale - (x < 0)) / 2, -512, 511) * 2 + (x < 0);
    const int y = clamp(-(v[2] * scale - feet) / 4, -512, 511) * 4; /* down */
    const uint32_t h = 3u | ((uint32_t)y & 0xFFCu) | (((uint32_t)x >> 1) & 0xFu) << 12;
    const uint32_t h2 = ((uint32_t)z & 0x7FFu) << 5 | (((uint32_t)x >> 5) & 0x3Fu);
    return h | h2 << 16;
}

static void write_faces(uint8_t* at, const op_character_t* c, int part, uint32_t textures) {
    Part* p = &s_part[part];
    put32(at, p->bytes);
    at += 4;
    for (uint32_t f = 0; f < c->n_faces; ++f) {
        if (s_face_part[f] != part) continue;
        const op_char_face_t* face = &c->faces[f];
        /* The game wants them clockwise on the screen. */
        const op_char_corner_t* k[3] = { &face->corner[0], &face->corner[2], &face->corner[1] };
        uint32_t v[3], col[3];
        for (int i = 0; i < 3; ++i) {
            v[i] = (uint32_t)vert_in(p, k[i]->vertex, 0);
            col[i] = (uint32_t)colour_in(p, rgb(k[i]), 0);
        }
        const uint32_t textured = face->texture >= 0;
        put32(at, v[0] << 24 | v[1] << 16 | v[2] << 8 | v[2]);
        put32(at + 4, textured << 31 | col[0] << 24 | col[1] << 17 | col[2] << 10 | (face->two_sided ? 8u : 0u));
        at += 8;
        if (!textured) continue;
        put32(at, k[0]->u | (uint32_t)k[0]->v << 8 | (textures + (uint32_t)face->texture) << 16);
        put32(at + 4, k[1]->u | (uint32_t)k[1]->v << 8 | 0x0180u << 16);   /* colour depth 3: a mod's texture */
        put32(at + 8, k[2]->u | (uint32_t)k[2]->v << 8);
        at += 12;
    }
}

static const char* wrong(const op_character_t* c) {
    if (!c->faces || !c->clips || !c->n_faces || !c->n_clips || !(c->scale > 0)) return "it has no mesh, clips or scale";
    if (c->n_vertices < 3 || c->n_vertices > OP_CHAR_MAX_VERTICES) return "wrong number of vertices";
    if (c->n_faces > 4 * OP_CHAR_MAX_VERTICES) return "too many faces";
    if (c->n_clips > OP_CHAR_MAX_CLIPS || c->n_textures > OP_CHAR_MAX_TEXTURES) return "too many clips or textures";
    for (uint32_t i = 0; i < c->n_clips; ++i) {
        if (!c->clips[i].positions || !c->clips[i].n_frames || c->clips[i].n_frames > OP_CHAR_MAX_FRAMES) return "a clip has no frames, or too many";
        if (c->clips[i].n_frames * (c->n_vertices > PART_VERTS ? PART_VERTS : c->n_vertices) * 2u > 0xFFFFu) return "a clip is too long";
    }
    for (uint32_t i = 0; i < c->n_textures; ++i) {
        const op_char_texture_t* t = &c->textures[i];
        if (!t->rgba || !t->w || !t->h || t->w > 256 || t->h > 256) return "a texture is missing or larger than 256x256";
    }
    for (uint32_t i = 0; i < c->n_faces; ++i) {
        if (c->faces[i].texture >= (int)c->n_textures) return "a face names a texture that is not there";
        for (int k = 0; k < 3; ++k) if (c->faces[i].corner[k].vertex >= c->n_vertices) return "a face names a vertex that is not there";
    }
    for (int i = 0; i < OP_CHAR_STATES; ++i) if (c->clip_of[i] >= (int)c->n_clips) return "a state names a clip that is not there";
    if (c->clip_of[OP_CHAR_IDLE] < 0) return "it has no idle clip";
    if (c->moves && (c->moves->struct_size < sizeof(op_char_moves_t) || !c->moves->tick)) return "its moveset has no tick";
    return NULL;
}

/* A mesh can hold several outfits. A clip puts the vertices of the others in one
 * point, and a part that is all in one point is neither stored nor drawn. */
static int part_shown(const op_character_t* c, const Part* part, const op_char_clip_t* clip) {
    for (uint32_t f = 0; f < clip->n_frames; ++f) {
        const float* first = clip->positions[f * c->n_vertices + part->vert[0]];
        for (int v = 1; v < part->n_verts; ++v)
            if (memcmp(first, clip->positions[f * c->n_vertices + part->vert[v]], sizeof(float[3]))) return 1;
    }
    return 0;
}

/* The size byte that makes each clip as large as a vertex can hold. */
static void sizes(Built* b, const op_character_t* c) {
    for (uint32_t i = 0; i < c->n_clips; ++i) {
        const op_char_clip_t* clip = &c->clips[i];
        float side = 1, up = 1;
        for (uint32_t v = 0; v < clip->n_frames * c->n_vertices; ++v) {
            const float* at = clip->positions[v];
            side = fmaxf(side, c->scale * fmaxf(fabsf(at[0]), fabsf(at[1])));
            up = fmaxf(up, fabsf(at[2] * c->scale - FEET));
        }
        b->size[i] = (uint8_t)clamp(floorf(32 * fminf(1020 / side, 2040 / up)), 32, 96);
    }
    for (uint32_t i = 0; i < c->n_clips; ++i)
        for (uint32_t k = 0; k < c->n_clips; ++k)
            if (b->shape[i] == b->shape[k] && b->size[k] < b->size[i]) b->size[i] = b->size[k];
}

static const char* build(Built* b, const op_character_t* c) {
    const uint32_t textures = TEXTURE_ID + (uint32_t)(b - s_built) * OP_CHAR_MAX_TEXTURES;
    const char* e = wrong(c);
    if (e) return e;
    s_face_part = malloc(c->n_faces);
    if (!s_face_part) return "no memory";
    const int parts = split_mesh(c);
    if (!parts) { free(s_face_part); return "the mesh has too many vertices or colours"; }
    uint32_t size = PART_VERTS * 4u + 16u;
    for (int p = 0; p < parts; ++p)
        size += 0x3Cu + 4u * c->n_clips + PART_COLOURS * 4u + 4u + s_part[p].bytes + 32u;
    for (uint32_t i = 0; i < c->n_clips; ++i) {
        int shown = 0;
        b->shape[i] = 0;
        for (int p = 0; p < parts; ++p) {
            if (!part_shown(c, &s_part[p], &c->clips[i])) continue;
            b->shape[i] |= (uint16_t)(1u << p);
            size += 0x24u + c->clips[i].n_frames * (8u + 4u * (uint32_t)s_part[p].n_verts);
            ++shown;
        }
        if (shown > MAX_SHOWN) { free(s_face_part); return "a clip shows too much of the mesh at once"; }
    }
    sizes(b, c);
    if (size > b->room) {
        void* view = NULL;
        const uint32_t at = g_mp_api->guest_alloc(s_self, size, 16u, OP_GALLOC_NO_DMA, &view);
        if (!at || !view) { free(s_face_part); return "no guest memory"; }
        b->block = view;
        b->at = at;
        b->room = size;
    }
    memset(b->block, 0, b->room);
    uint32_t used = PART_VERTS * 4u + 4u;   /* the base vertices stay zero: every vertex here is absolute */
    for (int p = 0; p < parts; ++p) {
        const Part* part = &s_part[p];
        const uint32_t model = used;
        used += 0x3Cu + 4u * c->n_clips;
        const uint32_t colours = used;
        for (int i = 0; i < part->n_colours; ++i) put32(b->block + colours + 4 * i, part->colour[i]);
        used += PART_COLOURS * 4u;
        const uint32_t faces = used;
        write_faces(b->block + faces, c, p, textures);
        used += 4u + part->bytes + 32u;     /* the game reads a little past the end */
        for (uint32_t i = 0; i < c->n_clips; ++i) {
            if (!(b->shape[i] >> p & 1)) continue;
            const op_char_clip_t* clip = &c->clips[i];
            const uint32_t head = used, stride = 4u * (uint32_t)part->n_verts;
            const uint32_t data = head + 0x24u + 8u * clip->n_frames;
            const float large = c->scale * b->size[i] / 32, feet = FEET * b->size[i] / 32.0f;
            float far = 0;
            put32(b->block + model + 0x3C + 4 * i, b->at + head);
            for (int f = 0; f < clip->n_frames; ++f) {
                put32(b->block + head + 0x24 + 8 * f, 0x82000000u | (uint32_t)f * stride / 2);
                for (int v = 0; v < part->n_verts; ++v) {
                    const float* at = clip->positions[(uint32_t)f * c->n_vertices + part->vert[v]];
                    const float dz = at[2] * large - feet;
                    const float d = large * large * (at[0] * at[0] + at[1] * at[1]) + dz * dz;
                    if (d > far) far = d;
                    put32(b->block + data + (uint32_t)f * stride + 4 * v, vertex_word(at, large, feet));
                }
            }
            uint8_t* h = b->block + head;
            h[0] = b->frames[i] = (uint8_t)clip->n_frames;
            h[1] = (uint8_t)part->n_colours;
            h[3] = b->size[i] >= 48 ? 2 : 1;
            h[4] = h[5] = (uint8_t)part->n_verts;
            h[7] = (uint8_t)clamp(ceilf(sqrtf(far) / 64), 1, 255);
            put32(h + 0x0C, b->at);
            put32(h + 0x10, b->at + faces);
            put32(h + 0x14, b->at + colours);
            put32(h + 0x18, b->at + faces);
            put32(h + 0x1C, b->at + colours);
            put32(h + 0x20, b->at + data);
            used = data + clip->n_frames * stride;
        }
        b->model[p] = b->at + model;
    }
    free(s_face_part);
    for (uint32_t i = 0; i < c->n_textures; ++i)
        g_mp_api->texture_register(s_self, (uint16_t)(textures + i), c->textures[i].rgba, c->textures[i].w, c->textures[i].h);
    b->parts = parts;
    b->c = *c;
    return NULL;
}

/* ---- which character ----------------------------------------------------- */

/* The byte at +0x40 of an object indexes a table at 0x80062868: length of the
 * step in the high nibble (0 = 16), place in it in the low one. */
static int s_moving;                    /* the moveset had control in the last tick */
static int s_clip, s_clip_was, s_blend, s_clip_asked;
static float s_time;
static uint8_t s_pose[5];               /* clip, next clip, frame, next frame, sixteenths between them */

static void moves_stop(void) {
    if (s_moving && s_me->c.moves && s_me->c.moves->stop) s_me->c.moves->stop();
    s_moving = 0;
    s_clip_asked = -1;
}

/* Types with no model and no object in any level. The table has one model per type, so each
 * part on screen takes one of these, and the same part of two players the same one. */
static const uint16_t kTypes[] = {
    0x2FF, 0x2FE, 0x2FD, 0x2FC, 0x2FB, 0x2FA, 0x2F9, 0x2F8, 0x2F7, 0x2F6, 0x2F5,
    0x2AC, 0x2AD, 0x2AE, 0x2AF, 0x2B0, 0x2B1, 0x2B2, 0x2B3, 0x2B4, 0x2B5, 0x2B6, 0x2B7,
    0x2D2, 0x2D3, 0x2D4, 0x2D5, 0x2D6, 0x2D7,
};
enum { N_TYPES = sizeof kTypes / sizeof *kTypes };
static struct { uint32_t model, tick; } s_type[N_TYPES];

static int is_ours(uint32_t model) {
    for (int i = 0; i < MAX_BUILT; ++i) if (s_built[i].at && model >= s_built[i].at && model < s_built[i].at + s_built[i].room) return 1;
    return 0;
}

static uint32_t type_for(uint32_t model) {      /* 0: none left */
    int best = -1;
    for (int i = 0; i < N_TYPES; ++i) {
        const uint32_t there = rd(MODEL_TABLE + 4u * kTypes[i]);
        if (there && !is_ours(there)) continue;
        if (s_type[i].model == model) { best = i; break; }
        /* The renderer still reads the ones of the last ticks. */
        if (s_ticks - s_type[i].tick > 4 || !s_type[i].model) if (best < 0 || s_type[i].tick < s_type[best].tick) best = i;
    }
    if (best < 0) return 0;
    s_type[best].model = model;
    s_type[best].tick = s_ticks;
    psx_mod_write_word(MODEL_TABLE + 4u * kTypes[best], model);   /* a level load clears the table */
    return kTypes[best];
}

static void types_restore(void) {
    for (int i = 0; i < N_TYPES; ++i) {
        const uint32_t at = MODEL_TABLE + 4u * kTypes[i];
        if (is_ours(rd(at))) psx_mod_write_word(at, 0);
        s_type[i].model = 0;
    }
}

static void drop(int gone) {
    if (gone) s_moving = 0; else moves_stop();   /* a mod that left cannot be called */
    s_clip_asked = -1;
    s_key = 0;
    s_me = &s_nobody;
    s_clip = s_clip_was = -1;
}

/* A mod's character, or NULL. One of another version still has a name. */
static const op_character_t* table_of(uint32_t key) {
    return g_mp_api->svc_get(s_self, key, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, sizeof(op_character_t));
}

static int mod_id(uint32_t key, char out[64]) {
    openpete_mod_bus_sender_t who = { .struct_size = sizeof who };
    if (g_mp_api->mod_info(s_self, key, &who) != 0 || !who.id) return 0;
    snprintf(out, 64, "%s", who.id);
    return 1;
}

/* A number for a character that is the same in every game: its mod and how many clips it has. */
static uint32_t look_of(const char* id, uint32_t clips) {
    uint32_t h = 2166136261u;
    for (; *id; ++id) h = (h ^ (uint8_t)*id) * 16777619u;
    h = (h ^ clips) * 16777619u;
    return h ? h : 1;
}

/* The character in guest memory, written there the first time. NULL if it cannot be. */
static Built* built_for(uint32_t key, const op_character_t* c) {
    char id[64];
    if (!c || !mod_id(key, id)) return NULL;
    if (c->struct_size >= sizeof *c && c->needs) return NULL;
    const uint32_t sum = key ^ (uint32_t)(uintptr_t)c->faces;
    for (int k = 0; k < 8; ++k) if (s_refused[k] == sum) return NULL;
    Built* b = NULL;
    for (int i = 0; i < MAX_BUILT; ++i) {
        Built* one = &s_built[i];
        if (one->key == key && !memcmp(&one->c, c, sizeof *c)) { one->used = one->checked = s_ticks; return one; }
        if (one == s_me || (one->key && s_ticks - one->used < 30)) continue;
        if (!b || one->used < b->used) b = one;     /* an empty one, or the one unused for longest */
    }
    if (!b) return NULL;
    b->key = 0;
    const char* e = c->struct_size < sizeof *c ? "it was built for another version" : build(b, c);
    if (e) {
        static int slot;
        s_refused[slot++ % 8] = sum;
        g_mp_api->log(s_self, OP_MOD_LOG_ERROR, "character %s cannot be used: %s", c->name ? c->name : "?", e);
        return NULL;
    }
    b->key = key;
    b->look = look_of(id, c->n_clips);
    b->used = b->checked = s_ticks;
    g_mp_api->log(s_self, OP_MOD_LOG_INFO, "character %s: %u vertices in %d parts, %u clips, %s, %u KB, size %u", c->name ? c->name : "?",
                  c->n_vertices, b->parts, c->n_clips, c->moves ? "with a moveset" : "skin only", b->room / 1024, b->size[c->clip_of[OP_CHAR_IDLE]]);
    return b;
}

static char s_chosen[64], s_trying[64];
static int s_is_trying;

static void read_choice(void) {
    static unsigned n;
    static char saved[64] = "?";
    if (n++ % 30u) return;
    char now[64];
    const char* e = getenv("SPYRO_MP_CHARACTER");   /* tests */
    if (e) snprintf(now, sizeof now, "%s", e);
    else g_mp_api->config_str(s_self, "player.character", "", now, sizeof now);
    /* What the menu chose stays until the file itself changes: it is read back a moment later. */
    if (strcmp(now, saved)) { strcpy(saved, now); strcpy(s_chosen, now); }
}

static void choose(void) {
    read_choice();
    const char* want = s_is_trying ? s_trying : s_chosen;
    uint32_t keys[MAX_CHARACTERS], key = 0;
    int n = g_mp_api->svc_list(s_self, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, keys, MAX_CHARACTERS), here = 0;
    if (n > MAX_CHARACTERS) n = MAX_CHARACTERS;
    static int off = -1;
    static uint32_t ticks;
    if (off < 0) off = atoi(getenv("SPYRO_MP_CHAR_OFF") ? getenv("SPYRO_MP_CHAR_OFF") : "0");
    const int away = off && ++ticks >= (uint32_t)off && ticks < (uint32_t)off + 60;
    char id[64];
    for (int i = 0; i < n; ++i) {
        here |= keys[i] == s_key;
        if (!away && want[0] && mod_id(keys[i], id) && !strcmp(id, want)) key = keys[i];
    }
    Built* b = key ? built_for(key, table_of(key)) : NULL;
    if (b) {
        if (b == s_me) return;
        if (s_key) drop(!here || s_key == key);
        s_me = b;
        s_key = key;
        g_mp_api->log(s_self, OP_MOD_LOG_INFO, "the player is %s", b->c.name ? b->c.name : "?");
        return;
    }
    if (s_key) {
        drop(!here);
        g_mp_api->log(s_self, OP_MOD_LOG_INFO, "back to Spyro");
    }
}

int spyro_mp_character_list(SpyroMpCharacter* out, int cap) {
    uint32_t keys[MAX_CHARACTERS];
    int n = g_mp_api->svc_list(s_self, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, keys, MAX_CHARACTERS), count = 1;
    if (n > MAX_CHARACTERS) n = MAX_CHARACTERS;
    memset(out, 0, sizeof *out);
    strcpy(out->name, "Spyro");
    snprintf(out->about[0], sizeof out->about[0], "The purple dragon. Choose his colors in Settings, under Customize.");
    snprintf(out->about[1], sizeof out->about[1], "El dragón morado. Elige sus colores en Ajustes, en Personalizar.");
    out->moves = 1;
    for (int i = 0; i < n && count < cap; ++i) {
        const op_character_t* c = table_of(keys[i]);
        SpyroMpCharacter one = { 0 };
        if (!c || c->struct_size < sizeof *c || !mod_id(keys[i], one.id)) continue;
        snprintf(one.name, sizeof one.name, "%s", c->name && c->name[0] ? c->name : one.id);
        snprintf(one.about[0], sizeof one.about[0], "%s", c->about ? c->about : "");
        snprintf(one.about[1], sizeof one.about[1], "%s", c->about_es ? c->about_es : one.about[0]);
        snprintf(one.needs[0], sizeof one.needs[0], "%s", c->needs ? c->needs : "");
        snprintf(one.needs[1], sizeof one.needs[1], "%s", c->needs && c->needs_es ? c->needs_es : one.needs[0]);
        one.moves = c->moves != NULL;
        int at = count++;
        for (; at > 1 && strcmp(out[at - 1].name, one.name) > 0; --at) out[at] = out[at - 1];
        out[at] = one;
    }
    return count;
}

const char* spyro_mp_character_chosen(void) { return s_chosen; }

void spyro_mp_character_try(const char* id) {
    s_is_trying = id != NULL;
    if (id) snprintf(s_trying, sizeof s_trying, "%s", id);
}

int spyro_mp_character_choose(const char* id) {
    snprintf(s_chosen, sizeof s_chosen, "%s", id);
    s_is_trying = 0;
    const int rc = g_mp_api->config_save(s_self, "player.character", id);
    g_mp_api->log(s_self, rc ? OP_MOD_LOG_ERROR : OP_MOD_LOG_INFO, "chose the character \"%s\"%s", id, rc ? ", but it could not be saved" : "");
    return rc;
}

/* The one who chooses sees the face, not the back. The camera would go round behind him
 * again and again, so it stays as it was. Only while he just stands there. */
void spyro_mp_character_face_camera(int open) {
    static uint32_t camera[CAMERA_SIZE / 4];
    static int held;
    const uint32_t action = player(0x50), mode = player(0x58);
    if (!open || rd(GAME_STATE) || rd(HIDDEN) || mode > 1 || (action != 0 && action != 14)) { held = 0; return; }
    for (uint32_t i = 0; i < CAMERA_SIZE / 4; ++i) {
        if (!held) camera[i] = rd(CAMERA + 4 * i);
        else psx_mod_write_word(CAMERA + 4 * i, camera[i]);
    }
    held = 1;
    const int32_t off = (int32_t)((rd16(CAMERA_YAW) + 0x800u - player(0x6C)) & 0xFFF), turn = off > 0x800 ? off - 0x1000 : off;
    psx_mod_write_word(SPYRO + 0x6C, (player(0x6C) + (uint32_t)(abs(turn) < 8 ? turn : turn / 4)) & 0xFFF);
}

/* ---- what the player is doing --------------------------------------------- */

static int flame_burning(void) {
    return (rd(FLAME + 0x20) | rd(FLAME + 0x24)) != 0;
}

static float s_shot = -1;               /* seconds since the last shot of the superflame, -1 = its clip has ended */
static int s_shots;                     /* one more with each shot */

/* How far the stick or the d-pad is from its rest, 0 to 127. x is right and y up. */
static int stick_now(int* x_, int* y_) {
    const uint32_t sample = rd(PAD_SAMPLE);
    int x = 0, y = 0;
    *x_ = *y_ = 0;
    if (sample < 0x80000000u || sample >= 0x80200000u) return 0;
    if (psx_mod_read_byte(PAD_ANALOG)) {
        x = psx_mod_read_byte(sample + 0xE) - 0x7F;
        y = 0x7F - psx_mod_read_byte(sample + 0xF);
    } else {
        const uint32_t held = rd(sample);
        x = (held & 0x2000 ? 127 : 0) - (held & 0x8000 ? 127 : 0);
        y = (held & 0x1000 ? 127 : 0) - (held & 0x4000 ? 127 : 0);
    }
    const double far = sqrt((double)(x * x + y * y));
    *x_ = x;
    *y_ = y;
    return far < 12 ? 0 : far > 127 ? 127 : (int)far;
}

static int stick_moved(void) { int x, y; return stick_now(&x, &y) > 0; }

static op_char_state_t base_state(void) {
    const uint32_t action = player(0x50), sub = player(0x54), mode = player(0x58);
    const int32_t speed = (int32_t)player(0xB8);
    const uint32_t state = rd(GAME_STATE);
    if (state == STATE_PORTAL || state == 8 ||
        ((state == 5 || state == 6 || state == STATE_RESPAWN) &&
         mode == 5 && (action == 16 || action == 24)))
        return OP_CHAR_FLY;
    const uint32_t level = rd(LEVEL);                    /* the speedways are 25, 35, 45 and 55; there he can also bump and fall */
    if (mode == 6 || spyro_mp_flight_active() || (level >= 25 && level < 65 && level % 10 == 5))
        return flame_burning() ? OP_CHAR_FLIGHT_FLAME : OP_CHAR_FLIGHT;
    if (mode >= 0x0A && mode <= 0x0C) {                  /* on the surface, under it, charging under it */
        const int under = mode != 0x0A;
        const op_char_state_t fire = under ? OP_CHAR_DIVE_FLAME : OP_CHAR_SWIM_FLAME;
        if (flame_burning() && s_me->c.clip_of[fire] >= 0) return fire;
        if (flame_burning() && s_me->c.clip_of[OP_CHAR_FLAME] >= 0) return OP_CHAR_FLAME;
        return action == 0x2A ? OP_CHAR_SWIM_CHARGE : speed > 0x100 ? (under ? OP_CHAR_DIVE : OP_CHAR_SWIM) : under ? OP_CHAR_DIVE_IDLE : OP_CHAR_SWIM_IDLE;
    }
    if (mode == 9 || action == 0x3D) return OP_CHAR_SUPERCHARGE;
    if (mode == 0x0D) return OP_CHAR_CLIMB;
    if (mode == ON_ICE) return stick_moved() ? OP_CHAR_ICE : OP_CHAR_ICE_IDLE;
    switch (action) {
    case 0: case 14: case 7: return flame_burning() ? OP_CHAR_FLAME : OP_CHAR_IDLE;
    case 1: case 2: case 22: return speed < 0xF00 ? OP_CHAR_WALK : OP_CHAR_RUN;
    case 3: case 4:          return OP_CHAR_SKID;
    case 5:                  return sub == 1 || sub == 4 ? OP_CHAR_FALL : OP_CHAR_JUMP;
    case 6:                  return OP_CHAR_FALL;
    case 12:                 return OP_CHAR_CHARGE;
    case 13:                 return OP_CHAR_BONK;
    case 15: case 8:         return OP_CHAR_HURT;
    case 0x13: case 0x26:    return OP_CHAR_IDLE;   /* standing in a conversation, and leaving it */
    case 16: case 24:        return OP_CHAR_GLIDE;
    case 17:                 return OP_CHAR_HOVER;
    case 21:                 return OP_CHAR_CHARGE_JUMP;
    case 46:                 return OP_CHAR_HEADBASH;
    }
    if (rd(0x80069894u) >> 31) return OP_CHAR_DEATH;
    switch (mode) {
    case 1:  return OP_CHAR_RUN;
    case 2:  return OP_CHAR_JUMP;
    case 3:  return OP_CHAR_FALL;
    case 7:  return OP_CHAR_HURT;
    }
    return OP_CHAR_IDLE;
}

/* A shot shows on top of what his legs do. */
static int s_struck;
static op_char_state_t state_now(void) {
    if (s_struck) return OP_CHAR_HURT;
    const op_char_state_t s = base_state();
    if (s_shot < 0) return s;
    switch (s) {
    case OP_CHAR_IDLE: case OP_CHAR_SKID: case OP_CHAR_FLAME: case OP_CHAR_ICE: case OP_CHAR_ICE_IDLE: return OP_CHAR_SHOOT;
    case OP_CHAR_WALK: case OP_CHAR_RUN:                      return OP_CHAR_SHOOT_RUN;
    case OP_CHAR_JUMP: case OP_CHAR_FALL: case OP_CHAR_GLIDE: case OP_CHAR_HOVER: return OP_CHAR_SHOOT_AIR;
    case OP_CHAR_SWIM_IDLE: case OP_CHAR_SWIM: case OP_CHAR_SWIM_CHARGE: case OP_CHAR_SWIM_FLAME:
    case OP_CHAR_DIVE_IDLE: case OP_CHAR_DIVE: case OP_CHAR_DIVE_FLAME: return OP_CHAR_SHOOT_SWIM;
    default: return s;
    }
}

static int clip_for(op_char_state_t s) {
    static const uint8_t instead[OP_CHAR_STATES] = {
        [OP_CHAR_WALK] = OP_CHAR_RUN, [OP_CHAR_FALL] = OP_CHAR_JUMP, [OP_CHAR_GLIDE] = OP_CHAR_FALL,
        [OP_CHAR_HOVER] = OP_CHAR_JUMP, [OP_CHAR_CHARGE] = OP_CHAR_RUN, [OP_CHAR_CHARGE_JUMP] = OP_CHAR_JUMP,
        [OP_CHAR_SUPERCHARGE] = OP_CHAR_CHARGE, [OP_CHAR_HEADBASH] = OP_CHAR_FALL, [OP_CHAR_BONK] = OP_CHAR_HURT,
        [OP_CHAR_HURT] = OP_CHAR_FALL, [OP_CHAR_DEATH] = OP_CHAR_HURT, [OP_CHAR_CLIMB] = OP_CHAR_WALK,
        [OP_CHAR_SWIM_IDLE] = OP_CHAR_SWIM, [OP_CHAR_SWIM] = OP_CHAR_GLIDE, [OP_CHAR_SWIM_CHARGE] = OP_CHAR_SWIM,
        [OP_CHAR_DIVE_IDLE] = OP_CHAR_SWIM_IDLE, [OP_CHAR_DIVE] = OP_CHAR_SWIM, [OP_CHAR_FLY] = OP_CHAR_GLIDE,
        [OP_CHAR_FLIGHT] = OP_CHAR_GLIDE, [OP_CHAR_FLIGHT_FLAME] = OP_CHAR_FLIGHT,
        [OP_CHAR_SHOOT] = OP_CHAR_FLAME, [OP_CHAR_SHOOT_RUN] = OP_CHAR_RUN, [OP_CHAR_SHOOT_AIR] = OP_CHAR_JUMP,
        [OP_CHAR_SHOOT_SWIM] = OP_CHAR_DIVE_IDLE, [OP_CHAR_ICE] = OP_CHAR_WALK,
    };   /* the rest: idle, 0 */
    while (s_me->c.clip_of[s] < 0) s = (op_char_state_t)instead[s];
    return s_me->c.clip_of[s];
}

static float tick_seconds(void) {
    const uint32_t d = rd(FRAME_DELTA);
    return (float)(d >= 1 && d <= 4 ? d : 2) / 60.0f;
}

/* Follows the superflame: the game sets the mouth to 6 and spawns the shot a moment later. */
static void shots(void) {
    static uint32_t before;
    const uint32_t mouth = rd(MOUTH_STATE);
    if (s_shot >= 0) s_shot += tick_seconds();
    if (mouth == 6 && before != 6) { s_shot = 0; ++s_shots; }
    before = mouth;
    if (s_shot < 0) return;
    const op_char_state_t s = state_now();
    if (s < OP_CHAR_SHOOT || s > OP_CHAR_SHOOT_SWIM || s_me->c.clip_of[s] < 0) { s_shot = -1; return; }
    const op_char_clip_t* c = &s_me->c.clips[s_me->c.clip_of[s]];
    if (s_shot * c->fps >= (float)c->n_frames) s_shot = -1;
}

static void animate(void) {
    static int shown;                   /* a new shot starts its clip again */
    shots();
    const op_char_state_t state = state_now();
    /* Portal flight can skip the movement pass entirely, leaving the last
     * takeoff or fall clip requested all the way through the loading scene. */
    if (state == OP_CHAR_FLY) moves_stop();
    const int clip = s_clip_asked >= 0 && state != OP_CHAR_HURT ? s_clip_asked : clip_for(state);
    const int shooting = s_shot >= 0 && s_clip_asked < 0 && state >= OP_CHAR_SHOOT && state <= OP_CHAR_SHOOT_SWIM;
    if (shooting && shown != s_shots) { shown = s_shots; if (clip == s_clip) s_time = -tick_seconds() * s_me->c.clips[clip].fps; }
    if (clip != s_clip) {
        /* What is on screen now stays as the start of the blend. */
        s_blend = s_clip < 0 || s_me->c.clips[s_clip].cut || s_me->c.clips[clip].cut || s_me->shape[s_clip] != s_me->shape[clip] ? 0 : BLEND_TICKS;
        if (s_pose[4] >= 8) { s_pose[0] = s_pose[1]; s_pose[2] = s_pose[3]; }
        s_clip_was = s_pose[0];
        s_clip = clip;
        s_time = shooting ? s_shot * s_me->c.clips[clip].fps : 0;       /* the legs changed, the shot goes on */
    } else {
        s_time += tick_seconds() * s_me->c.clips[clip].fps;
    }
    const op_char_clip_t* c = &s_me->c.clips[clip];
    const int n = c->n_frames;
    if (c->loop) s_time = fmodf(s_time, (float)n);
    else if (s_time > (float)(n - 1)) s_time = (float)(n - 1);
    const int frame = (int)s_time;
    if (s_blend > 0) {
        s_pose[1] = (uint8_t)clip;
        s_pose[3] = (uint8_t)frame;
        s_pose[0] = (uint8_t)s_clip_was;
        s_pose[4] = (uint8_t)(16 - 16 * s_blend / (BLEND_TICKS + 1));
        --s_blend;
        return;
    }
    s_pose[0] = s_pose[1] = (uint8_t)clip;
    s_pose[2] = (uint8_t)frame;
    s_pose[3] = (uint8_t)(frame + 1 < n ? frame + 1 : c->loop ? 0 : frame);
    s_pose[4] = (uint8_t)(16.0f * (s_time - (float)frame));
}

/* ---- the moveset ---------------------------------------------------------- */

/* The one list of when a moveset may act. Everything else is the game's: the
 * actions left out are being hurt, caught, squashed, towed or in a vehicle. */
static int may_move(void) {
    if (!s_key || !s_me->c.moves || rd(GAME_STATE) || !rd(LEVEL) || rd(DEMO) || rd(HIDDEN) ||
        (player(0x20C) & 0x8000) || spyro_mp_flight_active() || !spyro_mp_movesets_allowed()) return 0;
    const uint32_t action = player(0x50), mode = player(0x58);
    if (mode == ON_ICE) return action == 9;
    if (mode > 5 && mode != 0x0F) return 0;
    return action <= 7 || action == 0x13 ||     /* 0x13: bored of standing. Conversations stop at GAME_STATE */
           (action >= 12 && action <= 14) || action == 16 || action == 17 ||
           action == 21 || action == 22 || action == 24 || action == 0x26 || action == 46;
}

static uint32_t s_held, s_pressed;
static int s_landed;                    /* the last hit touched something */
static int s_hit;                       /* the hit of this tick, an op_char_hit_t */

int spyro_mp_character_hit(void) { return s_hit; }

/* What the game does in 0x8002B36C while Spyro walks. In other actions it leaves
 * something else in +0xAC and +0xB4. */
static void stick_read(op_char_move_t* m) {
    int x, y;
    m->camera_heading = rd16(CAMERA_YAW) & 0xFFF;
    m->stick = stick_now(&x, &y);
    m->stick_heading = m->stick ? (int32_t)(atan2(-x, y) * (4096 / 6.283185307179586) + (double)rd16(CAMERA_YAW)) & 0xFFF : m->heading;
}

static int standing(void) {
    return player(0x58) <= 1 || player(0x58) == 4 || player(0x58) == ON_ICE ? player(0x50) != 21 : 0;
}

static void move_read(op_char_move_t* m) {
    memset(m, 0, sizeof *m);
    m->struct_size = sizeof *m;
    m->state = state_now();
    m->action = player(0x50);
    m->action_ticks = player(0x5C);
    m->seconds = tick_seconds();
    m->held = s_held;
    m->pressed = s_pressed;
    m->on_ground = standing();
    m->can_swim = rd16(SWIM_TAUGHT) != 0;
    m->can_climb = rd16(CLIMB_TAUGHT) != 0;
    m->can_headbash = rd16(BASH_TAUGHT) != 0;
    m->flame_taken = rd(MOUTH_STATE) > 1 || player(0x1D8) != 0 || psx_mod_read_byte(SUPERFLAME) != 0;
    m->can_fly = player(0x1C4) != 0;
    m->can_supercharge = player(0x1CC) != 0;
    m->hit_landed = s_landed;
    for (uint32_t k = 0; k < 3; ++k) {
        m->position[k] = (int32_t)player(4 * k);
        m->step[k] = (int32_t)player(0x7C + 4 * k);
        m->velocity[k] = (int32_t)player(0x94 + 4 * k);
    }
    m->heading = (int32_t)(player(0x6C) & 0xFFF);
    stick_read(m);
    m->set_action = m->clip = -1;
}

static uint32_t call_with(CPUState* cpu, uint32_t f, uint32_t a0, uint32_t a1, uint32_t bits) {
    const CPUState saved = *cpu;
    cpu->sp -= 0x20;
    cpu->a0 = a0;
    cpu->a1 = a1;
    cpu->a2 = cpu->a3 = 0;
    psx_mod_write_word(cpu->sp + 0x10, bits);
    psx_mod_write_word(cpu->sp + 0x14, 0);
    g_mp_api->call(cpu, f);
    const uint32_t result = cpu->v0;
    *cpu = saved;
    return result;
}

/* The game returns one of the objects it hit, and it can be Sparx or a gem. Every
 * one keeps the bit until its own update, so count the ones that matter. Some keep
 * it for ever, because they never read it: only a new one is a hit. */
static int marked(uint32_t bit) {
    uint32_t at = rd(MOBYS);
    int n = 0;
    for (int i = 0; i < 512 && at >= 0x80000000u && at < 0x80200000u; ++i, at += 0x58) {
        const uint8_t state = psx_mod_read_byte(at + 0x48);
        if (state == 0xFF) break;
        const uint32_t type = rd(at + 0x34) >> 16;
        if (!(state & 0x80) && type != 0x78 && type != 1 && (rd(at + 0x18) & bit)) ++n;
    }
    return n;
}

static void hit(CPUState* cpu, const op_char_move_t* m) {
    static const uint32_t bits[] = { 0, 0x10000, 0x200000, 0x80000 };
    s_landed = 0;
    if (m->hit <= OP_CHAR_HIT_NONE || m->hit > OP_CHAR_HIT_HEADBASH || !(m->hit_radius > 0)) return;
    if (m->hit == OP_CHAR_HIT_HEADBASH && !m->can_headbash) return;
    if (m->hit_radius >= 200) s_hit = m->hit;           /* a small one is what he steps on, not a blow to another player */
    if (m->hit == OP_CHAR_HIT_HEADBASH) {
        call_with(cpu, BASH_LANDING, 0, 0, 0);
    }
    const double yaw = (player(0x6C) & 0xFFF) * (6.283185307179586 / 4096);
    const double f = m->hit_offset[0], l = m->hit_offset[1];
    psx_mod_write_word(s_scratch, player(0) + (uint32_t)(int32_t)(f * cos(yaw) - l * sin(yaw)));
    psx_mod_write_word(s_scratch + 4, player(4) + (uint32_t)(int32_t)(f * sin(yaw) + l * cos(yaw)));
    psx_mod_write_word(s_scratch + 8, player(8) - FEET + (uint32_t)(int32_t)m->hit_offset[2]);
    const uint32_t radius = (uint32_t)(m->hit_radius > 2000 ? 2000 : m->hit_radius);
    const int before = marked(bits[m->hit]);
    call_with(cpu, HIT_NEAR, s_scratch, radius, bits[m->hit]);
    call_with(cpu, HIT_LEVEL, s_scratch, radius, bits[m->hit]);
    s_landed = marked(bits[m->hit]) > before;
}

/* From the pad's read, with what the game has just read. */
void spyro_mp_character_pad(uint32_t held, uint32_t pressed, uint32_t* hide, uint32_t* press) {
    s_pressed = pressed;
    s_held = held;
    if (!may_move() || !s_me->c.moves->input) return;
    op_char_move_t m;
    move_read(&m);
    s_me->c.moves->input(&m, hide, press);
}

/* Around the game's collision and movement, 0x800347A4. */
void spyro_mp_character_move(CPUState* cpu, void (*base)(CPUState*)) {
    s_hit = OP_CHAR_HIT_NONE;
    if (!may_move()) {
        moves_stop();
        base(cpu);
        return;
    }
    op_char_move_t m;
    move_read(&m);
    const op_char_move_t was = m;
    s_moving = 1;
    s_me->c.moves->tick(&m);
    if (m.set_action >= 0 && m.set_action <= 0x3D) {
        call_with(cpu, SET_ACTION, (uint32_t)m.set_action, 0, 0);
        for (uint32_t k = 0; k < 3; ++k) if (m.velocity[k] == was.velocity[k]) m.velocity[k] = (int32_t)player(0x94 + 4 * k);
    }
    for (uint32_t k = 0; k < 3; ++k) {
        if (m.step[k] != was.step[k]) psx_mod_write_word(SPYRO + 0x7C + 4 * k, (uint32_t)m.step[k]);
        if (m.velocity[k] != was.velocity[k]) psx_mod_write_word(SPYRO + 0x94 + 4 * k, (uint32_t)m.velocity[k]);
    }
    if (m.heading != was.heading) psx_mod_write_word(SPYRO + 0x6C, (uint32_t)m.heading & 0xFFF);
    s_clip_asked = m.clip >= 0 && m.clip < (int)s_me->c.n_clips ? m.clip : -1;
    base(cpu);
    hit(cpu, &m);
}

/* ---- drawing -------------------------------------------------------------- */

int spyro_mp_character_shown(void) { return s_me->parts > 0 && s_clip >= 0; }

/* One object that is not drawn. Every player keeps the same place in the list, because the
 * smoothing between ticks knows an object by its address. */
static uint32_t nothing(uint32_t at) {
    for (uint32_t k = 0; k < 0x58; k += 4) psx_mod_write_word(at + k, 0);
    psx_mod_write_word(at + 0x34, 0x2FFu << 16 | 0xFFFF);
    psx_mod_write_word(at + 0x50, 0x00FF0000);
    return at + 0x58;
}

/* Its parts as objects at `at`, always MAX_SHOWN; the first free address after them. */
static uint32_t put_parts(uint32_t at, const Built* b, const uint8_t pose[5], const int32_t position[3], uint32_t turn, int fine) {
    int n = 0;
    for (int p = 0; p < b->parts && n < MAX_SHOWN; ++p) {
        if (!(b->shape[pose[0]] >> p & 1)) continue;
        const uint32_t type = type_for(b->model[p]);
        if (!type) break;
        for (uint32_t k = 0; k < 0x58; k += 4) psx_mod_write_word(at + k, 0);
        for (uint32_t k = 0; k < 3; ++k) psx_mod_write_word(at + 0x0C + 4 * k, (uint32_t)position[k]);
        psx_mod_write_word(at + 0x34, type << 16 | 0xFFFF);
        psx_mod_write_word(at + 0x3C, (uint32_t)pose[0] | (uint32_t)pose[1] << 8 | (uint32_t)pose[2] << 16 | (uint32_t)pose[3] << 24);
        psx_mod_write_word(at + 0x40, pose[4]);
        psx_mod_write_word(at + 0x44, turn & 0xFFFFFF);           /* roll, pitch and yaw, a byte each */
        psx_mod_write_word(at + 0x4C, 0x007F0060 | (uint32_t)b->size[pose[0]] << 24);                /* seen from 0x60 * 1024 units, always the near mesh */
        psx_mod_write_word(at + 0x50, 0x00FF0000);                /* in no sector: never culled with one */
        if (fine >= 0) psx_mod_write_word(at + 0x54, 0x40000000u | (uint32_t)fine << 16);
        at += 0x58;
        ++n;
    }
    for (; n < MAX_SHOWN; ++n) at = nothing(at);
    return at;
}

/* The heading has four bits more than the byte of yaw, when they agree. */
static int fine_heading(void) {
    const uint32_t heading = player(0x64 + 8) & 0xFFF;
    return heading >> 4 == (player(0x0C) >> 16 & 0xFF) ? (int)(heading & 0xF) : -1;
}

uint32_t spyro_mp_character_mobys(uint32_t at) {
    if (!spyro_mp_character_shown()) return at;
    const int32_t position[3] = { (int32_t)player(0), (int32_t)player(4), (int32_t)player(8) };
    return put_parts(at, s_me, s_pose, position, player(0x0C), fine_heading());
}

/* ---- the others ------------------------------------------------------------ */

static int own_flame_hidden(void) {     /* a powerup's is a weapon, and always shows */
    return (s_me->c.flags & OP_CHAR_HIDE_FLAME) && !player(0x1D8) && !psx_mod_read_byte(SUPERFLAME);
}

/* What the others need to draw the player as he looks here. */
void spyro_mp_character_publish(uint32_t* look, uint8_t pose[6]) {
    *look = 0;
    memset(pose, 0, 6);
    if (!s_key || !spyro_mp_character_shown()) return;
    *look = s_me->look;
    memcpy(pose, s_pose, 5);
    const int fine = fine_heading();
    pose[5] = (uint8_t)((fine >= 0 ? fine | MP_POSE_FINE : 0) | (own_flame_hidden() ? MP_POSE_NO_FLAME : 0) |
                        (s_me->c.flags & OP_CHAR_HIDE_SPARX ? MP_POSE_NO_SPARX : 0));
}

/* Which character another player wears, for spyro_mp_character_other. -1: Spyro, or one whose mod has not read this player's discs, or never will without them. */
int spyro_mp_character_find(uint32_t look) {
    if (!look) return -1;
    for (int i = 0; i < MAX_BUILT; ++i)
        if (s_built[i].key && s_built[i].look == look && s_ticks - s_built[i].checked < 60) { s_built[i].used = s_ticks; return i; }
    uint32_t keys[MAX_CHARACTERS];
    int n = g_mp_api->svc_list(s_self, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, keys, MAX_CHARACTERS);
    if (n > MAX_CHARACTERS) n = MAX_CHARACTERS;
    for (int i = 0; i < n; ++i) {
        char id[64];
        const op_character_t* c = table_of(keys[i]);
        if (!c || !mod_id(keys[i], id) || look_of(id, c->n_clips) != look) continue;
        const Built* b = built_for(keys[i], c);
        return b ? (int)(b - s_built) : -1;
    }
    return -1;
}

uint32_t spyro_mp_character_other(uint32_t at, int which, const uint8_t pose[6], const int32_t position[3], uint32_t turn) {
    if (which < 0 || which >= MAX_BUILT || !s_built[which].key) {
        for (int i = 0; i < MAX_SHOWN; ++i) at = nothing(at);
        return at;
    }
    const Built* b = &s_built[which];
    uint8_t p[5];
    memcpy(p, pose, sizeof p);          /* the other game can have the same clips with fewer frames */
    for (int k = 0; k < 2; ++k) {
        if (p[k] >= b->c.n_clips) p[k] = (uint8_t)b->c.clip_of[OP_CHAR_IDLE];
        if (p[2 + k] >= b->frames[p[k]]) p[2 + k] = (uint8_t)(b->frames[p[k]] - 1);
    }
    if (b->shape[p[0]] != b->shape[p[1]]) { p[1] = p[0]; p[3] = p[2]; p[4] = 0; }
    if (p[4] > 15) p[4] = 15;
    return put_parts(at, b, p, position, turn, pose[5] & MP_POSE_FINE ? pose[5] & 0xF : -1);
}

/* The object pass with a character: Spyro is drawn without his model, so his
 * shadow and his flame are the game's. */
void spyro_mp_character_pass(CPUState* cpu, void (*base)(CPUState*)) {
    const uint32_t sparx = s_me->c.flags & OP_CHAR_HIDE_SPARX ? rd(SPARX_PTR) : 0;
    const int has_sparx = sparx >= 0x80000000u && sparx < 0x80200000u && rd(sparx + 0x34) >> 16 == 0x78;
    const uint8_t distance = has_sparx ? psx_mod_read_byte(sparx + 0x4C) : 0;
    const uint8_t flame = psx_mod_read_byte(FLAME_ON);
    if (has_sparx) psx_mod_write_byte(sparx + 0x4C, 0);
    const int hide = own_flame_hidden();
    if (hide) psx_mod_write_byte(FLAME_ON, 0);
    g_mp_api->player_draw_hidden(s_self, 1);
    base(cpu);
    g_mp_api->player_draw_hidden(s_self, 0);
    if (hide) psx_mod_write_byte(FLAME_ON, flame);
    if (has_sparx) psx_mod_write_byte(sparx + 0x4C, distance);
}

/* ---- sounds ---------------------------------------------------------------- */

#define PLAY_SOUND  0x80050720u  /* id, object, flags; returns the voice, or -1 */
#define SOUND_OPTION 0x80066D48u /* 0 to 10 */
#define OWN_FIRST   0x8002FF80u  /* what calls it from here on are Spyro's movement and flame, */
#define OWN_BODY    0x80034000u  /* before this, his mouth, */
#define OWN_LAST    0x800369D8u  /* and the last one */

/* The sounds Spyro's body makes. A character that brings his own silences them. */
static void on_play_sound(CPUState* cpu) {
    const int his = cpu->ra >= OWN_FIRST && cpu->ra <= OWN_LAST && s_key && s_clip >= 0 && (s_me->c.flags & OP_CHAR_MUTE_SPYRO);
    const int mouth = cpu->ra < OWN_BODY && rd(MOUTH_STATE) > 1;
    static int log = -1;
    if (log < 0) log = getenv("SPYRO_MP_CHAR_LOG") != NULL;
    if (log) fprintf(stdout, "sound ra=%x id=%u mouth=%u %s\n", cpu->ra, cpu->a0, rd(MOUTH_STATE), his && !mouth ? "silenced" : "played");
    if (his && !mouth) cpu->v0 = UINT32_MAX;
    else g_mp_api->base(cpu);
}

/* The smoke and the sparks of the flame are loose particles, which nothing hides later. */
static void without_smoke(CPUState* cpu, int flame) {
    const uint32_t add = rd(ADD_PARTICLE);
    const int quiet = flame && add && s_key && s_clip >= 0 && own_flame_hidden();
    if (quiet) psx_mod_write_word(ADD_PARTICLE, 0);
    g_mp_api->base(cpu);
    if (quiet) psx_mod_write_word(ADD_PARTICLE, add);
}

static void on_mouth(CPUState* cpu) { without_smoke(cpu, rd(MOUTH_STATE) == 1); }     /* the bubbles are another state */
static void on_flame(CPUState* cpu) { without_smoke(cpu, 1); }

static void tell(void) {
    const uint32_t state = rd(GAME_STATE), option = rd(SOUND_OPTION);
    if (!s_me->c.shown || !rd(LEVEL) || rd(DEMO) || rd(HIDDEN) || (state && state != STATE_PORTAL && state != STATE_RESPAWN)) return;
    const op_char_shown_t now = {
        .struct_size = sizeof now, .state = state_now(), .clip = s_clip, .frame = (int)s_time, .seconds = tick_seconds(),
        .on_ground = standing(), .volume = option > 10 ? 1.0f : (float)option / 10,
    };
    s_me->c.shown(&now);
}

/* ---- once a tick ----------------------------------------------------------- */

/* SPYRO_MP_CHAR_TYPES=1: the types without a model in this level, and the ones its objects have. */
static void trace_types(void) {
    static uint32_t n;
    static uint8_t seen[0x300];
    if (!getenv("SPYRO_MP_CHAR_TYPES") || rd(GAME_STATE) || !rd(LEVEL)) return;
    uint32_t at = rd(MOBYS);
    for (int i = 0; i < 1024 && at >= 0x80000000u && at < 0x80200000u && psx_mod_read_byte(at + 0x48) != 0xFF; ++i, at += 0x58)
        if (rd(at + 0x34) >> 16 < 0x300) seen[rd(at + 0x34) >> 16] = 1;
    if (++n != 60) return;
    fprintf(stdout, "types level=%u model:", rd(LEVEL));
    for (uint32_t t = 0x200; t < 0x300; ++t) if (rd(MODEL_TABLE + 4 * t)) fprintf(stdout, " %x", t);
    fprintf(stdout, " objects:");
    for (uint32_t t = 0x200; t < 0x300; ++t) if (seen[t]) fprintf(stdout, " %x", t);
    fprintf(stdout, "\n");
    fflush(stdout);
}

static void trace(void) {
    static int on = -1;
    if (on < 0) on = getenv("SPYRO_MP_CHAR_LOG") != NULL;
    if (!on) return;
    static uint32_t n;
    fprintf(stdout, "char %u state=%u act=%02x,%x mode=%x ticks=%u is=%d clip=%d pose=%u,%u,%u,%u,%u flame=%x pos=%d,%d,%d head=%u,%x step=%d,%d,%d v88=%d,%d,%d plane=%d v94=%d,%d,%d vA0=%d,%d,%d spd=%x f20c=%x anim=%08x,%08x dt=%u shz=%d\n",
            n++, rd(GAME_STATE), player(0x50), player(0x54), player(0x58), player(0x5C), state_now(), s_clip,
            s_pose[0], s_pose[1], s_pose[2], s_pose[3], s_pose[4], psx_mod_read_byte(FLAME_ON), (int)player(0), (int)player(4), (int)player(8), player(0x6C), player(0x0C),
            (int)player(0x7C), (int)player(0x80), (int)player(0x84), (int)player(0x88), (int)player(0x8C), (int)player(0x90), (int)player(0xFC),
            (int)player(0x94), (int)player(0x98), (int)player(0x9C), (int)player(0xA0), (int)player(0xA4), (int)player(0xA8),
            player(0xB8), player(0x20C), player(0x14), player(0x18), rd(FRAME_DELTA), (int)rd(0x800698D0u + 0xC));
    fflush(stdout);
}

void spyro_mp_character_tick(int struck) {
    ++s_ticks;
    if (s_key) s_built[s_me - s_built].used = s_ticks;
    choose();
    s_struck = struck && s_key && s_me->c.clip_of[OP_CHAR_HURT] >= 0;
    if (s_key) { animate(); tell(); }
    trace();
    trace_types();
}

void spyro_mp_character_stop(void) { drop(0); types_restore(); }

int spyro_mp_character_init(openpete_mod_t* self) {
    s_self = self;
    s_clip = s_clip_was = s_clip_asked = -1;
    void* view = NULL;
    s_scratch = g_mp_api->guest_alloc(self, 16u, 8u, 0u, &view);
    if (g_mp_api->override_addr(self, PLAY_SOUND, on_play_sound) != 0 || g_mp_api->override_addr(self, MOUTH_UPDATE, on_mouth) != 0 ||
        g_mp_api->override_addr(self, FLAME_UPDATE, on_flame) != 0) return -1;
    return s_scratch ? 0 : -1;
}
