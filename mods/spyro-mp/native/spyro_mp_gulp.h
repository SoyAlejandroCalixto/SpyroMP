/* Gulp's Overlook. One client leads the fight: its Gulp, its pteros and what
 * they drop are the real ones, and it streams them. The others run the native
 * code between snapshots, but nothing is dropped or hatched there. The lead
 * follows the player nearest to Gulp and passes on when its holder dies,
 * pauses or leaves.
 * Dropped items live in different slots on each client, so they have an id.
 * Whoever launches an item leads it until it rests again, and only the hit
 * seen by that client counts. Taking a hit also takes the lead, so that no
 * older snapshot can give the life back. */
#define GU_HIT 0x10100000u        /* moby +0x18: the damage Gulp reacts to */
#define GU_SHOWN 0x70u            /* state 0x198 ignores: a bomb in someone else's mouth */
#define GU_NONE 0xFFu
#define GU_RELEASED 0x80u
enum { GU_ITEMS = 24, GU_PACK = 10, GU_BODY = 0x50, GU_MIND = 0x58, GU_PTERO_MIND = 0x30, GU_ITEM_MIND = 0x18 };
enum { GU_ROOM, GU_LIST, GU_WON };
enum { GU_EATING = 0xF, GU_DYING = 0x10 };
static const uint8_t gulp_pteros[3] = {1, 2, 4};

typedef struct {
    uint8_t tag, level, kind, heir;    /* heir: slot that should take the lead, or GU_NONE */
    uint16_t term, target;             /* target: id of the item Gulp is after, 0 = none */
    uint16_t ids[GU_ITEMS];            /* every item of the fight */
    uint8_t body[GU_BODY], mind[GU_MIND];
    struct { uint8_t body[GU_BODY], mind[GU_PTERO_MIND]; } ptero[3];
} GulpRoom;

typedef struct {
    uint16_t id;
    uint8_t by, gone;                  /* by: launcher, | GU_RELEASED once it rests */
    uint8_t body[GU_BODY], mind[GU_ITEM_MIND];
} GulpItem;

typedef struct {
    uint8_t tag, level, kind, n;
    GulpItem item[GU_PACK];
} GulpList;

typedef struct {
    uint16_t id;                       /* 0 = free entry */
    uint16_t type;
    uint32_t m;
    int32_t pos[3];                    /* where it was last */
    uint8_t by, busy;                  /* launcher; it was active on the last tick */
    unsigned seen, gone, released, ended; /* listed by the leader; removed here; rests; removed at its launcher's */
} GulpEntry;

static struct {
    uint32_t base, tick;
    uint8_t loaded, reload, lead, fresh_room, replay, known;
    int leader;                        /* slot we follow, or -1 */
    uint16_t term, count;
    unsigned since, heard;             /* we lead since; heard a leader (or loaded) at */
    int hp;
    unsigned won_until, win;           /* tell the others until; someone else won at */
    GulpRoom room;
    GulpEntry item[GU_ITEMS];
    struct { GulpItem it; int from; uint8_t fresh; } inbox[GU_ITEMS * 2];
    unsigned alive;                    /* slots playing here */
} gulp;

static int gulp_item_type(uint32_t t) {
    return t == 0x196 || t == 0x197 || t == 0x198 || t == 0x19E || t == 0x1BF;
}

static int gulp_active(void) {
    return s_base && s_level == W_GULP && s_count > 4 && moby_type(s_base) == 0x191 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_GULP && spyro_mp_net_my_slot() >= 0;
}

static int gulp_local(int i, uint32_t type) {
    return i == 0 || i == 1 || i == 2 || i == 4 || gulp_item_type(type);
}

/* ---- items ---- */

static GulpEntry* gulp_find(uint16_t id) {
    for (int k = 0; k < GU_ITEMS && id; ++k) if (gulp.item[k].id == id) return &gulp.item[k];
    return NULL;
}

static GulpEntry* gulp_at(uint32_t m) {
    for (int k = 0; k < GU_ITEMS && m; ++k)
        if (gulp.item[k].id && !gulp.item[k].gone && gulp.item[k].m == m) return &gulp.item[k];
    return NULL;
}

