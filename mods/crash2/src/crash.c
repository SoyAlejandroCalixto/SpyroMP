/* Crash from Crash Bandicoot 2, with his moves. This folder holds only our own code:
 * his model, clips, textures and sounds come from the player's discs (crash_disc.c).
 *
 * Every move runs on top of one of Spyro's: the slide is a charge and the belly
 * flop a headbash, so the levels answer as they always do.
 *
 *   circle              spin (hits like the flame)
 *   square, running     slide (hits like the charge), then crouch while held
 *   square, standing    crouch; with the stick, crawl
 *   cross               jump, landing on an enemy hits it and bounces
 *   cross in the air    second jump, as in Crash 3; he never glides
 *   cross from a crouch or a slide   high jump; out of a slide it keeps the speed
 *   circle in a slide   the spin leans forward
 *   circle, again and again in the air   the tornado of Crash 3: he falls slowly, for want of a glide
 *   triangle in the air belly flop, once the headbash has been learnt
 *
 * With the superflame, circle shoots the bazooka of Crash 3.
 *
 * Speeds are Crash 2's: 1 unit of his script is 1/256 of a quarter of a model
 * unit a second, and a model unit is SCALE of the game's. */
#include <openpete_character.h>
#include <openpete_mod_api.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "crash_disc.h"

#define SCALE         4.0f
#define SLIDE_SPEED   5600.0f   /* 0x15E000 / 256 at this scale */
#define SLIDE_END     2800.0f   /* 0x0AF000 */
#define SLIDE_LEAST   0.62f     /* of the charge's step: at half, the game takes it for a wall */
#define SLIDE_REST    0.45f
#define SLIDE_CARRY   5000.0f   /* a jump out of it goes on at this speed */
#define AIR_BRAKE     9000.0f
#define SPIN_TILT     0.6f      /* radians, for the spin out of a slide */
#define SLIDE_TIME    0.55f
#define SPIN_TIME     0.55f
#define SPIN_REST     0.20f
#define TORNADO_TIME  0.40f     /* what every press adds */
#define TORNADO_FALL  1500.0f   /* a glide of Spyro's sinks at 1800 and moves at 6400 */
#define TORNADO_SPEED 5300.0f
#define TORNADO_PUSH  4000.0f   /* gained in a second */
#define FLOP_SPEED    0.25f     /* of the speed he had, */
#define FLOP_TIME     0.30f     /* this long after it starts */
#define SPIN_REACH    500.0f
#define CRAWL         0.35f
#define RUNNING       700.0f    /* from this speed square slides instead of crouching */
#define HIGH_JUMP     1.25f     /* times the normal one, which is as high as Spyro's */
#define SLIDE_JUMP    1.39f     /* a jump out of a charge falls sooner: with this both reach the same height */
#define DOUBLE_JUMP   0.85f
#define CROUCH_GRACE  0.15f
#define LOUD          1.0f
#define ABOUT         "The marsupial, as in Crash Bandicoot 2. He spins, slides, crawls and flops on his belly, and jumps twice."
#define ABOUT_ES      "El marsupial, como en Crash Bandicoot 2. Gira, se desliza, gatea, da panzazos y salta dos veces."
#define JET_HUM       1.0f      /* seconds, a little less than the sound */

enum { ACT_IDLE = 0, ACT_SKID = 3, ACT_TURN = 4, ACT_JUMP = 5, ACT_FALL = 6, ACT_CHARGE = 12, ACT_BONK = 13, ACT_CHARGE_JUMP = 21, ACT_RUN = 22, ACT_BASH = 46 };

static op_char_clip_t s_clips[CLIPS];

static int s_tornado, s_bazooka;     /* 1 with the disc of Crash 3 */
static float s_flop_speed, s_flop_least, s_glide;
static float s_spin, s_spin_rest, s_slide, s_slide_rest, s_speed, s_air, s_get_up, s_crouched, s_momentum;
static int s_locked, s_ignored;      /* s_dir holds on the ground too; square was pressed too soon after a slide */
static int s_crouch, s_double, s_high, s_flop, s_tilt, s_running, s_log;
static int s_again, s_bounced, s_cried;      /* a new press keeps the spin going; he landed on something; one cry each time */
static int32_t s_dir, s_stick;       /* where he goes, and where the stick was on the pad when that was chosen */
static int32_t s_take_off = 3566;   /* Spyro's, until the first jump says it */

