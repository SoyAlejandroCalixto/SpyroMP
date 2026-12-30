/* Reads Crash from the player's images of Crash Bandicoot 2 (USA) and, for the diving
 * suit and the bazooka, of Crash Bandicoot: Warped (USA).
 *
 * The games keep their levels in NSF files: chunks of 64 KB, some of them packed, with
 * entries that have a name of five letters, a type and a list of items. */
#include "crash_disc.h"
#include <dirent.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define VERSION   "crash 3"
#define MIDDLE    90.0      /* the height Spyro's position has in the model */
#define GLOW      72        /* the glow is added to the picture in Crash 2; here a texel is drawn or not */
#define CHUNK     65536u
#define MAX_POINTS 1024

static void (*s_say)(const char*);

static void say(const char* fmt, ...) {
    char line[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    if (s_say) s_say(line);
}

static void* need(size_t n) {
    void* p = calloc(1, n ? n : 1);
    if (!p) abort();
    return p;
}

/* ---- the image ---- */

typedef struct { FILE* f; uint32_t sector, skip; } Disc;     /* 2352 bytes a sector, or only the 2048 of the files */
typedef struct { const uint8_t* p; uint32_t n; } Bytes;

/* Outside of the data everything is zero, so a damaged image cannot crash the game. */
static uint32_t u8(Bytes b, uint32_t at) { return at < b.n ? b.p[at] : 0; }
static uint32_t u16(Bytes b, uint32_t at) { return u8(b, at) | u8(b, at + 1) << 8; }
static uint32_t u32(Bytes b, uint32_t at) { return u16(b, at) | u16(b, at + 2) << 16; }
static int32_t  i16(Bytes b, uint32_t at) { return (int16_t)u16(b, at); }
static Bytes part(Bytes b, uint32_t from, uint32_t to) {
    if (from > b.n) from = b.n;
    if (to > b.n) to = b.n;
    return (Bytes){ b.p + from, to > from ? to - from : 0 };
}

static uint8_t* sectors(Disc* d, uint32_t lba, uint32_t size) {
    uint8_t* out = need((size_t)size + 2048);
    uint8_t raw[2352];
    for (uint32_t done = 0; done < size; done += 2048, ++lba) {
        if (_fseeki64(d->f, (int64_t)lba * d->sector, SEEK_SET) || fread(raw, 1, d->sector, d->f) != d->sector) { free(out); return NULL; }
        memcpy(out + done, raw + d->skip, 2048);
    }
    return out;
}

/* A name in the root or one folder below it. */
static int find_in(Disc* d, uint32_t lba, uint32_t size, const char* name, int deeper, uint32_t at[2]) {
    if (size > 1u << 20) return 0;
    uint8_t* dir = sectors(d, lba, size);
    if (!dir) return 0;
    const Bytes b = { dir, size };
    int found = 0;
    for (uint32_t i = 0; i < size && !found;) {
        const uint32_t n = dir[i], len = u8(b, i + 32);
        if (!n) { i = (i / 2048 + 1) * 2048; continue; }
        if (len > 1 && i + 33 + len <= size) {
            const uint32_t start = u32(b, i + 2), bytes = u32(b, i + 10);
            if (dir[i + 25] & 2) found = deeper && find_in(d, start, bytes, name, 0, at);
            else if (!strncmp((const char*)dir + i + 33, name, strlen(name)) && (len == strlen(name) || dir[i + 33 + strlen(name)] == ';')) {
                at[0] = start;
                at[1] = bytes;
                found = 1;
            }
        }
        i += n;
    }
    free(dir);
    return found;
}

static int find(Disc* d, const char* name, uint32_t at[2]) {
    uint8_t* p = sectors(d, 16, 2048);
    if (!p) return 0;
    const Bytes b = { p, 2048 };
    const int ok = !memcmp(p + 1, "CD001", 5) && find_in(d, u32(b, 158), u32(b, 166), name, 1, at);
    free(p);
    return ok;
}

static int open_disc(const char* path, Disc* d) {
    static const uint8_t sync[12] = { 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0 };
    uint8_t head[12];
    d->f = fopen(path, "rb");
    if (!d->f) return 0;
    if (fread(head, 1, 12, d->f) != 12) { fclose(d->f); return 0; }
    const int raw = !memcmp(head, sync, 12);
    d->sector = raw ? 2352 : 2048;
    d->skip = raw ? 24 : 0;
    return 1;
}

typedef struct { char crash[1200], warped[1200]; int other_region; } Found;

static void look_at(const char* path, Found* found) {
    static const char* const other[] = { "SCES_009.67", "SCPS_100.47" };    /* Crash 2 in Europe and Japan */
    Disc d;
    uint32_t at[2];
    if (!open_disc(path, &d)) return;
    if (!found->crash[0] && find(&d, "SCUS_941.54", at)) snprintf(found->crash, sizeof found->crash, "%s", path);
    else if (!found->warped[0] && find(&d, "SCUS_942.44", at)) snprintf(found->warped, sizeof found->warped, "%s", path);
    for (int i = 0; i < 2; ++i) if (find(&d, other[i], at)) found->other_region = 1;
    fclose(d.f);
}

static void look_in(const char* folder, int deeper, Found* found) {
    DIR* dir = opendir(folder);
    if (!dir) return;
    for (struct dirent* e; (e = readdir(dir)) != NULL;) {
        char path[1200];
        struct stat st;
        if (e->d_name[0] == '.' || snprintf(path, sizeof path, "%s/%s", folder, e->d_name) >= (int)sizeof path) continue;
        const char* dot = strrchr(e->d_name, '.');
        const int image = dot && (!stricmp(dot, ".bin") || !stricmp(dot, ".img") || !stricmp(dot, ".iso"));
        if (image) look_at(path, found);
        else if (deeper && !stat(path, &st) && S_ISDIR(st.st_mode)) look_in(path, 0, found);
    }
    closedir(dir);
}

/* ---- the levels ---- */

typedef struct { uint32_t name, type, n; Bytes chunk; uint32_t at; } Entry;    /* type 5: a chunk of textures */
typedef struct { Entry* e; int n; uint8_t** chunks; int n_chunks; } Level;

static uint32_t name_of(const char* s) {
    static const char letters[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_!";
    uint32_t v = 0;
    for (; *s; ++s) v = v << 6 | (uint32_t)(strchr(letters, *s) - letters);
    return v;
}

static Bytes item(const Entry* e, uint32_t i) {
    if (!e || i >= e->n) return (Bytes){ (const uint8_t*)"", 0 };
    return part(e->chunk, e->at + u32(e->chunk, e->at + 16 + 4 * i), e->at + u32(e->chunk, e->at + 20 + 4 * i));
}

static void add(Level* l, Entry e) {
    if (!(l->n & 255) && !(l->e = realloc(l->e, (size_t)(l->n + 256) * sizeof e))) abort();
    l->e[l->n++] = e;
}

static int load_level(Disc* d, const char* file, Level* l) {
    uint32_t at[2];
    memset(l, 0, sizeof *l);
    if (!find(d, file, at) || at[1] > 64u << 20) return 0;
    uint8_t* raw = sectors(d, at[0], at[1]);
    if (!raw) return 0;
    const Bytes b = { raw, at[1] };
    l->chunks = need((at[1] / 12 + 1) * sizeof *l->chunks);
    for (uint32_t pos = 0; pos + 12 <= b.n;) {
        uint8_t* c = need(CHUNK);
        const uint32_t kind = u16(b, pos);
        l->chunks[l->n_chunks++] = c;
        if (kind == 0x1234) {
            const Bytes whole = part(b, pos, pos + CHUNK);
            memcpy(c, whole.p, whole.n);
            pos += CHUNK;
        } else if (kind == 0x1235) {
            const uint32_t length = u32(b, pos + 4), skip = u32(b, pos + 8);
            uint32_t q = pos + 12, o = 0;
            while (o < length && o < CHUNK && q < b.n) {
                const uint32_t p = u8(b, q++);
                if (p & 128) {
                    const uint32_t s = u8(b, q++), back = s >> 3 | (p & 127) << 5;
                    for (uint32_t k = (s & 7) == 7 ? 64 : (s & 7) + 3; k && o < CHUNK; --k, ++o) c[o] = back && back <= o ? c[o - back] : 0;
                } else for (uint32_t k = 0; k < p && o < CHUNK; ++k) c[o++] = (uint8_t)u8(b, q++);
            }
            q += skip;
            const Bytes rest = part(b, q, q + (CHUNK - o));
            memcpy(c + o, rest.p, rest.n);
            pos = q + (CHUNK - o);
        } else break;
        const Bytes chunk = { c, CHUNK };
        if (u16(chunk, 2) == 1) { add(l, (Entry){ u32(chunk, 4), 5, 0, chunk, 0 }); continue; }
        for (uint32_t e = 0, n = u32(chunk, 8); e < n && e < CHUNK / 4; ++e) {
            const uint32_t o = u32(chunk, 16 + 4 * e);
            if (u32(chunk, o) == 0x100FFFF) add(l, (Entry){ u32(chunk, o + 4), u32(chunk, o + 8), u32(chunk, o + 12), chunk, o });
        }
    }
    free(raw);
    return l->n > 0;
}

static void free_level(Level* l) {
    for (int i = 0; i < l->n_chunks; ++i) free(l->chunks[i]);
    free(l->chunks);
    free(l->e);
    memset(l, 0, sizeof *l);
}

static const Entry* entry(const Level* l, const char* name, uint32_t type) {
    const uint32_t want = name_of(name);
    for (int i = 0; i < l->n; ++i) if ((l->e[i].name >> 1 & 0x3FFFFFFF) == want && l->e[i].type == type) return &l->e[i];
    return NULL;
}

/* ---- a model ---- */

typedef struct { int v[3], c[3], texture, animated, type, sub; } Face;
typedef struct {
    const Level* level;
    const Entry* e;
    int warped;                     /* from Crash 3 */
    double scale[3];
    uint32_t special, verts;
    Face* faces;
    int n_faces;
} Model;

typedef struct { int colour, type, sub, a, b, c; } Token;    /* a colour word: a and b; a corner: texture, animated, colour */

/* The faces are strips and fans written as a run of corners and pairs of colours. */
static void read_faces(Model* m) {
    const Bytes w = item(m->e, 1);
    const int most = (int)(w.n / 4);
    Token* t = need((size_t)(most + 1) * sizeof *t);
    int* vtx = need((size_t)(most + 1) * sizeof *vtx);
    int key[256] = { 0 }, n = 0, n_vtx = 0, v = 0;
    for (int i = 0; i < most; ++i) {
        const uint32_t x = u32(w, 4u * (uint32_t)i);
        if (x == 0xFFFFFFFF) break;
        if (x >> 16) {
            const uint32_t k = x >> 16 & 255;
            int at = key[k];
            if (!(x >> 26 & 1)) {
                at = v++;
                if (k != 0x57) key[k] = at;
            }
            vtx[n_vtx++] = at;
            t[n++] = (Token){ 0, (int)(x >> 30), (int)(x >> 28 & 3), (int)(x & 255), (int)(x >> 8 & 1), (int)(x >> 9 & 127) };
        } else t[n++] = (Token){ 1, 0, 0, (int)(x >> 2 & 127), (int)(x >> 9 & 127), 0 };
    }
    m->faces = need((size_t)(n + 1) * sizeof *m->faces);
    #define OWN(i) ((i) >= 0 && (i) < n ? t[i].c : 0)
    #define VTX(i) ((i) >= 0 && (i) < n_vtx ? vtx[i] : 0)
    int cur = 0, colours = -1, a = -1, c = -1, last = -1, fan = -3;
    for (int i = 0; i < n; ++i) {
        if (t[i].colour) { colours = i; continue; }
        Face f = { { VTX(cur), VTX(cur - 1), VTX(cur - 2) }, { t[i].c, OWN(i - 1), 0 }, t[i].a, t[i].b, t[i].type, t[i].sub };
        int have = 0;
        if (t[i].type == 0) {
            if (cur >= 2) {
                have = 1;
                if (colours == i - 1 && colours >= 0) { f.c[1] = t[colours].a; f.c[2] = t[colours].b; }
                else f.c[2] = colours == i - 2 && colours >= 0 ? t[colours].a : OWN(i - 2);
            }
            a = cur;
            last = i;
        } else if (t[i].type == 1) {
            have = 1;
            f.v[2] = c > a ? VTX(c) : VTX(a - 2);
            if (colours == i - 1 && colours >= 0) f.c[1] = t[colours].a;
            if (colours >= 0 && colours == last - 2) f.c[2] = t[colours].a;
            else if (colours >= 0 && colours >= last - 1) f.c[2] = t[colours].b;
            else f.c[2] = c > a ? OWN(last) : OWN(last - 2);
        } else if (t[i].type == 2) {
            if (i + 2 < n && fan + 2 < i && !t[i + 1].colour && !t[i + 2].colour) {
                have = 1;
                f.v[1] = VTX(cur + 1);
                f.v[2] = VTX(cur + 2);
                f.c[1] = OWN(i + 1);
                f.c[2] = OWN(i + 2);
                fan = i;
            }
            c = cur;
            last = i;
        }
        if (have) m->faces[m->n_faces++] = f;
        ++cur;
    }
    free(t);
    free(vtx);
}

static int open_model(const Level* l, const char* name, int warped, Model* m) {
    memset(m, 0, sizeof *m);
    m->level = l;
    m->warped = warped;
    m->e = entry(l, name, 2);
    if (!m->e) return 0;
    const Bytes h = item(m->e, 0);
    for (uint32_t i = 0; i < 3; ++i) m->scale[i] = (int32_t)u32(h, 4 * i);
    m->special = u32(h, 0x4C);
    m->verts = u32(h, 0x38) - m->special;
    if (m->verts < 3 || m->verts > MAX_POINTS || m->special > 64) return 0;
    read_faces(m);
    for (int i = 0; i < m->n_faces; ++i) for (int k = 0; k < 3; ++k) if (m->faces[i].v[k] < 0 || (uint32_t)m->faces[i].v[k] >= m->verts) return 0;
    return m->n_faces > 0;
}

typedef struct { Bytes data; uint32_t bit; } Bits;
static int bits(Bits* b, uint32_t k) {      /* a sign and k bits, from the top of each word */
    int v = 0;
    for (uint32_t j = 0; j <= k; ++j, ++b->bit) {
        const int on = (int)(u32(b->data, b->bit / 32 * 4) >> (31 - b->bit % 32) & 1);
        if (!j) v = on ? -(1 << k) : 0;
        else v |= on << (k - j);
    }
    return v;
}

/* One frame, forward, left and up. The vertices are differences packed in as few bits
 * as the model's sixth item says; without that item they are plain bytes. */
static void read_frame(const Model* m, Bytes f, double (*out)[3]) {
    const uint32_t more = m->warped ? 8 : 0, start = (m->warped ? 28 : 24) + 40 * u32(f, 12 + more);
    const Bytes data = part(f, start, f.n), how = item(m->e, 5);
    const double big = m->warped ? 8 : 1, off[3] = { i16(f, 0) / 4., i16(f, 2) / 4., i16(f, 4) / 4. };
    Bits b = { data, m->special * 24 };
    uint32_t p[3] = { 0, 0, 0 };
    for (uint32_t i = 0; i < m->verts; ++i) {
        if (how.n) {
            const uint32_t q = u32(how, 4 * i), bx = q >> 6 & 7, by = q & 7, bz = q >> 3 & 7;
            if (bx == 7) p[0] = 0;
            if (by == 7) p[1] = 0;
            if (bz == 7) p[2] = 0;
            const int x = bits(&b, bx), z = bits(&b, bz), y = bits(&b, by);
            p[0] = (p[0] + (uint32_t)x + (q >> 25 & 127) * 2) & 255;
            p[1] = (p[1] + (uint32_t)y + (q >> 9 & 255)) & 255;
            p[2] = (p[2] + (uint32_t)z + (q >> 17 & 255)) & 255;
        } else for (uint32_t k = 0; k < 3; ++k) p[k] = u8(data, 3 * i + k);
        out[i][0] = (p[1] * big + off[2]) * m->scale[2] / 4096;
        out[i][1] = (p[0] * big + off[0]) * m->scale[0] / 4096;
        out[i][2] = (p[2] * big + off[1]) * m->scale[1] / 4096;
    }
}

typedef double (*Points)[3];

/* The disc keeps every vertex as whole steps of a grid, 17 of the game's units from front
 * to back. Drawn sharp, that rounding is a tremble. This finds the calmest movement that the
 * same steps could have come from: no coordinate moves further than 3/4 of a step. */
static void calm(Points p, int n, uint32_t verts, const double grid[3], int loop) {
    if (n < 3) return;
    const uint32_t w = verts * 3;
    const int rows = loop ? n : n - 2;
    const size_t all = (size_t)n * w;
    float *raw = need(all * sizeof(float)), *x = need(all * sizeof(float)), *y = need(all * sizeof(float)), *g = need(all * sizeof(float));
    for (size_t i = 0; i < all; ++i) raw[i] = x[i] = y[i] = (float)(((double*)p)[i] / grid[i % 3]);
    double e[256], top = 16;                 /* the largest eigenvalue, by powers */
    for (int i = 0; i < n; ++i) e[i] = (i & 1 ? -1 : 1) + .01 * i;
    for (int r = 0; r < 4000; ++r) {
        double to[256] = { 0 }, size = 0;
        for (int i = 0; i < rows; ++i) {
            const int j = (i + 1) % n, k = (i + 2) % n;
            const double d = e[i] - 2 * e[j] + e[k];
            to[i] += d; to[j] -= 2 * d; to[k] += d;
        }
        for (int i = 0; i < n; ++i) size += to[i] * to[i];
        top = size = sqrt(size);
        for (int i = 0; i < n; ++i) e[i] = to[i] / size;
    }
    const float step = (float)(1 / (top + .02));
    double t = 1;
    for (int r = 0; r < 1500; ++r) {         /* projected gradient, accelerated */
        memset(g, 0, all * sizeof *g);
        for (int i = 0; i < rows; ++i) {
            const float *a = y + (size_t)i * w, *b = y + (size_t)((i + 1) % n) * w, *c = y + (size_t)((i + 2) % n) * w;
            float *ga = g + (size_t)i * w, *gb = g + (size_t)((i + 1) % n) * w, *gc = g + (size_t)((i + 2) % n) * w;
            for (uint32_t k = 0; k < w; ++k) {
                const float d = a[k] - 2 * b[k] + c[k];
                ga[k] += d;
                gb[k] -= 2 * d;
                gc[k] += d;
            }
        }
        const double u = (1 + sqrt(1 + 4 * t * t)) / 2;
        const float on = (float)((t - 1) / u);
        for (size_t i = 0; i < all; ++i) {
            float z = y[i] - step * (g[i] + .02f * (y[i] - raw[i]));
            const float low = raw[i] - .75f, high = raw[i] + .75f;
            z = z < low ? low : z;
            z = z > high ? high : z;
            y[i] = z + on * (z - x[i]);
            x[i] = z;
        }
        t = u;
    }
    for (size_t i = 0; i < all; ++i) ((double*)p)[i] = x[i] * grid[i % 3];
    free(raw); free(x); free(y); free(g);
}

/* Every frame of a clip, or NULL. */
static Points clip(const Model* m, const char* name, int steady, int loop, int* n) {
    const Entry* e = entry(m->level, name, 1);
    if (!e || !e->n || e->n > 255) { say("the disc has no clip %s", name); return NULL; }
    *n = (int)e->n;
    Points p = need((size_t)*n * m->verts * sizeof *p);
    for (int f = 0; f < *n; ++f) read_frame(m, item(e, (uint32_t)f), p + (size_t)f * m->verts);
    const double k = (m->warped ? 8 : 1) / 4096., grid[3] = { k * m->scale[2], k * m->scale[0], k * m->scale[1] };
    if (steady) calm(p, *n, m->verts, grid, loop);
    return p;
}

/* Where a part of the body holds the next one, in each frame: the first of its special points. */
static Points joints(const Model* m, const char* name, int* n) {
    const Entry* e = entry(m->level, name, 1);
    if (!e || !e->n || e->n > 255 || !m->special) return NULL;
    const uint32_t more = m->warped ? 8 : 0;
    const double big = m->warped ? 8 : 1;
    Points p = need(e->n * sizeof *p);
    *n = (int)e->n;
    for (uint32_t i = 0; i < e->n; ++i) {
        const Bytes f = item(e, i);
        const uint32_t at = (m->warped ? 28 : 24) + 40 * u32(f, 12 + more);
        p[i][0] = (u8(f, at + 1) * big + i16(f, 4) / 4.) * m->scale[2] / 4096;
        p[i][1] = (u8(f, at) * big + i16(f, 0) / 4.) * m->scale[0] / 4096;
        p[i][2] = (u8(f, at + 2) * big + i16(f, 2) / 4.) * m->scale[1] / 4096;
    }
    return p;
}

/* ---- textures ---- */

typedef struct { uint32_t key[7]; int record, x, y; } Rect;
typedef struct { Rect* r; int n, h; uint8_t* rgba; } Atlas;

static uint32_t texel(const Model* m, int record, uint32_t u, uint32_t v) {
    const Bytes t = part(item(m->e, 3), 12u * (uint32_t)record, 12u * (uint32_t)record + 12);
    const uint32_t mode = u8(t, 6) >> 7 | (u8(t, 7) & 1) << 1, id = u32(item(m->e, 0), 12 + 4 * (u8(t, 7) >> 2));
    Bytes page = { (const uint8_t*)"", 0 };
    for (int i = 0; i < m->level->n; ++i) if (m->level->e[i].type == 5 && m->level->e[i].name == id) page = m->level->e[i].chunk;
    uint32_t k = u8(page, v * 512 + (mode ? u : u >> 1));
    if (!mode) k = u & 1 ? k >> 4 : k & 15;
    return u16(page, (u8(t, 3) << 2 | u8(t, 2) >> 6) * 512 + (u8(t, 2) & 15) * 32 + 2 * k);
}

static void corners_uv(const Model* m, int record, uint32_t uv[4][2]) {
    const Bytes t = part(item(m->e, 3), 12u * (uint32_t)record, 12u * (uint32_t)record + 12);
    const uint32_t mode = u8(t, 6) >> 7 | (u8(t, 7) & 1) << 1, xo = mode > 2 ? 0 : (64 * (u8(t, 6) & 15)) << (2 - mode);
    static const uint8_t at[4] = { 0, 4, 8, 10 };
    for (int i = 0; i < 4; ++i) { uv[i][0] = u8(t, at[i]) + xo; uv[i][1] = u8(t, at[i] + 1u); }
}

static int face_texture(const Model* m, const Face* f) {
    if (!f->animated) return f->texture - 1;
    return (int)(u32(item(m->e, 4), 4u * (uint32_t)f->texture) & 0x7FF) - 1;
}

/* A face turned to its corners: vertex, colour, and which corner of the texture. */
static int turned(const Face* f, int out[3][3]) {
    const int two = f->sub == 0 || f->sub == 2, flip = ((f->type == 2) != (f->sub == 3)) && !two;
    const int back = (f->type != 2 && !flip) || (f->type == 2 && f->sub == 1);
    for (int k = 0; k < 3; ++k) {
        const int o = flip ? 2 - k : k;
        out[k][0] = f->v[o];
        out[k][1] = f->c[o];
        out[k][2] = back ? 2 - k : k;
    }
    return two;
}

static int taller(const void* a, const void* b) {
    const Rect *x = *(Rect* const*)a, *y = *(Rect* const*)b;
    const int hx = (int)(x->key[6] - x->key[4]), hy = (int)(y->key[6] - y->key[4]);
    return hx != hy ? hy - hx : x < y ? -1 : 1;
}

/* Each rectangle of texture once, with a border that repeats its edge. */
static int pack(const Model* m, Atlas* a) {
    Rect** by = need((size_t)(a->n + 1) * sizeof *by);
    for (int i = 0; i < a->n; ++i) by[i] = &a->r[i];
    qsort(by, (size_t)a->n, sizeof *by, taller);
    a->rgba = need(256 * 256 * 4);
    int x = 0, y = 0, high = 0, ok = 1;
    for (int i = 0; i < a->n && ok; ++i) {
        Rect* r = by[i];
        const int w = (int)(r->key[5] - r->key[3]) + 1, h = (int)(r->key[6] - r->key[4]) + 1;
        if (x + w + 2 > 256) { x = 0; y += high; high = 0; }
        if (y + h + 2 > 256 || w + 2 > 256) { ok = 0; break; }
        for (int j = -1; j <= h; ++j)
            for (int k = -1; k <= w; ++k) {
                const uint32_t u = r->key[3] + (uint32_t)(k < 0 ? 0 : k >= w ? w - 1 : k), v = r->key[4] + (uint32_t)(j < 0 ? 0 : j >= h ? h - 1 : j);
                const uint32_t c = texel(m, r->record, u, v), red = (c & 31) << 3, green = (c >> 5 & 31) << 3, blue = (c >> 10 & 31) << 3;
                uint8_t* o = a->rgba + 4 * ((y + 1 + j) * 256 + x + 1 + k);
                o[0] = (uint8_t)red; o[1] = (uint8_t)green; o[2] = (uint8_t)blue;
                o[3] = c && (!r->key[2] || red >= GLOW || green >= GLOW || blue >= GLOW) ? 255 : 0;
            }
        r->x = x + 1;
        r->y = y + 1;
        x += w + 2;
        if (h + 2 > high) high = h + 2;
    }
    a->h = y + high;
    free(by);
    return ok;
}

/* ---- the mesh ---- */

typedef struct { op_char_face_t* faces; uint32_t n_faces, n_verts, n_atlas; Atlas atlas[MAX_ATLAS]; } Mesh;

static int add_model(Mesh* out, const Model* m) {
    if (out->n_atlas == MAX_ATLAS) return 0;
    Atlas* a = &out->atlas[out->n_atlas];
    int* rect = need((size_t)m->n_faces * sizeof *rect);
    a->r = need((size_t)m->n_faces * sizeof *a->r);
    out->faces = realloc(out->faces, (out->n_faces + (size_t)m->n_faces) * sizeof *out->faces);
    if (!out->faces) abort();
    const uint32_t start = out->n_faces;
    for (int i = 0; i < m->n_faces; ++i) {
        int c[3][3];
        const int two = turned(&m->faces[i], c), record = face_texture(m, &m->faces[i]);
        op_char_face_t f;
        memset(&f, 0, sizeof f);
        rect[i] = -1;
        uint32_t uv[4][2] = { { 0 } };
        if (record >= 0) {
            const Bytes t = part(item(m->e, 3), 12u * (uint32_t)record, 12u * (uint32_t)record + 12);
            const uint32_t blend = u8(t, 6) >> 5 & 3;
            if (blend == 2) continue;            /* it darkens what is behind: not possible here */
            corners_uv(m, record, uv);
            uint32_t key[7] = { u8(t, 2), u8(t, 3), blend == 1, ~0u, ~0u, 0, 0 };
            for (int k = 0; k < 3; ++k)
                for (int s = 0; s < 2; ++s) {
                    const uint32_t x = uv[c[k][2]][s];
                    if (x < key[3 + s]) key[3 + s] = x;
                    if (x > key[5 + s]) key[5 + s] = x;
                }
            int r = 0;
            while (r < a->n && memcmp(a->r[r].key, key, sizeof key)) ++r;
            if (r == a->n) { memcpy(a->r[r].key, key, sizeof key); a->r[r].record = record; ++a->n; }
            rect[i] = r;
        }
        const Bytes colours = item(m->e, 2);
        for (int k = 0; k < 3; ++k) {
            op_char_corner_t* o = &f.corner[k];
            o->vertex = (uint16_t)(out->n_verts + (uint32_t)c[k][0]);
            o->r = (uint8_t)u8(colours, 4u * (uint32_t)c[k][1]);
            o->g = (uint8_t)u8(colours, 4u * (uint32_t)c[k][1] + 1);
            o->b = (uint8_t)u8(colours, 4u * (uint32_t)c[k][1] + 2);
        }
        f.texture = record >= 0 ? (int16_t)out->n_atlas : -1;
        f.two_sided = (uint8_t)two;
        out->faces[out->n_faces++] = f;
    }
    const int ok = pack(m, a);
    uint32_t at = start;                         /* the places are known now */
    for (int i = 0; i < m->n_faces && ok; ++i) {
        int c[3][3];
        const int record = face_texture(m, &m->faces[i]);
        if (record >= 0 && rect[i] < 0) continue;
        if (record >= 0) {
            const Rect* r = &a->r[rect[i]];
            uint32_t uv[4][2];
            turned(&m->faces[i], c);
            corners_uv(m, record, uv);
            for (int k = 0; k < 3; ++k) {
                out->faces[at].corner[k].u = (uint8_t)(uv[c[k][2]][0] - r->key[3] + (uint32_t)r->x);
                out->faces[at].corner[k].v = (uint8_t)(uv[c[k][2]][1] - r->key[4] + (uint32_t)r->y);
            }
        }
        ++at;
    }
    free(rect);
    out->n_verts += m->verts;
    ++out->n_atlas;
    return ok;
}

/* ---- poses of our own ---- */

/* The vertex on the other side of the body, from a pose where he stands even: the pairing
 * of the vertices and their mirror image with the least distance in all. */
static void find_mirror(Points p, int n, uint16_t* out) {
    double* left = need((size_t)n * sizeof *left);
    for (int i = 0; i < n; ++i) left[i] = p[i][1];
    for (int i = 1; i < n; ++i) for (int k = i; k && left[k - 1] > left[k]; --k) { const double s = left[k]; left[k] = left[k - 1]; left[k - 1] = s; }
    const double centre = n & 1 ? 2 * left[n / 2] : left[n / 2 - 1] + left[n / 2];
    #define COST(i, j) ((p[i][0] - p[j][0]) * (p[i][0] - p[j][0]) + (p[i][1] - centre + p[j][1]) * (p[i][1] - centre + p[j][1]) + (p[i][2] - p[j][2]) * (p[i][2] - p[j][2]))
    double *u = need((size_t)(n + 1) * sizeof *u), *v = need((size_t)(n + 1) * sizeof *v), *low = need((size_t)(n + 1) * sizeof *low);
    int *row = need((size_t)(n + 1) * sizeof *row), *way = need((size_t)(n + 1) * sizeof *way);
    char* used = need((size_t)n + 1);
    for (int i = 1; i <= n; ++i) {
        int j0 = 0;
        row[0] = i;
        for (int j = 0; j <= n; ++j) { low[j] = 1e30; used[j] = 0; }
        do {
            used[j0] = 1;
            const int i0 = row[j0];
            int j1 = 0;
            double delta = 1e30;
            for (int j = 1; j <= n; ++j) {
                if (used[j]) continue;
                const double c = COST(i0 - 1, j - 1) - u[i0] - v[j];
                if (c < low[j]) { low[j] = c; way[j] = j0; }
                if (low[j] < delta) { delta = low[j]; j1 = j; }
            }
            for (int j = 0; j <= n; ++j) if (used[j]) { u[row[j]] += delta; v[j] -= delta; } else low[j] -= delta;
            j0 = j1;
        } while (row[j0]);
        do { const int j1 = way[j0]; row[j0] = row[j1]; j0 = j1; } while (j0);
    }
    for (int j = 1; j <= n; ++j) out[row[j] - 1] = (uint16_t)(j - 1);
    free(left); free(u); free(v); free(low); free(row); free(way); free(used);
}

static void turn(double* a, double* b, double degrees) {
    const double r = degrees * 3.14159265358979323846 / 180, x = *a, y = *b;
    *a = x * cos(r) - y * sin(r);
    *b = x * sin(r) + y * cos(r);
}
static void pitch(double p[3], double degrees) { p[2] -= MIDDLE; turn(&p[0], &p[2], degrees); p[2] += MIDDLE; }   /* positive lifts the head */
static void roll(double p[3], double degrees) { p[2] -= MIDDLE; turn(&p[1], &p[2], degrees); p[2] += MIDDLE; }

typedef struct { double ref[MAX_POINTS][3]; int trunk[MAX_POINTS], n; } Trunk;

static int rising(const void* a, const void* b) { const double x = *(const double*)a, y = *(const double*)b; return (x > y) - (x < y); }

static double share(const double* sorted, int n, double part_of) {      /* a percentile */
    const double at = part_of * (n - 1);
    const int i = (int)at;
    return i + 1 < n ? sorted[i] + (at - i) * (sorted[i + 1] - sorted[i]) : sorted[n - 1];
}

static void find_trunk(Points stand, int n, Trunk* t) {
    double y[MAX_POINTS], z[MAX_POINTS], mean[3] = { 0 };
    for (int i = 0; i < n; ++i) { y[i] = stand[i][1]; z[i] = stand[i][2]; }
    qsort(y, (size_t)n, sizeof *y, rising);
    qsort(z, (size_t)n, sizeof *z, rising);
    const double low = share(z, n, .35), high = share(z, n, .62), middle = share(y, n, .5), wide = (y[n - 1] - y[0]) * .17;
    t->n = 0;
    for (int i = 0; i < n; ++i)
        if (stand[i][2] > low && stand[i][2] < high && fabs(stand[i][1] - middle) < wide) {
            for (int k = 0; k < 3; ++k) mean[k] += t->ref[t->n][k] = stand[i][k];
            t->trunk[t->n++] = i;
        }
    for (int i = 0; i < t->n; ++i) for (int k = 0; k < 3; ++k) t->ref[i][k] -= mean[k] / t->n;
}

/* A pose lying forward, with the trunk always in the same place: the turn that brings the
 * trunk closest to the one of the standing pose, as a quaternion. */
static void lie(const Trunk* t, double (*p)[3], int n, double up) {
    double mean[3] = { 0 }, s[3][3] = { { 0 } }, size = 0;
    for (int i = 0; i < t->n; ++i) for (int k = 0; k < 3; ++k) mean[k] += p[t->trunk[i]][k] / t->n;
    for (int i = 0; i < t->n; ++i) for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b) s[a][b] += (p[t->trunk[i]][a] - mean[a]) * t->ref[i][b];
    for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b) size += s[a][b] * s[a][b];
    size = 2 * sqrt(size) + 1e-9;
    const double m[4][4] = {
        { s[0][0] + s[1][1] + s[2][2], s[1][2] - s[2][1], s[2][0] - s[0][2], s[0][1] - s[1][0] },
        { s[1][2] - s[2][1], s[0][0] - s[1][1] - s[2][2], s[0][1] + s[1][0], s[2][0] + s[0][2] },
        { s[2][0] - s[0][2], s[0][1] + s[1][0], s[1][1] - s[0][0] - s[2][2], s[1][2] + s[2][1] },
        { s[0][1] - s[1][0], s[2][0] + s[0][2], s[1][2] + s[2][1], s[2][2] - s[0][0] - s[1][1] },
    };
    double q[4] = { 1, .1, .2, .3 };
    for (int r = 0; r < 5000; ++r) {
        double to[4], l = 0;
        for (int a = 0; a < 4; ++a) { to[a] = size * q[a]; for (int b = 0; b < 4; ++b) to[a] += m[a][b] * q[b]; l += to[a] * to[a]; }
        for (int a = 0; a < 4; ++a) q[a] = to[a] / sqrt(l);
    }
    const double w = q[0], x = q[1], y = q[2], z = q[3];
    const double o[3][3] = {
        { 1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y) },
        { 2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x) },
        { 2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y) },
    };
    for (int i = 0; i < n; ++i) {
        const double d[3] = { p[i][0] - mean[0], p[i][1] - mean[1], p[i][2] - mean[2] };
        for (int k = 0; k < 3; ++k) p[i][k] = o[k][0] * d[0] + o[k][1] * d[1] + o[k][2] * d[2] + (k == 2 ? MIDDLE : 0);
        pitch(p[i], up - 78);
    }
}

