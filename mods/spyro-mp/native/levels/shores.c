/* Dragon Shores. Its attractions write the local Spyro, camera and score
 * without checking who is playing, and the boats keep pointers to passengers
 * that each client spawns. So every client runs all the actors of the park.
 * The tokens, the gate and the theatre door are payment entries of price 0
 * (see merge_payments). This message carries the round of the dunk tank and who
 * is in the tunnel, since only one player at a time takes the boats. The car
 * or boat of a player travels in their snapshot, as the glider of Icy does. */
#include "../world/level.h"

enum { DS_GATEKEEPER = 2, DS_THROWER, DS_TANK = 4, DS_BOATMAN = 12, DS_CONTROLLER = 15, DS_SHOWMAN = 92, DS_GUARD = 98, DS_ACTORS = 118 };
enum { DS_TANK_ANIM = 0, DS_LAST_DOOR = 3, DS_OPEN = 0x3C }; /* terrain animations: 1 theatre, 2 gate, 3 superflame */
static const uint8_t shores_cars[] = {0, 22}, shores_boats[] = {6, 13, 14};

typedef struct {
    uint8_t tag, level;
    uint8_t round, tunnel;    /* falls of the dunk tank in this visit; 1 from the talk with the boatman to the landing */
    uint8_t boats, stop;      /* `boat` is filled in; they wait at the pier */
    uint8_t load, mate;       /* next passengers in their list; boat + 1 where somebody sits next to Spyro */
    struct { int32_t pos[3]; uint32_t move[5], point; uint8_t yaw, pad[3]; } boat[3];
    uint8_t body[W_MOBY - 0x0C];   /* the mate, a moby from its +0x0C, placed from its boat */
} ShoresRoom;
_Static_assert(sizeof(ShoresRoom) <= SPYRO_MP_MSG_MAX, "the park has to fit in a message");

static struct {
    ShoresRoom room, peer[SPYRO_MP_MAX_PLAYERS];
    uint8_t known[SPYRO_MP_MAX_PLAYERS];
    uint32_t base, tick;
    uint8_t replay;           /* our tank falls for somebody else's hit */
    uint8_t scene, busy;      /* our hit has the camera until the thrower takes over; his last +0x49 */
    int news;                 /* slot + 1 whose boats have just arrived */
    uint8_t draw[3];          /* draw distance of our boats that stand for another player's, 0 if shown */
    uint32_t parked;          /* the controller of the tunnel, while another player is on board */
    int32_t outside[2];       /* our last place outside its pier */
} shores;

static void shores_boats_read(void);

static uint32_t shores_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static int shores_active(void) {
    return g_base && g_level == W_DRAGON_SHORES && g_count >= DS_ACTORS &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_DRAGON_SHORES && spyro_mp_net_my_slot() >= 0;
}

/* Frame of a door, -1 if there is none. *busy: one of its tracks is moving. */
static int shores_door(uint32_t id, int* busy) {
    int frame = -1;
    *busy = 0;
    for (uint32_t l = 0; l < 7; ++l) {
        const uint32_t count = psx_mod_read_word(W_ANIM_LISTS + 8u * l), list = psx_mod_read_word(W_ANIM_LISTS + 8u * l + 4u);
        if (!in_ram(list) || count > 512) continue;
        for (uint32_t k = 0; k < count; ++k) {
            const uint32_t e = psx_mod_read_word(list + 4u * k);
            if (!in_ram(e) || psx_mod_read_byte(e) != id) continue;
            if (!(psx_mod_read_byte(e + 1) & 2u)) *busy = 1;
            if (psx_mod_read_byte(e + 2) > frame) frame = psx_mod_read_byte(e + 2);
        }
    }
    return frame;
}

/* Playing an open door again closes it. Whoever reloads the level opens the
 * superflame door once more, and a gatekeeper can open what is already open. */
int spyro_mp_world_door_kept(uint32_t id, uint32_t and_mask) {
    int busy;
    if (!shores_active() || id < 1 || id > DS_LAST_DOOR || and_mask != 0xFC) return 0;
    return shores_door(id, &busy) == DS_OPEN;
}

static void shores_send(void) {
    shores_boats_read();
    shores.room.tag = 'V';
    shores.room.level = W_DRAGON_SHORES;
    spyro_mp_net_send_msg(&shores.room, sizeof shores.room);
}

