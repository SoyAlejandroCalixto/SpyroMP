/* Balls that Spyro takes in his mouth and spits. Something drops them: a dispenser,
 * a dying beast, a thrower or the mole. Each client runs its own, so every drop
 * has a number that all clients share: even while the ball lies there, odd once
 * somebody has taken it. Whoever drops one first says how it left, and the others
 * launch theirs the same way. A ball that someone takes is gone for everyone.
 * Colossus, Gulp, Hurricos, Marsh and Zephyr have their own systems.
 *
 * Ball states: 0 lies, 1 carried, 2 and 3 spat, 4 bursts, 5 shard, 6 falls. In
 * Dragon Shores 4 is still in the thrower's hand and 5 falls. Moby +0x3A is the
 * index of whoever dropped it. AI +0 is its speed. */
#include "actors.h"

#define W_BALLS_MSG 'b'
#define BALLS_MAX   8

typedef struct {
    uint8_t level, falls, ready;     /* its falling state; the one before that, not free yet */
    uint8_t ai;                      /* bytes of its AI block that describe the fall */
    uint16_t dropper, type;
    uint8_t held, timer;             /* in the dropper's AI: its ball, and the wait for the next (0: none) */
    uint8_t watches;                 /* streamed by its own module, and throws again if its ball is lost or far */
} BallRow;

static const BallRow balls_table[] = {
    {W_GLIMMER,       6, 0x63, 12, W_GLIMMER_MOLE, W_GLIMMER_ROCK, 0x34, 0, 1},
    {W_SKELOS,        6, 0xFF, 12, 0x045,          0x03F,          4,    8},
    {W_SHADY,         6, 0xFF, 12, 0x40E,          0x249,          4,    8},
    {W_CLOUD_TEMPLES, 6, 0xFF, 16, 0x1EB,          0x0AB,          0,    0},
    {W_ROBOTICA,      6, 0xFF, 12, 0x279,          0x27A,          4,    8},
    {W_DRAGON_SHORES, 5, 4,    12, 0x29F,          0x299,          0x44, 0},
};

typedef struct {
    uint8_t tag, level, dropper, by;
    uint16_t number;
    uint8_t turn, lies;              /* it has landed, and `pos` is where */
    int32_t pos[3];
    uint8_t ai[16];
    uint8_t spent, pad[3];           /* odd numbers: whoever took it has already used it up */
} BallDrop;

static struct {
    BallDrop drop[BALLS_MAX];
    uint32_t mine[BALLS_MAX];        /* our copy of this drop, while it lies or falls */
    uint32_t taken[BALLS_MAX];       /* the last one our Spyro took */
    uint16_t number[BALLS_MAX];      /* the drop that `mine` stands for */
    unsigned copied[BALLS_MAX];      /* since when it is a copy */
    uint32_t stand[BALLS_MAX];       /* hidden stand-in for the ball that somebody else carries */
    uint32_t used[BALLS_MAX];        /* level tick when we knew that it was used up */
    uint8_t step[BALLS_MAX];         /* the mole's stage when somebody took it */
    uint8_t news[BALLS_MAX], lost[BALLS_MAX], dirty[BALLS_MAX];
    uint32_t base, tick;
    int count;
    uint8_t level;
} balls;

static const BallRow* balls_row(uint32_t level) {
    for (size_t i = 0; i < sizeof balls_table / sizeof *balls_table; ++i)
        if (balls_table[i].level == level) return &balls_table[i];
    return NULL;
}

/* The balls, and the droppers that keep a pointer to theirs. The one in Dragon
 * Shores also talks to the local Spyro before he throws. */
int balls_local(uint32_t type) {
    const BallRow* row = balls_row(g_level);
    return row && (type == row->type || (row->held && !row->watches && type == row->dropper));
}

static uint32_t balls_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static int balls_alive(const BallRow* row, uint32_t m) {
    return in_ram(m) && moby_type(m) == row->type && !gone_byte(m) && in_ram(psx_mod_read_word(m));
}

static int balls_free(const BallRow* row, uint32_t m) {
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    return balls_alive(row, m) && (state == 0 || state == row->falls);
}