/* A loop through these poses in n frames, without corners. */
static Points cycle(Points p, int k, int n, int verts) {
    Points out = need((size_t)n * (size_t)verts * sizeof *out);
    for (int i = 0; i < n; ++i) {
        const double t = (double)i * k / n, u = t - (int)t;
        const int j = (int)t;
        for (int v = 0; v < verts; ++v)
            for (int a = 0; a < 3; ++a) {
                const double p0 = p[(j + k - 1) % k * verts + v][a], p1 = p[j * verts + v][a], p2 = p[(j + 1) % k * verts + v][a], p3 = p[(j + 2) % k * verts + v][a];
                out[i * verts + v][a] = .5 * (2 * p1 + (p2 - p0) * u + (2 * p0 - 5 * p1 + 4 * p2 - p3) * u * u + (3 * p1 - p0 - 3 * p2 + p3) * u * u * u);
            }
    }
    return out;
}

/* ---- the bazooka ---- */

/* The trousers and the shoes of a body, as a model of their own: what is joined below the belt,
 * without the hands, which hang at the sides. `from` says which vertex of the body each one is. */
static void cut_legs(const Model* m, Points stand, Model* legs, int* from) {
    const double belt = 74, side = 30;
    const int n = (int)m->verts;
    int* group = need((size_t)n * sizeof *group);
    int* to = need((size_t)n * sizeof *to);
    #define BELOW(f) (stand[(f)->v[0]][2] < belt && stand[(f)->v[1]][2] < belt && stand[(f)->v[2]][2] < belt)
    for (int i = 0; i < n; ++i) group[i] = i;
    for (int again = 1; again;) {
        again = 0;
        for (int i = 0; i < m->n_faces; ++i) {
            const Face* f = &m->faces[i];
            if (!BELOW(f)) continue;
            int low = group[f->v[0]];
            for (int k = 1; k < 3; ++k) if (group[f->v[k]] < low) low = group[f->v[k]];
            for (int k = 0; k < 3; ++k) if (group[f->v[k]] != low) { group[f->v[k]] = low; again = 1; }
        }
    }
    for (int i = 0; i < n; ++i) if (fabs(stand[i][1]) < side && stand[i][2] < belt) to[group[i]] = 1;
    *legs = *m;
    legs->verts = 0;
    legs->n_faces = 0;
    legs->faces = need((size_t)m->n_faces * sizeof *legs->faces);
    for (int i = 0; i < m->n_faces; ++i) if (BELOW(&m->faces[i]) && to[group[m->faces[i].v[0]]]) legs->faces[legs->n_faces++] = m->faces[i];
    for (int i = 0; i < n; ++i) to[i] = -1;
    for (int i = 0; i < legs->n_faces; ++i)
        for (int k = 0; k < 3; ++k) {
            int* v = &legs->faces[i].v[k];
            if (to[*v] < 0) { from[legs->verts] = *v; to[*v] = (int)legs->verts++; }
            *v = to[*v];
        }
    #undef BELOW
    free(group);
    free(to);
}