static void shores_receive(const uint8_t* msg, int from) {
    ShoresRoom in;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS) return;
    shores.known[from] = 1;
    shores.peer[from] = in;
    if (in.boats) shores.news = from + 1;
}

static uint32_t shores_boat(int k) { return shores_moby(shores_boats[k]); }

/* The car under the local Spyro, or the boat that came for them. The boat has
 * its +0x49 set from the moment it leaves the tunnel empty until it goes back. */
uint32_t spyro_mp_world_shores_ride(void) {
    if (!shores_active()) return 0;
    for (int k = 0; k < 2; ++k) {
        const uint32_t car = shores_moby(shores_cars[k]);
        if (psx_mod_read_byte(car + 0x49) == 2 && !gone_byte(car)) return car;
    }
    for (int k = 0; k < 3; ++k)
        if (psx_mod_read_byte(shores_boat(k) + 0x49) && !gone_byte(shores_boat(k))) return shores_boat(k);
    return 0;
}

/* In the dark part of the tunnel Spyro waits at its mouth while the boat goes
 * round. From outside they stay seated: 1 and the seat, if that is the case. */
int spyro_mp_world_shores_seat(int32_t seat[3], uint8_t* yaw) {
    if (!shores_active() || psx_mod_read_byte(shores_moby(DS_CONTROLLER) + 0x48) != 10) return 0;
    for (int k = 0; k < 3; ++k) {
        const uint32_t m = shores_boat(k);
        if (psx_mod_read_byte(m + 0x49) != 2) continue;
        for (uint32_t c = 0; c < 3; ++c) seat[c] = rd(m + 0x0C + 4u * c) + (c == 2 ? 0x200 : 0);
        *yaw = psx_mod_read_byte(m + 0x46);
        return 1;
    }
    return 0;
}

static int shores_boat_index(int moby) {
    for (int k = 0; k < 3; ++k) if (shores_boats[k] == moby) return k;
    return -1;
}

/* Whether to draw the car or boat of another player. After our own turn has
 * started, the empty boat of the last one is only one of ours again. */
int spyro_mp_world_shores_shows(int slot, int moby) {
    return shores_boat_index(moby) < 0 || !shores.room.tunnel ||
           (slot >= 0 && slot < SPYRO_MP_MAX_PLAYERS && shores.peer[slot].tunnel);
}

static void shores_tunnel(int in) {
    if (shores.room.tunnel == in) return;
    shores.room.tunnel = (uint8_t)in;
    shores_send();
}

/* Another player is on board. Their claim ends with the ride, or when they die,
 * leave or disconnect. */
static int shores_tunnel_taken(void) {
    static SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    for (int i = 0; i < n; ++i)
        if (peers[i].cur.level == W_DRAGON_SHORES && peers[i].slot < SPYRO_MP_MAX_PLAYERS &&
            shores.peer[peers[i].slot].tunnel) return 1;
    return 0;
}

static int shores_talk_blocked(uint32_t npc) {
    return shores_active() && npc == shores_moby(DS_BOATMAN) && !shores.room.tunnel && shores_tunnel_taken();
}

/* Walking up to the pier also starts the talk: its controller locks Spyro and
 * sets the +0x49 of the boatman, who reads it on the next tick. While the boats
 * are taken, the controller waits in a state that its update ignores, and the
 * pier is a wall. */
#define DS_PARKED 0x70

static void shores_unpark(void) {
    if (shores.parked && psx_mod_read_word(W_LEVEL_ADDR) == W_DRAGON_SHORES && psx_mod_read_byte(shores.parked + 0x48) == DS_PARKED)
        psx_mod_write_byte(shores.parked + 0x48, 0);
    shores.parked = 0;
}

static void shores_park(void) {
    const uint32_t m = shores_moby(DS_CONTROLLER), npc = shores_moby(DS_BOATMAN);
    if (shores.room.tunnel || psx_mod_read_byte(m + 0x48) || psx_mod_read_byte(npc + 0x48) > 1 ||
        psx_mod_read_byte(npc + 0x49) || !shores_tunnel_taken()) return;
    shores.parked = m;
    psx_mod_write_byte(m + 0x48, DS_PARKED);
}