static int gulp_there(const GulpEntry* e) {
    return e->id && !e->gone && !gone_byte(e->m) && moby_type(e->m) == e->type;
}

static int gulp_other(uint8_t slot) {
    return slot < SPYRO_MP_MAX_PLAYERS && (int)slot != spyro_mp_net_my_slot() && (gulp.alive & (1u << slot));
}

/* Launched, carried or broken by someone, as opposed to lying there. */
static int gulp_busy(uint32_t m) {
    const uint32_t type = moby_type(m), s = psx_mod_read_byte(m + 0x48), ai = psx_mod_read_word(m);
    if (type == 0x19E) return in_ram(ai) && rd16(ai + 0xC) == 0xFFFF;
    if (type == 0x1BF) return s == 2;
    if (type == 0x198) return s >= 1 && s <= 5;
    return s && s < 0x61;
}

static void gulp_track(GulpEntry* e, uint16_t id, uint32_t m) {
    memset(e, 0, sizeof *e);
    e->id = id;
    e->m = m;
    e->type = (uint16_t)moby_type(m);
    e->by = GU_NONE;
    e->seen = s_frame;
    e->busy = (uint8_t)gulp_busy(m);
    for (int c = 0; c < 3; ++c) e->pos[c] = rd(m + 12 + 4 * (uint32_t)c);
}

static GulpEntry* gulp_free(void) {
    GulpEntry* old = NULL;
    for (int k = 0; k < GU_ITEMS; ++k) {
        GulpEntry* e = &gulp.item[k];
        if (!e->id) return e;
        if (e->gone && (!old || e->gone < old->gone)) old = e;
    }
    return old;
}

/* The level's spawn function. Only the leader's pteros and eggs produce
 * something; the native code copes with a full array, which is what the
 * others see. What Gulp himself throws stays local to each client. */
static void gulp_spawn(CPUState* cpu) {
    const uint32_t type = cpu->a0, parent = cpu->a1;
    const int ours = !gulp.replay && gulp.loaded && gulp_active() && gulp_item_type(type) && in_ram(parent) &&
                     (moby_type(parent) == 0x199 || moby_type(parent) == 0x19E);
    if (ours && !gulp.lead) { cpu->v0 = 0; return; }
    g_mp_api->base(cpu);
    const uint32_t m = cpu->v0;
    if (!in_ram(m) || gulp.replay) return;
    GulpEntry* e = gulp_at(m);         /* the slot of something that has just gone */
    if (e) e->gone = s_frame;
    if (!ours || !(e = gulp_free())) return;
    gulp.count = (uint16_t)((gulp.count + 1) & 0xFFF);
    if (!gulp.count) gulp.count = 1;
    gulp_track(e, (uint16_t)(spyro_mp_net_my_slot() << 12 | gulp.count), m);
}

/* Despawn walks the actor's bucket until it finds it. An actor that is not
 * there any more would keep it walking forever. */
static void gulp_despawn(CPUState* cpu) {
    const uint32_t m = cpu->a0;
    if (gulp_active() || ripto_active()) {
        if (!in_ram(m) || gone_byte(m)) return;
        const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
        if (bucket >= 0) {
            uint32_t v = psx_mod_read_word(psx_mod_read_word(W_BUCKETS) + 4u * (uint32_t)bucket);
            for (int n = 0; n < 4096 && in_ram(v) && v != m; ++n) v = psx_mod_read_word(v + 4);
            if (v != m) psx_mod_write_word(m + 0x34, psx_mod_read_word(m + 0x34) | 0xFFFFu);
        }
    }
    g_mp_api->base(cpu);
}

static uint32_t gulp_create(uint32_t type) {
    const uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!s_cpu || !in_ram(slot) || !in_ram(limit) || slot < psx_mod_read_word(W_ARRAY_END) ||
        slot >= limit - 4 * W_MOBY || psx_mod_read_word(W_SPAWN_FN_PTR) != W_GULP_SPAWN) return 0;
    const CPUState saved = *s_cpu;
    s_cpu->a0 = type;
    s_cpu->a1 = s_base + gulp_pteros[0] * W_MOBY;
    gulp.replay = 1;
    g_mp_api->call(s_cpu, W_GULP_SPAWN);
    gulp.replay = 0;
    const uint32_t m = s_cpu->v0;
    *s_cpu = saved;
    return in_ram(m) && in_ram(psx_mod_read_word(m)) ? m : 0;
}

