/* core/mods/mod_pack.c - see mod_pack.h.
 *
 * The block: "OPMP1", 0, then for each file, in path order, u16 length of its
 * path, the path with '/', u32 size and the bytes. Little-endian. */
#include "mod_pack.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0755)
#endif

#include "../host/sha256.h"
#include "openpete_paths.h"

enum { PATH_MOST = 240, FILES_MOST = 4096, DEPTH_MOST = 12 };
static const char MAGIC[6] = "OPMP1";

typedef struct { char** path; int n; int failed; } list_t;

static void list_free(list_t* l) {
    for (int i = 0; i < l->n; i++) free(l->path[i]);
    free(l->path);
}

static int by_path(const void* a, const void* b) { return strcmp(*(char* const*)a, *(char* const*)b); }

/* rel is "" at the top. */
static void walk(const char* dir, const char* rel, int depth, list_t* l) {
    char at[1200];
    snprintf(at, sizeof at, "%s%s%s", dir, rel[0] ? "/" : "", rel);
    DIR* d = opendir(at);
    if (!d) { l->failed = 1; return; }
    struct dirent* e;
    while (!l->failed && (e = readdir(d)) != NULL) {
        const char* n = e->d_name;
        if (!strcmp(n, ".") || !strcmp(n, "..")) continue;
        if (!rel[0] && (!strcmp(n, "data") || !strcmp(n, ".git") || !strcmp(n, ".build"))) continue;
        char sub[PATH_MOST + 260], full[1500];
        snprintf(sub, sizeof sub, "%s%s%s", rel, rel[0] ? "/" : "", n);
        snprintf(full, sizeof full, "%s/%s", dir, sub);
        struct stat st;
        if (openpete_paths_is_link(full) || stat(full, &st) != 0) continue;
        if (strlen(sub) >= PATH_MOST || l->n >= FILES_MOST || depth >= DEPTH_MOST) { l->failed = 1; break; }
        if (S_ISDIR(st.st_mode)) { walk(dir, sub, depth + 1, l); continue; }
        if (!S_ISREG(st.st_mode)) continue;
        char** more = realloc(l->path, (size_t)(l->n + 1) * sizeof *more);
        char* copy = malloc(strlen(sub) + 1);
        if (more) l->path = more;
        if (!more || !copy) { free(copy); l->failed = 1; break; }
        strcpy(copy, sub);
        l->path[l->n++] = copy;
    }
    closedir(d);
}

typedef struct { uint8_t* d; size_t n, cap; int failed; } block_t;

static void put(block_t* b, const void* p, size_t n) {
    if (b->failed) return;
    if (b->n + n > MOD_PACK_MOST) { b->failed = 1; return; }
    if (b->n + n > b->cap) {
        const size_t cap = (b->n + n) * 2;
        uint8_t* d = realloc(b->d, cap);
        if (!d) { b->failed = 1; return; }
        b->d = d;
        b->cap = cap;
    }
    if (n) memcpy(b->d + b->n, p, n);
    b->n += n;
}

static void add_file(block_t* b, const char* dir, const char* rel) {
    char full[1500];
    snprintf(full, sizeof full, "%s/%s", dir, rel);
    FILE* f = fopen(full, "rb");
    if (!f) { b->failed = 1; return; }
    const uint16_t len = (uint16_t)strlen(rel);
    put(b, &len, 2);
    put(b, rel, len);
    const size_t at = b->n;
    uint32_t size = 0;
    put(b, &size, 4);
    static uint8_t buf[65536];
    size_t got;
    while (!b->failed && (got = fread(buf, 1, sizeof buf, f)) > 0) { put(b, buf, got); size += (uint32_t)got; }
    if (ferror(f)) b->failed = 1;
    fclose(f);
    if (!b->failed) memcpy(b->d + at, &size, 4);
}

