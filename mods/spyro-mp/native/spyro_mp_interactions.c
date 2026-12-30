#include "mod_plugins.h"
#include "spyro_mp_effects.h"
#include "spyro_mp_net.h"
#include "spyro_mp_character.h"
#include <openpete_character.h>
#include <psx_runtime.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPYRO       0x80069FF0u
#define GAME_STATE  0x800681C8u
#define LEVEL       0x80066F90u
#define HEADBASH    0x8006468Au
#define MOVE        0x800347A4u
#define SET_ACTION  0x800351D8u
#define BONK        0x0Du
#define BONK_RISE   3400   /* vertical velocity (+0x90) at the hit */

extern const openpete_mod_api_t* g_mp_api;

typedef struct { double x, y, z; } Vec;

static Vec s_impulse;
/* A hit pushes for this many ticks, fading out. The push is spread out so
 * that no single tick moves Spyro far enough to skip a thin wall. */
#define PUSH_TICKS 15
static uint32_t s_frame, s_attack_id;
static int s_cooldown, s_reaction, s_reaction_fx, s_bonk_pending, s_bonk_played, s_hit_started, s_last_action, s_bash_window;
static uint16_t s_level;
static int s_slot = -1;
static uint32_t s_contact_id[SPYRO_MP_MAX_PLAYERS];
static double s_separated[SPYRO_MP_MAX_PLAYERS];

static uint32_t player(unsigned offset) { return psx_mod_read_word(SPYRO + offset); }
static int in_water(void) {
    const uint32_t mode = player(0x58);
    return mode == 0x0b || mode == 0x0c;
}

static int can_interact(void) {
    const uint32_t group = player(0x58);
    return (group <= 6 || group == 9 || group == 15 || in_water()) && !(player(0x20c) & 0x8000);
}

double spyro_mp_speed = 1.0;
void spyro_mp_character_move(CPUState* cpu, void (*base)(CPUState*));   /* spyro_mp_character.c */

/* Free flight (/ff). The collision dispatch below moves Spyro by the tick's
 * accumulated vector (+0x7C..+0x87, 1/64 units). Replacing it with the
 * player's input discards gravity and every state's own motion while walls
 * and floors still collide. Camera yaw: g_Camera (0x80067E84) +0x48, a
 * 12-bit angle. The d-pad moves relative to it, cross rises, square sinks
 * and R1 triples the speed. */
#define CAMERA_YAW   0x80067ECCu
#define FRAME_DELTA  0x80067018u
#define FLY_UP       0x0010u
#define FLY_RIGHT    0x0020u
#define FLY_DOWN     0x0040u
#define FLY_LEFT     0x0080u
#define FLY_BOOST    0x0800u   /* R1 */
#define FLY_RISE     0x4000u   /* cross */
#define FLY_SINK     0x8000u   /* square */
#define FLY_SPEED    96.0      /* position units per frame */
int spyro_mp_free_flight;
static openpete_mod_t* s_self;

int spyro_mp_flight_active(void) {
    return spyro_mp_free_flight && (spyro_mp_room_cheats() & MP_FLIGHT) &&
           spyro_mp_net_my_slot() >= 0 && !psx_mod_read_word(GAME_STATE) && psx_mod_read_word(LEVEL);
}

uint32_t spyro_mp_flight_block(void) {
    return spyro_mp_flight_active() ?
        FLY_UP | FLY_RIGHT | FLY_DOWN | FLY_LEFT | FLY_BOOST | FLY_RISE | FLY_SINK : 0;
}