/* The two areas the controller tests: the pier and, for a jump, the water. */
static int shores_on_pier(void) {
    const uint32_t m = shores_moby(DS_CONTROLLER), ai = psx_mod_read_word(m);
    if (!g_cpu || !in_ram(ai)) return 0;
    const int32_t up = rd(0x80069FF8u) - rd(m + 0x14);
    int in = 0;
    const CPUState saved = *g_cpu;
    for (uint32_t k = 0; k < 2 && !in; ++k) {
        if (k ? up <= 0 || !psx_mod_read_word(0x8006A0B0u) : up < -0x400 || up > 0xA00) continue;
        g_cpu->a0 = 0x80069FF0u;
        g_cpu->a1 = ai + (k ? 0x1Cu : 4u);
        g_mp_api->call(g_cpu, 0x8003873Cu);
        in = g_cpu->v0 != 0;
        *g_cpu = saved;
    }
    return in;
}

static void shores_pier_tick(void) {
    const uint32_t npc = shores_moby(DS_BOATMAN);
    const uint8_t ride = psx_mod_read_byte(shores_moby(DS_CONTROLLER) + 0x48);
    /* +0x49 is 1 before both talks. The turn lasts until the one after the ride. */
    shores_tunnel((ride >= 1 && ride <= 11) || psx_mod_read_byte(npc + 0x48) == 3 || psx_mod_read_byte(npc + 0x49) == 1);
    const int32_t x = rd(0x80069FF0u), y = rd(0x80069FF4u);
    if (!shores_on_pier()) {
        shores.outside[0] = x;
        shores.outside[1] = y;
    } else if (shores.parked && abs(x - shores.outside[0]) < 1500 && abs(y - shores.outside[1]) < 1500) {
        psx_mod_write_word(0x80069FF0u, (uint32_t)shores.outside[0]);
        psx_mod_write_word(0x80069FF4u, (uint32_t)shores.outside[1]);
    }
}

/* The three boats go round for ever, and stop together at the pier. One player
 * leads them: whoever has the turn, or the lowest slot. The others run theirs
 * from the same places, so the boat that stops for the leader stops for all. */
static void shores_boats_read(void) {
    shores.room.boats = shores.room.mate = 0;
    if (!shores_active()) return;
    for (int k = 0; k < 3; ++k) {
        const uint32_t m = shores_boat(k), ai = psx_mod_read_word(m);
        if (!in_ram(ai) || !in_ram(psx_mod_read_word(ai + 0x2C)) || !in_ram(psx_mod_read_word(ai + 0x30)) ||
            psx_mod_read_byte(m + 0x48) != 1) return;
        for (uint32_t c = 0; c < 3; ++c) shores.room.boat[k].pos[c] = rd(m + 0x0C + 4u * c);
        for (uint32_t c = 0; c < 5; ++c) shores.room.boat[k].move[c] = psx_mod_read_word(ai + 4u + 4u * c);
        shores.room.boat[k].point = psx_mod_read_word(ai + 0x28);
        shores.room.boat[k].yaw = psx_mod_read_byte(m + 0x46);
        const uint32_t mate = psx_mod_read_word(ai + 0x18);
        /* 3: on the way back. In the dark round (2) it loads the usual passengers, without Spyro. */
        if (psx_mod_read_byte(m + 0x49) == 3 && in_ram(mate) && !gone_byte(mate)) {
            shores.room.mate = (uint8_t)(k + 1);
            for (uint32_t c = 0; c < sizeof shores.room.body; ++c) shores.room.body[c] = psx_mod_read_byte(mate + 0x0C + c);
            for (uint32_t c = 0; c < 3; ++c) {
                const int32_t gap = rd(mate + 0x0C + 4u * c) - shores.room.boat[k].pos[c];
                memcpy(shores.room.body + 4u * c, &gap, 4);
            }
        }
        if (k) continue;
        const uint32_t mode = psx_mod_read_word(psx_mod_read_word(ai + 0x30));
        shores.room.stop = mode == 3 || mode == 7;
        shores.room.load = psx_mod_read_byte(psx_mod_read_word(ai + 0x2C));
    }
    shores.room.boats = 1;
}

/* On the way back somebody sits next to Spyro. Drawn after the picture of the
 * boat, whose 0x58 bytes are `boat`. Returns the next free place. */