static void gulp_remove(GulpEntry* e) {
    if (gulp_there(e) && s_cpu) {
        const uint32_t ai = psx_mod_read_word(e->m), mind = psx_mod_read_word(s_base);
        if (e->type == 0x197 && (int32_t)psx_mod_read_word(ai + 0x14) >= 0) {
            /* The sound of a rolling barrel, as at 0x8007541C. */
            const uint32_t voice = psx_mod_read_word(ai + 0x14);
            const CPUState saved = *s_cpu;
            s_cpu->a0 = e->m;
            s_cpu->a1 = voice;
            g_mp_api->call(s_cpu, 0x80050B74u);
            const uint32_t on = s_cpu->v0;
            *s_cpu = saved;
            if (on) {
                s_cpu->a0 = voice;
                g_mp_api->call(s_cpu, 0x80050A40u);
                *s_cpu = saved;
            }
        }
        if (in_ram(mind) && psx_mod_read_word(mind + 0x38) == e->m) {
            psx_mod_write_word(mind + 0x38, 0);
            if (psx_mod_read_byte(s_base + 0x48) == GU_EATING) wr16(mind + 0x32, 2);
        }
        despawn_spawned(e->m);
    }
    e->gone = s_frame;
}

/* ---- snapshots ---- */

static void gulp_copy(uint8_t* out, uint32_t from, int len) {
    for (int k = 0; k < len; ++k) out[k] = psx_mod_read_byte(from + (uint32_t)k);
}

/* The body of actor m, except its links and the hit it has just received. The
 * same animation keeps its own frame, or it would stutter with the network. */
static void gulp_wear(uint32_t m, const uint8_t* body, int same) {
    uint32_t pos[3], turn;
    int64_t far = 0;
    const int anim = same && psx_mod_read_byte(m + 0x3D) == body[0x3D - 8] && psx_mod_read_byte(m + 0x3C) == body[0x3C - 8];
    for (uint32_t off = 8; off < W_MOBY; off += 4) {
        uint32_t w;
        if (off == 0x18 || off == 0x34 || (off >= 12 && off < 0x18) || off == 0x44) continue;
        if (anim && (off == 0x3C || off == 0x40)) continue;
        memcpy(&w, body + off - 8, 4);
        psx_mod_write_word(m + off, w);
    }
    memcpy(pos, body + 4, sizeof pos);
    memcpy(&turn, body + 0x44 - 8, 4);
    for (int c = 0; c < 3; ++c) {
        const int64_t d = (int64_t)(int32_t)pos[c] - rd(m + 12 + 4 * (uint32_t)c);
        far += d * d;
    }
    if (far < 1024LL * 1024)
        for (int c = 0; c < 3; ++c) {
            const int32_t at = rd(m + 12 + 4 * (uint32_t)c);
            pos[c] = (uint32_t)(at + ((int32_t)pos[c] - at) / 2);
        }
    breeze_place(m, pos, turn);
}

static void gulp_send_room(uint8_t heir) {
    GulpRoom r;
    memset(&r, 0, sizeof r);
    r.tag = 'V';
    r.level = W_GULP;
    r.kind = GU_ROOM;
    r.heir = heir;
    r.term = gulp.term;
    int n = 0;
    for (int k = 0; k < GU_ITEMS; ++k) if (gulp_there(&gulp.item[k])) r.ids[n++] = gulp.item[k].id;
    const uint32_t ai = psx_mod_read_word(s_base);
    gulp_copy(r.body, s_base + 8, GU_BODY);
    gulp_copy(r.mind, ai, GU_MIND);
    const GulpEntry* e = gulp_at(psx_mod_read_word(ai + 0x38));
    if (e) r.target = e->id;
    for (int k = 0; k < 3; ++k) {
        const uint32_t m = s_base + gulp_pteros[k] * W_MOBY;
        gulp_copy(r.ptero[k].body, m + 8, GU_BODY);
        gulp_copy(r.ptero[k].mind, psx_mod_read_word(m), GU_PTERO_MIND);
    }
    spyro_mp_net_send_msg(&r, sizeof r);
}