/* A ball of this dropper other than `not`: a free one, or one that it still holds. */
static uint32_t balls_find(const BallRow* row, uint8_t dropper, uint32_t not, int free) {
    for (int i = 0; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = balls_moby(i);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (state == 0xFF) break;
        if (m == not || psx_mod_read_byte(m + 0x3A) != dropper || !balls_alive(row, m)) continue;
        if (free ? balls_free(row, m) : state == row->ready) return m;
    }
    return 0;
}

static void balls_remove(const BallRow* row, uint32_t m) {
    if (!balls_alive(row, m)) return;
    if (psx_mod_read_word(W_HELD_MOBY) == m) {
        psx_mod_write_word(W_MOUTH_STATE, 0);
        psx_mod_write_word(W_MOUTH_TIMER, 0);
        psx_mod_write_word(W_HELD_MOBY, 0);
    }
    despawn_spawned(m);
}

/* What the dropper knows about its ball. The mole of each client must watch the
 * shared rock: with one of its own, two moles replace each other's for ever. */
static void balls_tell(const BallRow* row, int k, uint32_t m, uint32_t wait) {
    const uint32_t ai = psx_mod_read_word(balls_moby(balls.drop[k].dropper));
    if (!row->held || !in_ram(ai)) return;
    if (balls_find(row, balls.drop[k].dropper, 0, 0)) return;   /* it is throwing the next one through this pointer */
    psx_mod_write_word(ai + row->held, m);
    if (row->timer) psx_mod_write_word(ai + row->timer, wait);
}

static void balls_launch(const BallRow* row, int k, uint32_t m) {
    const BallDrop* d = &balls.drop[k];
    const uint32_t ai = psx_mod_read_word(m);
    for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(m + 12 + 4 * c, (uint32_t)d->pos[c]);
    for (uint32_t c = 0; c < row->ai; ++c) psx_mod_write_byte(ai + c, d->ai[c]);
    psx_mod_write_byte(m + 0x46, d->turn);
    psx_mod_write_byte(m + 0x48, d->lies ? 0 : row->falls);
    relink_bucket(m);
}

static void balls_copy(const BallRow* row, int k) {
    const uint32_t m = moby_spawn(row->type, balls_moby(balls.drop[k].dropper));
    if (!m) return;
    psx_mod_write_word(m + 0x1C, psx_mod_read_word(m + 0x1C) | 0x80000000u);   /* as the droppers do */
    balls_launch(row, k, m);
    balls.mine[k] = m;
    balls.number[k] = balls.drop[k].number;
    balls.copied[k] = g_frame ? g_frame : 1;
    balls_tell(row, k, m, 0);
}

static void balls_claim(int k, uint16_t number) {
    balls.drop[k].number = number;
    balls.drop[k].by = (uint8_t)spyro_mp_net_my_slot();
    balls.drop[k].spent = 0;
    balls.dirty[k] = 1;
}

/* The game deletes a lying ball by itself, unseen, once the local Spyro is 20000
 * away from it. That is no bite: the others keep theirs, and ours returns when
 * we come back. Announcing it made the dropper throw another one for ever. */
static int balls_far(const BallDrop* d) {
    int64_t sum = 0;
    for (uint32_t c = 0; c < 3; ++c) {
        const int64_t gap = (int64_t)rd(0x80069FF0u + 4 * c) - d->pos[c];
        sum += gap * gap;
    }
    return sum > (int64_t)16000 * 16000;
}

/* The mole gives one rock at a time: its own code offers no other while the last
 * one exists, in a mouth or in the air. The others' moles have nothing to look
 * at then, so they get a rock that nobody can see, touch or bite. */
#define BALLS_STAND 0x70