static void fly(void) {
    const uint32_t held = ~g_mp_api->pad_unfiltered(s_self) & 0xFFFFu;
    const double forward = !!(held & FLY_UP) - !!(held & FLY_DOWN);
    const double right = !!(held & FLY_RIGHT) - !!(held & FLY_LEFT);
    const double up = !!(held & FLY_RISE) - !!(held & FLY_SINK);
    const double yaw = (psx_mod_read_word(CAMERA_YAW) & 0xFFFu) * (6.283185307179586 / 4096);
    double dx = forward * cos(yaw) + right * sin(yaw);
    double dy = forward * sin(yaw) - right * cos(yaw);
    const double flat = sqrt(dx * dx + dy * dy);
    if (flat > 1) { dx /= flat; dy /= flat; }
    uint32_t frames = psx_mod_read_word(FRAME_DELTA);
    if (frames < 1 || frames > 4) frames = 1;
    const double step = FLY_SPEED * 64 * frames * (held & FLY_BOOST ? 3 : 1);
    psx_mod_write_word(SPYRO + 0x7c, (uint32_t)(int32_t)(dx * step));
    psx_mod_write_word(SPYRO + 0x80, (uint32_t)(int32_t)(dy * step));
    psx_mod_write_word(SPYRO + 0x84, (uint32_t)(int32_t)(up * step));
    if (flat > 0) {   /* face the flight direction (+0x6C becomes yaw byte +0xE) */
        const double heading = atan2(dy, dx) * (4096 / 6.283185307179586);
        psx_mod_write_word(SPYRO + 0x6c, (uint32_t)((int32_t)lround(heading) & 0xFFF));
    }
}

static void on_move(CPUState* cpu) {
    if (spyro_mp_flight_active()) {
        fly();
        g_mp_api->base(cpu);
        return;
    }
    if (spyro_mp_speed != 1.0 && (spyro_mp_room_cheats() & MP_SPEED) &&
        !psx_mod_read_word(GAME_STATE) && can_interact()) {
        for (unsigned off = 0x7c; off <= 0x80; off += 4) {
            double delta = (int32_t)player(off) * spyro_mp_speed;
            if (delta >= INT32_MIN && delta <= INT32_MAX)
                psx_mod_write_word(SPYRO + off, (uint32_t)(int32_t)delta);
        }
    }
    if (s_reaction > 0 && psx_mod_read_word(GAME_STATE) == 0 &&
        psx_mod_read_word(LEVEL) == s_level && can_interact()) {
        const double scale = s_reaction / (double)PUSH_TICKS;
        psx_mod_write_word(SPYRO + 0x7c, player(0x7c) + (uint32_t)(int32_t)(s_impulse.x * scale));
        psx_mod_write_word(SPYRO + 0x80, player(0x80) + (uint32_t)(int32_t)(s_impulse.y * scale));
        const int32_t surface = (int32_t)player(0xfc);
        if (in_water() && (!surface || (int32_t)player(8) < surface - 0x140))
            psx_mod_write_word(SPYRO + 0x84, player(0x84) + (uint32_t)(int32_t)(s_impulse.z * scale));
    }
    spyro_mp_character_move(cpu, g_mp_api->base);
}

int spyro_mp_interaction_init(openpete_mod_t* self) {
    s_self = self;
    return g_mp_api->override_addr(self, MOVE, on_move);
}