/* The middle of the upper edge of those legs. */
static void hips(const double (*body)[3], const double (*stand)[3], const int* from, uint32_t n, double out[3]) {
    int found = 0;
    out[0] = out[1] = out[2] = 0;
    for (uint32_t i = 0; i < n; ++i) if (stand[from[i]][2] > 60) { for (int k = 0; k < 3; ++k) out[k] += body[from[i]][k]; ++found; }
    for (int k = 0; k < 3; ++k) out[k] /= found ? found : 1;
}

/* ---- the sounds ---- */

#define AKU_HIT "WD20A"
static const struct { const char *ours, *name; int from; } kSounds[] = {      /* from: 0 and 1 are Crash 2's levels, 2 and 4 Crash 3's */
    { "aku_hit", AKU_HIT, 0 },
    { "spin", "spn0A", 0 }, { "spin_no", "!sp0A", 0 }, { "step", "fs40A", 0 }, { "jump", "jmp0A", 0 },
    { "slide", "Sld0A", 0 }, { "bump", "bnk0A", 0 }, { "land", "ld20A", 0 }, { "bounce", "bnc0A", 0 },
    { "cry", "arg0A", 0 }, { "fall", "fal0A", 0 }, { "jet", "JstTA", 1 }, { "jet_start", "JPfTA", 1 },
    { "stroke1", "CS1eA", 2 }, { "stroke2", "CS2eA", 2 }, { "stroke3", "CS3eA", 2 }, { "dive_spin", "CS4eA", 2 },
    { "bazooka", "Cg10A", 4 },
};