static void input(const op_char_move_t* now, uint32_t* hide, uint32_t* press) {
    if (!now->flame_taken) {
        *hide |= OP_CHAR_BTN_CIRCLE;
        if ((now->pressed & OP_CHAR_BTN_CIRCLE) && s_spin <= 0 && s_spin_rest <= 0 && !s_crouch && now->action != ACT_BASH) {
            s_spin = SPIN_TIME;
            s_tilt = s_slide > 0;
        } else if ((now->pressed & OP_CHAR_BTN_CIRCLE) && !now->on_ground && (s_spin > 0 || s_spin_rest > 0) && now->action != ACT_BASH) {
            s_spin = fmaxf(s_spin, TORNADO_TIME);
            s_tornado = 1;
            s_again = 1;
        }
    }
    const int square = (now->held & OP_CHAR_BTN_SQUARE) != 0;
    *hide |= OP_CHAR_BTN_SQUARE;
    if ((now->pressed & OP_CHAR_BTN_SQUARE) && now->on_ground && s_speed > RUNNING && s_slide <= 0 && s_slide_rest <= 0) {
        s_slide = SLIDE_TIME;
        s_spin = 0;
    }
    if (!square) s_ignored = 0;
    else if ((now->pressed & OP_CHAR_BTN_SQUARE) && s_slide_rest > 0) s_ignored = 1;
    if (!now->on_ground && now->action != ACT_CHARGE) s_slide = 0;
    if (s_slide > 0) *press |= OP_CHAR_BTN_SQUARE;
    s_crouch = square && !s_ignored && now->on_ground && s_slide <= 0 && s_spin <= 0 && now->action != ACT_BASH && now->action != ACT_CHARGE;

    /* He does not glide: the game never sees a press in the air. It does see the
     * button held afterwards, which is what makes a jump a high one. */
    if ((now->pressed & OP_CHAR_BTN_CROSS) && !now->on_ground) {
        *hide |= OP_CHAR_BTN_CROSS;
        if (s_double == 0 && now->action != ACT_BASH) s_double = 1;
    }
}

/* Moves along a heading, the way it does everything at once: no turning circle. */
static void go(op_char_move_t* m, int32_t heading, float step, float speed) {
    const float a = (float)heading * (6.2831853f / 4096), c = cosf(a), s = sinf(a);
    m->heading = heading;
    m->step[0] = (int32_t)(c * step);
    m->step[1] = (int32_t)(s * step);
    m->velocity[0] = (int32_t)(c * speed);
    m->velocity[1] = (int32_t)(s * speed);
}

/* The camera swings a lot around a slide and a jump, and the way the stick points
 * swings with it. He only turns if the stick itself moves. */
static void steer(const op_char_move_t* m) {
    const int32_t now = (m->stick_heading - m->camera_heading) & 0xFFF, off = (now - s_stick) & 0xFFF;
    if (off <= 170 || off >= 4096 - 170) return;
    s_stick = now;
    s_dir = m->stick_heading;
    s_locked = 0;
}