uint32_t spyro_mp_world_shores_mate(uint32_t at, const uint8_t* boat, int slot, int moby) {
    const int k = shores_boat_index(moby);
    if (!shores_active() || k < 0 || slot < 0 || slot >= SPYRO_MP_MAX_PLAYERS || shores.peer[slot].mate != k + 1) return at;
    const ShoresRoom* r = &shores.peer[slot];
    const uint8_t turned = (uint8_t)(boat[0x46] - r->boat[k].yaw);
    const double angle = (int8_t)turned * (3.14159265358979 / 128.0);
    int32_t gap[3], to[3];
    memcpy(gap, r->body, sizeof gap);
    memcpy(to, boat + 0x0C, sizeof to);
    for (uint32_t c = 0; c < 0x0C; c += 4) psx_mod_write_word(at + c, 0);
    for (uint32_t c = 0x0C; c < W_MOBY; ++c) psx_mod_write_byte(at + c, r->body[c - 0x0C]);
    psx_mod_write_word(at + 0x0C, (uint32_t)(to[0] + (int32_t)(gap[0] * cos(angle) - gap[1] * sin(angle))));
    psx_mod_write_word(at + 0x10, (uint32_t)(to[1] + (int32_t)(gap[0] * sin(angle) + gap[1] * cos(angle))));
    psx_mod_write_word(at + 0x14, (uint32_t)(to[2] + gap[2]));
    psx_mod_write_byte(at + 0x46, boat[0x46]);
    psx_mod_write_byte(at + 0x4C, boat[0x4C]);  /* seen from as far as the boat */
    return at + W_MOBY;
}

/* Slot of the leader of the boats. */
static int shores_boats_leader(const SpyroMpPeer* peers, int n) {
    int first = spyro_mp_net_my_slot();
    if (shores.room.tunnel) return first;
    for (int i = 0; i < n; ++i) {
        if (peers[i].cur.level != W_DRAGON_SHORES || peers[i].slot >= SPYRO_MP_MAX_PLAYERS) continue;
        if (shores.peer[peers[i].slot].tunnel) return peers[i].slot;
        if (peers[i].slot < first) first = peers[i].slot;
    }
    return first;
}

static void shores_boats_follow(void) {
    static SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const uint8_t ride = psx_mod_read_byte(shores_moby(DS_CONTROLLER) + 0x48);
    const uint32_t first = psx_mod_read_word(shores_boat(0));
    if (!g_cpu || shores.room.tunnel || (ride && ride != DS_PARKED) || !in_ram(first)) return;
    const uint32_t load = psx_mod_read_word(first + 0x2C), mode = psx_mod_read_word(first + 0x30);
    if (!in_ram(load) || !in_ram(mode)) return;
    const int leader = shores_boats_leader(peers, spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS));
    const ShoresRoom* r = &shores.peer[leader];
    const int led = leader != spyro_mp_net_my_slot() && shores.known[leader] && r->boats;
    psx_mod_write_word(mode, led && r->tunnel && r->stop ? 3 : 0);
    if (!led || shores.news != leader + 1) return;
    shores.news = 0;
    psx_mod_write_word(load, r->load);
    for (int k = 0; k < 3; ++k) {
        const uint32_t m = shores_boat(k), ai = psx_mod_read_word(m);
        if (!in_ram(ai) || psx_mod_read_byte(m + 0x48) != 1) continue;
        int gap = 0;
        for (uint32_t c = 0; c < 2; ++c) {
            const int d = abs(rd(m + 0x0C + 4u * c) - r->boat[k].pos[c]);
            if (d > gap) gap = d;
        }
        if (gap <= (r->stop ? 0 : 700)) continue;     /* about five ticks of travel */
        for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(m + 0x0C + 4u * c, (uint32_t)r->boat[k].pos[c]);
        for (uint32_t c = 0; c < 5; ++c) psx_mod_write_word(ai + 4u + 4u * c, r->boat[k].move[c]);
        psx_mod_write_word(ai + 0x28, r->boat[k].point);
        psx_mod_write_byte(m + 0x46, r->boat[k].yaw);
        const CPUState saved = *g_cpu;
        g_cpu->a0 = m;
        g_cpu->a1 = 4;
        g_mp_api->call(g_cpu, 0x80041538u);
        *g_cpu = saved;
    }
}

/* The boat of a passenger is drawn from their snapshot, in step with Spyro.
 * Ours in the same place is not drawn, nor are the passengers it would carry. */