static void put(uint8_t* at, uint32_t v, int n) { while (n--) { *at++ = (uint8_t)v; v >>= 8; } }

/* The console's ADPCM, at 11025 Hz, as a WAV. */
static int write_sound(Bytes d, const char* path) {
    static const int k[5][2] = { { 0, 0 }, { 60, 0 }, { 115, -52 }, { 98, -55 }, { 122, -60 } };
    uint8_t* w = need(44 + (size_t)d.n / 16 * 56);
    uint32_t n = 0;
    int a = 0, b = 0;
    for (uint32_t i = 0; i + 16 <= d.n; i += 16) {
        const int shift = d.p[i] & 15, f = d.p[i] >> 4 > 4 ? 4 : d.p[i] >> 4;
        for (uint32_t j = 0; j < 28; ++j) {
            const int nibble = d.p[i + 2 + j / 2] >> (j & 1 ? 4 : 0) & 15;
            int v = ((((nibble ^ 8) - 8) * 4096) >> shift) + ((a * k[f][0] + b * k[f][1] + 32) >> 6);
            v = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
            b = a;
            a = v;
            put(w + 44 + 2 * n++, (uint32_t)v, 2);
        }
        if (d.p[i + 1] & 1) break;
    }
    memcpy(w, "RIFF", 4); put(w + 4, 36 + 2 * n, 4);
    memcpy(w + 8, "WAVEfmt ", 8); put(w + 16, 16, 4); put(w + 20, 1, 2); put(w + 22, 1, 2);
    put(w + 24, 11025, 4); put(w + 28, 22050, 4); put(w + 32, 2, 2); put(w + 34, 16, 2);
    memcpy(w + 36, "data", 4); put(w + 40, 2 * n, 4);
    FILE* f = fopen(path, "wb");
    int ok = f && fwrite(w, 1, 44 + 2 * n, f) == 44 + 2 * n;
    if (f && fclose(f)) ok = 0;
    free(w);
    return ok;
}