static void tick(op_char_move_t* m) {
    const float per_tick = m->seconds * 64;
    const float step = hypotf((float)m->step[0], (float)m->step[1]);
    const float speed = hypotf((float)m->velocity[0], (float)m->velocity[1]);
    const int stick = m->stick > 0;
    const float was = s_speed;
    s_speed = step / per_tick;

    /* Spyro bounces off what he charges into. Crash stops against it. */
    if (m->action == ACT_BONK) {
        m->set_action = m->on_ground ? ACT_IDLE : ACT_FALL;
        m->velocity[0] = m->velocity[1] = m->step[0] = m->step[1] = 0;
        s_slide = s_momentum = 0;
        s_slide_rest = SLIDE_REST;
        s_speed = 0;
    }
    const int jumping = m->action == ACT_JUMP || m->action == ACT_CHARGE_JUMP;

    if (s_double == 1) {
        s_double = 2;                   /* next tick, when the game sees cross held again */
    } else if (s_double == 2) {
        s_double = 3;                   /* one until he lands */
        m->set_action = ACT_JUMP;
        m->velocity[2] = (int32_t)((float)s_take_off * DOUBLE_JUMP);
        s_high = 0;
        s_air = 0;
    } else if (s_double == 3 && jumping && m->action_ticks == 0) {
        /* the second jump itself */
    } else if (jumping && m->action_ticks == 0 && m->velocity[2] > 0) {
        s_high = s_crouched > 0 || s_slide > 0 || m->action == ACT_CHARGE_JUMP;
        if (s_high) m->velocity[2] = (int32_t)((float)m->velocity[2] * (m->action == ACT_CHARGE_JUMP ? SLIDE_JUMP : HIGH_JUMP));
        else s_take_off = m->velocity[2];
        s_momentum = m->action == ACT_CHARGE_JUMP ? SLIDE_CARRY : 0;
        s_running = s_speed > RUNNING;
        s_slide = 0;
        s_slide_rest = 0;
        s_crouch = 0;
        s_crouched = 0;
    }
    s_crouched = s_crouch ? CROUCH_GRACE : s_crouched - m->seconds;
    if (m->on_ground) {
        s_air = 0;
        s_double = 0;
        s_high = s_high && jumping;
        if (!jumping) s_momentum = 0;
    } else {
        s_air += m->seconds;
    }

    /* He faces where the stick points at once, on the ground and in the air. */
    if (stick && m->set_action < 0 && (m->action == 1 || m->action == 2 || m->action == ACT_SKID || m->action == ACT_TURN || m->action == ACT_RUN)) {
        if (m->action == ACT_TURN || m->action == ACT_SKID) m->set_action = ACT_RUN;
        if (s_locked) {
            steer(m);
            const int32_t off = (m->stick_heading - s_dir) & 0xFFF;
            if (off < 512 || off > 4096 - 512) s_locked = 0;    /* the camera is behind him again */
        }
        go(m, s_locked ? s_dir : m->stick_heading, step, speed);
        s_dir = m->heading;
        if (!s_locked) s_stick = (m->stick_heading - m->camera_heading) & 0xFFF;
    } else if (m->action == ACT_CHARGE || (!m->on_ground && (jumping || m->action == ACT_FALL))) {
        if (stick) steer(m);
        s_locked = stick;
        if (stick || m->action == ACT_CHARGE || s_momentum > 0) go(m, s_dir, step, speed);
    } else {
        s_locked = 0;
        s_dir = m->heading;
        s_stick = (m->stick_heading - m->camera_heading) & 0xFFF;
    }
    /* A jump out of a slide keeps the speed of the slide. */
    if (s_momentum > 0 && !m->on_ground) {
        if (!stick) s_momentum = fmaxf(s_momentum - AIR_BRAKE * m->seconds, 0);
        if (s_momentum * per_tick > step) go(m, m->heading, s_momentum * per_tick, speed);
    }

    if (m->action == ACT_BASH) {
        s_spin = 0;
        if (!s_flop) {                  /* the game stops Spyro dead */
            s_flop_speed = was;
            s_flop_least = was * FLOP_SPEED;
        }
        s_flop = 1;
        s_flop_speed = fmaxf(s_flop_speed - s_flop_least * (1 / FLOP_SPEED - 1) * m->seconds / FLOP_TIME, s_flop_least);
        if (m->step[2] != 0) go(m, s_dir, s_flop_speed * per_tick, 0);
        m->clip = m->step[2] < 0 ? C_CfS1V : C_CfS2V;
    } else {
        if (s_flop) { s_flop = 0; s_get_up = 0.6f; }
        if (s_get_up > 0) {
            s_get_up -= m->seconds;
            if (m->on_ground && s_speed < 200) m->clip = s_get_up > 0.3f ? C_CfS1V : C_CfS6V;
            else s_get_up = 0;
        }
        if (!m->on_ground) {
            if (s_double == 3) m->clip = C_CJF1V;
            else if (s_high) m->clip = C_CJH1V;
            else if (s_running && s_air > 0) m->clip = m->step[2] > 0 ? C_CJR1V : C_CJR2V;
        } else if (!jumping) {
            s_running = 0;
        }
    }

    if (s_slide_rest > 0) s_slide_rest -= m->seconds;
    if (s_slide > 0) {
        s_slide -= m->seconds;
        if (s_slide <= 0) s_slide_rest = SLIDE_REST;
    }
    if (m->action == ACT_CHARGE) {      /* it can last a tick more than the slide */
        m->clip = C_CrS1V;
        if (step > 1) {
            const float want = fmaxf((SLIDE_END + (SLIDE_SPEED - SLIDE_END) * fmaxf(s_slide, 0) / SLIDE_TIME) * per_tick, SLIDE_LEAST * step);
            for (int k = 0; k < 2; ++k) m->step[k] = (int32_t)((float)m->step[k] * want / step);
        }
    } else if (s_slide > 0) {
        m->clip = C_CrS1V;
    } else if (s_crouch) {
        for (int k = 0; k < 2; ++k) m->step[k] = (int32_t)((float)m->step[k] * CRAWL);
        m->clip = s_speed * CRAWL > 60 ? C_CCw1V : C_CrD1V;
    }

    if (s_spin <= 0 || m->on_ground) s_tornado = 0;
    if (!s_tornado) s_glide = s_speed;
    else if (m->step[2] < 0) {
        if (stick) s_glide = fminf(s_glide + TORNADO_PUSH * m->seconds, TORNADO_SPEED);
        if (stick && step < s_glide * per_tick) go(m, m->heading, s_glide * per_tick, speed);
        if ((float)m->step[2] < -TORNADO_FALL * per_tick) m->step[2] = (int32_t)(-TORNADO_FALL * per_tick);
        if (m->velocity[2] < 0) m->velocity[2] = m->step[2];
    }

    if (s_spin > 0) {
        s_spin -= m->seconds;
        if (s_spin <= 0) s_spin_rest = SPIN_REST;
        m->clip = s_tilt ? C_SPIN_TILT : C_SPIN;
        m->hit = OP_CHAR_HIT_FLAME;
        m->hit_radius = SPIN_REACH;
        m->hit_offset[2] = 180;
    } else {
        if (s_spin_rest > 0) s_spin_rest -= m->seconds;
        /* Falling on something. What the last tick touched throws him up again. */
        if (s_air > 0.1f && m->step[2] < 0 && m->action != ACT_BASH) {
            m->hit = OP_CHAR_HIT_FLAME;
            m->hit_radius = 60;
            m->hit_offset[2] = -20;
            if (m->hit_landed && s_take_off > 0) {
                s_bounced = 1;
                m->set_action = ACT_JUMP;
                m->velocity[2] = s_take_off;
                s_air = 0;
                s_high = s_double = 0;
            }
        }
    }
    /* The bazooka goes over the jumps and the crouch, not over a blow. */
    if (m->state >= OP_CHAR_SHOOT && m->state <= OP_CHAR_SHOOT_AIR && s_bazooka && s_spin <= 0 && s_slide <= 0 && m->action != ACT_CHARGE && m->action != ACT_BASH) m->clip = -1;
    if (s_log) printf("crash act=%u t=%u gnd=%d spd=%.0f out=%.0f vz=%d stepz=%d pos=%d,%d,%d head=%d wish=%d,%d spin=%.2f slide=%.2f crouch=%d high=%d dbl=%d landed=%d set=%d clip=%d\n",
                      m->action, m->action_ticks, m->on_ground, s_speed, hypotf((float)m->step[0], (float)m->step[1]) / per_tick, m->velocity[2], m->step[2],
                      m->position[0], m->position[1], m->position[2], m->heading, m->stick_heading, m->stick, s_spin, s_slide, s_crouch, s_high, s_double, m->hit_landed, m->set_action, m->clip), fflush(stdout);
}

