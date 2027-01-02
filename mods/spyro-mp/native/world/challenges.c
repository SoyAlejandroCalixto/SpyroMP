/* Spyro 2 multiplayer - the challenges that a level lists in its LevelModule.
 *
 * shared/challenge.c decides. This gives it the room and the network, so a level only says what
 * its player did and applies the answers (see LevelModule.challenges in level.h). */
#include "level.h"

Challenge g_challenge[W_CHALLENGES];
static const ChallengeDef* s_list;      /* whose challenges g_challenge holds */
static int s_slot;

static int count(void) { return g_here->n_challenges; }

void challenges_forget(void) { s_list = NULL; }

/* Before anything uses them in a tick. */
void challenges_open(int slot) {
    if (s_list == g_here->challenges && s_slot == slot) return;
    s_list = g_here->challenges;
    s_slot = slot;
    for (int k = 0; k < count(); ++k) challenge_init(&g_challenge[k], &s_list[k], slot);
}

int challenges_receive(const Packet* p) {
    if (p->msg[0] != 'c') return 0;
    for (int k = 0; s_list && k < count(); ++k)
        if (challenge_receive(&g_challenge[k], p->from, p->msg, p->len)) break;
    return 1;
}

/* After the messages, in any game state. */
void challenges_tick(uint32_t state) {
    static SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    if (!count() || !s_list) return;
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    ChallengeView v = { .frame = g_frame, .slot = s_slot, .present = 1u << s_slot };
    if (state == 3) v.dead |= 1u << s_slot;
    for (int i = 0; i < n; ++i) {
        if (peers[i].cur.level != g_level || peers[i].slot >= SPYRO_MP_MAX_PLAYERS) continue;
        v.present |= 1u << peers[i].slot;
        if (peers[i].cur.game_state == 3) v.dead |= 1u << peers[i].slot;
    }
    v.near = v.present;
    for (int k = 0; k < count(); ++k) {
        uint8_t msg[CHALLENGE_MSG_MAX];
        challenge_tick(&g_challenge[k], &v);
        const int len = challenge_pack(&g_challenge[k], msg);
        if (len) spyro_mp_net_send_msg(msg, len);
    }
}