/* ---- all together ---- */

typedef struct { uint8_t* p; uint32_t n; } Block;

static uint32_t append(Block* b, const void* from, size_t n) {
    const uint32_t at = b->n;
    b->n = (uint32_t)((at + n + 7) & ~(size_t)7);
    b->p = realloc(b->p, b->n);
    if (!b->p) abort();
    memset(b->p + at, 0, b->n - at);
    memcpy(b->p + at, from, n);
    return at;
}

typedef struct { int16_t* p; uint32_t n; } Shorts;

static uint32_t keep(Shorts* s, Points p, size_t verts) {
    const uint32_t at = s->n;
    s->p = realloc(s->p, (at + verts * 3 + 1) * sizeof *s->p);
    if (!s->p) abort();
    for (size_t i = 0; i < verts * 3; ++i) s->p[at + i] = (int16_t)lrint(((double*)p)[i] * 32);
    s->n += (uint32_t)verts * 3;
    return at;
}

/* These do not join their end to their start. */
static int once(int c) {
    static const uint8_t k[] = { C_CJH1V, C_CJR1V, C_CJR2V, C_CJU1V, C_CJF1V, C_CJL1V, C_CrS1V, C_CrD1V, C_CfS1V, C_CfS2V, C_CfS6V, C_Ce20V, C_CCw1V, C_CI40V };
    for (size_t i = 0; i < sizeof k; ++i) if (k[i] == c) return 1;
    return 0;
}

