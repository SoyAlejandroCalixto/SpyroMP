/* Spyro 2 multiplayer - conversations. Each one belongs to the player who started it. */
#include "level.h"

static uint32_t s_manual_talk;   /* NPC whose dialogue we asked for in this tick */

void talk_forget(void) { s_manual_talk = 0; }

/* The native check consumes AI +5 before StartDialog. Only remember a
 * successful Triangle request with no queued conversation. The game still
 * decides proximity, facing, eligibility and which dialogue to start. */
static void native_talk_check(CPUState* cpu) {
    const uint32_t npc = cpu->a0;
    if (g_here->on_talk_check && g_here->on_talk_check(cpu)) return;
    const uint32_t ai = in_ram(npc) && !(npc & 3) ? psx_mod_read_word(npc) : 0;
    const int manual = in_ram(ai) && in_ram(ai + 5) && !psx_mod_read_byte(ai + 5) &&
                       (psx_mod_read_word(0x800683A4u) & 0x10);
    g_mp_api->base(cpu);
    s_manual_talk = manual && cpu->v0 == 1 ? npc : 0;
    if (cpu->v0 == 1 && g_here->talk_started) g_here->talk_started(npc);
}

int talk_init(openpete_mod_t* self) {
    return g_mp_api->override_addr(self, 0x8003A98Cu, native_talk_check);
}

/* A streamed NPC can reach StartDialog (0x80015BE4) on every client.
 * A dialog is refused for a moby updated from another
 * player in the last W_TALK_REMOTE frames unless the local game accepted
 * a manual request or a known local reward. Returns 1 to refuse. */
#define W_TALK_NPC    0x80066F78u /* the moby of the open dialog */
#define W_TALK_REMOTE 300   /* 5 s: the talker sends nothing while its dialog is open */
int spyro_mp_world_refuse_dialog(uint32_t moby) {
    const int manual = s_manual_talk == moby;
    s_manual_talk = 0;
    if (!g_base || moby < g_base || (moby - g_base) % W_MOBY) return 0;
    const int i = (int)((moby - g_base) / W_MOBY);
    if (i >= g_setup) return 0;
    /* The answer to a Yes/No menu starts another dialog of the NPC we are
     * already talking to. Moneybags has taken the gems by then, so refusing
     * it would leave his menu open. */
    if (psx_mod_read_word(W_STATE_ADDR) == 1 && psx_mod_read_word(W_TALK_NPC) == moby) return 0;
    if (g_here->allow_dialog && g_here->allow_dialog(moby, i)) return 0;
    return !manual && g_applied_at[i] && g_frame - g_applied_at[i] <= W_TALK_REMOTE;
}
