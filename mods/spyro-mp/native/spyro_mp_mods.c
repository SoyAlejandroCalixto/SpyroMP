/* mods/spyro-mp/native/spyro_mp_mods.c - everyone in a room uses the host's mods.
 *
 * The host offers the mods it has on. A guest compares them with its own and
 * with those it kept from other days, downloads the rest and asks the engine to
 * use that set and no other. The engine keeps them apart from the guest's mods
 * and gives those back when the guest leaves.
 *
 * A mod is a program, so the guest is asked before the first download. What a
 * mod keeps in data/ is never sent: it comes from the discs of each player. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "openpete_mod_api.h"
#include "spyro_mp_net.h"

extern const openpete_mod_api_t* g_mp_api;

enum { MODS_MOST = 64 };
static openpete_session_mod_t s_rows[MODS_MOST];
static uint8_t s_lacks[MODS_MOST];
static int s_n, s_stage, s_at, s_done, s_of, s_grown, s_in_use;
static int s_agreed;    /* in this room, the player said yes to its mods */

int spyro_mp_mods_stage(void) { return s_stage; }

void spyro_mp_mods_join(void) {
    s_stage = MODS_LIST;
    s_grown = 0;
    spyro_mp_net_mods_ask();
}

int spyro_mp_mods_progress(int* at, int* of) {
    *at = s_done + 1 < s_of ? s_done + 1 : s_of;
    *of = s_of;
    return s_grown;
}

int spyro_mp_mods_lacking(char names[3][24]) {
    int n = 0;
    for (int i = 0; i < s_n; ++i) {
        if (!s_lacks[i]) continue;
        if (n < 3) {
            snprintf(names[n], 24, "%s", s_rows[i].name);
            for (char* p = names[n]; *p; ++p) if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7E) *p = ' ';
        }
        ++n;
    }
    return n;
}

static void apply(openpete_mod_t* self) {
    s_stage = g_mp_api->session_mods_use(self, s_rows, s_n) == 0 ? MODS_APPLY : MODS_FAIL;
    s_in_use = 1;
}

static void get_next(openpete_mod_t* self) {
    while (s_at < s_n && !s_lacks[s_at]) ++s_at;
    if (s_at == s_n) { apply(self); return; }
    s_stage = spyro_mp_net_mod_get(s_at) == 0 ? MODS_GET : MODS_FAIL;
}

void spyro_mp_mods_accept(void) {
    s_agreed = 1;
    if (s_stage == MODS_ASK) s_stage = MODS_LIST;   /* read again, and now it goes on */
}

static void host_tick(openpete_mod_t* self) {
    static unsigned n;
    static int asked;
    if (spyro_mp_net_mods_wanted()) asked = 1;
    else if (!asked || n++ % 30u) return;       /* the host may turn one on or off later */
    const int count = g_mp_api->session_mods_offer(self, s_rows, MODS_MOST);
    if (count >= 0) spyro_mp_net_mods_offer(s_rows, count < MODS_MOST ? count : MODS_MOST);
}

void spyro_mp_mods_tick(openpete_mod_t* self, int joined, int title) {
    if (g_mp_api->api_version < 22u) { s_stage = joined ? MODS_READY : MODS_OFF; return; }
    if (!joined) {
        if (s_in_use) (void)g_mp_api->session_mods_use(self, NULL, -1);
        s_in_use = s_agreed = 0;
        s_stage = MODS_OFF;
        if (spyro_mp_net_is_host() && spyro_mp_net_my_slot() == 0) host_tick(self);
        return;
    }
    if (s_stage == MODS_LIST) {
        s_n = spyro_mp_net_mods_list(s_rows, MODS_MOST);
        if (s_n < 0) { s_n = 0; return; }
        if (s_n > MODS_MOST) { s_stage = MODS_FAIL; return; }
        s_of = s_at = s_done = 0;
        for (int i = 0; i < s_n; ++i) {
            const int have = g_mp_api->session_mods_have(self, &s_rows[i]);
            if (have < 0) { s_stage = MODS_FAIL; return; }
            s_lacks[i] = !have;
            s_of += !have;
        }
        g_mp_api->log(self, OP_MOD_LOG_INFO, "the host uses %d mods; %d to download", s_n, s_of);
        if (getenv("SPYRO_MP_MODS_YES")) s_agreed = 1;     /* tests */
        if (!s_of) apply(self);
        else if (s_agreed) get_next(self);
        else s_stage = title ? MODS_ASK : MODS_FAIL;        /* in a level nothing can be asked: out, and it is asked on the way in */
    } else if (s_stage == MODS_GET) {
        int chunks = 0;
        const int here = spyro_mp_net_mod_here(&chunks);
        static int last;
        if (chunks != last) { last = chunks; ++s_grown; }
        if (!here) return;
        s_rows[s_at].pack = spyro_mp_net_mod_pack();
        const int bad = g_mp_api->session_mods_store(self, &s_rows[s_at]) != 0;
        s_rows[s_at].pack = NULL;
        if (bad) { s_stage = MODS_FAIL; return; }
        ++s_done;
        ++s_at;
        get_next(self);
    } else if (s_stage == MODS_APPLY) {
        const int state = g_mp_api->session_mods_state(self);
        if (state) s_stage = state > 0 ? MODS_READY : MODS_FAIL;
    } else if (s_stage == MODS_READY && spyro_mp_net_mods_changed()) {
        g_mp_api->log(self, OP_MOD_LOG_INFO, "the host changed the mods of the room");
        spyro_mp_mods_join();
    }
}
