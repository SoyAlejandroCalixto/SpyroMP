/* Spyro 2 multiplayer - network layer. See spyro_mp_net.h.
 *
 * Wire format (little-endian, UDP, one message per datagram):
 *   header  u32 magic 'S2MP', u8 type, u8 protocol version
 *   HELLO   client->host  name[16]
 *   WELCOME host->client  u8 slot, u8 max_players
 *   REJECT  host->client  u8 reason (1 = full, 2 = version)
 *   STATE   client->host  u32 seq, snapshot
 *   WORLD   host->client  u32 seq, u8 count, count x (u8 slot, snapshot)
 *   NAMES   host->client  u8 count, count x (u8 slot, name[16])
 *   BYE     either way
 * A client that is silent for TIMEOUT seconds is dropped; a client that hears
 * nothing from the host for TIMEOUT seconds says hello again.
 */
#include "spyro_mp_net.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
typedef SOCKET sock_t;
#  define SOCK_BAD INVALID_SOCKET
#  define sock_close closesocket
#else
#  include <arpa/inet.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
typedef int sock_t;
#  define SOCK_BAD (-1)
#  define sock_close close
#endif

namespace {

constexpr uint32_t kMagic = 0x504D3253u;   /* "S2MP" */
constexpr uint8_t kVersion = 1;
constexpr double kTimeout = 5.0;
constexpr double kSendInterval = 1.0 / 30.0;
constexpr int kWorldPerPacket = 16;        /* keeps a WORLD datagram under ~1.2 KB */

enum : uint8_t { HELLO = 1, WELCOME, REJECT, STATE, WORLD, NAMES, BYE };

struct Config {
    std::string mode = "off", address = "127.0.0.1", name = "Spyro";
    int port = 27542, max_players = 8;
};

struct Slot {
    bool used = false;
    sockaddr_storage addr{};
    socklen_t addr_len = 0;
    double last_heard = 0;
    SpyroMpPeer peer{};
    bool has_state = false;
};

std::mutex g_mu;
std::atomic<bool> g_started{false};
Config g_cfg;
SpyroMpSnapshot g_local{};
bool g_local_valid = false;
Slot g_slots[SPYRO_MP_MAX_PLAYERS];   /* host: everyone (0 = us); client: peers by slot */
int g_my_slot = -1;
std::string g_status = "off";

double now_s() {
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return duration<double>(steady_clock::now() - t0).count();
}

std::string exe_dir() {
#ifdef _WIN32
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string p(buf, n);
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    std::string p(buf, n > 0 ? (size_t)n : 0);
#endif
    size_t k = p.find_last_of("/\\");
    return k == std::string::npos ? "." : p.substr(0, k);
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n\""), b = s.find_last_not_of(" \t\r\n\"");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

Config load_config() {
    Config c;
    std::ifstream f(exe_dir() + "/multiplayer.ini");
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string v = line.substr(eq + 1);
        size_t hash = v.find_first_of("#;");   /* trailing comment */
        if (hash != std::string::npos) v.erase(hash);
        std::string k = trim(line.substr(0, eq));
        v = trim(v);
        if (k == "mode") c.mode = v;
        else if (k == "address") c.address = v;
        else if (k == "port") c.port = std::atoi(v.c_str());
        else if (k == "name") c.name = v;
        else if (k == "max_players") c.max_players = std::atoi(v.c_str());
    }
    if (const char* e = std::getenv("SPYRO_MP_MODE")) c.mode = e;
    if (const char* e = std::getenv("SPYRO_MP_ADDR")) c.address = e;
    if (const char* e = std::getenv("SPYRO_MP_PORT")) c.port = std::atoi(e);
    if (const char* e = std::getenv("SPYRO_MP_NAME")) c.name = e;
    if (const char* e = std::getenv("SPYRO_MP_MAX")) c.max_players = std::atoi(e);
    if (c.max_players < 1) c.max_players = 1;
    if (c.max_players > SPYRO_MP_MAX_PLAYERS) c.max_players = SPYRO_MP_MAX_PLAYERS;
    if (c.port <= 0 || c.port > 65535) c.port = 27542;
    return c;
}

/* ---- packet building ---------------------------------------------------- */
struct Buf {
    uint8_t d[1500];
    size_t n = 0;
    void u8(uint8_t v) { d[n++] = v; }
    void u16(uint16_t v) { std::memcpy(d + n, &v, 2); n += 2; }
    void u32(uint32_t v) { std::memcpy(d + n, &v, 4); n += 4; }
    void raw(const void* p, size_t k) { std::memcpy(d + n, p, k); n += k; }
    void head(uint8_t type) { u32(kMagic); u8(type); u8(kVersion); }
    void snap(const SpyroMpSnapshot& s) { u16(s.level); u16(s.game_state); raw(s.block, SPYRO_MP_BLOCK); }
};
constexpr size_t kSnapBytes = 4 + SPYRO_MP_BLOCK;