#define NAME(name) #name,
static const char* const kNames[] = { CRASH_CLIPS(NAME) };
enum { BODY_CLIPS = sizeof kNames / sizeof *kNames };

static crash_data_t* extract(const Found* found, const char* data_dir) {
    Disc d2 = { 0 }, d3 = { 0 };
    Level l[6] = { { 0 } };                   /* Crash 2's first level and one with the jetpack; Crash 3's sea, first level and one with the bazooka; Crash 2's ice */
    Model body = { 0 }, late = { 0 }, blur = { 0 }, suit[4] = { { 0 } }, old = { 0 }, gun = { 0 }, gun_legs = { 0 }, run_legs = { 0 }, sub = { 0 };
    int from[MAX_POINTS];
    Mesh mesh = { 0 };
    crash_data_t h = { .version = VERSION };
    Shorts pos = { 0 }, blurs = { 0 }, swim = { 0 }, suits = { 0 };
    uint16_t mirror[MAX_POINTS] = { 0 };
    Points p = NULL;
    Trunk* trunk = need(sizeof *trunk);
    crash_data_t* out = NULL;
    int n = 0;

    if (!open_disc(found->crash, &d2) || !load_level(&d2, "S000000A.NSF", &l[0]) || !load_level(&d2, "S0000012.NSF", &l[1]) ||
        !load_level(&d2, "S000001B.NSF", &l[5])) goto end;
    if (found->warped[0] && open_disc(found->warped, &d3))
        h.warped = load_level(&d3, "S000000E.NSF", &l[2]) && load_level(&d3, "S0000002.NSF", &l[3]) &&
                   open_model(&l[2], "CS1eG", 1, &suit[2]) && open_model(&l[2], "CS2eG", 1, &suit[3]) && open_model(&l[2], "CS3eG", 1, &sub) && open_model(&l[3], "Cr10G", 1, &old) &&
                   load_level(&d3, "S000000B.NSF", &l[4]) && open_model(&l[4], "Cgt0G", 1, &gun) && open_model(&l[4], "Cgb0G", 1, &gun_legs);
    if (!open_model(&l[0], "Cr10G", 0, &body) || !open_model(&l[0], "WiBlG", 0, &blur) || !open_model(&l[5], "Cr10G", 0, &late) || late.verts != body.verts ||
        !open_model(&l[1], "CR10G", 0, &suit[0]) || !open_model(&l[1], "WiBiG", 0, &suit[1])) goto end;
    const int verts = (int)body.verts;
    if (h.warped && old.verts != body.verts) h.warped = 0;
    const int n_models = h.warped ? 4 : 2;
    uint32_t base[4];
    int ok = add_model(&mesh, &body) && add_model(&mesh, &blur);
    for (int i = 0; i < n_models && ok; ++i) { base[i] = mesh.n_verts; ok = add_model(&mesh, &suit[i]); }
    uint32_t gun_base = 0, sub_base = 0;
    Points stand = NULL;
    if (h.warped && ok) {
        if (!(stand = clip(&old, "Cr10V", 0, 0, &n))) goto end;
        cut_legs(&old, stand, &run_legs, from);
        gun_base = mesh.n_verts;
        ok = run_legs.n_faces > 0 && add_model(&mesh, &gun_legs) && add_model(&mesh, &gun) && add_model(&mesh, &run_legs);
        sub_base = mesh.n_verts;
        ok = ok && add_model(&mesh, &sub);
    }
    if (!ok) { free(stand); goto end; }

    for (int c = 0; c < BODY_CLIPS; ++c) {
        if (!(p = clip(c < C_CI10V ? &body : &late, kNames[c], 1, !once(c), &n))) goto end;
        h.clip[c].first = h.body_frames;
        h.clip[c].n = (uint32_t)n;
        h.body_frames += (uint32_t)n;
        keep(&pos, p, (size_t)n * body.verts);
        free(p);
    }
    if (!(p = clip(&blur, "WiBlV", 1, 1, &n))) goto end;
    h.clip[C_SPIN].first = h.body_frames;
    h.clip[C_SPIN].n = h.blur_frames = (uint32_t)n;
    keep(&blurs, p, (size_t)n * blur.verts);
    free(p);

    if (!(p = clip(&body, "Cr20V", 0, 0, &n)) || n < 15) goto end;
    find_mirror(p + 14 * verts, verts, mirror);
    free(p);
    if (!(p = clip(&body, "Cr10V", 0, 0, &n))) goto end;
    find_trunk(p, verts, trunk);
    free(p);
    if (trunk->n < 3) goto end;

    /* He never swims in Crash 2. Like a torpedo: one stretched pose, lying, that turns round. */
    if (h.warped) {
        if (!(p = clip(&old, "Cw62V", 0, 0, &n)) || n < 12) goto end;
        memmove(p, p + 11 * verts, (size_t)verts * sizeof *p);
    } else if (!(p = clip(&body, "CCw1V", 0, 0, &n))) goto end;
    lie(trunk, p, verts, 14);
    h.swim_frames = 12;
    for (int f = 0; f < 12; ++f) {
        Points q = need((size_t)verts * sizeof *q);
        memcpy(q, p, (size_t)verts * sizeof *q);
        for (int v = 0; v < verts; ++v) roll(q[v], 360. * f / 12);
        keep(&swim, q, (size_t)verts);
        free(q);
    }
    free(p);

    /* The other outfits. On the surface the game keeps the feet, and not the body, at the level of the water. */
    #define SUIT(c, start, count, n_, at_, up_, fps_, cut_) \
        (h.suit[h.n_suits].clip = (c), h.suit[h.n_suits].first = (start), h.suit[h.n_suits].n = (count), h.suit[h.n_suits].frames = (uint32_t)(n_), \
         h.suit[h.n_suits].at = (at_), h.suit[h.n_suits].up = (up_), h.suit[h.n_suits].fps = (fps_), h.suit[h.n_suits].cut = (cut_), h.suit_frames += (uint32_t)(n_), ++h.n_suits)
    static const struct { int clip, model; const char* name; int up, fps, cut; } kRows[] = {
        { C_JET, 0, "CR30V", 0, 15, 0 }, { C_JET_SPIN, 1, "WiBiV", 0, 30, 1 },
        { C_DIVER, 2, "CS1eV", 60, 15, 0 }, { C_DIVER_SWIM, 2, "CS2eV", 60, 20, 0 }, { C_DIVER_FAST, 2, "CS2eV", 60, 36, 0 }, { C_DIVER_SPIN, 3, "CS4eV", 60, 30, 1 },
        { C_FLOAT, 2, "CS1eV", -20, 15, 0 }, { C_FLOAT_SWIM, 2, "CS2eV", -20, 20, 0 }, { C_FLOAT_SPIN, 3, "CS4eV", -20, 30, 1 },
    };
    for (int i = 0; i < (h.warped ? (int)(sizeof kRows / sizeof *kRows) : 2); ++i) {
        const Model* m = &suit[kRows[i].model];
        uint32_t at = 0, had = 0;
        for (int k = 0; k < i; ++k) if (kRows[k].model == kRows[i].model && !strcmp(kRows[k].name, kRows[i].name)) { at = h.suit[k].at; had = h.suit[k].frames; break; }
        if (!had) {
            if (!(p = clip(m, kRows[i].name, 1, 1, &n))) goto end;
            at = keep(&suits, p, (size_t)n * m->verts);
            had = (uint32_t)n;
            free(p);
        }
        SUIT((uint32_t)kRows[i].clip, base[kRows[i].model], m->verts, had, at, kRows[i].up, (uint32_t)kRows[i].fps, (uint32_t)kRows[i].cut);
    }
    if (h.warped) {
        /* Under water he shoots from the little submarine of Crash 3, which jumps back a bit. */
        static const int kick[] = { -12, -36, -28, -19, -11, -5 };
        enum { AIM = 18 };
        if (!(p = clip(&sub, "CS5eV", 1, 0, &n))) goto end;
        if (n < AIM) goto end;
        for (int f = 0; f < (int)(sizeof kick / sizeof *kick); ++f)
            for (uint32_t v = 0; v < sub.verts; ++v) p[(size_t)f * sub.verts + v][0] += kick[f];
        SUIT(C_SUBMARINE, sub_base, sub.verts, AIM, keep(&suits, p, (size_t)AIM * sub.verts), 60, 15, 1);
        free(p);
        p = NULL;
        /* The bazooka. Crash 3 has the body and the legs apart, and he only shoots standing. For a
         * shot on the run or in the air, the same body goes on the legs of those clips. */
        enum { SHOT = 5, HOLD = 8, DRAW = 7, AWAY = DRAW - 2,   /* put away as he drew it, less the hop */
               STAND = SHOT + HOLD + AWAY, MOVING = 11 };
        int n_shot = 0, n_draw = 0, n_legs = 0, n_down = 0, n_run = 0, n_up = 0, n_j = 0;
        Points shot = clip(&gun, "Cgt0V", 1, 0, &n_shot), draw = clip(&gun, "CgT0V", 0, 0, &n_draw);
        Points legs = clip(&gun_legs, "Cgb0V", 0, 0, &n_legs), down = clip(&gun_legs, "CgB0V", 0, 0, &n_down);
        Points at_legs = joints(&gun_legs, "Cgb0V", &n_j), at_down = joints(&gun_legs, "CgB0V", &n_j);
        Points run = clip(&old, "CrR0V", 1, 1, &n_run), up = clip(&old, "CJU1V", 0, 0, &n_up);
        const int good = shot && draw && legs && down && at_legs && at_down && run && up && n_shot >= SHOT && n_draw >= DRAW && n_run >= MOVING;
        const uint32_t G = gun.verts, L = gun_legs.verts, R = run_legs.verts;
        Points q = need((size_t)STAND * (G + L + R) * sizeof *q);
        if (good) {
            for (int f = 0; f < STAND; ++f) {
                const int away = f - SHOT - HOLD, k = away < 0 ? 0 : DRAW - 1 - away, b = k < n_down ? k : n_down - 1;
                const double (*top)[3] = away < 0 ? shot + (size_t)(f < SHOT ? f : 0) * G : draw + (size_t)k * G;
                const double (*low)[3] = away < 0 ? legs : down + (size_t)b * L;
                const double* belt = away < 0 ? at_legs[0] : at_down[b];
                Points o = q + (size_t)f * (L + G);
                memcpy(o, low, L * sizeof *o);
                for (uint32_t v = 0; v < G; ++v) for (int a = 0; a < 3; ++a) o[L + v][a] = top[v][a] + belt[a];
            }
            SUIT(C_BAZOOKA, gun_base, L + G, STAND, keep(&suits, q, (size_t)STAND * (L + G)), 0, 15, 1);
            double rest[3], now[3];
            hips(stand, stand, from, R, rest);
            for (int air = 0; air < 2; ++air) {
                for (int f = 0; f < MOVING; ++f) {
                    const double (*pose)[3] = air ? up + (size_t)(n_up - 1) * old.verts : run + (size_t)f * old.verts;
                    const double (*top)[3] = shot + (size_t)(f < SHOT ? f : 0) * G;
                    Points o = q + (size_t)f * (G + R);
                    hips(pose, stand, from, R, now);
                    for (uint32_t v = 0; v < G; ++v) for (int a = 0; a < 3; ++a) o[v][a] = top[v][a] + at_legs[0][a] + now[a] - rest[a];
                    for (uint32_t v = 0; v < R; ++v) memcpy(o[G + v], pose[from[v]], sizeof *o);
                }
                SUIT(air ? C_BAZOOKA_AIR : C_BAZOOKA_RUN, gun_base + L, G + R, MOVING, keep(&suits, q, (size_t)MOVING * (G + R)), 0, 15, 1);
            }
        }
        free(shot); free(draw); free(legs); free(down); free(at_legs); free(at_down); free(run); free(up); free(q); free(stand);
        p = NULL;
        if (!good) goto end;
    }
    if (!h.warped) {
        /* Without the diving suit: his crawl, lying in the water, and the wave of his arms to keep afloat. */
        if (!(p = clip(&body, "CCw1V", 0, 0, &n)) || n != 10) goto end;
        Points all = need((size_t)n * (size_t)verts * sizeof *all), q;
        for (int i = 0; i < n; ++i) {
            const int f = i * 2 % n, other = i >= n / 2;
            memcpy(all + i * verts, p + f * verts, (size_t)verts * sizeof *all);
            lie(trunk, all + i * verts, verts, 16);
            if (!other) continue;
            q = need((size_t)verts * sizeof *q);
            memcpy(q, all + i * verts, (size_t)verts * sizeof *q);
            for (int v = 0; v < verts; ++v) { memcpy(all[i * verts + v], q[mirror[v]], sizeof *q); all[i * verts + v][1] *= -1; }
            free(q);
        }
        free(p);
        q = cycle(all, n, 20, verts);
        free(all);
        const uint32_t stroke = keep(&suits, q, 20 * (size_t)verts);
        free(q);
        if (!(p = clip(&body, "CWD0V", 0, 0, &n)) || n < 10) goto end;
        static const uint8_t wave[8] = { 5, 6, 7, 8, 9, 8, 7, 6 };
        all = need(8 * (size_t)verts * sizeof *all);
        for (int i = 0; i < 8; ++i) {
            memcpy(all + i * verts, p + wave[i] * verts, (size_t)verts * sizeof *all);
            lie(trunk, all + i * verts, verts, 70);
        }
        free(p);
        q = cycle(all, 8, 24, verts);
        free(all);
        const uint32_t tread = keep(&suits, q, 24 * (size_t)verts);
        free(q);
        SUIT(C_DIVER, 0, body.verts, 24, tread, 0, 15, 0);
        SUIT(C_DIVER_SWIM, 0, body.verts, 20, stroke, 0, 20, 0);
        SUIT(C_DIVER_FAST, 0, body.verts, 20, stroke, 0, 36, 0);
        SUIT(C_FLOAT, 0, body.verts, 24, tread, -92, 15, 0);
        SUIT(C_FLOAT_SWIM, 0, body.verts, 20, stroke, -82, 20, 0);
    }
    p = NULL;

    char path[1200];
    snprintf(path, sizeof path, "%s/sfx", data_dir);
    mkdir(path);
    for (size_t i = 0; i < sizeof kSounds / sizeof *kSounds; ++i) {
        if (kSounds[i].from >= 2 && !h.warped) continue;
        const Entry* e = entry(&l[kSounds[i].from], kSounds[i].name, 12);
        snprintf(path, sizeof path, "%s/sfx/%s.wav", data_dir, kSounds[i].ours);
        if (!e || !write_sound(item(e, 0), path)) say("no sound %s", kSounds[i].ours);
    }

    h.body = body.verts;
    h.blur = blur.verts;
    h.n_verts = mesh.n_verts;
    h.n_faces = mesh.n_faces;
    h.n_textures = mesh.n_atlas;
    Block b = { 0 };
    append(&b, &h, sizeof h);
    h.faces = append(&b, mesh.faces, mesh.n_faces * sizeof *mesh.faces);
    h.mirror = append(&b, mirror, body.verts * sizeof *mirror);
    h.body_pos = append(&b, pos.p, pos.n * sizeof *pos.p);
    h.blur_pos = append(&b, blurs.p, blurs.n * sizeof *blurs.p);
    h.swim_pos = append(&b, swim.p, swim.n * sizeof *swim.p);
    h.suit_pos = append(&b, suits.p, suits.n * sizeof *suits.p);
    for (uint32_t i = 0; i < mesh.n_atlas; ++i) {
        h.atlas_h[i] = (uint32_t)mesh.atlas[i].h;
        h.atlas[i] = append(&b, mesh.atlas[i].rgba, 256u * 4 * (size_t)mesh.atlas[i].h);
    }
    h.size = b.n;
    memcpy(b.p, &h, sizeof h);
    out = (crash_data_t*)b.p;
end:
    free(mesh.faces);
    for (int i = 0; i < MAX_ATLAS; ++i) { free(mesh.atlas[i].r); free(mesh.atlas[i].rgba); }
    for (int i = 0; i < 4; ++i) free(suit[i].faces);
    for (int i = 0; i < 6; ++i) free_level(&l[i]);
    free(late.faces);
    free(gun.faces); free(gun_legs.faces); free(run_legs.faces); free(sub.faces);
    free(body.faces); free(blur.faces); free(old.faces);
    free(pos.p); free(blurs.p); free(swim.p); free(suits.p); free(trunk);
    if (d2.f) fclose(d2.f);
    if (d3.f) fclose(d3.f);
    return out;
}