void mod_pack_sum(const uint8_t* pack, size_t size, char out[65]) {
    openpete_sha256_ctx c;
    uint8_t digest[32];
    openpete_sha256_init(&c);
    openpete_sha256_update(&c, pack, size);
    openpete_sha256_final(&c, digest);
    openpete_sha256_hex(digest, out);
}

static int exists(const char* dir, const char* rel) {
    char full[1500];
    struct stat st;
    snprintf(full, sizeof full, "%s/%s", dir, rel);
    return stat(full, &st) == 0;
}

int mod_pack_build(const char* dir, const char* game, const char* id, uint8_t** out, size_t* size, char same[65]) {
    static const char* const kinds[] = { ".dll", ".so", ".dylib", ".hash" };
    list_t l = { 0 };
    block_t b = { 0 };
    walk(dir, "", 0, &l);
    if (l.n) qsort(l.path, (size_t)l.n, sizeof *l.path, by_path);
    put(&b, MAGIC, sizeof MAGIC);
    for (int i = 0; i < l.n; i++) add_file(&b, dir, l.path[i]);
    const int source = exists(dir, "src");
    if (source && !b.failed) mod_pack_sum(b.d, b.n, same);
    for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++) {
        char rel[PATH_MOST];
        const int n = snprintf(rel, sizeof rel, ".build/%s/%s%s", game, id, kinds[k]);
        if (n > 0 && n < (int)sizeof rel && exists(dir, rel)) add_file(&b, dir, rel);
    }
    if (!source && !b.failed) mod_pack_sum(b.d, b.n, same);
    const int bad = l.failed || b.failed;
    list_free(&l);
    if (bad || !out) free(b.d);
    else *out = b.d;
    if (size) *size = bad ? 0 : b.n;
    return bad ? -1 : 0;
}

/* Another player wrote this path. It must stay inside the folder on any system. */
static int path_ok(const char* p, size_t len) {
    if (!len || len >= PATH_MOST || memchr(p, 0, len)) return 0;
    const char* part = p;
    for (size_t i = 0; i <= len; i++) {
        if (i < len && ((unsigned char)p[i] < 0x20 || strchr("\\:<>\"|?*", p[i]))) return 0;
        if (i < len && p[i] != '/') continue;
        const size_t n = (size_t)(p + i - part);
        if (!n || part[n - 1] == '.' || part[n - 1] == ' ') return 0;   /* "", "." and ".." too */
        part = p + i + 1;
    }
    return len < 4 || !((p[0] | 32) == 'd' && (p[1] | 32) == 'a' && (p[2] | 32) == 't' && (p[3] | 32) == 'a' && (len == 4 || p[4] == '/'));
}

int mod_pack_write(const uint8_t* pack, size_t size, const char* dir) {
    if (size < sizeof MAGIC || memcmp(pack, MAGIC, sizeof MAGIC)) return -1;
    for (int writing = 0; writing < 2; writing++) {     /* all of it is checked before any of it is written */
        if (writing && make_dir(dir) != 0) return -1;
        for (size_t at = sizeof MAGIC; at < size;) {
            uint16_t len;
            uint32_t n;
            if (size - at < 2) return -1;
            memcpy(&len, pack + at, 2);
            at += 2;
            if (size - at < (size_t)len + 4 || !path_ok((const char*)pack + at, len)) return -1;
            char full[1500];
            const size_t root = (size_t)snprintf(full, sizeof full, "%s/", dir);
            if (root + len >= sizeof full) return -1;
            memcpy(full + root, pack + at, len);
            full[root + len] = 0;
            at += len;
            memcpy(&n, pack + at, 4);
            at += 4;
            if (size - at < n) return -1;
            if (writing) {
                for (char* s = full + root; *s; s++)
                    if (*s == '/') { *s = 0; (void)make_dir(full); *s = '/'; }
                FILE* f = fopen(full, "wb");
                if (!f) return -1;
                const int ok = fwrite(pack + at, 1, n, f) == n;
                if (fclose(f) != 0 || !ok) return -1;
            }
            at += n;
        }
    }
    return 0;
}