struct Reader {
    const uint8_t* d;
    size_t n, i = 0;
    bool ok(size_t k) const { return i + k <= n; }
    uint8_t u8() { return d[i++]; }
    uint16_t u16() { uint16_t v; std::memcpy(&v, d + i, 2); i += 2; return v; }
    uint32_t u32() { uint32_t v; std::memcpy(&v, d + i, 4); i += 4; return v; }
    void raw(void* p, size_t k) { std::memcpy(p, d + i, k); i += k; }
    void snap(SpyroMpSnapshot& s) { s.level = u16(); s.game_state = u16(); raw(s.block, SPYRO_MP_BLOCK); }
};

void push_snapshot(SpyroMpPeer& p, const SpyroMpSnapshot& s, double t, bool first) {
    p.prev = first ? s : p.cur;
    p.prev_time = first ? t : p.cur_time;
    p.cur = s;
    p.cur_time = t;
}

bool same_addr(const sockaddr_storage& a, const sockaddr_storage& b) {
    if (a.ss_family != b.ss_family) return false;
    if (a.ss_family == AF_INET) {
        auto& x = (const sockaddr_in&)a; auto& y = (const sockaddr_in&)b;
        return x.sin_port == y.sin_port && x.sin_addr.s_addr == y.sin_addr.s_addr;
    }
    auto& x = (const sockaddr_in6&)a; auto& y = (const sockaddr_in6&)b;
    return x.sin6_port == y.sin6_port && !std::memcmp(&x.sin6_addr, &y.sin6_addr, 16);
}

/* ---- the thread --------------------------------------------------------- */
void send_to(sock_t s, const Buf& b, const sockaddr_storage& a, socklen_t len) {
    sendto(s, (const char*)b.d, (int)b.n, 0, (const sockaddr*)&a, len);
}

