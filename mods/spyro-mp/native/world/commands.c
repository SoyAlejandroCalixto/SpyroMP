/* Spyro 2 multiplayer - the chat commands that act on the world, and the room's cheats.
 * The host sets which ones work. */
#include "level.h"

#define W_LEVEL_IDS   0x80064994u

static int teleport_enabled(void) {
    return spyro_mp_room_cheats() & MP_TELEPORT;
}

static void teleport_to(const Player* dest) {
    /* Release the previous area's scripted camera and re-enter normal follow. */
    psx_mod_write_word(W_SPYRO_ADDR, (uint32_t)dest->x);
    psx_mod_write_word(W_SPYRO_ADDR + 4, (uint32_t)dest->y);
    psx_mod_write_word(W_SPYRO_ADDR + 8, (uint32_t)dest->z);
    CPUState saved = *g_cpu;
    g_cpu->a0 = g_cpu->a1 = 0;
    g_mp_api->call(g_cpu, 0x8001F1E4u);
    g_cpu->a0 = 0;
    g_mp_api->call(g_cpu, 0x800216D8u);
    *g_cpu = saved;
}

static int named_slot(const SpyroMpPeer* peers, int n, const char* name) {
    int slot = -1;
    for (int i = 0; i < n; ++i) {
        if (_stricmp(peers[i].name, name)) continue;
        if (slot >= 0) return -2;
        slot = peers[i].slot;
    }
    return slot;
}

const Player* find_player(int slot, const Player* me, const Player* others, int n) {
    if (slot == me->slot) return me;
    for (int i = 0; i < n; ++i) if (others[i].slot == slot) return others + i;
    return NULL;
}

static void complete_level(int gems, int orbs) {
    if (!(spyro_mp_room_cheats() & MP_COMPLETE)) {
        spyro_mp_feedback(spyro_mp_tr("The host has disabled Complete Cmd."));
        return;
    }
    const unsigned n = psx_mod_read_word(W_LEVEL_INDEX);
    if (n >= 29 || psx_mod_read_byte(W_LEVEL_IDS + n) != g_level) {
        spyro_mp_feedback(spyro_mp_tr("Wait for the level to load."));
        return;
    }
    const unsigned target = 100u * psx_mod_read_byte(W_LEVEL_TARGET + n);
    const uint8_t flags = psx_mod_read_byte(W_ORB_TARGET + n);
    if ((!gems || !target) && (!orbs || !flags)) {
        spyro_mp_feedback(spyro_mp_tr("No matching collectibles in this level."));
        return;
    }
    if (gems && target) {
        const uint32_t addr = W_LEVEL_GEMS + 4 * n;
        if (speedway_level(g_level)) {
            speedway_merge_victories(1u << ((g_level - W_OCEAN) / 10));
        } else {
            /* Check the whole map before changing anything. Non-gem bits
             * can belong to local scripts such as Glimmer's tutorial. */
            unsigned sum = psx_mod_read_word(addr);
            for (int key = 0; key < W_GEM_KEYS; ++key) {
                if (g_gem_colour[key] == W_NO_COLOUR) continue;
                const uint32_t bits = W_GEM_BITS + W_GEM_BYTES * n + key / 8;
                if (!(psx_mod_read_byte(bits) & (1u << (key % 8))))
                    sum += psx_mod_read_byte(W_GEM_VALUES + g_gem_colour[key]);
            }
            if (sum != target) {
                spyro_mp_feedback(spyro_mp_tr("Gem map incomplete. Try re-entering the level."));
                return;
            }
            for (int key = 0; key < W_GEM_KEYS; ++key) collect_saved_gem(key);
        }
        if (psx_mod_read_word(addr) != target) {
            spyro_mp_feedback(spyro_mp_tr("Finish the current attempt first."));
            return;
        }
        send_bits();
    }
    if (orbs) merge_orbs(n, flags);
    if (gems && orbs && g_level % 10 >= 1 && g_level % 10 <= 4)
        psx_mod_write_byte(W_TALISMANS + n, 1);
    sync_talisman_total();
    send_progress();
    spyro_mp_feedback(spyro_mp_tr(gems && orbs ? "Level collectibles complete." :
                      gems ? "All level gems collected." : "All level orbs collected."));
}