static crash_data_t* saved(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    crash_data_t h, *all = NULL;
    if (fread(&h, 1, sizeof h, f) == sizeof h && !strncmp(h.version, VERSION, sizeof h.version) && h.size > sizeof h && h.size < 64u << 20) {
        all = need(h.size);
        rewind(f);
        if (fread(all, 1, h.size, f) != h.size) { free(all); all = NULL; }
    }
    fclose(f);
    return all;
}

int crash_load(const char* data_dir, const char* const* folders, const crash_data_t** out, void (*tell)(const char*)) {
    char path[1200], half[1210];
    s_say = tell;
    snprintf(path, sizeof path, "%s/crash.bin", data_dir);
    snprintf(half, sizeof half, "%s.new", path);
    crash_data_t* had = saved(path);
    *out = had;
    char hit[1200];
    struct stat st;
    snprintf(hit, sizeof hit, "%s/sfx/aku_hit.wav", data_dir);
    const int missing_hit = had && stat(hit, &st) != 0;
    if (had && had->warped && !missing_hit) return CRASH_READY;
    Found found = { 0 };
    for (; *folders; ++folders) if (**folders) look_in(*folders, 1, &found);
    if (had && (had->warped || !found.crash[0] || !found.warped[0])) {
        /* Upgrade old sound folders without rebuilding the model or requiring Warped. */
        Disc disc = { 0 };
        if (missing_hit && found.crash[0] && open_disc(found.crash, &disc)) {
            Level level = { 0 };
            if (load_level(&disc, "S000000A.NSF", &level)) {
                const Entry* e = entry(&level, AKU_HIT, 12);
                if (e && !write_sound(item(e, 0), hit)) remove(hit);
            }
            free_level(&level);
            fclose(disc.f);
        }
        return CRASH_READY;
    }
    if (!found.crash[0]) return found.other_region ? CRASH_OTHER_REGION : CRASH_NO_DISC;
    say("reading Crash from %s%s%s, only this once", found.crash, found.warped[0] ? " and " : "", found.warped);
    crash_data_t* now = extract(&found, data_dir);
    if (!now) { say("the disc could not be read"); return had ? CRASH_READY : CRASH_BAD_DISC; }
    free(had);
    *out = now;
    FILE* f = fopen(half, "wb");               /* whole or not at all */
    int ok = f && fwrite(now, 1, now->size, f) == now->size;
    if (f && fclose(f)) ok = 0;
    if (ok) { remove(path); ok = !rename(half, path); }
    if (!ok) say("could not write %s: it will be read again next time", path);
    return CRASH_READY;
}