static void gulp_send_items(int rest) {
    const uint8_t me = (uint8_t)spyro_mp_net_my_slot();
    GulpList l;
    memset(&l, 0, sizeof l);
    l.tag = 'V';
    l.level = W_GULP;
    l.kind = GU_LIST;
    for (int k = 0; k < GU_ITEMS; ++k) {
        const GulpEntry* e = &gulp.item[k];
        if (!e->id) continue;
        const int mine = e->by == me, released = e->released && s_frame - e->released < 20;
        if (!mine && !released && !(rest && gulp.lead && e->by == GU_NONE && !e->gone)) continue;
        GulpItem* it = &l.item[l.n];
        memset(it, 0, sizeof *it);
        it->id = e->id;
        it->by = mine ? me : released ? (uint8_t)(me | GU_RELEASED) : GU_NONE;
        it->gone = !gulp_there(e);
        if (it->gone && !mine) continue;
        if (!it->gone) {
            /* State 2 of a bomb throws it from the mouth of the local Spyro. */
            if (e->type == 0x198 && psx_mod_read_byte(e->m + 0x48) == 2) continue;
            gulp_copy(it->body, e->m + 8, GU_BODY);
            gulp_copy(it->mind, psx_mod_read_word(e->m), GU_ITEM_MIND);
        }
        if (++l.n == GU_PACK) {
            spyro_mp_net_send_msg(&l, sizeof l);
            l.n = 0;
        }
    }
    if (l.n) spyro_mp_net_send_msg(&l, (int)(4 + l.n * sizeof(GulpItem)));
}

static void gulp_receive(const uint8_t* msg, int len, int from) {
    if (len < 4 || from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == spyro_mp_net_my_slot()) return;
    if (msg[2] == GU_WON) { gulp.win = s_frame; return; }
    if (!gulp.loaded || gulp.reload) return;
    if (msg[2] == GU_LIST) {
        if (msg[3] > GU_PACK || len != (int)(4 + msg[3] * sizeof(GulpItem))) return;
        for (int k = 0; k < msg[3]; ++k) {
            GulpItem it;
            memcpy(&it, msg + 4 + k * sizeof it, sizeof it);
            int free = -1, at = -1;
            for (int j = 0; j < GU_ITEMS * 2 && at < 0; ++j) {
                if (gulp.inbox[j].fresh && gulp.inbox[j].it.id == it.id) at = j;
                else if (!gulp.inbox[j].fresh && free < 0) free = j;
            }
            if (at < 0) at = free;
            if (at < 0 || !it.id) continue;
            gulp.inbox[at].it = it;
            gulp.inbox[at].from = from;
            gulp.inbox[at].fresh = 1;
        }
        return;
    }
    if (msg[2] != GU_ROOM || len != sizeof(GulpRoom)) return;
    GulpRoom r;
    memcpy(&r, msg, sizeof r);
    if (gulp.lead) {
        if (r.term < gulp.term || (r.term == gulp.term && from > spyro_mp_net_my_slot())) return;
        gulp.lead = 0;
    } else if (r.term < gulp.term || (r.term == gulp.term && gulp.leader >= 0 && from > gulp.leader &&
                                      s_frame - gulp.heard < 45)) return;
    gulp.leader = from;
    gulp.term = r.term;
    gulp.heard = s_frame;
    gulp.room = r;
    gulp.fresh_room = 1;
}

/* ---- each tick, before the native update ---- */

static void gulp_take(uint16_t term) {
    gulp.lead = 1;
    gulp.leader = spyro_mp_net_my_slot();
    gulp.term = term;
    gulp.since = s_frame;
    gulp.fresh_room = 0;
}

static void gulp_load(void) {
    const unsigned won = gulp.reload ? gulp.won_until : 0, win = gulp.win;
    memset(&gulp, 0, sizeof gulp);
    gulp.won_until = won;
    gulp.win = win;
    gulp.loaded = 1;
    gulp.base = s_base;
    gulp.leader = -1;
    gulp.heard = s_frame;
    gulp.hp = (int16_t)rd16(psx_mod_read_word(s_base) + 0x4A);
}