void host_loop(sock_t s) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_slots[0].used = true;
        std::snprintf(g_slots[0].peer.name, SPYRO_MP_NAME_LEN, "%s", g_cfg.name.c_str());
        g_my_slot = 0;
    }
    double next_send = 0, next_names = 0;
    uint32_t seq = 0;
    for (;;) {
        fd_set rs; FD_ZERO(&rs); FD_SET(s, &rs);
        timeval tv{0, 5000};
        if (select((int)s + 1, &rs, nullptr, nullptr, &tv) > 0) {
            uint8_t pkt[1500];
            sockaddr_storage from{}; socklen_t flen = sizeof(from);
            int n = recvfrom(s, (char*)pkt, sizeof(pkt), 0, (sockaddr*)&from, &flen);
            Reader r{pkt, n > 0 ? (size_t)n : 0};
            if (r.ok(6) && r.u32() == kMagic) {
                uint8_t type = r.u8(), ver = r.u8();
                double t = now_s();
                std::lock_guard<std::mutex> lk(g_mu);
                int idx = -1;
                for (int i = 1; i < SPYRO_MP_MAX_PLAYERS; ++i)
                    if (g_slots[i].used && same_addr(g_slots[i].addr, from)) idx = i;
                if (type == HELLO) {
                    Buf b;
                    if (ver != kVersion) { b.head(REJECT); b.u8(2); send_to(s, b, from, flen); continue; }
                    if (idx < 0) {
                        for (int i = 1; i < g_cfg.max_players; ++i) if (!g_slots[i].used) { idx = i; break; }
                        if (idx < 0) { b.head(REJECT); b.u8(1); send_to(s, b, from, flen); continue; }
                        g_slots[idx] = Slot{};
                        g_slots[idx].used = true;
                        g_slots[idx].addr = from;
                        g_slots[idx].addr_len = flen;
                        g_slots[idx].peer.slot = (uint8_t)idx;
                        std::fprintf(stdout, "spyro-mp: player joined slot %d\n", idx);
                    }
                    if (r.ok(SPYRO_MP_NAME_LEN)) {
                        r.raw(g_slots[idx].peer.name, SPYRO_MP_NAME_LEN);
                        g_slots[idx].peer.name[SPYRO_MP_NAME_LEN - 1] = 0;
                    }
                    g_slots[idx].last_heard = t;
                    b.head(WELCOME); b.u8((uint8_t)idx); b.u8((uint8_t)g_cfg.max_players);
                    send_to(s, b, from, flen);
                    next_names = 0;
                } else if (idx >= 0 && type == STATE && r.ok(4 + kSnapBytes)) {
                    r.u32();
                    SpyroMpSnapshot snap; r.snap(snap);
                    push_snapshot(g_slots[idx].peer, snap, t, !g_slots[idx].has_state);
                    g_slots[idx].has_state = true;
                    g_slots[idx].last_heard = t;
                } else if (idx >= 0 && type == BYE) {
                    g_slots[idx].used = false;
                    std::fprintf(stdout, "spyro-mp: slot %d left\n", idx);
                }
            }
        }
        double t = now_s();
        if (t < next_send) continue;
        next_send = t + kSendInterval;
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_local_valid) {
            push_snapshot(g_slots[0].peer, g_local, t, !g_slots[0].has_state);
            g_slots[0].has_state = true;
        }
        int players = 1;
        for (int i = 1; i < SPYRO_MP_MAX_PLAYERS; ++i) {
            if (!g_slots[i].used) continue;
            if (t - g_slots[i].last_heard > kTimeout) {
                g_slots[i].used = false;
                std::fprintf(stdout, "spyro-mp: slot %d timed out\n", i);
                continue;
            }
            ++players;
        }
        ++seq;
        bool names = t >= next_names;
        if (names) next_names = t + 1.0;
        for (int dst = 1; dst < SPYRO_MP_MAX_PLAYERS; ++dst) {
            if (!g_slots[dst].used) continue;
            /* WORLD: everyone but the receiver, in packets of kWorldPerPacket */
            int list[SPYRO_MP_MAX_PLAYERS], cnt = 0;
            for (int i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i)
                if (i != dst && g_slots[i].used && g_slots[i].has_state) list[cnt++] = i;
            for (int off = 0; off < cnt; off += kWorldPerPacket) {
                int k = cnt - off < kWorldPerPacket ? cnt - off : kWorldPerPacket;
                Buf b; b.head(WORLD); b.u32(seq); b.u8((uint8_t)k);
                for (int j = 0; j < k; ++j) { b.u8((uint8_t)list[off + j]); b.snap(g_slots[list[off + j]].peer.cur); }
                send_to(s, b, g_slots[dst].addr, g_slots[dst].addr_len);
            }
            if (names) {
                Buf b; b.head(NAMES); size_t cpos = b.n; b.u8(0); uint8_t k = 0;
                for (int i = 0; i < SPYRO_MP_MAX_PLAYERS && b.n + 17 < sizeof(b.d); ++i)
                    if (g_slots[i].used) { b.u8((uint8_t)i); b.raw(g_slots[i].peer.name, SPYRO_MP_NAME_LEN); ++k; }
                b.d[cpos] = k;
                send_to(s, b, g_slots[dst].addr, g_slots[dst].addr_len);
            }
        }
        char st[96];
        std::snprintf(st, sizeof(st), "host :%d  %d/%d players", g_cfg.port, players, g_cfg.max_players);
        g_status = st;
    }
}