static void shores_boats_hide(const SpyroMpPeer* peers, int n) {
    unsigned theirs = 0;
    for (int i = 0; i < n; ++i) {
        const int k = shores_boat_index(peers[i].cur.item_index);
        if (k >= 0 && peers[i].cur.level == W_DRAGON_SHORES && (peers[i].cur.item[0x28] | peers[i].cur.item[0x29] |
            peers[i].cur.item[0x2A] | peers[i].cur.item[0x2B]) && spyro_mp_world_shores_shows(peers[i].slot, peers[i].cur.item_index))
            theirs |= 1u << k;
    }
    for (int k = 0; k < 3; ++k) {
        const uint32_t m = shores_boat(k), ai = psx_mod_read_word(m);
        const int hide = (theirs >> k & 1) && !psx_mod_read_byte(m + 0x49);
        if (!in_ram(ai) || (!hide && !shores.draw[k])) continue;
        if (hide && psx_mod_read_byte(m + 0x4C)) shores.draw[k] = psx_mod_read_byte(m + 0x4C);
        const uint8_t draw = hide ? 0 : shores.draw[k];
        psx_mod_write_byte(m + 0x4C, draw);
        for (uint32_t c = 0; c < 3; ++c) {
            const uint32_t rider = psx_mod_read_word(ai + 0x18 + 4u * c);
            if (in_ram(rider) && !gone_byte(rider)) psx_mod_write_byte(rider + 0x4C, draw);
        }
        if (!hide) shores.draw[k] = 0;
    }
}

/* Who sits in the tank: one of these per round. Hidden in state 3, they come up
 * when the camera of the reward scene arrives, which only the shooter has. */
static const uint8_t shores_sitters[] = {8, 7, 5};
#define DS_FALLING 0x71       /* ignored by their update */

static void shores_sitter_hide(uint32_t m) {
    psx_mod_write_byte(m + 0x48, 3);
    psx_mod_write_byte(m + 0x4C, 0);
    psx_mod_write_byte(m + 0x4D, 0);
}

static void shores_sitter_show(uint32_t m) {  /* as at 0x8007B2F8 */
    const uint32_t ai = psx_mod_read_word(m);
    if (!in_ram(ai)) return;
    if (psx_mod_read_word(ai + 8)) psx_mod_write_word(m + 0x14, psx_mod_read_word(ai + 8));
    psx_mod_write_byte(m + 0x4C, 0x20);
    psx_mod_write_byte(m + 0x48, 0);
    const uint32_t model = psx_mod_read_word(0x80068C94u + 4u * (psx_mod_read_word(m + 0x34) >> 16));
    const uint32_t anim = in_ram(model) ? psx_mod_read_word(model + 0x3C) : 0;
    psx_mod_write_word(m + 0x3C, 0x01000000u);
    psx_mod_write_byte(m + 0x40, in_ram(anim) && psx_mod_read_byte(anim) < 2 ? 0 : 0x30);
}

/* The session is over: our own boats go on. */
static void shores_release(void) {
    shores_unpark();
    if (!shores.base || psx_mod_read_word(W_LEVEL_ADDR) != W_DRAGON_SHORES || psx_mod_read_word(W_LEVEL_TICK) < shores.tick) return;
    for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t sitter = shores.base + shores_sitters[k] * (uint32_t)W_MOBY;
        if (psx_mod_read_byte(sitter + 0x48) == DS_FALLING) shores_sitter_hide(sitter);
        const uint32_t m = shores.base + shores_boats[k] * (uint32_t)W_MOBY, ai = psx_mod_read_word(m);
        if (!in_ram(ai)) continue;
        if (!shores.room.tunnel && in_ram(psx_mod_read_word(ai + 0x30))) psx_mod_write_word(psx_mod_read_word(ai + 0x30), 0);
        if (!shores.draw[k]) continue;
        psx_mod_write_byte(m + 0x4C, shores.draw[k]);
        for (uint32_t c = 0; c < 3; ++c)
            if (in_ram(psx_mod_read_word(ai + 0x18 + 4u * c))) psx_mod_write_byte(psx_mod_read_word(ai + 0x18 + 4u * c) + 0x4C, shores.draw[k]);
    }
}