static void stop(void) {
    s_spin = s_spin_rest = s_slide = s_slide_rest = s_air = s_get_up = s_crouched = s_momentum = 0;
    s_crouch = s_double = s_high = s_flop = s_running = s_locked = s_ignored = s_tornado = 0;
}

/* ---- his sounds ---- */

static const openpete_mod_api_t* s_api;
static openpete_mod_t* s_me;
static float s_volume;

/* The gains are the ones Crash's script asks for, of its loudest. */
static void sound(const char* name, float gain) {
    if (s_log) printf("crash sound %s %.2f\n", name, gain), fflush(stdout);
    if (s_volume > 0) s_api->sfx_play(s_me, name, gain * s_volume * LOUD);
}

static int crossed(int was, int now, int at) { return was <= now ? was < at && now >= at : was < at || now >= at; }

static void shown(const op_char_shown_t* now) {
    static int clip = -1, frame, down = 1, stroke;
    static float air, quiet, jet = -2, slid;
    const int c = now->clip, begins = c != clip;
    const int spin = c == C_SPIN || c == C_SPIN_TILT || c == C_JET_SPIN, was_spin = clip == C_SPIN || clip == C_SPIN_TILT || clip == C_JET_SPIN;
    const int whirl = c == C_DIVER_SPIN || c == C_FLOAT_SPIN, was_whirl = clip == C_DIVER_SPIN || clip == C_FLOAT_SPIN;
    const int flying = now->state == OP_CHAR_FLIGHT || now->state == OP_CHAR_FLIGHT_FLAME;
    const int swims = c == C_DIVER_SWIM || c == C_DIVER_FAST || c == C_FLOAT_SWIM;
    const int up = c == C_CJU1V || c == C_CJH1V || c == C_CJR1V || c == C_CJF1V;
    const int was_up = clip == C_CJU1V || clip == C_CJH1V || clip == C_CJR1V || clip == C_CJR2V;
    const int gun = c == C_BAZOOKA || c == C_BAZOOKA_RUN || c == C_BAZOOKA_AIR, was_gun = clip == C_BAZOOKA || clip == C_BAZOOKA_RUN || clip == C_BAZOOKA_AIR;
    s_volume = now->volume;
    if (gun && (!was_gun || now->frame < frame)) sound("bazooka", .5f);
    quiet -= now->seconds;
    slid -= now->seconds;
    if (spin && (!was_spin || s_again)) sound("spin", .4f);
    s_again = 0;
    if (whirl && !was_whirl) sound("dive_spin", .4f);
    if (begins && c == C_CrS1V && slid <= 0) sound("slide", .35f), slid = .4f;
    if (begins && up && (c == C_CJF1V || (air < .2f && !was_up))) sound("jump", .25f);
    if (s_bounced) sound("bounce", .3f);
    s_bounced = 0;
    if (!begins && c == C_CrR0V && (crossed(frame, now->frame, 4) || crossed(frame, now->frame, 9))) sound("step", .25f);
    if (!begins && c == C_CrW0V && (crossed(frame, now->frame, 6) || crossed(frame, now->frame, 12))) sound("step", .15f);
    if (swims && (begins || crossed(frame, now->frame, 0) || crossed(frame, now->frame, 8))) {
        static const char* const strokes[] = { "stroke1", "stroke2", "stroke3" };
        if (quiet <= 0) sound(strokes[stroke++ % 3], .2f), quiet = .35f;
    }
    if (now->on_ground && !down) {
        if (c == C_CfS1V || c == C_CfS2V || clip == C_CfS1V) sound("land", 1), sound("bump", .7f);
        else if (air > .25f) sound("land", .3f);
    }
    if (begins && now->state == OP_CHAR_BONK) sound("bump", .4f);
    if ((now->state == OP_CHAR_HURT || now->state == OP_CHAR_DEATH) && !s_cried) sound("cry", .5f);
    s_cried = now->state == OP_CHAR_HURT || now->state == OP_CHAR_DEATH;
    /* The jetpack's hum lasts a second: one follows the other. */
    if (flying) {
        if (jet < -1) sound("jet_start", .3f), jet = .2f;
        else if ((jet -= now->seconds) <= 0) sound("jet", .15f), jet += JET_HUM;
    } else jet = -2;
    air = now->on_ground ? 0 : air + now->seconds;
    down = now->on_ground;
    clip = c;
    frame = now->frame;
}