static void gulp_apply_items(void) {
    const uint8_t me = (uint8_t)spyro_mp_net_my_slot();
    for (int j = 0; j < GU_ITEMS * 2; ++j) {
        if (!gulp.inbox[j].fresh) continue;
        gulp.inbox[j].fresh = 0;
        const GulpItem* it = &gulp.inbox[j].it;
        const int from = gulp.inbox[j].from, released = it->by != GU_NONE && (it->by & GU_RELEASED);
        const uint8_t by = it->by == GU_NONE || released ? GU_NONE : it->by;
        GulpEntry* e = gulp_find(it->id);
        if (it->by == GU_NONE && (gulp.lead || from != gulp.leader)) continue; /* only the leader's idle items */
        if (it->gone) {
            if (e && !e->gone && e->by != me && !e->ended) e->ended = s_frame;
            continue;
        }
        if (e && e->gone) continue;
        if (e && e->released && s_frame - e->released < 20) continue;
        if (e && e->by == me) {
            if (by == GU_NONE || by > me) continue;
            /* Two players took it at once. The lower slot keeps it, and ours becomes another one. */
            gulp.count = (uint16_t)((gulp.count + 1) & 0xFFF);
            e->id = (uint16_t)(me << 12 | (gulp.count ? gulp.count : ++gulp.count));
            e = NULL;
        }
        if (e && by == GU_NONE && !released && gulp_other(e->by)) continue; /* its launcher knows better */
        uint16_t type;
        memcpy(&type, it->body + 0x36 - 8, 2);
        if (!gulp_item_type(type)) continue;
        if (!e) {
            GulpEntry* room = gulp_free();
            const uint32_t m = room ? gulp_create(type) : 0;
            if (!m) continue;
            e = room;
            gulp_track(e, it->id, m);
        }
        if (!gulp_there(e) || e->type != type) continue;
        const uint32_t ai = psx_mod_read_word(e->m);
        uint8_t state = it->body[0x48 - 8];
        if (state >= 0xFD) continue;
        if (type == 0x198 && state == 1) state = GU_SHOWN;
        const int same = psx_mod_read_byte(e->m + 0x48) == state;
        gulp_wear(e->m, it->body, same);
        psx_mod_write_byte(e->m + 0x48, state);
        for (uint32_t off = 0; off < GU_ITEM_MIND; ++off)
            if (type != 0x197 || off < 0x14) psx_mod_write_byte(ai + off, it->mind[off]);
        e->by = by;
        e->busy = (uint8_t)gulp_busy(e->m);
        e->seen = s_frame;
        e->ended = 0;
    }
}

/* What the level did with the items since the last tick. */
static void gulp_watch_items(const Player* me) {
    const uint8_t slot = (uint8_t)me->slot;
    for (int k = 0; k < GU_ITEMS; ++k) {
        GulpEntry* e = &gulp.item[k];
        if (!e->id) continue;
        if (e->gone) {
            if (s_frame - e->gone > 90) memset(e, 0, sizeof *e);
            continue;
        }
        if (!gulp_there(e)) { e->gone = s_frame; continue; }
        const uint32_t m = e->m;
        for (int c = 0; c < 3; ++c) e->pos[c] = rd(m + 12 + 4 * (uint32_t)c);
        const int busy = gulp_busy(m);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (e->by != GU_NONE && e->by != slot && !gulp_other(e->by)) {
            e->by = GU_NONE;               /* its launcher died or left */
            if (state == GU_SHOWN) {
                uint32_t pos[3] = {(uint32_t)e->pos[0], (uint32_t)e->pos[1], (uint32_t)(e->pos[2] - 0x164)};
                breeze_place(m, pos, psx_mod_read_word(m + 0x44));
                psx_mod_write_byte(m + 0x48, 0);
                psx_mod_write_word(m + 0x4C, 0x40400040u | (psx_mod_read_word(m + 0x4C) & 0xFF00u));
            }
        }
        if (busy && !e->busy && e->by == GU_NONE) {
            const int64_t dx = (int64_t)me->x - e->pos[0], dy = (int64_t)me->y - e->pos[1];
            if ((e->type == 0x198 && state == 1) || dx * dx + dy * dy < 2500LL * 2500) {
                e->by = slot;
                e->released = 0;
            }
        } else if (!busy && e->by == slot) {
            e->by = GU_NONE;
            e->released = s_frame ? s_frame : 1;
        }
        e->busy = (uint8_t)busy;
        if (e->ended && s_frame - e->ended > 15) gulp_remove(e);
    }
}