void client_loop(sock_t s, const sockaddr_storage& host, socklen_t hlen) {
    double next_send = 0, next_hello = 0, last_heard = -1e9;
    uint32_t seq = 0;
    bool joined = false;
    for (;;) {
        fd_set rs; FD_ZERO(&rs); FD_SET(s, &rs);
        timeval tv{0, 5000};
        if (select((int)s + 1, &rs, nullptr, nullptr, &tv) > 0) {
            uint8_t pkt[1500];
            sockaddr_storage from{}; socklen_t flen = sizeof(from);
            int n = recvfrom(s, (char*)pkt, sizeof(pkt), 0, (sockaddr*)&from, &flen);
            Reader r{pkt, n > 0 ? (size_t)n : 0};
            if (r.ok(6) && r.u32() == kMagic && same_addr(from, host)) {
                uint8_t type = r.u8(); r.u8();
                double t = now_s();
                last_heard = t;
                std::lock_guard<std::mutex> lk(g_mu);
                if (type == WELCOME && r.ok(2)) {
                    g_my_slot = r.u8();
                    int maxp = r.u8();
                    if (!joined) std::fprintf(stdout, "spyro-mp: joined as slot %d of %d\n", g_my_slot, maxp);
                    joined = true;
                } else if (type == REJECT && r.ok(1)) {
                    g_status = r.u8() == 1 ? "room is full" : "version mismatch";
                    joined = false;
                } else if (type == WORLD && r.ok(5)) {
                    r.u32();
                    int k = r.u8();
                    for (int j = 0; j < k && r.ok(1 + kSnapBytes); ++j) {
                        int slot = r.u8();
                        SpyroMpSnapshot snap; r.snap(snap);
                        if (slot >= SPYRO_MP_MAX_PLAYERS || slot == g_my_slot) continue;
                        Slot& sl = g_slots[slot];
                        if (!sl.used) { sl = Slot{}; sl.used = true; sl.peer.slot = (uint8_t)slot; }
                        push_snapshot(sl.peer, snap, t, !sl.has_state);
                        sl.has_state = true;
                        sl.last_heard = t;
                    }
                } else if (type == NAMES && r.ok(1)) {
                    int k = r.u8();
                    for (int j = 0; j < k && r.ok(1 + SPYRO_MP_NAME_LEN); ++j) {
                        int slot = r.u8();
                        char nm[SPYRO_MP_NAME_LEN]; r.raw(nm, SPYRO_MP_NAME_LEN); nm[SPYRO_MP_NAME_LEN - 1] = 0;
                        if (slot < SPYRO_MP_MAX_PLAYERS) std::memcpy(g_slots[slot].peer.name, nm, SPYRO_MP_NAME_LEN);
                    }
                }
            }
        }
        double t = now_s();
        if (joined && t - last_heard > kTimeout) {
            joined = false;
            std::lock_guard<std::mutex> lk(g_mu);
            for (auto& sl : g_slots) sl.used = false;
            g_status = "lost the host, retrying";
        }
        if (!joined && t >= next_hello) {
            next_hello = t + 1.0;
            Buf b; b.head(HELLO);
            char nm[SPYRO_MP_NAME_LEN] = {};
            std::snprintf(nm, sizeof(nm), "%s", g_cfg.name.c_str());
            b.raw(nm, sizeof(nm));
            send_to(s, b, host, hlen);
        }
        if (joined && t >= next_send) {
            next_send = t + kSendInterval;
            std::lock_guard<std::mutex> lk(g_mu);
            for (auto& sl : g_slots)
                if (sl.used && t - sl.last_heard > kTimeout) sl.used = false;
            if (g_local_valid) {
                Buf b; b.head(STATE); b.u32(++seq); b.snap(g_local);
                send_to(s, b, host, hlen);
            }
            int peers = 0;
            for (auto& sl : g_slots) peers += sl.used;
            char st[96];
            std::snprintf(st, sizeof(st), "joined %s:%d as slot %d, %d others",
                          g_cfg.address.c_str(), g_cfg.port, g_my_slot, peers);
            g_status = st;
        }
    }
}

void net_main() {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    const bool host = g_cfg.mode == "host";
    sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == SOCK_BAD) { g_status = "socket() failed"; return; }
    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    bind_addr.sin_port = htons(host ? (uint16_t)g_cfg.port : 0);
    if (bind(s, (sockaddr*)&bind_addr, sizeof(bind_addr)) != 0) {
        std::lock_guard<std::mutex> lk(g_mu);
        g_status = "cannot bind UDP port " + std::to_string(g_cfg.port);
        std::fprintf(stdout, "spyro-mp: %s\n", g_status.c_str());
        sock_close(s);
        return;
    }
    if (host) {
        std::fprintf(stdout, "spyro-mp: hosting on UDP %d, max %d players\n", g_cfg.port, g_cfg.max_players);
        host_loop(s);
        return;
    }
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    std::string port = std::to_string(g_cfg.port);
    if (getaddrinfo(g_cfg.address.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
        std::lock_guard<std::mutex> lk(g_mu);
        g_status = "cannot resolve " + g_cfg.address;
        return;
    }
    sockaddr_storage h{};
    std::memcpy(&h, res->ai_addr, res->ai_addrlen);
    socklen_t hlen = (socklen_t)res->ai_addrlen;
    freeaddrinfo(res);
    std::fprintf(stdout, "spyro-mp: joining %s:%d\n", g_cfg.address.c_str(), g_cfg.port);
    client_loop(s, h, hlen);
}

}  // namespace

extern "C" void spyro_mp_net_start(void) {
    if (g_started.exchange(true)) return;
    g_cfg = load_config();
    if (g_cfg.mode != "host" && g_cfg.mode != "join") {
        g_status = "off";
        return;
    }
    std::thread(net_main).detach();
}

extern "C" void spyro_mp_net_publish(const SpyroMpSnapshot* snap) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_local = *snap;
    g_local_valid = true;
}

extern "C" int spyro_mp_net_peers(SpyroMpPeer* out, int max) {
    std::lock_guard<std::mutex> lk(g_mu);
    int n = 0;
    for (int i = 0; i < SPYRO_MP_MAX_PLAYERS && n < max; ++i)
        if (i != g_my_slot && g_slots[i].used && g_slots[i].has_state) out[n++] = g_slots[i].peer;
    return n;
}

extern "C" double spyro_mp_net_now(void) { return now_s(); }

extern "C" void spyro_mp_net_status(char* out, int cap) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::snprintf(out, (size_t)cap, "%s", g_status.c_str());
}