static void balls_stand(const BallRow* row, int k, const SpyroMpPeer* peers, int n) {
    BallDrop* d = &balls.drop[k];
    const uint32_t mole = balls_moby(d->dropper), ai = psx_mod_read_word(mole);
    if (!row->watches || !in_ram(ai)) return;
    const int mine = d->by == spyro_mp_net_my_slot(), out = (d->number & 1) && !d->spent;
    if (out && mine && !balls_alive(row, balls.taken[k])) {
        d->spent = 1;
        balls.dirty[k] = 1;
    }
    /* Whoever used it gets the next one, or walks on with the mole if it hit a
     * lizard. If nothing comes, they are too far away and any mole will do. */
    const uint8_t step = psx_mod_read_byte(ai + 0x50);
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (!(d->number & 1)) balls.step[k] = step;
    if (!d->spent) balls.used[k] = tick;
    const int hit = balls.step[k] != step;
    const int open = (d->number & 1) && !hit && tick - balls.used[k] < 150;
    int wait = 0;
    for (int i = 0; i < n; ++i) wait |= open && !mine && peers[i].slot == d->by && peers[i].cur.level == g_level;
    uint32_t m = balls.stand[k];
    if (m && !(balls_alive(row, m) && psx_mod_read_byte(m + 0x48) == BALLS_STAND && psx_mod_read_byte(m + 0x3A) == d->dropper)) m = 0;
    if (wait && !m && (m = moby_spawn(row->type, mole)) != 0) {
        psx_mod_write_byte(m + 0x48, BALLS_STAND);
        psx_mod_write_byte(m + 0x4C, 0);
        psx_mod_write_byte(m + 0x4D, 0);
    }
    if (m && !wait) {
        despawn_spawned(m);           /* the mole sees a dead rock and throws the next one */
        if (hit && psx_mod_read_word(ai + row->held) == m) psx_mod_write_word(ai + row->held, 0);
        m = 0;
    }
    if (m) {                          /* under the mole: a distant rock counts as lost */
        for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(m + 12 + 4 * c, psx_mod_read_word(mole + 12 + 4 * c) - (c == 2 ? 0x1000u : 0));
        relink_bucket(m);
        if (!balls_find(row, d->dropper, 0, 0)) psx_mod_write_word(ai + row->held, m);
    }
    balls.stand[k] = m;
}

static void balls_dropper_tick(const BallRow* row, int k) {
    BallDrop* d = &balls.drop[k];
    uint32_t m = balls.mine[k];
    if (balls.lost[k]) {                              /* two bites at once: the lower slot keeps it */
        const uint32_t mouth = psx_mod_read_word(W_MOUTH_STATE);
        if (balls.taken[k] && balls.taken[k] == psx_mod_read_word(W_HELD_MOBY) && mouth >= 1 && mouth <= 3)
            balls_remove(row, balls.taken[k]);
        balls.lost[k] = 0;
    }
    if (m && balls.news[k]) {
        if (d->number != balls.number[k]) {           /* somebody took it */
            balls_remove(row, m);
            if (!row->watches) balls_tell(row, k, 0, 90);   /* the mole throws again by itself on seeing a dead rock, never on 0 */
            m = balls.mine[k] = 0;
        } else if (balls_free(row, m)) balls_launch(row, k, m);
    }
    balls.news[k] = 0;
    if (m && !balls_free(row, m)) {                   /* our Spyro has it, or it is gone */
        const int bitten = balls_alive(row, m);
        balls.taken[k] = bitten ? m : 0;
        m = balls.mine[k] = 0;
        if (bitten || !balls_far(d)) balls_claim(k, (uint16_t)(d->number + 1));
    }
    const uint32_t own = balls_find(row, d->dropper, m, 1);
    if (own) {
        const int lying = d->number && !(d->number & 1);
        const int same = lying && (!m || (balls.copied[k] && g_frame - balls.copied[k] < 90));
        if (m) balls_remove(row, m);
        balls.mine[k] = m = own;
        balls.copied[k] = 0;
        if (same) balls_launch(row, k, m);
        else {
            const uint32_t ai = psx_mod_read_word(m);
            balls_claim(k, (uint16_t)((d->number | 1) + 1));
            for (uint32_t c = 0; c < 3; ++c) d->pos[c] = rd(m + 12 + 4 * c);
            for (uint32_t c = 0; c < row->ai; ++c) d->ai[c] = psx_mod_read_byte(ai + c);
            d->turn = psx_mod_read_byte(m + 0x46);
            d->lies = 0;
        }
        balls.number[k] = d->number;
        balls_tell(row, k, m, 0);
    }
    if (m && !d->lies && psx_mod_read_byte(m + 0x48) == 0) {
        for (uint32_t c = 0; c < 3; ++c) d->pos[c] = rd(m + 12 + 4 * c);
        d->lies = 1;
    }
    /* A dropper too far to see the bite keeps waiting for a ball that is gone. */
    const uint32_t ai = psx_mod_read_word(balls_moby(d->dropper));
    const int away = d->number && !(d->number & 1) && balls_far(d);
    const uint32_t held = !m && !away && row->held && !row->watches && in_ram(ai) ? psx_mod_read_word(ai + row->held) : 0;
    if (held && !(balls_alive(row, held) && psx_mod_read_byte(held + 0x3A) == d->dropper)) balls_tell(row, k, 0, 90);
    if (!m && !away && d->number && !(d->number & 1) && !balls_find(row, d->dropper, 0, 0)) balls_copy(row, k);
}