/* Before the native update: our tank ends its fall before its thrower (actor 3) takes it for our hit. */
static void shores_before(void) {
    shores_unpark();
    if (!shores_active() || shores.base != g_base || psx_mod_read_word(W_LEVEL_TICK) < shores.tick) return;
    const uint32_t tank = shores_moby(DS_TANK);
    if (shores.replay && psx_mod_read_byte(tank + 0x48) == 3) {
        psx_mod_write_word(tank + 0x18, 0);
        psx_mod_write_byte(tank + 0x48, 0);
        shores.replay = 0;
    }
    /* Our hit starts a camera that only the thrower ends, and only if he is free
     * in the few ticks the tank spends in state 3. A ball that somebody else
     * takes can have him throwing then, so the tank waits for him. */
    const uint8_t busy = psx_mod_read_byte(shores_moby(DS_THROWER) + 0x49), state = psx_mod_read_byte(tank + 0x48);
    if (state == 1) shores.scene = 1;
    else if (shores.scene && !shores.busy && busy == 1 && state != 2) shores.scene = 0;
    else if (shores.scene && !state) psx_mod_write_byte(tank + 0x48, 3);
    shores.busy = busy;
    shores_park();
    if (psx_mod_read_word(W_LEVEL_TICK) > 30) shores_boats_follow();
}

/* Our own talk was accepted. The tick stops while it is open, so say it now. */
static void shores_talk_started(uint32_t npc) {
    if (shores_active() && npc == shores_moby(DS_BOATMAN)) shores_tunnel(1);
}

/* Somebody else's hit: the seat falls and comes back, without the camera or the
 * way back to the thrower. State 2 is where the native fall already is under way. */
static void shores_tank_tick(const SpyroMpPeer* peers, int n) {
    const uint32_t m = shores_moby(DS_TANK), ai = psx_mod_read_word(m);
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    if (!g_cpu || !in_ram(ai)) return;
    if (state == 1) shores.replay = 0;
    uint32_t round = psx_mod_read_word(ai + 0x20), theirs = 0;
    /* Our hit counts at once, but the others see it when the seat falls. */
    if (state != 1 && shores.room.round != (uint8_t)round) {
        shores.room.round = (uint8_t)round;
        shores_send();
    }
    for (int i = 0; i < n; ++i)
        if (peers[i].cur.level == W_DRAGON_SHORES && shores.peer[peers[i].slot].round > theirs) theirs = shores.peer[peers[i].slot].round;
    /* The fall in front of us goes on until the seat is back. */
    for (int k = 0; k < 3; ++k) {
        const uint32_t sitter = shores_moby(shores_sitters[k]);
        const uint8_t now = psx_mod_read_byte(sitter + 0x48);
        if (shores.replay && now == 4) psx_mod_write_byte(sitter + 0x48, DS_FALLING);
        else if (now == DS_FALLING && state != 2) shores_sitter_hide(sitter);
        else if (now == DS_FALLING) psx_mod_write_word(sitter + 0x14, psx_mod_read_word(sitter + 0x14) - 0x40u);
    }
    if (state || shores.scene || shores.replay) return;
    if (theirs > round) {
        /* Just arrived, or behind by more than a hit: no show. */
        const int quiet = theirs > round + 1 || psx_mod_read_word(W_LEVEL_TICK) < 150;
        int busy;
        if (!quiet && (shores_door(DS_TANK_ANIM, &busy) < 0 || busy)) return;
        psx_mod_write_word(ai + 0x20, theirs);
        shores.room.round = (uint8_t)theirs;
        round = theirs;
        if (!quiet) {
            shores.replay = 1;
            psx_mod_write_word(ai, 0x78);
            const CPUState saved = *g_cpu;
            g_cpu->a0 = m; g_cpu->a1 = 3; g_cpu->a2 = 0;
            g_mp_api->call(g_cpu, 0x800506ACu);
            *g_cpu = saved;
            g_cpu->a0 = DS_TANK_ANIM; g_cpu->a1 = 0xFC; g_cpu->a2 = 0;
            g_mp_api->call(g_cpu, W_ANIM_FN);
            *g_cpu = saved;
            psx_mod_write_byte(m + 0x48, 2);
            return;
        }
    }
    for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t sitter = shores_moby(shores_sitters[k]);
        const uint8_t now = psx_mod_read_byte(sitter + 0x48);
        if (now == 3 && k == round % 3) shores_sitter_show(sitter);
        else if (!now && k != round % 3) shores_sitter_hide(sitter);
    }
}

/* A door another player paid for. A load removes its keeper and opens it. Do
 * the same here, unless our own keeper is opening it now. */