static int32_t coord(const uint8_t* b) {
    return (int32_t)((uint32_t)b[0] | (uint32_t)b[1] << 8 |
                     (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24);
}
static Vec position(const uint8_t* b) { return (Vec){coord(b), coord(b + 4), coord(b + 8)}; }
static Vec sub(Vec a, Vec b) { return (Vec){a.x-b.x, a.y-b.y, a.z-b.z}; }
static double dot(Vec a, Vec b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static Vec facing(const SpyroMpSnapshot* s) {
    const double yaw = s->block[0x0e] * (6.283185307179586 / 256);
    const double pitch = s->in_water ? (int8_t)s->block[0x0d] * (6.283185307179586 / 256) : 0;
    return (Vec){cos(yaw)*cos(pitch), sin(yaw)*cos(pitch), -sin(pitch)};
}

static int flame_active(const SpyroMpSnapshot* s) {
    for (int i = 0x20; i < 0x28; ++i)
        if (s->flame[i]) return 1;
    return 0;
}

static int attack(const SpyroMpSnapshot* s) {
    const unsigned state = player(0x50), group = player(0x58);
    const int own = spyro_mp_character_hit();
    if (own == OP_CHAR_HIT_FLAME) return MP_ATTACK_SPIN;
    if (own == OP_CHAR_HIT_CHARGE && !s->in_water) return MP_ATTACK_CHARGE;
    if (own == OP_CHAR_HIT_HEADBASH) s_bash_window = 10;
    if (s->in_water) return state == 0x2a ? MP_ATTACK_SWIM : MP_ATTACK_NONE;
    const int landed = state == 0x2e && player(0x54) == 1;
    if (landed && !s_hit_started && psx_mod_read_byte(HEADBASH))
        s_bash_window = 10;
    s_hit_started = landed;
    if (s_bash_window > 0) {
        --s_bash_window;
        return MP_ATTACK_HEADBASH;
    }
    if (state == 0x3d || (group == 9 && state == 0x15)) return MP_ATTACK_SUPERCHARGE;
    if (state == 0x0c || state == 0x15) return MP_ATTACK_CHARGE;
    return flame_active(s) ? MP_ATTACK_FLAME : MP_ATTACK_NONE;
}

static int contact(const SpyroMpPeer* peer, Vec target, Vec* force) {
    const SpyroMpSnapshot* s = &peer->cur;
    const Vec forward = facing(s);
    const Vec origin = position(s->block);
    Vec delta = sub(target, origin);
    *force = delta;
    if (s->attack == MP_ATTACK_HEADBASH)
        return fabs(delta.z) < 510 && delta.x*delta.x + delta.y*delta.y < 1150*1150;
    if (s->attack == MP_ATTACK_SPIN)
        return fabs(delta.z) < 520 && delta.x*delta.x + delta.y*delta.y < 800*800;
    if (s->attack == MP_ATTACK_FLAME) {
        target.z += 320;  /* the position in the snapshot is at the feet */
        delta = sub(target, position(s->flame));
        const double along = dot(delta, forward);
        return fabs(delta.z) < 520 && along > -80 && along < 1600 &&
               dot(delta, delta) - along*along - delta.z*delta.z < 475*475;
    }
    if (s->attack != MP_ATTACK_CHARGE && s->attack != MP_ATTACK_SUPERCHARGE &&
        s->attack != MP_ATTACK_SWIM) return 0;

    const Vec old = position(peer->prev.block);
    const Vec travel = sub(origin, old);
    const double length = dot(travel, travel);
    if (peer->prev.attack == s->attack && peer->prev.level == s->level &&
        peer->prev.attack_id == s->attack_id && length > 16 && length < 2048*2048) {
        const double t = fmax(0, fmin(1, dot(sub(target, old), travel) / length));
        delta = sub(target, (Vec){old.x + t*travel.x, old.y + t*travel.y, old.z + t*travel.z});
    }
    *force = forward;
    const double along = dot(delta, forward);
    return fabs(delta.z) < 390 && along >= -220 && dot(delta, delta) <= 460*460;
}

static void play_bonk(CPUState* cpu) {
    const uint32_t group = player(0x58);
    /* Bonk is a land movement state. Leave swimming, flying and gliding
     * physics in charge until Spyro returns to a ground state. */
    if ((group > 1 && player(0x50) != 0x0C) || player(0x50) == BONK) return;
    const uint32_t a0 = cpu->a0, a1 = cpu->a1, a2 = cpu->a2, a3 = cpu->a3;
    const uint32_t v0 = cpu->v0, v1 = cpu->v1;
    cpu->a0 = BONK;
    g_mp_api->call(cpu, SET_ACTION);
    cpu->a0 = a0; cpu->a1 = a1; cpu->a2 = a2; cpu->a3 = a3;
    cpu->v0 = v0; cpu->v1 = v1;
    /* The wall recoil points along Spyro's old motion. The existing hit
     * impulse supplies the recoil instead and points away from the attacker. */
    psx_mod_write_word(SPYRO + 0x88, 0);
    psx_mod_write_word(SPYRO + 0x8c, 0);
    psx_mod_write_word(SPYRO + 0x90, BONK_RISE);
    psx_mod_write_word(SPYRO + 0x94, 0);
    psx_mod_write_word(SPYRO + 0x98, 0);
    s_bonk_pending = 0;
    s_bonk_played = 1;
}

int spyro_mp_interaction_roll(void) {
    return s_bonk_played ? 0 : s_reaction * 10 / PUSH_TICKS * (s_impulse.x < 0 ? -1 : 1);
}

/* Use only the pose of action 15. Entering the damage action would change
 * the movement mode and interrupt the multiplayer impulse. Both halves of
 * Spyro use the same frame pair and interpolation byte. */
int spyro_mp_interaction_pose(uint8_t pose[10]) {
    if (!s_reaction) return 0;
    const unsigned tick = PUSH_TICKS - s_reaction;
    const unsigned frame = tick < 4 ? tick / 2 : tick < 8 ? tick - 2 : 6;
    pose[0] = pose[1] = pose[4] = pose[5] = 15;
    pose[2] = pose[6] = (uint8_t)frame;
    pose[3] = pose[7] = (uint8_t)(frame < 6 ? frame + 1 : frame);
    pose[8] = pose[9] = tick < 4 ? 0x30 + 2 * (tick & 1) : 0x10;
    return 1;
}

void spyro_mp_interaction_tick(openpete_mod_t* self, SpyroMpSnapshot* me, CPUState* cpu) {
    me->frame = ++s_frame;
    const int slot = spyro_mp_net_my_slot();
    me->interactions = slot == 0 && g_mp_api->config_bool(self, "session.interactions", 1) != 0;
    if (slot == 0) {
        if (g_mp_api->config_bool(self, "developer.speed", 0)) me->cheats |= MP_SPEED;
        if (g_mp_api->config_bool(self, "developer.teleport", 0)) me->cheats |= MP_TELEPORT;
        if (g_mp_api->config_bool(self, "developer.free_flight", 0)) me->cheats |= MP_FLIGHT;
        if (g_mp_api->config_bool(self, "developer.freecam", 0)) me->cheats |= MP_FREECAM;
        if (g_mp_api->config_bool(self, "developer.complete_cmd", 0)) me->cheats |= MP_COMPLETE;
        if (g_mp_api->config_bool(self, "developer.abilities", 0)) me->cheats |= MP_ABILITIES;
        if (!spyro_mp_movesets_allowed()) me->cheats |= MP_NO_MOVESETS;
    }
    const uint16_t level = me->game_state == 0 ? me->level : 0;
    if (slot != s_slot || level != s_level) {
        s_cooldown = s_reaction = s_bonk_pending = s_bonk_played = s_bash_window = s_last_action = s_hit_started = 0;
        memset(s_contact_id, 0, sizeof s_contact_id);
        memset(s_separated, 0, sizeof s_separated);
        s_level = level;
        s_slot = slot;
    }
    if (slot < 0 || !level) return;
    if (s_cooldown) --s_cooldown;
    if (s_reaction) --s_reaction;
    if (!s_reaction) s_bonk_pending = s_bonk_played = 0;

    me->in_water = in_water();
    me->can_hit = can_interact();
    if (!me->can_hit) {
        s_reaction = s_bonk_pending = s_bonk_played = s_bash_window = s_hit_started = s_last_action = 0;
        return;
    }
    me->attack = attack(me);
    if (me->attack && me->attack != s_last_action) ++s_attack_id;
    me->attack_id = s_attack_id;
    s_last_action = me->attack;
    const int debug = getenv("SPYRO_MP_HIT_LOG") != NULL;
    if (debug) {
        static int trace;
        if (s_reaction > 0) trace = 40;
        if (trace > 0) {
            --trace;
            fprintf(stdout, "mp recoil react=%d state=%02x pos=%d,%d,%d move=%d,%d,%d vel=%d,%d,%d\n", s_reaction,
                    player(0x50), coord(me->block), coord(me->block+4), coord(me->block+8),
                    (int)player(0x7c), (int)player(0x80), (int)player(0x84),
                    (int)player(0x88), (int)player(0x8c), (int)player(0x90));
        }
        static int prev_state = -1, prev_sub = -1, prev_attack = -1;
        const int state = (int)player(0x50), substate = (int)player(0x54);
        if (state != prev_state || substate != prev_sub || me->attack != prev_attack) {
            fprintf(stdout, "mp action level=%u state=%02x,%d group=%u speed=%x attack=%u pos=%d,%d,%d\n",
                    level, state, substate, player(0x58), player(0xb8), me->attack,
                    coord(me->block), coord(me->block+4), coord(me->block+8));
            if (me->attack == MP_ATTACK_FLAME && me->attack != prev_attack)
                fprintf(stdout, "mp flame origin=%d,%d,%d yaw=%u\n", coord(me->flame),
                        coord(me->flame+4), coord(me->flame+8), me->block[0x0e]);
            prev_state = state;
            prev_sub = substate;
            prev_attack = me->attack;
            fflush(stdout);
        }
    }
    SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    const double now = spyro_mp_net_now();
    for (int i = 0; i < n; ++i)
        if (peers[i].slot == 0 && now - peers[i].cur_time < 0.25)
            me->interactions = peers[i].cur.interactions;
    if (!me->interactions) {
        s_reaction = s_bonk_pending = s_bonk_played = 0;
        return;
    }
    const Vec target = position(me->block);
    for (int i = 0; i < n; ++i) {
        const SpyroMpPeer* p = &peers[i];
        const SpyroMpSnapshot* s = &p->cur;
        if (p->slot >= SPYRO_MP_MAX_PLAYERS || !s->can_hit || s->game_state || s->level != level ||
            s->in_water != me->in_water || now - p->cur_time >= 0.25) continue;
        Vec impulse;
        if (!contact(p, target, &impulse)) {
            if (!s_separated[p->slot]) s_separated[p->slot] = now;
            continue;
        }
        const double separated = s_separated[p->slot];
        s_separated[p->slot] = 0;
        const int charge = s->attack == MP_ATTACK_CHARGE || s->attack == MP_ATTACK_SUPERCHARGE ||
                           s->attack == MP_ATTACK_SWIM;
        if (s_cooldown || (s_contact_id[p->slot] == s->attack_id &&
            !(charge && separated && now - separated >= 0.08))) continue;
        if (!me->in_water) impulse.z = 0;
        else impulse.z *= 0.70;
        if (dot(impulse, impulse) < 1) impulse = facing(s);
        const double strength[] = {0, 0x2940, 0x4C52, 0x6720, 0x4620, 0x2D60, 0x4C52};
        const double scale = strength[s->attack] / sqrt(dot(impulse, impulse));
        s_impulse = (Vec){impulse.x*scale, impulse.y*scale, impulse.z*scale};
        s_contact_id[p->slot] = s->attack_id;
        s_cooldown = 24;
        s_reaction = PUSH_TICKS;
        s_bonk_pending = !me->in_water;
        s_reaction_fx = s->attack == MP_ATTACK_SWIM ? MP_FX_BUBBLES : MP_FX_SPARK;
        if (debug) {
            fprintf(stdout, "mp hit slot=%u attack=%u sparx=%u lives=%u\n",
                    p->slot, s->attack, player(0x258), psx_mod_read_word(0x8006712Cu));
            fflush(stdout);
        }
        break;
    }
    if (s_bonk_pending) play_bonk(cpu);
    if (s_bash_window > 0) me->effect = MP_FX_WAVE << 4 | (9 - s_bash_window);
    else if (s_reaction > 0) me->effect = s_reaction_fx << 4 | (PUSH_TICKS - s_reaction) * 10 / PUSH_TICKS;
}
