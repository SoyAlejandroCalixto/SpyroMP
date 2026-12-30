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
 *   cross in the air    second jump, as in Crash 3; he never glides. With the superflight, he flies
 *   cross from a crouch or a slide   high jump; out of a slide it keeps the speed
 *   circle in a slide   the spin leans forward
 *   circle, again and again in the air   the tornado of Crash 3: he falls slowly, for want of a glide
 *   triangle in the air belly flop, once the headbash has been learnt
 *
 * On ice he skates: he only spins and jumps, and the game slides him. The
 * supercharge is the run of the boost pads.
 *
 * With the superflame, circle shoots the bazooka of Crash 3, and in water its submarine.
 *
 * Speeds and times are Crash 2's: 1 unit of his script is 1/256 of a quarter of a
 * model unit a second, and a model unit is SCALE of the game's. His script counts
 * ticks of 1/30 s. Jumps last what his last, but reach as high as Spyro's, since
 * the levels are made for those: TALL is how much more that is. */
#include <openpete_character.h>
#include <openpete_mod_api.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "crash_disc.h"

#define SCALE         4.0f
#define RUN_SPEED     4253.0f   /* Spyro's, half as fast again as Crash's */
#define SLIDE_SPEED   (RUN_SPEED * 12 / 7)  /* 1200000 against 700000, from the first tick to the last */
#define RUN_UP        0.27f     /* seconds from a standstill to that */
#define SLIDE_LEAST   0.62f     /* of the charge's step: at half, the game takes it for a wall */
#define SLIDE_REST    0.20f     /* after hitting a wall; otherwise there is none */
#define LOW           5.0f      /* frames of getting up from a crouch, one each 1/30 s. */
#define LOW_WALK      2.0f      /* From this one he walks, and can slide again */
#define SLIDE_CARRY   SLIDE_SPEED   /* a jump out of it goes on at this speed */
#define AIR_BRAKE     9000.0f
#define SPIN_TILT     0.6f      /* radians, for the spin out of a slide */
#define SLIDE_TIME    0.30f     /* 9 ticks */
#define SPIN_TIME     0.40f     /* 12 ticks, */
#define SPIN_REST     0.30f     /* and 21 from one to the next */
#define TORNADO_TIME  0.40f     /* what every press adds */
#define TORNADO_FALL  1500.0f   /* a glide of Spyro's sinks at 1800 and moves at 6400 */
#define TORNADO_SPEED 5300.0f
#define TORNADO_PUSH  4000.0f   /* gained in a second */
#define FLOP_SPEED    0.25f     /* of the speed he had, */
#define FLOP_TIME     0.30f     /* this long after it starts */
#define SPIN_REACH    500.0f
#define CRAWL         0.35f
#define RUNNING       700.0f    /* from this speed a jump is a running one */
#define TALL          1.66f
#define JUMP          (4188.0f * TALL)      /* 0x105B99 */
#define HIGH_JUMP     (5681.0f * TALL)      /* 0x163090 */
#define GRAVITY       (16000.0f * TALL)     /* 4000 for each 1/1024 s */
#define HELD_UP       (4848.0f * TALL)      /* what holding cross takes from it: 0x12F000 on the way up, */
#define HELD_DOWN     (2424.0f * TALL)      /* 0x097800 on the way down, */
#define HELD_HIGH     (2868.0f * TALL)      /* and 0x0B3466 in a high jump */
#define FALL_MOST     9000.0f
#define DOUBLE_JUMP   0.85f     /* of a normal one */
#define CROUCH_GRACE  0.15f
#define LOUD          1.0f
#define ABOUT         "The marsupial, as in Crash Bandicoot 2. He spins, slides, crawls and flops on his belly, and jumps twice."
#define ABOUT_ES      "El marsupial, como en Crash Bandicoot 2. Gira, se desliza, gatea, da panzazos y salta dos veces."
#define JET_HUM       1.0f      /* seconds, a little less than the sound */

enum { ACT_IDLE = 0, ACT_SKID = 3, ACT_TURN = 4, ACT_JUMP = 5, ACT_FALL = 6, ACT_ICE = 9, ACT_CHARGE = 12, ACT_BONK = 13, ACT_CHARGE_JUMP = 21, ACT_RUN = 22, ACT_BASH = 46 };