/* Is the hit that Gulp is about to take from something another player launched? */
static int gulp_not_ours(void) {
    const GulpEntry* best = NULL;
    int64_t near = 4000LL * 4000;
    for (int k = 0; k < GU_ITEMS; ++k) {
        const GulpEntry* e = &gulp.item[k];
        if (!e->id || (e->gone ? s_frame - e->gone > 10 : !e->busy)) continue;
        int64_t d = 0;
        for (int c = 0; c < 3; ++c) {
            const int64_t v = (int64_t)e->pos[c] - rd(s_base + 12 + 4 * (uint32_t)c);
            d += v * v;
        }
        if (d < near) { near = d; best = e; }
    }
    return best && gulp_other(best->by);
}

static void gulp_apply_room(void) {
    const GulpRoom* r = &gulp.room;
    const uint32_t ai = psx_mod_read_word(s_base);
    const uint8_t state = r->body[0x48 - 8];
    gulp.fresh_room = 0;
    gulp.known = 1;
    for (int k = 0; k < GU_ITEMS; ++k) {
        GulpEntry* e = &gulp.item[k];
        if (!e->id || e->gone) continue;
        for (int j = 0; j < GU_ITEMS && r->ids[j]; ++j) if (r->ids[j] == e->id) { e->seen = s_frame; break; }
        if (e->by == GU_NONE && s_frame - e->seen > 20) gulp_remove(e);
    }
    for (int k = 0; k < 3; ++k) {
        const uint32_t m = s_base + gulp_pteros[k] * W_MOBY, mind = psx_mod_read_word(m);
        if (gone_byte(m) || r->ptero[k].body[0x40] >= 0xFD || !in_ram(mind)) continue;
        gulp_wear(m, r->ptero[k].body, psx_mod_read_byte(m + 0x48) == r->ptero[k].body[0x40]);
        for (uint32_t off = 0; off < GU_PTERO_MIND; ++off) psx_mod_write_byte(mind + off, r->ptero[k].mind[off]);
    }
    if (psx_mod_read_byte(s_base + 0x48) == GU_DYING || state >= 0xFD) return; /* the end plays here */
    gulp_wear(s_base, r->body, psx_mod_read_byte(s_base + 0x48) == state);
    /* +0 and the actors at +0x34 and +0x38 are ours. So is +0x2A, which counts
     * since Gulp ran over the local Spyro and keeps him flat meanwhile. */
    for (uint32_t off = 4; off < GU_MIND; ++off)
        if (off != 0x2A && (off < 0x34 || off >= 0x3C)) psx_mod_write_byte(ai + off, r->mind[off]);
    const GulpEntry* e = gulp_find(r->target);
    psx_mod_write_word(ai + 0x38, e && gulp_there(e) ? e->m : 0);
}

/* Gulp must not grab or swallow something that is not there. */
static void gulp_check_target(void) {
    const uint32_t ai = psx_mod_read_word(s_base), m = psx_mod_read_word(ai + 0x38);
    if (psx_mod_read_byte(s_base + 0x48) != GU_EATING || rd16(ai + 0x32) >= 2) return;
    if (in_ram(m) && !gone_byte(m) && gulp_item_type(moby_type(m))) return;
    psx_mod_write_word(ai + 0x38, 0);
    wr16(ai + 0x32, 2);
}