static void shores_door_tick(int keeper, uint32_t flag) {
    const uint32_t m = shores_moby(keeper), ai = psx_mod_read_word(m);
    if (!rd16(flag) || despawned(m) || !in_ram(ai) || psx_mod_read_byte(m + 0x48) || psx_mod_read_byte(m + 0x49)) return;
    const uint32_t scene = psx_mod_read_word(ai + 0x48), id = psx_mod_read_word(ai + 0x50);
    if (scene >= (uint32_t)g_count || psx_mod_read_byte(shores_moby((int)scene) + 0x48)) return;
    int busy;
    const int frame = shores_door(id, &busy);
    if (frame < 0 || busy) return;
    if (frame != DS_OPEN) resume_door_tracks(id, DS_OPEN);
    else despawn_local(keeper);
}

static void shores_tick(const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (shores.base != g_base || tick < shores.tick) {
        shores.base = g_base;
        shores.replay = shores.scene = shores.busy = 0;
        shores.parked = 0;
        memset(shores.draw, 0, sizeof shores.draw);
    }
    shores.tick = tick;
    if (tick < 5) return;
    /* The three dunk tokens come in order: a hit counts from the highest one, so
     * a lower one that went missing could never be won again. */
    for (uint32_t k = 27; k >= 26; --k)
        if (rd16(W_PAY_TABLE + 4u * (k + 1) + 2) && !rd16(W_PAY_TABLE + 4u * k + 2)) wr16(W_PAY_TABLE + 4u * k + 2, 1);
    shores_tank_tick(peers, n);
    if (tick > 60 && g_frame % 15 == 0) {
        shores_door_tick(DS_GATEKEEPER, W_PAY_TABLE + 4u * 34 + 2);
        shores_door_tick(DS_SHOWMAN, W_PAY_TABLE + 4u * 35 + 2);
        int busy;
        const uint32_t guard = shores_moby(DS_GUARD);
        if (!despawned(guard) && psx_mod_read_byte(guard + 0x48) <= 2 &&
            shores_door(DS_LAST_DOOR, &busy) == DS_OPEN && !busy) despawn_local(DS_GUARD);
    }
    shores_pier_tick();
    /* Whoever leaves in the middle of their turn never gives it back. */
    unsigned here = 0;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_DRAGON_SHORES) here |= 1u << peers[i].slot;
    for (int k = 0; k < SPYRO_MP_MAX_PLAYERS; ++k) if (!(here >> k & 1)) shores.peer[k].tunnel = shores.peer[k].mate = shores.peer[k].round = 0;
    shores_boats_hide(peers, n);
    const uint8_t stopped = shores.room.stop;
    shores_boats_read();
    const int leading = shores.room.tunnel && shores.room.boats;
    if (n && (g_frame % (shores.room.mate ? 2 : leading ? 10 : 20) == 0 || (leading && stopped != shores.room.stop))) shores_send();
}

static int shores_local(int i, uint32_t type) {   /* the whole park */
    (void)i;
    (void)type;
    return 1;
}

static int shores_local_anim(uint32_t id) { return !id; }   /* The dunk tank */

static int shores_awarded(void) { return 1; }   /* tokens: the dialogue and the films can last */

static void shores_reset(void) {
    shores_release();
    memset(&shores, 0, sizeof shores);
}

static void shores_leave(unsigned why) {
    (void)why;
    shores_reset();
}

static int shores_on_receive(const Packet* p) {
    if (!room_packet(p, W_DRAGON_SHORES, sizeof(ShoresRoom))) return 0;
    if (shores_active()) shores_receive(p->msg, p->from);
    return 1;
}

static void shores_on_tick(const Tick* t) {
    if (shores_active()) shores_tick(t->peers, t->n_peers);
}

static int shores_talk_check(CPUState* cpu) {
    if (!shores_talk_blocked(cpu->a0)) return 0;
    cpu->v0 = 0;
    return 1;
}

const LevelModule shores_level = {
    .id = W_DRAGON_SHORES,
    .reset = shores_reset,
    .leave = shores_leave,
    .before_update = shores_before,
    .receive = shores_on_receive,
    .tick = shores_on_tick,
    .awarded = shores_awarded,
    .local_actor = shores_local,
    .local_anim = shores_local_anim,
    .on_talk_check = shores_talk_check,
    .talk_started = shores_talk_started,
};