static op_char_clip_t s_clips[CLIPS];

static int s_tornado, s_bazooka;     /* 1 with the disc of Crash 3 */
static float s_flop_speed, s_flop_least, s_glide;
static float s_spin, s_spin_rest, s_slide, s_slide_rest, s_speed, s_air, s_get_up, s_crouched, s_momentum;
static int s_locked, s_ignored;      /* s_dir holds on the ground too; square was pressed too soon after a slide */
static int s_crouch, s_double, s_high, s_flop, s_tilt, s_running, s_log;
static int s_again, s_bounced;      /* a new press keeps the spin going; he landed on something */
static const char* s_hit_sound = "bump";
static int32_t s_dir, s_stick;       /* where he goes, and where the stick was on the pad when that was chosen */
static float s_walk;                /* his speed from a standstill, while the game waits for Spyro to turn */
static float s_rise, s_low;          /* how fast he goes up; how far down he is, in frames of getting up */
static int s_airborne, s_carry;      /* the fall is ours; the speed of a slide goes on in the spin */
static int32_t s_told;               /* what the game was told of s_rise */

static const openpete_mod_api_t* s_api;
static void stop(void);

/* A script of the game is holding or carrying the player, as when Moneybags walks him to
 * the submarine. Any move of ours would take him off the path and the script never ends.
 * The bits lock the pad, walk him to a point, set his action or place, and make him jump. */
static int scripted(void) {
    const uint32_t order = op_read_u32(s_api, 0x8006A1FCu);
    return (order & 0x10000000u) && (order & 0x4DC2u);
}

