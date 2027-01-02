/* Spyro 2 multiplayer - tests and diagnostics.
 *
 * Debug server: {"cmd":"mod_cmd","name":"world","args":"status"}
 * Tests with a second instance (no debug server): SPYRO_MP_WORLD_LOG=<file>
 * appends the status and the positions of the objects listed in
 * SPYRO_MP_WORLD_WATCH (comma-separated indexes) once a second; in that
 * test mode it also obeys "world tp <x> <y> <z>" sent from another instance
 * (message 'T': puts our Spyro there). */
#include "level.h"

static volatile int s_test_gem;

/* Sunny Beach plates run locally. Each client reports the plates its own
 * Spyro stands on; a remote press holds the receiver's native plate down. */
int g_plate_n;
uint8_t g_plate_permanent, g_plate_latched;
uint8_t g_plate_sent;
unsigned g_shot_sent, g_shot_recv;
FILE* g_test_log;

static int test_mode(void) {
    static int v = -1;
    if (v < 0) { const char* e = getenv("SPYRO_MP_WORLD_LOG"); v = e && *e; }
    return v;
}

int test_mode_log(void) { return g_test_log != NULL; }

void test_log_line(const char* s) { if (g_test_log) { fprintf(g_test_log, "%s\n", s); fflush(g_test_log); } }

void debug_log(void) {
    static FILE* f;
    static int tried, watch[8], n_watch;
    if (!tried) {
        tried = 1;
        const char* path = getenv("SPYRO_MP_WORLD_LOG");
        if (path && *path) g_test_log = f = fopen(path, "w");
        const char* w = getenv("SPYRO_MP_WORLD_WATCH");
        while (w && *w && n_watch < 8) {
            watch[n_watch++] = atoi(w);
            w = strchr(w, ',');
            if (w) ++w;
        }
    }
    if (!f || g_frame % 60) return;
    const uint32_t level_index = psx_mod_read_word(W_LEVEL_INDEX);
    const int level_gems = level_index < W_LEVELS ? rd(W_LEVEL_GEMS + 4u * level_index) : 0;
    fprintf(f, "gems=%d/%d/%d s%u r%u ", rd(W_TOTAL_GEMS), rd(0x80067660u), level_gems, g_gems_sent, g_gems_recv);
    fprintf(f, "collected=%d bits=%08x ", rd(W_COLLECT_SUM), psx_mod_read_word(W_COLLECTED));
    fprintf(f, "snap n%u big%u rms%.0f max%.0f ", g_snap_n, g_snap_big, g_snap_n ? sqrt((double)g_snap_sum / g_snap_n) : 0.0, sqrt((double)g_snap_max));
    fprintf(f, "prog idol=%d orbs2=%02x tal2=%u total gems=%d orbs=%u r%u m%u ", rd(W_LEVEL_GEMS + 8), psx_mod_read_byte(W_LEVEL_ORBS + 2),
            psx_mod_read_byte(W_TALISMANS + 2), rd(W_TOTAL_GEMS), psx_mod_read_byte(W_TOTAL_ORBS), g_prog_recv, g_prog_merged);
    fprintf(f, "sum s%u r%u g%u desp s%u a%u ", g_sum_sent, g_sum_recv, g_sum_gems, g_desp_sent, g_desp_applied);
    fprintf(f, "dyn s%u r%u pay m%u glimmer=%u drops=%u ", g_dyn_sent, g_dyn_recv, g_pay_merged,
            rd16(W_PAY_TABLE + 4 * 3 + 2), g_drop_spawned);
    fprintf(f, "anim s%u r%u setup=%d shot s%u r%u plates=%d sent=%02x latched=%02x ", g_anim_sent, g_anim_recv, g_setup - g_count,
            g_shot_sent, g_shot_recv, g_plate_n, g_plate_sent, g_plate_latched);
    fprintf(f, "bits s%u r%u m%u visited=%08x idx=%d ", g_bits_sent, g_bits_recv, g_bits_merged, psx_mod_read_word(W_VISITED),
            rd(W_LEVEL_INDEX));
    fprintf(f, "f=%u level=%u mobys=%d sent=%u recv=%u applied=%u gone s/r/a=%u/%u/%u", g_frame, g_level, g_count,
            g_stat_sent, g_stat_recv, g_stat_applied, g_gone_sent, g_gone_recv, g_gone_applied);
    for (int i = 0; i < n_watch; ++i)
        if (g_base && watch[i] < g_count) {
            const uint32_t m = g_base + (uint32_t)watch[i] * W_MOBY;
            fprintf(f, " [%d p%08x %d,%d,%d s%u a%u k%u]", watch[i], psx_mod_read_word(m), rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14),
                    g_sent_n[watch[i]], g_applied_n[watch[i]], g_kept_n[watch[i]]);
        }
    fputc('\n', f);
    fflush(f);
}

