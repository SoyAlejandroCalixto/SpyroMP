/* What the mod needs from the player's own discs. Nothing of Crash's comes with the
 * mod: his model, clips, textures and sounds are read from the player's images. */
#ifndef CRASH_DISC_H
#define CRASH_DISC_H
#include <openpete_character.h>
#include <stdint.h>

/* The clips of his body, by their name on the disc of Crash 2. */
#define CRASH_CLIPS(X) \
    X(CC20V) X(CCw1V) X(CCw2V) X(CJF1V) X(CJH1V) X(CJL1V) X(CJR1V) X(CJR2V) X(CJU1V) X(CWD0V) \
    X(Ce10V) X(Ce20V) X(Ce30V) X(CfS1V) X(CfS2V) X(CfS3V) X(CfS4V) X(CfS5V) X(CfS6V) X(Cr10V) \
    X(Cr20V) X(CrD1V) X(CrD2V) X(CrR0V) X(CrS1V) X(CrW0V) X(CrW2V) X(CrW3V) X(Cw10V) X(Cwa0V) \
    X(CI10V) X(CI40V) X(Ct10V)      /* sliding and skating on ice, and running on a boost pad: from a later level */
#define CRASH_ENUM(name) C_##name,

enum {
    CRASH_CLIPS(CRASH_ENUM)
    C_SPIN, N_CLIPS, C_SPIN_TILT = N_CLIPS, C_TORPEDO,
    C_JET, C_JET_SPIN, C_DIVER, C_DIVER_SWIM, C_DIVER_FAST, C_DIVER_SPIN, C_FLOAT, C_FLOAT_SWIM, C_FLOAT_SPIN,
    C_BAZOOKA, C_BAZOOKA_RUN, C_BAZOOKA_AIR, C_SUBMARINE, CLIPS
};

enum { MAX_SUITS = 13, MAX_ATLAS = 12 };

/* One block, kept as it is in a file. Positions are 32 to a unit: forward, left, up. */
typedef struct {
    char     version[16];
    uint32_t size;
    uint32_t warped;                    /* it has the diving suit and the bazooka of Crash 3 */
    uint32_t body, blur, n_verts, n_faces, n_textures;
    uint32_t body_frames, blur_frames, swim_frames, suit_frames, n_suits;
    struct { uint32_t first, n; } clip[N_CLIPS];
    struct { uint32_t clip, first, n, frames, at; int32_t up; uint32_t fps, cut; } suit[MAX_SUITS];
    uint32_t atlas_h[MAX_ATLAS];
    /* Where each table starts in the block. */
    uint32_t faces, mirror, body_pos, blur_pos, swim_pos, suit_pos, atlas[MAX_ATLAS];
} crash_data_t;

enum { CRASH_READY, CRASH_NO_DISC, CRASH_OTHER_REGION, CRASH_BAD_DISC };

/* Fills *out from the file in data_dir, or from the discs in the folders and in their
 * subfolders (NULL ends the list). The sounds go to data_dir/sfx. */
int crash_load(const char* data_dir, const char* const* folders, const crash_data_t** out,
               void (*say)(const char* text));
#endif