static void input(const op_char_move_t* now, uint32_t* hide, uint32_t* press) {
    if (scripted()) return;
    if (!now->flame_taken) {
        *hide |= OP_CHAR_BTN_CIRCLE;
        if ((now->pressed & OP_CHAR_BTN_CIRCLE) && s_spin <= 0 && s_spin_rest <= 0 && !s_crouch && s_low <= LOW_WALK && now->action != ACT_BASH) {
            s_spin = SPIN_TIME;
            s_tilt = s_slide > 0;
        } else if ((now->pressed & OP_CHAR_BTN_CIRCLE) && !now->on_ground && (s_spin > 0 || s_spin_rest > 0) && now->action != ACT_BASH) {
            s_spin = fmaxf(s_spin, TORNADO_TIME);
            s_tornado = 1;
            s_again = 1;
        }
    }
    if (now->action == ACT_ICE || now->can_supercharge) {   /* square is the game's: nothing on ice, and the supercharge */
        s_slide = s_low = s_crouch = 0;
        return;
    }
    const int square = (now->held & OP_CHAR_BTN_SQUARE) != 0;
    *hide |= OP_CHAR_BTN_SQUARE;
    /* Only a press while he walks or stands counts. One that comes during a slide, or
     * before he is up again, is lost, as in Crash 2. */
    if ((now->pressed & OP_CHAR_BTN_SQUARE) && now->on_ground && now->stick > 0 && s_low <= LOW_WALK && s_spin <= 0 && s_slide <= 0 && s_slide_rest <= 0) {
        s_slide = SLIDE_TIME;
        s_low = 0;
    }
    if (!square) s_ignored = 0;
    else if ((now->pressed & OP_CHAR_BTN_SQUARE) && (s_slide_rest > 0 || (s_low > 0 && !s_crouch))) s_ignored = 1;   /* or mashing would keep him down */
    if (!now->on_ground && now->action != ACT_CHARGE) s_slide = 0;
    if (s_slide > 0) *press |= OP_CHAR_BTN_SQUARE;
    s_crouch = square && !s_ignored && now->on_ground && s_slide <= 0 && s_spin <= 0 && now->action != ACT_BASH && now->action != ACT_CHARGE;

    /* He does not glide: the game never sees a press in the air. It does see the
     * button held afterwards, which is what makes a jump a high one. */
    if ((now->pressed & OP_CHAR_BTN_CROSS) && !now->on_ground && !now->can_fly) {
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

/* His jump: Crash's gravity instead of Spyro's. Anything else that pushes him up
 * or stops him, such as a whirlwind or a ceiling, shows in what the game says. */
static void rise(op_char_move_t* m, int jumping) {
    const float to_game = 64.0f / 60;
    if ((m->on_ground && !jumping) || (!jumping && m->action != ACT_FALL) ) {
        s_airborne = 0;
        return;
    }
    const int32_t off = m->velocity[2] - s_told;
    if (!s_airborne || off > 600 || off < -1500) s_rise = (float)m->velocity[2] / to_game;
    s_airborne = 1;
    float pull = GRAVITY;
    if (m->held & OP_CHAR_BTN_CROSS) pull -= s_high ? HELD_HIGH : s_rise > 0 ? HELD_UP : HELD_DOWN;
    const float next = fmaxf(s_rise - pull * m->seconds, -FALL_MOST);
    m->step[2] = (int32_t)((s_rise + next) / 2 * m->seconds * 64);
    s_rise = next;
    m->velocity[2] = s_told = (int32_t)(next * to_game);
}

static void take_off(op_char_move_t* m, float speed) {
    s_rise = speed;
    s_airborne = 1;
    s_told = m->velocity[2] = (int32_t)(speed * 64 / 60);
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
    if (scripted()) {
        stop();
        return;
    }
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
        s_slide = s_momentum = s_walk = 0;
        s_slide_rest = SLIDE_REST;
        s_speed = 0;
    } else if (m->action == ACT_CHARGE && s_slide_rest > 0 && s_slide <= 0) {
        m->set_action = ACT_IDLE;       /* the game would charge into it once more */
        m->velocity[0] = m->velocity[1] = m->step[0] = m->step[1] = 0;
    }
    const int jumping = m->action == ACT_JUMP || m->action == ACT_CHARGE_JUMP;

    if (s_double == 1) {
        s_double = 2;                   /* next tick, when the game sees cross held again */
    } else if (s_double == 2) {
        s_double = 3;                   /* one until he lands */
        m->set_action = ACT_JUMP;
        take_off(m, JUMP * DOUBLE_JUMP);
        s_high = 0;
        s_air = 0;
    } else if (s_double == 3 && jumping && m->action_ticks == 0) {
        /* the second jump itself */
    } else if (jumping && m->action_ticks == 0 && m->velocity[2] > 0) {
        s_high = s_crouched > 0 || s_slide > 0 || m->action == ACT_CHARGE_JUMP;
        take_off(m, s_high ? HIGH_JUMP : JUMP);
        s_momentum = m->action == ACT_CHARGE_JUMP ? SLIDE_CARRY : 0;
        s_running = s_speed > RUNNING;
        s_slide = 0;
        s_slide_rest = 0;
        s_crouch = 0;
        s_crouched = 0;
    }
    rise(m, jumping || m->set_action == ACT_JUMP);
    s_crouched = s_crouch || s_low > 0 ? CROUCH_GRACE : s_crouched - m->seconds;
    if (!m->on_ground || jumping) s_low = 0;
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
        s_walk = s_locked && !s_crouch && s_low <= LOW_WALK ? fminf(fmaxf(s_walk, s_speed) + RUN_SPEED / RUN_UP * m->seconds, RUN_SPEED) : 0;
        go(m, s_locked ? s_dir : m->stick_heading, fmaxf(step, s_walk * per_tick), fmaxf(speed, s_walk * 64 / 60));
        s_dir = m->heading;
        if (!s_locked) s_stick = (m->stick_heading - m->camera_heading) & 0xFFF;
    } else if (m->action == ACT_CHARGE || (!m->on_ground && (jumping || m->action == ACT_FALL))) {
        if (stick) steer(m);
        s_locked = stick && s_slide_rest <= 0;     /* after a wall he turns to the stick */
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
        s_carry = s_spin > 0;
        if (s_slide <= 0.001f) {
            s_slide = 0;
            if (!s_carry) s_low = LOW + 2;      /* he ends it crouched, and this tick still slides */
        }
    }
    const int low = s_low > LOW_WALK && s_low <= LOW + 1 && s_spin <= 0;
    if (s_low > 0) s_low = s_crouch && s_low <= LOW ? fminf(s_low + m->seconds * 30, LOW) : fmaxf(s_low - m->seconds * 30, 0);
    else if (s_crouch) s_low = 1;
    if (low && !s_crouch) {             /* getting up: he stands still */
        if (m->action == ACT_CHARGE) m->set_action = ACT_IDLE;
        m->step[0] = m->step[1] = m->velocity[0] = m->velocity[1] = 0;
        s_speed = s_walk = 0;
        m->clip = C_CrD1V;
    } else if (m->action == ACT_CHARGE) {   /* it can last a tick more than the slide */
        m->clip = C_CrS1V;
        if (step > 1) {
            const float want = fmaxf((s_slide > 0 ? SLIDE_SPEED : RUN_SPEED) * per_tick, SLIDE_LEAST * step);
            for (int k = 0; k < 2; ++k) m->step[k] = (int32_t)((float)m->step[k] * want / step);
        }
    } else if (s_slide > 0) {
        m->clip = C_CrS1V;
    } else if (s_crouch) {
        for (int k = 0; k < 2; ++k) m->step[k] = (int32_t)((float)m->step[k] * CRAWL);
        m->clip = s_speed * CRAWL > 60 ? C_CCw1V : C_CrD1V;
    }

    /* A spin out of a slide does not stop him, as the crouch does. */
    if (s_spin <= 0 || !m->on_ground) s_carry = 0;
    else if (s_carry && s_slide <= 0 && stick && m->action != ACT_CHARGE && step < RUN_SPEED * per_tick) go(m, m->heading, RUN_SPEED * per_tick, speed);

    if (s_spin <= 0 || m->on_ground) s_tornado = 0;
    if (!s_tornado) s_glide = s_speed;
    else if (m->step[2] < 0) {
        if (stick) s_glide = fminf(s_glide + TORNADO_PUSH * m->seconds, TORNADO_SPEED);
        if (stick && step < s_glide * per_tick) go(m, m->heading, s_glide * per_tick, speed);
        if ((float)m->step[2] < -TORNADO_FALL * per_tick) m->step[2] = (int32_t)(-TORNADO_FALL * per_tick);
        if (s_rise < -TORNADO_FALL) take_off(m, -TORNADO_FALL);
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
            if (m->hit_landed) {
                s_bounced = 1;
                m->set_action = ACT_JUMP;
                take_off(m, JUMP);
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
    s_walk = s_low = s_spin = s_spin_rest = s_slide = s_slide_rest = s_air = s_get_up = s_crouched = s_momentum = 0;
    s_airborne = s_carry = s_crouch = s_double = s_high = s_flop = s_running = s_locked = s_ignored = s_tornado = 0;
}

/* ---- his sounds ---- */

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
    const int gun = c == C_BAZOOKA || c == C_BAZOOKA_RUN || c == C_BAZOOKA_AIR || c == C_SUBMARINE, was_gun = clip == C_BAZOOKA || clip == C_BAZOOKA_RUN || clip == C_BAZOOKA_AIR || clip == C_SUBMARINE;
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
    if (!begins && c == C_Ct10V && (crossed(frame, now->frame, 4) || crossed(frame, now->frame, 9))) sound("step", .25f);
    if (swims && (begins || crossed(frame, now->frame, 0) || crossed(frame, now->frame, 8))) {
        static const char* const strokes[] = { "stroke1", "stroke2", "stroke3" };
        if (quiet <= 0) sound(strokes[stroke++ % 3], .2f), quiet = .35f;
    }
    if (now->on_ground && !down) {
        if (c == C_CfS1V || c == C_CfS2V || clip == C_CfS1V) sound("land", 1), sound("bump", .7f);
        else if (air > .25f) sound("land", .3f);
    }
    if (begins && now->state == OP_CHAR_BONK) sound("bump", .4f);
    static op_char_state_t previous;
    if (now->state == OP_CHAR_HURT && previous != OP_CHAR_HURT) sound(s_hit_sound, .5f);
    if (now->state == OP_CHAR_DEATH && previous != OP_CHAR_DEATH) sound("cry", .5f);
    previous = now->state;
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
    const uint32_t N = d->n_verts, half = d->clip[C_CCw1V].n + d->clip[C_CI40V].n, frames = d->body_frames + d->blur_frames;
    float (*to)[3] = malloc((frames + 2 * half + d->blur_frames + d->swim_frames + d->suit_frames) * (size_t)N * sizeof *to);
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
    /* The disc has half a crawl, one hand, and half a stride on ice, one foot. The other half is the mirror image. */
    static const int halves[] = { C_CCw1V, C_CI40V };
    for (int h = 0; h < 2; ++h) {
        op_char_clip_t* clip = &s_clips[halves[h]];
        const uint32_t n = clip->n_frames;
        for (uint32_t f = 0; f < n; ++f)
            for (uint32_t v = 0; v < N; ++v) {
                const float (*one)[3] = &clip->positions[f * N];
                const float* two = one[v < d->body ? mirror[v] : v];
                float (*o)[3] = &to[f * N + v];
                memcpy(o[0], one[v], sizeof o[0]);
                memcpy(o[n * N], two, sizeof o[0]);
                o[n * N][1] = -two[1];
            }
        clip->positions = to;
        clip->n_frames = (uint16_t)(2 * n);
        to += 2 * n * N;
    }
    s_clips[C_CI10V].fps = s_clips[C_CI40V].fps = 15;
    s_clips[C_Cr10V].fps = s_clips[C_Cr20V].fps = 15;
    s_clips[C_CrR0V].fps = 15;          /* the script plays half a frame per tick; at 15 the feet do not slip */
    s_clips[C_Ct10V].fps = 22;
    /* One recoil over the push, without repeating the four poses. */
    s_clips[C_Ce30V].fps = 10;
    s_clips[C_Ce30V].loop = 0;
    s_clips[C_CrW0V].fps = 22;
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
    s_clips[C_SUBMARINE] = s_clips[C_BAZOOKA] = s_clips[C_BAZOOKA_RUN] = s_clips[C_BAZOOKA_AIR] = s_clips[C_Cr10V];
    for (uint32_t c = 0; c < d->n_suits; ++c) {
        const uint32_t first = d->suit[c].first, n = d->suit[c].n;
        s_clips[d->suit[c].clip] = (op_char_clip_t){ .positions = to, .n_frames = (uint16_t)d->suit[c].frames, .loop = 1, .fps = (float)d->suit[c].fps, .cut = (uint8_t)d->suit[c].cut };
        for (uint32_t f = 0; f < d->suit[c].frames; ++f)
            for (uint32_t v = 0; v < N; ++v, ++to)
                if (v >= first && v < first + n) POINT(*to, d->suit_pos + 2 * d->suit[c].at, f * n + v - first, d->suit[c].up); else NOWHERE(*to);
    }
    s_clips[C_BAZOOKA].loop = s_clips[C_BAZOOKA_RUN].loop = s_clips[C_BAZOOKA_AIR].loop = s_clips[C_SUBMARINE].loop = 0;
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
                   : "Missing or incompatible mods/crash2/data/crash.bin. Restore the mod's data folder and restart. To generate it, put your Crash Bandicoot 2 (USA) .bin beside the Spyro 2 disc.",
            .needs_es = state == CRASH_OTHER_REGION ? "Tu Crash Bandicoot 2 es de otra región. Necesita el americano (SCUS-94154)."
                      : state == CRASH_BAD_DISC ? "No se pudo leer tu imagen de Crash Bandicoot 2. Prueba con otra copia de tu disco."
                      : "Falta mods/crash2/data/crash.bin o es incompatible. Restaura la carpeta data del mod y reinicia. Para generarla, coloca el .bin de Crash Bandicoot 2 (USA) junto al disco de Spyro 2.",
        };
        return api->svc_export(self, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, &none, sizeof none);
    }
    char hit_path[1200];
    snprintf(hit_path, sizeof hit_path, "%s/sfx/aku_hit.wav", api->data_dir(self));
    FILE* hit = fopen(hit_path, "rb");
    if (hit) { s_hit_sound = "aku_hit"; fclose(hit); }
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
    me.clip_of[OP_CHAR_CHARGE] = C_CrR0V;
    me.clip_of[OP_CHAR_SUPERCHARGE] = C_Ct10V;
    me.clip_of[OP_CHAR_ICE] = C_CI40V;
    me.clip_of[OP_CHAR_ICE_IDLE] = C_CI10V;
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
        me.clip_of[OP_CHAR_SHOOT_SWIM] = C_SUBMARINE;
    }
    return api->svc_export(self, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, &me, sizeof me);
}