void debug_reset(void) { s_test_gem = 0; }

void debug_gem_tick(void) {
    if (!s_test_gem) return;
    const int g = s_test_gem - 1;
    s_test_gem = 0;
    if (g < g_count && moby_type(g_base + (uint32_t)g * W_MOBY) == 1 && !gem_picked(g_base + (uint32_t)g * W_MOBY)) pick_gem(g);
}

void debug_teleport_receive(const uint8_t* msg) {
    if (!test_mode()) return;
    for (int k = 0; k < 3; ++k) {
        uint32_t w; memcpy(&w, msg + 1 + 4 * k, 4);
        psx_mod_write_word(W_SPYRO_ADDR + 4u * (uint32_t)k, w);
    }
}

/* SPYRO_MP_TEST_PAY=<entry> (tests): pays that Moneybags entry 600 ticks into gameplay */
void debug_pay_tick(void) {
    static int entry = -2;
    static unsigned frames;
    if (entry == -2) {
        const char* e = getenv("SPYRO_MP_TEST_PAY");
        entry = e && *e ? atoi(e) : -1;
        if (entry >= 0) { fprintf(stdout, "spyro-mp test: will pay Moneybags entry %d\n", entry); fflush(stdout); }
    }
    if (entry < 0 || entry >= W_PAYMENTS || ++frames != 600) return;
    const uint32_t e = W_PAY_TABLE + 4u * (uint32_t)entry;
    const uint32_t price = rd16(e), total = psx_mod_read_word(W_TOTAL_GEMS);
    wr16(e + 2, 1);
    psx_mod_write_word(W_TOTAL_GEMS, total > price ? total - price : 0);
    /* and a spawned gem: the first moby past the fixed array stands in */
    const uint32_t m = g_base + (uint32_t)g_count * W_MOBY;
    spyro_mp_world_add_gem(m);
    spyro_mp_world_anim_changed(1, 0xFC, 0);   /* and Glimmer's bridge, as a terrain animation */
    fprintf(stdout, "spyro-mp test: paid Moneybags entry %d (%u gems), flag now %u; spawned gem colour %u\n", entry, price,
            rd16(e + 2), psx_mod_read_byte(m + 0x49));
    fflush(stdout);
}

int spyro_mp_world_command(const char* args, char* reply, int cap) {
    int n = snprintf(reply, (size_t)cap, "level=%u base=%08x mobys=%d sent=%u msgs recv=%u objects applied=%u gone s/r/a=%u/%u/%u summary s/r=%u/%u gems=%u despawn s/a=%u/%u progress s/r/merged=%u/%u/%u spawned gems s/r=%u/%u payments merged=%u",
                     g_level, g_base, g_count, g_stat_sent, g_stat_recv, g_stat_applied, g_gone_sent, g_gone_recv, g_gone_applied,
                     g_sum_sent, g_sum_recv, g_sum_gems, g_desp_sent, g_desp_applied,
                     g_prog_sent, g_prog_recv, g_prog_merged, g_dyn_sent, g_dyn_recv, g_pay_merged);
    int32_t tp[3];
    int gem;   /* "gem <i>": count gem i as picked up by another player (tests) */
    if (args && sscanf(args, "gem %d", &gem) == 1) s_test_gem = gem + 1;
    if (args && sscanf(args, "tp %d %d %d", &tp[0], &tp[1], &tp[2]) == 3) {
        uint8_t msg[13] = {'T'};
        memcpy(msg + 1, tp, 12);
        spyro_mp_net_send_msg(msg, sizeof(msg));
    }
    int i;   /* "watch <i> <j> ...": per-object sent/applied/kept counts */
    const char* a = args && !strncmp(args, "watch", 5) ? args + 5 : 0;
    while (a && sscanf(a, "%d", &i) == 1 && n < cap - 48) {
        if (i >= 0 && i < g_count)
            n += snprintf(reply + n, (size_t)(cap - n), " [%d s%u a%u k%u]", i, g_sent_n[i], g_applied_n[i], g_kept_n[i]);
        while (*a == ' ') ++a;
        while (*a && *a != ' ') ++a;
    }
    return 0;
}