void cheat_command(char* line, const Player* me, const Player* others, int n) {
    if (!strcmp(line, "/complete") || !strcmp(line, "/allgems") || !strcmp(line, "/allorbs")) {
        complete_level(strcmp(line, "/allorbs") != 0, strcmp(line, "/allgems") != 0);
        return;
    }
    char* args = strchr(line, ' ');
    if (!args) args = line + strlen(line);
    while (*args == ' ') ++args;
    size_t size = strlen(args);
    while (size && args[size - 1] == ' ') args[--size] = 0;
    if (!strncmp(line, "/speed", 6)) {
        if (!(spyro_mp_room_cheats() & MP_SPEED)) {
            spyro_mp_feedback(spyro_mp_tr("The host has disabled /speed."));
            return;
        }
        char* end;
        double value = strtod(args, &end);
        if (*end || !(value >= 0.1 && value <= 10)) {
            spyro_mp_feedback(spyro_mp_tr("Use /speed 0.1 to 10. Reset with /speed 1."));
            return;
        }
        spyro_mp_speed = value;
        char reply[64];
        snprintf(reply, sizeof reply, spyro_mp_tr("Speed %.4gx"), value);
        spyro_mp_feedback(reply);
        return;
    }
    if (!strncmp(line, "/ff", 3)) {
        if (!(spyro_mp_room_cheats() & MP_FLIGHT)) {
            spyro_mp_feedback(spyro_mp_tr("The host has disabled /ff."));
            return;
        }
        spyro_mp_free_flight = !spyro_mp_free_flight;
        spyro_mp_feedback(spyro_mp_tr(spyro_mp_free_flight ?
            "Free flight on. D-pad moves, Cross rises, Square sinks, R1 is faster. /ff again to land." :
            "Free flight off."));
        return;
    }
    if (!strncmp(line, "/fc", 3)) {
        if (!(spyro_mp_room_cheats() & MP_FREECAM)) {
            spyro_mp_feedback(spyro_mp_tr("The host has disabled /fc."));
            return;
        }
        const int on = !spyro_mp_freecam;
        spyro_mp_freecam_set(on);
        spyro_mp_feedback(spyro_mp_tr(spyro_mp_freecam != on ? "The camera is not available now." : on ?
            "Free camera on. WASD or left stick moves, mouse or right stick looks, Space or R1 rises, Shift or L1 sinks. /fc again to return." :
            "Free camera off."));
        return;
    }
    if (!teleport_enabled()) {
        spyro_mp_feedback(spyro_mp_tr("The host has disabled /tp."));
        return;
    }
    static SpyroMpPeer roster[SPYRO_MP_MAX_PLAYERS];
    const int count = spyro_mp_net_roster(roster, SPYRO_MP_MAX_PLAYERS);
    int src = me->slot, dst = named_slot(roster, count, args);
    if (!strcmp(args, "*")) {
        src = 255;
        dst = me->slot;
    } else if (dst == -1) {
        /* Try each boundary so names containing spaces also work. */
        for (char* p = args; *p; ++p) {
            if (*p != ' ') continue;
            *p = 0;
            int a = named_slot(roster, count, args), b = named_slot(roster, count, p + 1);
            *p = ' ';
            if (a < 0 || b < 0) continue;
            if (dst >= 0) { dst = -2; break; }
            src = a;
            dst = b;
        }
    }
    const Player* target = find_player(dst, me, others, n);
    if (!target || (src != 255 && !find_player(src, me, others, n))) {
        spyro_mp_feedback(spyro_mp_tr("Use unique names in this level. /tp NAME, /tp NAME NAME or /tp *"));
    } else if (src == me->slot) {
        teleport_to(target);
        spyro_mp_feedback(spyro_mp_tr("Teleported."));
    } else {
        const uint8_t msg[] = { 't', 'p', (uint8_t)g_level, (uint8_t)src, (uint8_t)dst };
        spyro_mp_feedback(spyro_mp_tr(spyro_mp_net_send_msg(msg, sizeof msg) ?
            "Teleport requested." : "Could not queue teleport."));
    }
}

void teleport_receive(const Packet* p) {
    const uint8_t* msg = p->msg;
    const Tick* t = p->tick;
    if (!t || msg[2] != g_level || (msg[3] != t->me->slot && (msg[3] != 255 || msg[4] != p->from)) ||
        !teleport_enabled() || !find_player(p->from, t->me, t->others, t->n_others)) return;
    /* Resolve only live slots. Never accept coordinates from a command. */
    const Player* dest = find_player(msg[4], t->me, t->others, t->n_others);
    if (dest) teleport_to(dest);
}

void cheats_frame(int slot) {
    if (slot < 0 || (spyro_mp_speed != 1 && !(spyro_mp_room_cheats() & MP_SPEED)))
        spyro_mp_speed = 1;
    if (slot < 0 || !(spyro_mp_room_cheats() & MP_FLIGHT)) spyro_mp_free_flight = 0;
    /* The camera's place means nothing in another level. */
    static uint32_t cam_level;
    const uint32_t level = psx_mod_read_word(W_LEVEL_ADDR);
    if (slot < 0 || !(spyro_mp_room_cheats() & MP_FREECAM) || level != cam_level) spyro_mp_freecam_set(0);
    cam_level = level;
    unlock_abilities(slot >= 0 ? spyro_mp_room_cheats() & MP_ABILITIES : spyro_mp_solo_abilities());
}