static const op_char_moves_t kMoves = { sizeof kMoves, input, tick, stop };

static void say(const char* text) { s_api->log(s_me, OP_MOD_LOG_INFO, "%s", text); }

static void folder_of(const char* file, char out[1024]) {
    snprintf(out, 1024, "%s", file ? file : "");
    char* cut = strrchr(out, '/');
    char* back = strrchr(out, '\\');
    if (back && (!cut || back > cut)) cut = back;
    if (cut) *cut = 0;
}

/* Turns the numbers of the disc into clips of the whole mesh: the body, the whirl of the
 * spin and the other outfits are one. What a clip does not show has all its vertices in
 * one point, so its faces have no size. */
static int make_clips(const crash_data_t* d) {
    const uint8_t* block = (const uint8_t*)d;
    const uint16_t* mirror = (const uint16_t*)(block + d->mirror);
    const uint32_t N = d->n_verts, crawl = d->clip[C_CCw1V].n, frames = d->body_frames + d->blur_frames;
    float (*to)[3] = malloc((frames + 2 * crawl + d->blur_frames + d->swim_frames + d->suit_frames) * (size_t)N * sizeof *to);
    if (!to) return 0;
    #define POINT(o, table, i, up) do { const int16_t* p_ = (const int16_t*)(block + (table)) + 3 * (i); \
        (o)[0] = p_[0] / 32.f; (o)[1] = p_[1] / 32.f; (o)[2] = p_[2] / 32.f + (float)(up); } while (0)
    #define NOWHERE(o) ((o)[0] = (o)[1] = 0, (o)[2] = 90)
    float (*const pos)[3] = to;
    for (uint32_t f = 0; f < frames; ++f)
        for (uint32_t v = 0; v < N; ++v, ++to) {
            const int body = f < d->body_frames;
            if (body && v < d->body) POINT(*to, d->body_pos, f * d->body + v, 0);
            else if (!body && v >= d->body && v < d->body + d->blur) POINT(*to, d->blur_pos, (f - d->body_frames) * d->blur + v - d->body, 0);
            else NOWHERE(*to);
        }
    for (int c = 0; c < N_CLIPS; ++c)
        s_clips[c] = (op_char_clip_t){ .positions = &pos[d->clip[c].first * N], .n_frames = (uint16_t)d->clip[c].n, .loop = 1, .fps = 30 };
    /* The disc has half a crawl, one hand. The other half is its mirror image. */
    float (*const both)[3] = to;
    for (uint32_t f = 0; f < crawl; ++f)
        for (uint32_t v = 0; v < N; ++v) {
            const float (*one)[3] = &s_clips[C_CCw1V].positions[f * N];
            const float* two = one[v < d->body ? mirror[v] : v];
            float (*o)[3] = &both[f * N + v];
            memcpy(o[0], one[v], sizeof o[0]);
            memcpy(o[crawl * N], two, sizeof o[0]);
            o[crawl * N][1] = -two[1];
        }
    to += 2 * crawl * N;
    s_clips[C_CCw1V].positions = both;
    s_clips[C_CCw1V].n_frames = (uint16_t)(2 * crawl);
    s_clips[C_Cr10V].fps = s_clips[C_Cr20V].fps = 15;
    s_clips[C_CrR0V].fps = 15;          /* the script plays half a frame per tick; at 15 the feet do not slip */
    s_clips[C_CrW0V].fps = 22;
    s_clips[C_CJH1V].fps = s_clips[C_CJR1V].fps = s_clips[C_CJR2V].fps = 15;
    s_clips[C_SPIN].cut = 1;
    /* The spin out of a slide leans forward. */
    s_clips[C_SPIN_TILT] = s_clips[C_SPIN];
    s_clips[C_SPIN_TILT].positions = to;
    for (uint32_t k = 0; k < d->blur_frames * N; ++k, ++to) {
        const float* o = s_clips[C_SPIN].positions[k];
        const float x = o[0], z = o[2] - 90, c = cosf(SPIN_TILT), s = sinf(SPIN_TILT);
        (*to)[0] = x * c + z * s;
        (*to)[1] = o[1];
        (*to)[2] = z * c - x * s + 90;
    }
    s_clips[C_TORPEDO] = (op_char_clip_t){ .positions = to, .n_frames = (uint16_t)d->swim_frames, .loop = 1, .fps = 20 };
    for (uint32_t f = 0; f < d->swim_frames; ++f)
        for (uint32_t v = 0; v < N; ++v, ++to)
            if (v < d->body) POINT(*to, d->swim_pos, f * d->body + v, 0); else NOWHERE(*to);
    /* The jetpack of Crash 2 for the speedways and the diving suit of Crash 3 for the water. */
    s_clips[C_DIVER_SPIN] = s_clips[C_FLOAT_SPIN] = s_clips[C_SPIN];      /* without Crash 3 */
    s_clips[C_BAZOOKA] = s_clips[C_BAZOOKA_RUN] = s_clips[C_BAZOOKA_AIR] = s_clips[C_Cr10V];
    for (uint32_t c = 0; c < d->n_suits; ++c) {
        const uint32_t first = d->suit[c].first, n = d->suit[c].n;
        s_clips[d->suit[c].clip] = (op_char_clip_t){ .positions = to, .n_frames = (uint16_t)d->suit[c].frames, .loop = 1, .fps = (float)d->suit[c].fps, .cut = (uint8_t)d->suit[c].cut };
        for (uint32_t f = 0; f < d->suit[c].frames; ++f)
            for (uint32_t v = 0; v < N; ++v, ++to)
                if (v >= first && v < first + n) POINT(*to, d->suit_pos + 2 * d->suit[c].at, f * n + v - first, d->suit[c].up); else NOWHERE(*to);
    }
    s_clips[C_BAZOOKA].loop = s_clips[C_BAZOOKA_RUN].loop = s_clips[C_BAZOOKA_AIR].loop = 0;
    static const uint8_t once[] = { C_CJH1V, C_CJR1V, C_CJR2V, C_CJU1V, C_CJF1V, C_CJL1V, C_CrS1V, C_CrD1V, C_CfS1V, C_CfS2V, C_CfS6V, C_Ce20V };
    for (size_t i = 0; i < sizeof once; ++i) s_clips[once[i]].loop = 0;
    s_clips[C_CrS1V].n_frames = 4;      /* the fifth is already getting up */
    return 1;
}

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    s_log = getenv("CRASH_LOG") != NULL;
    s_api = api;
    s_me = self;
    char image[1024], sheet[1024];
    folder_of(api->disc_path(self, 1), image);
    folder_of(api->disc_path(self, 0), sheet);
    const char* const folders[] = { image, strcmp(image, sheet) ? sheet : "", NULL };
    const crash_data_t* d = NULL;
    const int state = crash_load(api->data_dir(self), folders, &d, say);
    if (state != CRASH_READY || !make_clips(d)) {
        /* He is on the Character page all the same, and says what is missing. */
        const op_character_t none = {
            .struct_size = sizeof none, .name = "Crash",
            .about = ABOUT, .about_es = ABOUT_ES,
            .needs = state == CRASH_OTHER_REGION ? "Your Crash Bandicoot 2 is from another region. He needs the American one (SCUS-94154)."
                   : state == CRASH_BAD_DISC ? "Your image of Crash Bandicoot 2 could not be read. Try another copy of your disc."
                   : "Put the image (.bin) of your Crash Bandicoot 2 disc (USA) in the folder of your Spyro 2 image and start the game again. With Crash Bandicoot: Warped (USA) too, he wears its diving suit and shoots its bazooka.",
            .needs_es = state == CRASH_OTHER_REGION ? "Tu Crash Bandicoot 2 es de otra región. Necesita el americano (SCUS-94154)."
                      : state == CRASH_BAD_DISC ? "No se pudo leer tu imagen de Crash Bandicoot 2. Prueba con otra copia de tu disco."
                      : "Pon la imagen (.bin) de tu disco de Crash Bandicoot 2 (USA) en la carpeta de tu imagen de Spyro 2 y vuelve a abrir el juego. Con Crash Bandicoot: Warped (USA) también, lleva su traje de buzo y dispara su bazooka.",
        };
        return api->svc_export(self, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, &none, sizeof none);
    }
    static op_char_texture_t textures[MAX_ATLAS];
    for (uint32_t i = 0; i < d->n_textures; ++i) textures[i] = (op_char_texture_t){ (const uint8_t*)d + d->atlas[i], 256, (uint16_t)d->atlas_h[i] };
    op_character_t me = {
        .struct_size = sizeof me, .name = "Crash", .scale = SCALE,
        .n_vertices = d->n_verts, .n_faces = d->n_faces, .n_clips = CLIPS, .n_textures = d->n_textures,
        .faces = (const op_char_face_t*)((const uint8_t*)d + d->faces), .clips = s_clips, .textures = textures, .moves = &kMoves, .flags = OP_CHAR_HIDE_FLAME | OP_CHAR_MUTE_SPYRO, .shown = shown,
        .about = ABOUT,
        .about_es = ABOUT_ES,
    };
    for (int i = 0; i < OP_CHAR_STATES; ++i) me.clip_of[i] = -1;
    me.clip_of[OP_CHAR_IDLE] = C_Cr10V;
    me.clip_of[OP_CHAR_WALK] = C_CrW0V;
    me.clip_of[OP_CHAR_RUN] = C_CrR0V;
    me.clip_of[OP_CHAR_CHARGE] = me.clip_of[OP_CHAR_SUPERCHARGE] = C_CrR0V;
    me.clip_of[OP_CHAR_JUMP] = C_CJU1V;
    me.clip_of[OP_CHAR_HURT] = C_Ce30V;
    me.clip_of[OP_CHAR_DEATH] = C_Ce10V;
    me.clip_of[OP_CHAR_CLIMB] = C_CCw1V;
    me.clip_of[OP_CHAR_SWIM] = C_FLOAT_SWIM;
    me.clip_of[OP_CHAR_DIVE] = C_DIVER_SWIM;
    me.clip_of[OP_CHAR_SWIM_IDLE] = C_FLOAT;
    me.clip_of[OP_CHAR_DIVE_IDLE] = C_DIVER;
    me.clip_of[OP_CHAR_SWIM_CHARGE] = C_DIVER_FAST;
    me.clip_of[OP_CHAR_FLY] = C_TORPEDO;
    me.clip_of[OP_CHAR_FLAME] = C_SPIN;
    me.clip_of[OP_CHAR_SWIM_FLAME] = C_FLOAT_SPIN;
    me.clip_of[OP_CHAR_DIVE_FLAME] = C_DIVER_SPIN;
    me.clip_of[OP_CHAR_FLIGHT] = C_JET;
    me.clip_of[OP_CHAR_FLIGHT_FLAME] = C_JET_SPIN;
    if (d->warped) {
        s_bazooka = 1;
        me.clip_of[OP_CHAR_SHOOT] = C_BAZOOKA;
        me.clip_of[OP_CHAR_SHOOT_RUN] = C_BAZOOKA_RUN;
        me.clip_of[OP_CHAR_SHOOT_AIR] = C_BAZOOKA_AIR;
    }
    return api->svc_export(self, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, &me, sizeof me);
}