static void gulp_tick(const Player* me, const Player* others, int n_others) {
    const uint32_t ai = psx_mod_read_word(s_base), tick = psx_mod_read_word(W_LEVEL_TICK);
    if (!in_ram(ai)) return;
    if (!gulp.loaded || gulp.reload || gulp.base != s_base || tick < gulp.tick) gulp_load();
    gulp.tick = tick;
    gulp.alive = 0;
    unsigned rank = 0;
    for (int i = 0; i < n_others; ++i) {
        gulp.alive |= 1u << others[i].slot;
        if (others[i].slot < me->slot) ++rank;
    }
    int urgent = 0;
    const int hp = (int16_t)rd16(ai + 0x4A);
    uint8_t state = psx_mod_read_byte(s_base + 0x48);
    if (hp < gulp.hp && (state == 2 || state == GU_DYING)) {     /* a hit landed here */
        if (!gulp.lead) gulp_take((uint16_t)(gulp.term + 1));
        urgent = 1;
    }
    const int unknown = !n_others && !gulp.known;
    if (!gulp.lead && (unknown || s_frame - gulp.heard > 45 + 45 * rank)) {
        /* A fight we were in goes on. A fresh one gives way to any other. */
        gulp_take((uint16_t)(gulp.known ? gulp.term + 1 : 1));
        urgent = 1;
    }
    if (gulp.lead && gulp.term < 2 && psx_mod_read_word(ai + 0x50) && s_frame - gulp.since > 60) gulp.term = 2;

    gulp_watch_items(me);
    gulp_apply_items();
    if (gulp.fresh_room && !gulp.lead) {
        gulp_apply_room();
        if (gulp.room.heir == me->slot) {
            gulp_take((uint16_t)(gulp.term + 1));
            urgent = 1;
        }
    }
    state = psx_mod_read_byte(s_base + 0x48);

    if (gulp.win && s_frame - gulp.win < 1200 && state != GU_DYING && tick > 30) {
        /* The others beat him while we were down. The last hit, for the native end. */
        if (!gulp.lead) gulp_take((uint16_t)(gulp.term + 1));
        if (state != 2) {
            wr16(ai + 0x4A, 1);
            wr16(ai + 0x18, 0);
            psx_mod_write_byte(ai + 6, 1);
            psx_mod_write_word(ai + 0x50, 1);
            psx_mod_write_word(s_base + 0x18, GU_HIT);
        }
    } else if ((psx_mod_read_word(s_base + 0x18) & GU_HIT) && gulp_not_ours())
        psx_mod_write_word(s_base + 0x18, psx_mod_read_word(s_base + 0x18) & ~GU_HIT);
    if (state == GU_DYING) {
        gulp.won_until = s_frame + 1200;
        gulp.win = 0;
    }
    gulp_check_target();
    gulp.hp = (int16_t)rd16(ai + 0x4A);
    if (!n_others) return;

    uint8_t heir = GU_NONE;
    if (gulp.lead && s_frame - gulp.since > 45 && state != 2 && state != GU_EATING && state != GU_DYING) {
        const double gx = rd(s_base + 12), gy = rd(s_base + 16);
        double best = 0.5625 * ((me->x - gx) * (me->x - gx) + (me->y - gy) * (me->y - gy)); /* 3/4 of our distance */
        for (int i = 0; i < n_others; ++i) {
            const double d = (others[i].x - gx) * (others[i].x - gx) + (others[i].y - gy) * (others[i].y - gy);
            if (d < best) { best = d; heir = (uint8_t)others[i].slot; }
        }
    }
    if (gulp.lead && (urgent || s_frame % 4 == 0)) gulp_send_room(heir);
    if (s_frame % 3 == 0) gulp_send_items(s_frame % 9 == 0);
}

static void gulp_reload(void) {
    gulp.reload = 1;
    gulp.lead = 0;
}

/* Runs in every state and level: the winner is already watching the ending
 * while a player who was down loads the level again. */
static void gulp_always(uint32_t level, int slot) {
    if (slot < 0) { memset(&gulp, 0, sizeof gulp); return; }
    if (level && level != W_GULP && gulp.loaded) {
        const unsigned won = gulp.won_until;
        memset(&gulp, 0, sizeof gulp);
        gulp.won_until = won;
    }
    if (gulp.won_until > s_frame && s_frame % 20 == 0) {
        const uint8_t msg[4] = {'V', W_GULP, GU_WON, 0};
        spyro_mp_net_send_msg(msg, sizeof msg);
    }
    if (level && level != W_GULP) gulp.win = 0;
}
