/* The "?" jar of Skelos Badlands, Zephyr, Shady Oasis and Robotica Farms (type 0xCE). It
 * jumps to its next place each time it breaks, and the camera follows for whoever broke it.
 * Where it goes next is in its path (AI +0, halfword +2) and not in its AI
 * block, so streaming it cannot work. The others break theirs instead,
 * without the camera. AI: +0 path, +4 timer. States: 1 idle, 2 broken,
 * 3 and 4 coming back. */
#define W_JAR      0xCEu
#define W_JARS_MSG 'N'
enum { JAR_MAX = 4, JAR_BROKEN = 15 };

typedef struct {
    uint8_t tag, level;
    uint8_t breaks[JAR_MAX];   /* times each one was broken, JAR_BROKEN: for good */
} JarRoom;

static struct {
    JarRoom room;
    uint32_t base, tick;
    int count, moby[JAR_MAX];
    uint8_t quiet[JAR_MAX], dirty;
} jars;

static int jar_level(uint32_t level) { return level == W_SKELOS || level == W_ZEPHYR || level == W_SHADY || level == W_ROBOTICA; }

static void jar_send(void) {
    jars.room.tag = W_JARS_MSG;
    jars.room.level = (uint8_t)s_level;
    if (spyro_mp_net_send_msg(&jars.room, sizeof jars.room)) jars.dirty = 0;
}

static void jar_receive(const uint8_t* msg) {
    if (!s_base || !jar_level(s_level) || msg[1] != s_level) return;
    for (int k = 0; k < JAR_MAX; ++k)
        if (msg[2 + k] <= JAR_BROKEN && msg[2 + k] > jars.room.breaks[k]) jars.room.breaks[k] = msg[2 + k];
}

static void jar_one(int k) {
    const uint32_t m = s_base + (uint32_t)jars.moby[k] * W_MOBY;
    uint8_t done = JAR_BROKEN;
    if (!gone_byte(m)) {
        const uint32_t ai = psx_mod_read_word(m), path = in_ram(ai) ? psx_mod_read_word(ai) : 0;
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (!in_ram(path) || !state || state > 4) return;
        done = (uint8_t)(rd16(path + 2) / 2 + (state == 2));
        if (jars.quiet[k] && state == 4 && rd(ai + 4) >= 0x20) {
            psx_mod_write_byte(m + 0x4A, 0x1E); /* 0x8007B704 in Zephyr, without releasing the camera */
            psx_mod_write_byte(m + 0x48, 1);
        } else if (state == 1 && done < jars.room.breaks[k]) {
            jars.quiet[k] = 1;
            /* Idle and far away it is not updated: it would stay where it
             * is until the local player came close. 0xFF: at any distance. */
            psx_mod_write_byte(m + 0x4A, 0xFF);
            psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
        } else if (state == 1) jars.quiet[k] = 0;
    }
    if (done > jars.room.breaks[k]) {
        jars.room.breaks[k] = done;
        jars.dirty = 1;
    }
}

static void jar_tick(const SpyroMpPeer* peers, int n) {
    if (!jar_level(s_level)) return;
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (jars.base != s_base || tick < jars.tick) {
        int alone = 1;
        for (int i = 0; i < n; ++i) if (peers[i].cur.level == s_level) alone = 0;
        if (alone) memset(&jars.room, 0, sizeof jars.room);
        memset(jars.quiet, 0, sizeof jars.quiet);
        jars.base = s_base;
        jars.count = 0;
        for (int i = 0; i < s_count && jars.count < JAR_MAX; ++i)
            if (s_setup_type[i] == W_JAR) jars.moby[jars.count++] = i;
    }
    jars.tick = tick;
    if (tick < 5) return;
    for (int k = 0; k < jars.count; ++k) jar_one(k);
    if (n && jars.count && (jars.dirty || s_frame % 20 == 5)) jar_send();
}

/* The camera move belongs to a jar that someone else broke. The level's update
 * keeps its moby in s4 in Shady Oasis and Robotica Farms and in s5 in the others. */
int spyro_mp_world_quiet_camera(uint32_t s4, uint32_t s5) {
    if (!s_base || !jar_level(s_level)) return 0;
    const uint32_t moby = s_level == W_SHADY || s_level == W_ROBOTICA ? s4 : s5;
    for (int k = 0; k < jars.count; ++k)
        if (jars.quiet[k] && moby == s_base + (uint32_t)jars.moby[k] * W_MOBY) return 1;
    return 0;
}
