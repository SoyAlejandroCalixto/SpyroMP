/* Spyro 2 multiplayer - homeworld portals.
 *
 * Moneybags or an NPC opens a portal in its own script, on the client that
 * paid or talked: the portal's moby goes to state 0 and byte +0x40 of its
 * scenery record becomes the distance it is drawn at, in 1024 units. The
 * other clients would only repeat it at the next load. Send those bytes:
 *   u8 'Q', u8 n, u16 level, u32 moby array address, PORTALS bytes */
#include "level.h"

/* Moneybags or an NPC opens a portal in its own script, on the client that
 * paid or talked: the portal's moby goes to state 0 and byte +0x40 of its
 * scenery record becomes the distance it is drawn at, in 1024 units. The
 * other clients would only repeat it at the next load. Send those bytes. */
#define W_PORTAL_RECORDS 0x80066F00u
#define W_PORTAL_COUNT   0x80066FA8u

static int portal_scene(uint8_t* seen) {
    const uint32_t records = psx_mod_read_word(W_PORTAL_RECORDS), n = psx_mod_read_word(W_PORTAL_COUNT);
    memset(seen, 0, PORTALS);
    if (g_level != W_SUMMER_FOREST && g_level != W_AUTUMN_PLAINS && g_level != W_TUNDRA) return 0;
    if (!n || n > PORTALS || !in_ram(records) || !in_ram(records + n * PORTAL_BYTES)) return 0;
    for (uint32_t k = 0; k < n; ++k) seen[k] = psx_mod_read_byte(records + k * PORTAL_BYTES + 0x40);
    return (int)n;
}

void portal_tick(int n_others) {
    static uint8_t sent[PORTALS];
    uint8_t msg[PORTAL_LEN] = { 'Q' };
    const int n = portal_scene(msg + 8);
    if (!n || !n_others || (!memcmp(sent, msg + 8, PORTALS) && g_frame % W_SUMMARY)) return;
    msg[1] = (uint8_t)n;
    memcpy(msg + 2, &g_level, 2);
    memcpy(msg + 4, &g_base, 4);
    if (spyro_mp_net_send_msg(msg, sizeof msg)) memcpy(sent, msg + 8, PORTALS);
}

void portal_receive(const uint8_t* msg) {
    uint8_t mine[PORTALS];
    const int n = portal_scene(mine);
    if (!n || msg[1] != n || psx_mod_read_word(W_LEVEL_TICK) < 60) return;
    for (int k = 0; k < n; ++k) {
        const uint32_t record = psx_mod_read_word(W_PORTAL_RECORDS) + (uint32_t)k * PORTAL_BYTES;
        if (mine[k] || !msg[8 + k]) continue;
        for (int i = 0; i < g_count; ++i) {
            const uint32_t m = g_base + (uint32_t)i * W_MOBY;
            if (moby_type(m) != W_LEVEL_PORTAL || psx_mod_read_byte(m + 0x48) != 1 ||
                abs(rd(m + 0x0C) - rd(record + 0x18)) > 700 || abs(rd(m + 0x10) - rd(record + 0x1C)) > 700) continue;
            psx_mod_write_byte(m + 0x48, 0);
            psx_mod_write_byte(record + 0x40, msg[8 + k]);
            /* Two speedways are opened by an NPC, who keeps it in a table
             * entry without a price that merge_payments leaves alone. */
            const uint8_t to = psx_mod_read_byte(record + 0x42);
            if (to == W_OCEAN) wr16(W_PAY_TABLE + 4u * 31 + 2, 1);
            if (to == W_METRO) wr16(W_PAY_TABLE + 4u * 32 + 2, 1);
            fprintf(stdout, "spyro-mp: portal to level %u opened by another player\n", to);
            fflush(stdout);
        }
    }
}