static void balls_send(int k) {
    BallDrop* d = &balls.drop[k];
    d->tag = W_BALLS_MSG;
    d->level = balls.level;
    if (spyro_mp_net_send_msg(d, sizeof *d)) balls.dirty[k] = 0;
}

static void balls_receive(const uint8_t* msg, int from) {
    BallDrop in;
    memcpy(&in, msg, sizeof in);
    if (from == spyro_mp_net_my_slot() || in.level != balls.level || balls.base != g_base) return;
    for (int k = 0; k < balls.count; ++k) {
        BallDrop* d = &balls.drop[k];
        if (d->dropper != in.dropper) continue;
        const int16_t ahead = (int16_t)(in.number - d->number);
        if (!ahead && (in.number & 1) && in.by == d->by) d->spent |= in.spent;
        if (ahead < 0 || !in.number || (!ahead && in.by >= d->by)) return;
        if (!ahead && (d->number & 1) && d->by == spyro_mp_net_my_slot()) balls.lost[k] = 1;
        *d = in;
        balls.news[k] = 1;
        return;
    }
}

static void balls_clear(void) { memset(&balls, 0, sizeof balls); }

void balls_tick(const SpyroMpPeer* peers, int n) {
    const BallRow* row = balls_row(g_level);
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (!row || !g_base || g_count <= 0 || psx_mod_read_word(W_LEVEL_ADDR) != g_level || spyro_mp_net_my_slot() < 0) return;
    int company = 0;
    for (int i = 0; i < n; ++i) company |= peers[i].cur.level == g_level;
    if (balls.level != g_level) {
        balls_clear();
        balls.level = (uint8_t)g_level;
    }
    if (balls.base != g_base || tick < balls.tick) {  /* loaded, or back at a checkpoint */
        BallDrop was[BALLS_MAX];
        const int known = company ? balls.count : 0;
        memcpy(was, balls.drop, sizeof was);
        balls_clear();
        balls.level = (uint8_t)g_level;
        balls.base = g_base;
        for (int i = 0; i < g_count && i < 256 && balls.count < BALLS_MAX; ++i) {
            if (moby_type(balls_moby(i)) != row->dropper) continue;
            BallDrop* d = &balls.drop[balls.count++];
            d->dropper = (uint8_t)i;
            for (int k = 0; k < known; ++k) if (was[k].dropper == i) *d = was[k];
        }
    }
    balls.tick = tick;
    if (tick < 5) return;
    for (int k = 0; k < balls.count; ++k) {
        balls_dropper_tick(row, k);
        balls_stand(row, k, peers, n);
        if (company && balls.drop[k].number && (balls.dirty[k] || g_frame % 40 == (unsigned)k * 5)) balls_send(k);
    }
}

void balls_frame(const Frame* f) {
    if (f->slot < 0 || (f->level && f->level != balls.level)) balls_clear();
    if (f->state == 3) balls.base = 0;
}

int balls_on_receive(const Packet* p) {
    if (p->len != sizeof(BallDrop) || p->msg[0] != W_BALLS_MSG) return 0;
    balls_receive(p->msg, p->from);
    return 1;
}
