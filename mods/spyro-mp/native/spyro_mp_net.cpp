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
 *   BYE     either way (host closes the game, client leaves)
 *   PUNCH   host->joiner  (empty; opens the host's NAT towards a joiner)
 *   MSG     either way    u8 from slot, u16 len, payload (game messages:
 *                         the host relays a client's MSG to everyone else)
 *   CARDREQ client->host  u16 count, count x u16 chunk (of the host's card)
 *   CARD    host->client  u16 chunk, u16 chunks (low byte) and active file + 1 (high byte), kCardChunk bytes
 *   MODREQ  client->host  u8 mod (0xFF: the list), u16 count, count x u16 chunk (of its pack)
 *   MODINFO host->client  u16 revision, u8 index, u8 count, id[64], name[64], same[65], sum[65], u32 size;
 *                         only the first four bytes when there is none
 *   MODDATA host->client  u16 revision, u8 mod, u16 chunk, kCardChunk bytes (fewer in the last)
 * NAMES ends with the u16 revision of the host's mods.
 *
 * Mods: everyone uses the host's. A guest asks for the list before it enters and
 * for the packs it lacks; spyro_mp_mods.c decides and hands them to the engine.
 *
 * Save data: Join to Server requests the host's memory card 1 (128 KB, asked chunk by chunk
 * until complete); the emulation thread installs it as a read-only image in
 * memory. The local card is restored only once the game has returned to the
 * title, so a change of room settings cannot re-enable saving remote progress.
 * A silent client is dropped. A client disconnected during gameplay must
 * return to the title before reconnecting to a new host game.
 *
 * Rooms: with `room = <key>` in multiplayer.ini, players meet through the
 * room finder Worker (repository SpyroWorker) instead of an IP. The host
 * registers its port there and holds a WebSocket to it; the Worker hands each joiner the
 * host's public address (or its LAN address when both share a public IP) and
 * tells the host who is joining, so both send first and their NATs let the
 * other in. Each also asks its own router for a port (UPnP), so that nobody has
 * to set anything up. Game data never goes through the Worker.
 */
#include "spyro_mp_net.h"
extern "C" {
#include "spyro_mp_save.h"
#include "spyro_mp_text.h"
}

extern "C" {
/* Card access goes through the mod API, which is legal only in tick context
 * (spyro_mp.c implements these on the game thread). */
int spyro_mp_card_copy(uint8_t* dst);                      /* 0 = ok */
int spyro_mp_card_bind(const char* path, const uint8_t* image);
}

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <random>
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
#  include <winhttp.h>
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
constexpr uint8_t kVersion = 16;  /* shared challenges */
constexpr double kTimeout = 5.0;
constexpr double kSendInterval = 1.0 / 30.0;
constexpr int kWorldPerPacket = 3;         /* entries in one WORLD datagram, checked below kSnapBytes */

enum : uint8_t { HELLO = 1, WELCOME, REJECT, STATE, WORLD, NAMES, BYE, PUNCH, MSG, CARDREQ, CARD, MODREQ, MODINFO, MODDATA };

constexpr const char* kDefaultServer = "https://spyroworker.soyalejandrocalixto.workers.dev";
constexpr double kPunchFor = 10.0;         /* seconds the host keeps punching a joiner */

struct Config {
    std::string mode = "off", address = "127.0.0.1", name = "Spyro";
    std::string room, server = kDefaultServer;
    int port = 27542, max_players = 8;
};

struct Slot {
    bool used = false;
    sockaddr_storage addr{};
    socklen_t addr_len = 0;
    double last_heard = 0;
    SpyroMpPeer peer{};
    bool has_state = false;
    uint32_t seq = 0;
};

std::mutex g_mu;
std::atomic<bool> g_guest_exit{false};
Config g_cfg;
SpyroMpSnapshot g_local{};
bool g_local_valid = false;
Slot g_slots[SPYRO_MP_MAX_PLAYERS];   /* host: everyone (0 = us); client: peers by slot */
int g_my_slot = -1;
sock_t g_host_socket = SOCK_BAD;    /* under g_mu, owned by host_loop */
std::string g_status = "off";
std::string g_room_status;   /* room finder state, shown before g_status */
std::deque<std::string> g_notices;   /* messages for the player, not shown yet */
std::string g_last_notice;

/* Under g_mu. Retries repeat the same news: show it once. */
void notice(const std::string& text) {
    if (text == g_last_notice) return;
    g_last_notice = text;
    g_notices.push_back(text);
}

/* Game messages (spyro_mp_net_send_msg / recv_msg), under g_mu. */
struct Msg { int from; std::vector<uint8_t> data; };
std::deque<Msg> g_out, g_in;
constexpr size_t kMsgQueue = 256;
constexpr uint8_t kChat = 0xfe, kChatAck = 0xff;
struct ChatPending {
    std::vector<uint8_t> data;
    uint16_t waiting;
    double retry, expiry;
};
std::deque<ChatPending> g_chat_pending;
std::deque<SpyroMpChatLine> g_chat;
std::deque<uint32_t> g_chat_seen[SPYRO_MP_MAX_PLAYERS];
double g_chat_last[SPYRO_MP_MAX_PLAYERS]{};
uint32_t g_chat_id;
char g_command[SPYRO_MP_CHAT_CAP]{};

double now_s();

bool valid_chat(const char* body, size_t n) {
    if (!n || n >= SPYRO_MP_CHAT_CAP) return false;
    int chars = 0;
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = body[i];
        if (c < 32 || c == 127) return false;
        if ((c & 0xc0) != 0x80) ++chars;
    }
#ifdef _WIN32
    return chars <= 200 && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body, (int)n, nullptr, 0) > 0;
#else
    return chars <= 200;
#endif
}

void add_chat(const char* name, const char* text, size_t n, double t) {
    SpyroMpChatLine line{};
    std::snprintf(line.name, sizeof line.name, "%s", *name ? name : "Spyro");
    std::memcpy(line.text, text, n);
    line.time = t;
    if (g_chat.size() == SPYRO_MP_CHAT_LINES) g_chat.pop_front();
    g_chat.push_back(line);
}

void reset_chat() {
    g_command[0] = 0;
    g_chat.clear();
    g_chat_pending.clear();
    for (int i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i) {
        g_chat_seen[i].clear();
        g_chat_last[i] = -1;
    }
}

void pump_chat(double t) {
    for (auto it = g_chat_pending.begin(); it != g_chat_pending.end();) {
        if (!it->waiting || t >= it->expiry) it = g_chat_pending.erase(it);
        else {
            if (t >= it->retry && g_out.size() < kMsgQueue) {
                g_out.push_back(Msg{g_my_slot, it->data});
                it->retry = t + 0.30;
            }
            ++it;
        }
    }
}

/* Card transfer (see the header comment). Under g_mu. */
constexpr int kCardSize = 128 * 1024;
constexpr int kCardChunk = 1024;
constexpr int kCardChunks = kCardSize / kCardChunk;
std::vector<uint8_t> g_card(kCardSize);        /* joiner: what arrived; host: last export */
std::vector<bool> g_card_have(kCardChunks);
int g_card_file = -1;
int g_card_count = 0;                          /* joiner: chunks in */
double g_card_exported = -1e9;                 /* host: when g_card was exported */
std::atomic<int> g_card_state{0};              /* 0 no gate, 1 waiting, 2 complete, 3 loaded */
std::atomic<bool> g_card_offer{false};
std::atomic<bool> g_card_wanted{false};             /* host: a joiner asked for the card */

/* The host's mods (see the header comment). Under g_mu. */
struct Mod { openpete_session_mod_t row{}; std::vector<uint8_t> pack; };
constexpr size_t kModInfo = 4 + 64 + 64 + 65 + 65 + 4;
constexpr int kModWindow = 20;                 /* chunks asked for at once, every 40 ms */
std::vector<Mod> g_mods;                       /* host: what it offers; guest: what it was told */
std::vector<bool> g_mods_told;                 /* guest: the rows that arrived */
int g_mods_rev = 0, g_mods_seen = 0;           /* of g_mods; guest: the last the host named */
bool g_mods_offered = false;                   /* host: g_mods is filled in */
bool g_mods_listed = false;                    /* guest: g_mods is complete */
bool g_mods_ask = false;                       /* guest: the list is wanted */
std::atomic<bool> g_mods_wanted{false};        /* host: a guest asked for the list */
int g_mod_get = -1, g_mod_got = 0;             /* guest: the pack on its way, and its chunks here */
std::vector<double> g_mod_asked;               /* when each chunk was asked for; < 0 = here */

int mod_chunks(uint32_t size) { return (int)((size + kCardChunk - 1) / kCardChunk); }

void push_in(int from, const uint8_t* d, size_t n) {
    if (n && (d[0] == kChat || d[0] == kChatAck)) {
        if (n < 5 || from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == g_my_slot) return;
        uint32_t id;
        std::memcpy(&id, d + 1, sizeof id);
        if (d[0] == kChatAck) {
            if (n != 6 || d[5] != g_my_slot) return;
            for (auto& pending : g_chat_pending)
                if (!std::memcmp(pending.data.data() + 1, d + 1, sizeof id))
                    pending.waiting &= ~(1u << from);
            return;
        }
        const char* body = reinterpret_cast<const char*>(d + 5);
        if (!valid_chat(body, n - 5)) return;
        auto& seen = g_chat_seen[from];
        if (std::find(seen.begin(), seen.end(), id) == seen.end()) {
            const double t = now_s();
            if (t - g_chat_last[from] < 0.65) return;
            g_chat_last[from] = t;
            if (seen.size() == 64) seen.pop_front();
            seen.push_back(id);
            add_chat(g_slots[from].peer.name, body, n - 5, t);
        }
        if (g_out.size() < kMsgQueue) {
            std::vector<uint8_t> ack(d, d + 5);
            ack[0] = kChatAck;
            ack.push_back((uint8_t)from);
            g_out.push_back(Msg{g_my_slot, std::move(ack)});
        }
        return;
    }
    if (g_in.size() >= kMsgQueue) g_in.pop_front();
    g_in.push_back(Msg{from, std::vector<uint8_t>(d, d + n)});
}

/* Restart (spyro_mp_net_restart): every thread notes the generation it was
 * started in and leaves when it changes; g_threads counts the ones still
 * running, so the next session starts only after the last one is gone. */
std::atomic<int> g_gen{0};
std::atomic<int> g_threads{0};
struct ThreadMark {
    ThreadMark() { ++g_threads; }
    ~ThreadMark() { --g_threads; }
};
/* Sleep up to secs; false as soon as a restart begins. */
bool nap(double secs, int gen) {
    for (double t = 0; t < secs; t += 0.1) {
        if (g_gen != gen) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return g_gen == gen;
}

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

/* The settings the mod read from its config.toml (spyro_mp_net_configure);
 * without them multiplayer.ini next to the executable is read. */
Config g_given;
bool g_given_set = false;

Config load_config() {
    Config c;
    if (g_given_set) c = g_given;
    std::ifstream f;
    if (!g_given_set) f.open(exe_dir() + "/multiplayer.ini");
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
        else if (k == "room") c.room = v;
        else if (k == "server") c.server = v;
    }
    if (const char* e = std::getenv("SPYRO_MP_MODE")) c.mode = e;
    if (const char* e = std::getenv("SPYRO_MP_ADDR")) c.address = e;
    if (const char* e = std::getenv("SPYRO_MP_PORT")) c.port = std::atoi(e);
    if (const char* e = std::getenv("SPYRO_MP_NAME")) c.name = e;
    if (const char* e = std::getenv("SPYRO_MP_MAX")) c.max_players = std::atoi(e);
    if (const char* e = std::getenv("SPYRO_MP_ROOM")) c.room = e;
    if (const char* e = std::getenv("SPYRO_MP_SERVER")) c.server = e;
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
    void snap(const SpyroMpSnapshot& s) {
        u16(s.level); u16(s.game_state); raw(s.block, SPYRO_MP_BLOCK); raw(s.shadow, SPYRO_MP_SHADOW);
        raw(s.sparx, SPYRO_MP_SPARX); raw(s.flame, SPYRO_MP_FLAME); u32(s.frame); u32(s.attack_id);
        u8(s.attack); u8(s.in_water); u8(s.can_hit); u8(s.interactions); u8(s.effect); u8(s.cheats); u8(s.visible);
        raw(s.item, SPYRO_MP_ITEM); u16(s.item_index); raw(s.colour, sizeof s.colour); u32(s.look); raw(s.pose, sizeof s.pose);
    }
};
constexpr size_t kSnapBytes = 31 + 3 * SPYRO_MP_COLOURS + SPYRO_MP_ITEM + SPYRO_MP_BLOCK + SPYRO_MP_SHADOW + SPYRO_MP_SPARX + SPYRO_MP_FLAME;
static_assert(11 + kWorldPerPacket * (1 + kSnapBytes) <= 1400, "a WORLD datagram would be split on the way");

struct Reader {
    const uint8_t* d;
    size_t n, i = 0;
    bool ok(size_t k) const { return i + k <= n; }
    uint8_t u8() { return d[i++]; }
    uint16_t u16() { uint16_t v; std::memcpy(&v, d + i, 2); i += 2; return v; }
    uint32_t u32() { uint32_t v; std::memcpy(&v, d + i, 4); i += 4; return v; }
    void raw(void* p, size_t k) { std::memcpy(p, d + i, k); i += k; }
    void snap(SpyroMpSnapshot& s) {
        s.level = u16(); s.game_state = u16(); raw(s.block, SPYRO_MP_BLOCK); raw(s.shadow, SPYRO_MP_SHADOW);
        raw(s.sparx, SPYRO_MP_SPARX); raw(s.flame, SPYRO_MP_FLAME); s.frame = u32(); s.attack_id = u32();
        s.attack = u8(); s.in_water = u8(); s.can_hit = u8(); s.interactions = u8(); s.effect = u8(); s.cheats = u8(); s.visible = u8();
        raw(s.item, SPYRO_MP_ITEM); s.item_index = u16(); raw(s.colour, sizeof s.colour); s.look = u32(); raw(s.pose, sizeof s.pose);
    }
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

/* ---- room finder (HTTPS to the Worker) -------------------------------- */
std::string json_escape(const std::string& v) {
    std::string o;
    for (char ch : v) {
        if (ch == '"' || ch == '\\') o += '\\';
        if ((unsigned char)ch >= 0x20) o += ch;
    }
    return o;
}

/* Value of "name" in a flat JSON object: a string or a number, as text. */
std::string json_get(const std::string& j, const char* name) {
    std::string k = std::string("\"") + name + "\":";
    size_t i = j.find(k);
    if (i == std::string::npos) return "";
    i += k.size();
    if (i < j.size() && j[i] == '"') {
        size_t e = j.find('"', i + 1);
        return e == std::string::npos ? "" : j.substr(i + 1, e - i - 1);
    }
    size_t e = j.find_first_of(",}]", i);
    return j.substr(i, e == std::string::npos ? std::string::npos : e - i);
}

#ifdef _WIN32
/* POST body (or GET when body is empty) to a URL; returns the response body,
 * whatever its status, or "" on any failure. */
std::string http_url(const std::string& url, const std::string& body, const wchar_t* hdr, DWORD proxy, int timeout) {
    std::wstring wurl(url.begin(), url.end());
    URL_COMPONENTS uc{}; uc.dwStructSize = sizeof(uc);
    wchar_t host[256], upath[1024];
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = upath; uc.dwUrlPathLength = 1024;
    wchar_t extra[1024]; uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 1024;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) return "";
    std::wstring full = std::wstring(upath, uc.dwUrlPathLength) + std::wstring(extra, uc.dwExtraInfoLength);
    std::string out;
    HINTERNET ses = WinHttpOpen(L"spyro-mp/1", proxy, nullptr, nullptr, 0);
    HINTERNET con = ses ? WinHttpConnect(ses, std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0) : nullptr;
    HINTERNET req = con ? WinHttpOpenRequest(con, body.empty() ? L"GET" : L"POST", full.c_str(), nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                        : nullptr;
    if (req) WinHttpSetTimeouts(req, timeout, timeout, timeout, timeout);
    if (req && WinHttpSendRequest(req, body.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : hdr, body.empty() ? 0 : (DWORD)-1L,
                                  (void*)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD n = 0;
        while (out.size() < 1u << 20 && WinHttpQueryDataAvailable(req, &n) && n) {
            std::string chunk(n, '\0'); DWORD got = 0;
            if (!WinHttpReadData(req, &chunk[0], n, &got) || !got) break;
            out.append(chunk.data(), got);
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    return out;
}
#else
std::string http_url(const std::string&, const std::string&, const wchar_t*, unsigned long, int) { return ""; }
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 0
#define WINHTTP_ACCESS_TYPE_NO_PROXY 0
/* Rooms are Windows-only for now: Linux players run the Windows build under
 * Wine/Proton. A native Linux build still plays by direct IP. */
#endif

/* The same to the room service. */
std::string http(const std::string& path, const std::string& body) {
    return http_url(g_cfg.server + path, body, L"Content-Type: application/json\r\n", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, 5000);
}

/* This machine's LAN IPv4 (the interface towards the internet), or "". */
std::string lan_ip() {
    sock_t t = socket(AF_INET, SOCK_DGRAM, 0);
    if (t == SOCK_BAD) return "";
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &a.sin_addr);
    std::string ip;
    if (connect(t, (sockaddr*)&a, sizeof(a)) == 0) {
        sockaddr_in me{}; socklen_t len = sizeof(me);
        char buf[INET_ADDRSTRLEN] = {};
        if (getsockname(t, (sockaddr*)&me, &len) == 0 && inet_ntop(AF_INET, &me.sin_addr, buf, sizeof(buf))) ip = buf;
    }
    sock_close(t);
    return ip;
}

/* How this socket is seen from the Internet, "a.b.c.d:port", or "" when no
 * answer comes. The Worker only sees the address of the HTTP request, which can
 * be IPv6, and the port the router picked for the game is not the local one.
 * Asks Cloudflare's STUN server (RFC 5389); before the loops own the socket. */
std::string public_address(sock_t s) {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo("stun.cloudflare.com", "3478", &hints, &res) != 0 || !res) return "";
    uint8_t ask[20] = {0, 1, 0, 0, 0x21, 0x12, 0xA4, 0x42};
    std::random_device rnd;
    for (int i = 8; i < 20; ++i) ask[i] = (uint8_t)rnd();
    std::string out;
    for (int tries = 0; tries < 3 && out.empty(); ++tries) {
        sendto(s, (const char*)ask, sizeof(ask), 0, res->ai_addr, (socklen_t)res->ai_addrlen);
        const double until = now_s() + 0.4;
        while (out.empty() && now_s() < until) {
            fd_set rs; FD_ZERO(&rs); FD_SET(s, &rs);
            timeval tv{0, 50000};
            if (select((int)s + 1, &rs, nullptr, nullptr, &tv) <= 0) continue;
            uint8_t d[1500];
            const int n = recvfrom(s, (char*)d, sizeof(d), 0, nullptr, nullptr);
            if (n < 20 || d[0] != 1 || d[1] != 1 || std::memcmp(d + 4, ask + 4, 16)) continue;
            for (int i = 20; i + 4 <= n;) {
                const int type = d[i] << 8 | d[i + 1], len = d[i + 2] << 8 | d[i + 3];
                if (type == 0x0020 && len >= 8 && i + 12 <= n && d[i + 5] == 1) {
                    char text[32];
                    std::snprintf(text, sizeof(text), "%d.%d.%d.%d:%d", d[i + 8] ^ 0x21, d[i + 9] ^ 0x12, d[i + 10] ^ 0xA4,
                                  d[i + 11] ^ 0x42, (d[i + 6] << 8 | d[i + 7]) ^ 0x2112);
                    out = text;
                    break;
                }
                i += 4 + ((len + 3) & ~3);
            }
        }
    }
    freeaddrinfo(res);
    return out;
}
std::string g_public;   /* of this session's socket; set before its threads start, then settle_address */

/* ---- the player's router (UPnP) ----------------------------------------
 * Punching needs both routers to keep a socket's outside port. With a port that
 * either router forwards to the game, any router on the other side will do.
 * Most home routers give one to a program that asks: find the router (SSDP),
 * read where its WANIPConnection service listens and call AddPortMapping. The
 * port only leads to the game and is given back at the end of the session.
 * SPYRO_MP_UPNP=0 turns this off; a URL is taken as the router's description. */
bool to_addr(const std::string& ip, int port, sockaddr_storage& out, socklen_t& len);
struct Router { std::string control, service; };

/* Text between <name> and </name>, from position at on. */
std::string xml_get(const std::string& x, const std::string& name, size_t at = 0) {
    const size_t a = x.find("<" + name + ">", at);
    if (a == std::string::npos) return "";
    const size_t b = a + name.size() + 2, e = x.find("</" + name + ">", b);
    return e == std::string::npos ? "" : trim(x.substr(b, e - b));
}

/* The router's description URL. Only a device on this network counts, and only
 * for a URL of its own. */
std::string find_router(const std::string& lan) {
    if (const char* e = std::getenv("SPYRO_MP_UPNP")) return std::strncmp(e, "http://", 7) ? "" : e;
    sockaddr_storage me{}, group{};
    socklen_t len = 0;
    if (lan.empty() || !to_addr(lan, 0, me, len) || !to_addr("239.255.255.250", 1900, group, len)) return "";
    sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == SOCK_BAD) return "";
    std::string found;
    const in_addr via = ((sockaddr_in&)me).sin_addr;
    if (!bind(s, (sockaddr*)&me, len) && !setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (const char*)&via, sizeof(via))) {
        const std::string ask = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\n"
                                "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n";
        const double start = now_s();
        double next = 0;
        while (found.empty() && now_s() - start < 2.0) {
            if (now_s() >= next) {
                next = now_s() + 0.7;
                sendto(s, ask.data(), (int)ask.size(), 0, (sockaddr*)&group, len);
            }
            fd_set rs; FD_ZERO(&rs); FD_SET(s, &rs);
            timeval tv{0, 50000};
            if (select((int)s + 1, &rs, nullptr, nullptr, &tv) <= 0) continue;
            char d[2048], who[INET_ADDRSTRLEN] = {};
            sockaddr_in from{}; socklen_t flen = sizeof(from);
            const int n = recvfrom(s, d, sizeof(d), 0, (sockaddr*)&from, &flen);
            if (n <= 0 || !inet_ntop(AF_INET, &from.sin_addr, who, sizeof(who))) continue;
            const std::string text(d, (size_t)n);
            std::string low = text;
            for (char& ch : low) ch = (char)std::tolower((unsigned char)ch);
            size_t a = low.find("\nlocation:");
            if (a == std::string::npos) continue;
            a += 10;
            const std::string url = trim(text.substr(a, text.find_first_of("\r\n", a) - a));
            if (url.rfind("http://" + std::string(who) + ":", 0) == 0 || url.rfind("http://" + std::string(who) + "/", 0) == 0) found = url;
        }
    }
    sock_close(s);
    return found;
}

bool read_router(const std::string& url, Router& out) {
    const std::string x = http_url(url, "", L"", WINHTTP_ACCESS_TYPE_NO_PROXY, 2000);
    const std::string base = url.substr(0, url.find('/', 7));
    for (size_t at = x.find("<service>"); at != std::string::npos; at = x.find("<service>", at + 1)) {
        const std::string type = xml_get(x, "serviceType", at), control = xml_get(x, "controlURL", at);
        if (type.find(":WANIPConnection:") == std::string::npos && type.find(":WANPPPConnection:") == std::string::npos) continue;
        if (control.empty() || (control.rfind("http://", 0) == 0 && control.rfind(base + "/", 0))) continue;
        out.service = type;
        out.control = control.rfind("http://", 0) == 0 ? control : base + (control[0] == '/' ? "" : "/") + control;
        return true;
    }
    return false;
}

std::string router_call(const Router& r, const std::string& action, const std::string& args) {
    const std::string body = "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + action + " xmlns:u=\"" +
                             r.service + "\">" + args + "</u:" + action + "></s:Body></s:Envelope>";
    const std::string hdr = "Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" + r.service + "#" + action + "\"\r\n";
    return http_url(r.control, body, std::wstring(hdr.begin(), hdr.end()).c_str(), WINHTTP_ACCESS_TYPE_NO_PROXY, 2000);
}

/* Forward outside port `port` to this game for an hour, or for good on routers
 * that know nothing else. */
bool add_port(const Router& r, const std::string& lan, int inside, int port) {
    for (const char* lease : {"3600", "0"}) {
        const std::string a = router_call(r, "AddPortMapping",
            "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(port) + "</NewExternalPort><NewProtocol>UDP</NewProtocol>"
            "<NewInternalPort>" + std::to_string(inside) + "</NewInternalPort><NewInternalClient>" + lan + "</NewInternalClient>"
            "<NewEnabled>1</NewEnabled><NewPortMappingDescription>SpyroMP</NewPortMappingDescription><NewLeaseDuration>" +
            lease + "</NewLeaseDuration>");
        if (a.find("AddPortMappingResponse") != std::string::npos) return true;
        if (xml_get(a, "errorCode") != "725") return false;
    }
    return false;
}

std::atomic<int> g_router_done{0};   /* 1 = router_main has given its answer */
std::string g_router_address;        /* the forwarded address, "a.b.c.d:port", or "" (g_mu) */

/* Hold a port of the router, leading to this one, while the session lasts. */
void router_main(int inside, int gen) {
    ThreadMark mark;
    const std::string lan = lan_ip();
    const std::string url = find_router(lan);
    Router r;
    int port = 0;
    if (!url.empty() && read_router(url, r)) {
        for (int i = 0; i < 4 && !port && g_gen == gen; ++i)   /* another PC at home may hold the first */
            if (inside + i < 65536 && add_port(r, lan, inside, inside + i)) port = inside + i;
        const std::string ip = port ? xml_get(router_call(r, "GetExternalIPAddress", ""), "NewExternalIPAddress") : "";
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_gen == gen && !ip.empty()) g_router_address = ip + ":" + std::to_string(port);
    }
    std::fprintf(stdout, "spyro-mp: router: %s\n", port ? "port open" : url.empty() ? "no answer" : "refused the port");
    g_router_done = 1;
    while (port && nap(1800, gen)) add_port(r, lan, inside, port);
    if (port) router_call(r, "DeletePortMapping", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(port) +
                                                  "</NewExternalPort><NewProtocol>UDP</NewProtocol>");
}

/* Give the router up to 4 s to answer, then settle this session's address. */
void settle_address(int gen) {
    for (int i = 0; i < 40 && !g_router_done && nap(0.1, gen); ++i) {}
    /* A forwarded port is of use only if the router itself faces the Internet:
     * with a second one in front, STUN sees another address. */
    std::lock_guard<std::mutex> lk(g_mu);
    const size_t n = g_router_address.find(':');
    if (n != std::string::npos && (g_public.empty() || g_public.compare(0, n + 1, g_router_address, 0, n + 1) == 0))
        g_public = g_router_address;
}

struct Punch { sockaddr_storage addr{}; socklen_t len = 0; double until = 0; };
std::vector<Punch> g_punch;   /* host: joiners to open the NAT to (g_mu) */

bool to_addr(const std::string& ip, int port, sockaddr_storage& out, socklen_t& len) {
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip.c_str(), &a.sin_addr) != 1) return false;
    std::memset(&out, 0, sizeof(out));
    std::memcpy(&out, &a, sizeof(a));
    len = sizeof(a);
    return true;
}


/* Value-escaped joiner from a pushed or polled JSON object: start punching it. */
void punch_joiner(const std::string& obj, double t) {
    Punch pu;
    if (!to_addr(json_get(obj, "ip"), std::atoi(json_get(obj, "port").c_str()), pu.addr, pu.len)) return;
    pu.until = t + kPunchFor;
    for (auto& q : g_punch) if (same_addr(q.addr, pu.addr)) { q.until = pu.until; return; }
    g_punch.push_back(pu);
}

std::string url_escape(const std::string& v) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char ch : v) {
        if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') o += (char)ch;
        else { o += '%'; o += hex[ch >> 4]; o += hex[ch & 15]; }
    }
    return o;
}

#ifdef _WIN32
/* Host: hold a WebSocket to the room; the Worker pushes each join at once and
 * the open socket keeps the room alive, so there is no polling. Returns false
 * if the socket could not be opened. */
#ifdef _WIN32
HINTERNET g_ws;   /* the host's open socket, so a restart can close it (g_mu) */
#endif
bool ws_session(const std::string& token, int gen) {
    std::string url = g_cfg.server + "/ws?key=" + url_escape(g_cfg.room) + "&token=" + token;
    std::wstring wurl(url.begin(), url.end());
    URL_COMPONENTS uc{}; uc.dwStructSize = sizeof(uc);
    wchar_t host[256], upath[1024], extra[1024];
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = upath; uc.dwUrlPathLength = 1024;
    uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 1024;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) return false;
    std::wstring full = std::wstring(upath, uc.dwUrlPathLength) + std::wstring(extra, uc.dwExtraInfoLength);
    HINTERNET ses = WinHttpOpen(L"spyro-mp/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    HINTERNET con = ses ? WinHttpConnect(ses, std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0) : nullptr;
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", full.c_str(), nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                        : nullptr;
    HINTERNET ws = nullptr;
    if (req) WinHttpSetTimeouts(req, 5000, 5000, 5000, 0);   /* the socket itself waits for pushes */
    if (req && WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) &&
        WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD code = 0, len = sizeof(code);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &code, &len, WINHTTP_NO_HEADER_INDEX);
        if (code == 101) ws = WinHttpWebSocketCompleteUpgrade(req, 0);
    }
    if (req) WinHttpCloseHandle(req);
    if (!ws) {
        if (con) WinHttpCloseHandle(con);
        if (ses) WinHttpCloseHandle(ses);
        return false;
    }
    bool current;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        current = g_gen == gen;
        if (current) {
            g_ws = ws;
            g_room_status = "room \"" + g_cfg.room + "\" open";
        }
    }
    if (!current) {
        WinHttpWebSocketClose(ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
        WinHttpCloseHandle(ws);
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        return false;
    }
    /* A ping a minute keeps NATs and proxies from closing the idle socket;
     * the Worker answers it without waking up. */
    std::atomic<bool> alive{true};
    std::thread pinger([&] {
        for (int i = 0; alive; ++i) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            if (i % 50 == 49 && WinHttpWebSocketSend(ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, (void*)"ping", 4))
                break;
        }
    });
    char buf[1024];
    std::string msg;
    for (;;) {
        DWORD got = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
        if (WinHttpWebSocketReceive(ws, buf, sizeof(buf), &got, &type) != NO_ERROR) break;
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) break;
        msg.append(buf, got);
        if (type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE)
            continue;
        if (msg.find("\"joiner\"") != std::string::npos) {
            std::lock_guard<std::mutex> lk(g_mu);
            punch_joiner(msg, now_s());
        }
        msg.clear();
    }
    alive = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_ws == ws) g_ws = nullptr;
    }
    WinHttpWebSocketClose(ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
    pinger.join();
    WinHttpCloseHandle(ws);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return true;
}
#else
bool ws_session(const std::string&, int) { return false; }
#endif

/* Host: register the room, then hold a WebSocket to it: the open socket keeps
 * the room alive and the Worker pushes each joiner to punch. No polling. */
constexpr const char* kKeyTooShort = "The room key needs at least 3 letters or numbers";
void host_room_main(int gen) {
    ThreadMark mark;
    settle_address(gen);
    const std::string body = "{\"key\":\"" + json_escape(g_cfg.room) + "\",\"port\":" + std::to_string(g_cfg.port) +
                             ",\"name\":\"" + json_escape(g_cfg.name) + "\",\"max\":" + std::to_string(g_cfg.max_players) +
                             ",\"lan\":\"" + lan_ip() + "\",\"udp\":\"" + g_public + "\"";
    std::string token, last_token;   /* last_token: ours, to take the room back after a drop */
    while (g_gen == gen) {
        if (token.empty()) {
            std::string r = http("/host", body + (last_token.empty() ? "" : ",\"token\":\"" + last_token + "\"") + "}");
            token = json_get(r, "token");
            if (!token.empty()) last_token = token;
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_gen != gen) break;
            if (json_get(r, "error") == "bad key") {
                g_room_status = "room key too short";
                notice(spyro_mp_tr(kKeyTooShort));
                return;
            }
            if (json_get(r, "error") == "room taken") {
                /* Someone else hosts this key: say so and stop; the game still
                 * hosts by IP. Applying another key restarts this. */
                g_room_status = "room key in use, choose another";
                notice(spyro_mp_tr("Someone is already using that room key. Try another one"));
                return;
            }
            g_room_status = token.empty() ? "room server: " + (r.empty() ? std::string("unreachable") : json_get(r, "error"))
                                          : "room \"" + g_cfg.room + "\" open";
            notice(token.empty() ? std::string(spyro_mp_tr("Can't reach the room service. Trying again..."))
                                 : spyro_mp_tr("Room open! Your friends can join with the key ") + g_cfg.room);
        } else if (ws_session(token, gen)) {
            /* Socket closed (network, Worker restart): reopen at once. */
            nap(2, gen);
            continue;
        } else {
            /* Could not open it: the room expired (bad token) or the Worker
             * is unreachable. Register again. */
            token.clear();
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_gen == gen) {
                g_room_status = "room server: no connection, retrying";
                notice(spyro_mp_tr("Can't reach the room service. Trying again..."));
            }
        }
        nap(5, gen);
    }
    /* Restarted: take the room down so nobody is sent to it. */
    if (!last_token.empty())
        http("/close", "{\"key\":\"" + json_escape(g_cfg.room) + "\",\"token\":\"" + last_token + "\"}");
}

/* Joiner: ask the Worker for the host. Fills address/port; false if none. */
bool join_room(int local_port) {
    std::string r = http("/join", "{\"key\":\"" + json_escape(g_cfg.room) + "\",\"port\":" + std::to_string(local_port) +
                                      ",\"name\":\"" + json_escape(g_cfg.name) + "\",\"udp\":\"" + g_public + "\"}");
    std::string ip = json_get(r, "lan").size() ? json_get(r, "lan") : json_get(r, "ip");
    std::lock_guard<std::mutex> lk(g_mu);
    if (ip.empty()) {
        g_room_status = r.empty() ? "room server unreachable" : "no room \"" + g_cfg.room + "\"";
        notice(r.empty() ? std::string(spyro_mp_tr("Can't reach the room service. Trying again..."))
               : json_get(r, "error") == "bad key" ? std::string(spyro_mp_tr(kKeyTooShort))
                         : spyro_mp_tr("No open room with the key ") + g_cfg.room + spyro_mp_tr(". Still looking..."));
        return false;
    }
    g_cfg.address = ip;
    g_cfg.port = std::atoi(json_get(r, "port").c_str());
    if (int m = std::atoi(json_get(r, "max").c_str())) g_cfg.max_players = m;
    g_room_status = "room \"" + g_cfg.room + "\"";
    return true;
}

/* ---- the thread --------------------------------------------------------- */
void send_to(sock_t s, const Buf& b, const sockaddr_storage& a, socklen_t len) {
    sendto(s, (const char*)b.d, (int)b.n, 0, (const sockaddr*)&a, len);
}

void host_loop(sock_t s, int gen) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_gen != gen) return;
        g_host_socket = s;
        g_slots[0].used = true;
        std::snprintf(g_slots[0].peer.name, SPYRO_MP_NAME_LEN, "%s", g_cfg.name.c_str());
        g_my_slot = 0;
    }
    double next_send = 0, next_names = 0, next_punch = 0;
    uint32_t seq = 0;
    while (g_gen == gen) {
        fd_set rs; FD_ZERO(&rs); FD_SET(s, &rs);
        timeval tv{0, 5000};
        if (select((int)s + 1, &rs, nullptr, nullptr, &tv) > 0) {
            uint8_t pkt[1500];
            sockaddr_storage from{}; socklen_t flen = sizeof(from);
            int n = recvfrom(s, (char*)pkt, sizeof(pkt), 0, (sockaddr*)&from, &flen);
            Reader r{pkt, n > 0 ? (size_t)n : 0};
            if (r.ok(6) && r.u32() == kMagic) {
                uint8_t type = r.u8(), ver = r.u8();
                if (ver != kVersion && type != HELLO) continue;
                double t = now_s();
                std::lock_guard<std::mutex> lk(g_mu);
                if (g_gen != gen) break;
                int idx = -1;
                for (int i = 1; i < SPYRO_MP_MAX_PLAYERS; ++i)
                    if (g_slots[i].used && same_addr(g_slots[i].addr, from)) idx = i;
                if (type == HELLO) {
                    if (!g_local_valid || g_local.game_state == 9 || g_local.game_state == 0x0B) continue;
                    Buf b;
                    if (ver != kVersion) { b.head(REJECT); b.u8(2); send_to(s, b, from, flen); continue; }
                    if (idx < 0) {
                        for (int i = 1; i < g_cfg.max_players; ++i) if (!g_slots[i].used) { idx = i; break; }
                        if (idx < 0) { b.head(REJECT); b.u8(1); send_to(s, b, from, flen); continue; }
                        g_slots[idx] = Slot{};
                        g_chat_last[idx] = -1;
                        g_chat_seen[idx].clear();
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
                    const uint32_t incoming = r.u32();
                    if (g_slots[idx].has_state && (int32_t)(incoming - g_slots[idx].seq) <= 0) continue;
                    g_slots[idx].seq = incoming;
                    SpyroMpSnapshot snap; r.snap(snap);
                    snap.cheats = 0;
                    push_snapshot(g_slots[idx].peer, snap, t, !g_slots[idx].has_state);
                    g_slots[idx].has_state = true;
                    g_slots[idx].last_heard = t;
                } else if (idx >= 0 && type == BYE) {
                    g_slots[idx].used = false;
                    std::fprintf(stdout, "spyro-mp: slot %d left\n", idx);
                } else if (idx >= 0 && type == CARDREQ && r.ok(2)) {
                    int count = r.u16();
                    g_card_wanted = true;   /* the tick refreshes g_card (spyro_mp_net_card_tick) */
                    if (!g_card_offer || g_card_exported < 0) count = 0;   /* nothing exported yet: the joiner asks again */
                    for (int k = 0; k < count && k < 64 && r.ok(2); ++k) {
                        int c = r.u16();
                        if (c >= kCardChunks) continue;
                        const int file = g_card_file == SPYRO_MP_CARD_NEW_GAME ? 4
                                       : g_card_file == SPYRO_MP_CARD_COMPLETE_GAME ? 0 : g_card_file + 1;
                        Buf b; b.head(CARD); b.u16((uint16_t)c); b.u16((uint16_t)(kCardChunks | (file << 8)));
                        b.raw(g_card.data() + c * kCardChunk, kCardChunk);
                        send_to(s, b, from, flen);
                    }
                    g_slots[idx].last_heard = t;
                } else if (idx >= 0 && type == MODREQ && r.ok(3)) {
                    const int m = r.u8(), count = r.u16();
                    g_slots[idx].last_heard = t;
                    if (m == 0xFF) {
                        g_mods_wanted = true;   /* the tick looks at the mods folder */
                        if (!g_mods_offered) continue;
                        const size_t n_mods = g_mods.size();
                        for (size_t i = 0; i < (n_mods ? n_mods : 1); ++i) {
                            Buf b; b.head(MODINFO); b.u16((uint16_t)g_mods_rev); b.u8((uint8_t)i); b.u8((uint8_t)n_mods);
                            if (n_mods) {
                                const openpete_session_mod_t& o = g_mods[i].row;
                                b.raw(o.id, 64); b.raw(o.name, 64); b.raw(o.same, 65); b.raw(o.sum, 65); b.u32(o.size);
                            }
                            send_to(s, b, from, flen);
                        }
                    } else if (g_mods_offered && m < (int)g_mods.size()) {
                        const std::vector<uint8_t>& pack = g_mods[m].pack;
                        for (int k = 0; k < count && k < kModWindow && r.ok(2); ++k) {
                            const size_t at = (size_t)r.u16() * kCardChunk;
                            if (at >= pack.size()) continue;
                            Buf b; b.head(MODDATA); b.u16((uint16_t)g_mods_rev); b.u8((uint8_t)m); b.u16((uint16_t)(at / kCardChunk));
                            b.raw(pack.data() + at, std::min(pack.size() - at, (size_t)kCardChunk));
                            send_to(s, b, from, flen);
                        }
                    }
                } else if (idx >= 0 && type == MSG && r.ok(3)) {
                    r.u8();
                    size_t len = r.u16();
                    if (len <= SPYRO_MP_MSG_MAX && r.ok(len)) {
                        const uint8_t* body = r.d + r.i;
                        if (len == 5 && body[0] == 't' && body[1] == 'p' &&
                            (!g_local_valid || !(g_local.cheats & MP_TELEPORT))) continue;
                        push_in(idx, body, len);
                        Buf b; b.head(MSG); b.u8((uint8_t)idx); b.u16((uint16_t)len); b.raw(body, len);
                        for (int dst = 1; dst < SPYRO_MP_MAX_PLAYERS; ++dst)
                            if (dst != idx && g_slots[dst].used) send_to(s, b, g_slots[dst].addr, g_slots[dst].addr_len);
                    }
                    g_slots[idx].last_heard = t;
                }
            }
        }
        double t = now_s();
        {   /* our own game messages, to every client */
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_gen != gen) break;
            pump_chat(t);
            while (!g_out.empty()) {
                const Msg& m = g_out.front();
                Buf b; b.head(MSG); b.u8(0); b.u16((uint16_t)m.data.size()); b.raw(m.data.data(), m.data.size());
                for (int dst = 1; dst < SPYRO_MP_MAX_PLAYERS; ++dst)
                    if (g_slots[dst].used) send_to(s, b, g_slots[dst].addr, g_slots[dst].addr_len);
                g_out.pop_front();
            }
        }
        if (t >= next_punch) {
            next_punch = t + 0.5;
            std::lock_guard<std::mutex> lk(g_mu);
            Buf b; b.head(PUNCH);
            for (size_t i = 0; i < g_punch.size();) {
                if (t > g_punch[i].until) { g_punch.erase(g_punch.begin() + (long)i); continue; }
                send_to(s, b, g_punch[i].addr, g_punch[i].len);
                ++i;
            }
        }
        if (t < next_send) continue;
        next_send = t + kSendInterval;
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_gen != gen) break;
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
                for (int i = 0; i < SPYRO_MP_MAX_PLAYERS && b.n + 19 < sizeof(b.d); ++i)
                    if (g_slots[i].used) { b.u8((uint8_t)i); b.raw(g_slots[i].peer.name, SPYRO_MP_NAME_LEN); ++k; }
                b.d[cpos] = k;
                b.u16((uint16_t)g_mods_rev);
                send_to(s, b, g_slots[dst].addr, g_slots[dst].addr_len);
            }
        }
        char st[96];
        std::snprintf(st, sizeof(st), "host :%d  %d/%d players", g_cfg.port, players, g_cfg.max_players);
        g_status = st;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_host_socket == s) g_host_socket = SOCK_BAD;
}

/* Under g_mu. Drop queued world updates before the emulation thread exits.
 * A client waiting at the title can reconnect without a game transition. */
void disconnect_guest(const char* status) {
    g_guest_exit = (g_local_valid && g_local.level && g_local.game_state != 0x0B)
                   || g_card_state >= 2;
    g_my_slot = -1;
    for (auto& sl : g_slots) sl = Slot{};
    g_card_state = 0;
    reset_chat();
    g_in.clear();
    g_out.clear();
    g_status = status;
}

void client_loop(sock_t s, sockaddr_storage host, socklen_t hlen, int gen) {
    double next_send = 0, asking = now_s(), next_hello = 0, last_heard = -1e9, next_card = 0, next_mods = 0;
    uint32_t seq = 0;
    bool joined = false;
    std::string room_at;
    while (g_gen == gen) {
        fd_set rs; FD_ZERO(&rs); FD_SET(s, &rs);
        timeval tv{0, 5000};
        if (select((int)s + 1, &rs, nullptr, nullptr, &tv) > 0) {
            uint8_t pkt[1500];
            sockaddr_storage from{}; socklen_t flen = sizeof(from);
            int n = recvfrom(s, (char*)pkt, sizeof(pkt), 0, (sockaddr*)&from, &flen);
            Reader r{pkt, n > 0 ? (size_t)n : 0};
            /* The host's router may give its packets to us another port than the
             * one the room knows: answer where the host's punch came from. */
            if (!joined && !g_cfg.room.empty() && n >= 6 && !std::memcmp(pkt, &kMagic, 4) && pkt[4] == PUNCH && !same_addr(from, host) &&
                from.ss_family == AF_INET && ((sockaddr_in&)from).sin_addr.s_addr == ((sockaddr_in&)host).sin_addr.s_addr) {
                host = from;
                hlen = flen;
                next_hello = 0;
            }
            if (r.ok(6) && r.u32() == kMagic && same_addr(from, host)) {
                const uint8_t type = r.u8(), ver = r.u8();
                if (ver != kVersion && type != REJECT) continue;
                double t = now_s();
                last_heard = t;
                std::lock_guard<std::mutex> lk(g_mu);
                if (g_gen != gen) break;
                if (type == BYE && joined) {
                    joined = false;
                    disconnect_guest("the host closed the game");
                    notice(spyro_mp_tr("The host closed the room"));
                } else if (g_guest_exit) {
                    continue;
                } else if (type == WELCOME && r.ok(2)) {
                    const int slot = r.u8();
                    int maxp = r.u8();
                    if (slot < 1 || slot >= SPYRO_MP_MAX_PLAYERS) continue;
                    g_my_slot = slot;
                    g_slots[0].used = true;
                    if (!joined) std::fprintf(stdout, "spyro-mp: joined as slot %d of %d\n", g_my_slot, maxp);
                    joined = true;
                } else if (type == REJECT && r.ok(1)) {
                    const bool full = r.u8() == 1;
                    g_status = full ? "room is full" : "version mismatch";
                    notice(spyro_mp_tr(full ? "That room is full" : "You and the host have different versions of the mod"));
                    joined = false;
                } else if (type == WORLD && r.ok(5)) {
                    const uint32_t incoming = r.u32();
                    int k = r.u8();
                    for (int j = 0; j < k && r.ok(1 + kSnapBytes); ++j) {
                        int slot = r.u8();
                        SpyroMpSnapshot snap; r.snap(snap);
                        if (slot >= SPYRO_MP_MAX_PLAYERS || slot == g_my_slot) continue;
                        Slot& sl = g_slots[slot];
                        if (!sl.used) { sl = Slot{}; sl.used = true; sl.peer.slot = (uint8_t)slot; }
                        if (sl.has_state && (int32_t)(incoming - sl.seq) <= 0) continue;
                        sl.seq = incoming;
                        if (!sl.has_state || sl.peer.cur.frame != snap.frame)
                            push_snapshot(sl.peer, snap, t, !sl.has_state);
                        sl.has_state = true;
                        sl.last_heard = t;
                    }
                } else if (type == CARD && g_card_state == 1 && r.ok(4 + kCardChunk)) {
                    const int c = r.u16(), metadata = r.u16();
                    if ((metadata & 255) != kCardChunks) continue;
                    const int file = metadata >> 8;
                    if (file > 4) continue;
                    const int offered_file = file == 4 ? SPYRO_MP_CARD_NEW_GAME : file - 1;
                    if (g_card_count && offered_file != g_card_file) {
                        std::fill(g_card_have.begin(), g_card_have.end(), false);
                        g_card_count = 0;
                    }
                    g_card_file = offered_file;
                    if (c < kCardChunks && !g_card_have[c]) {
                        r.raw(g_card.data() + c * kCardChunk, kCardChunk);
                        g_card_have[c] = true;
                        if (++g_card_count == kCardChunks && g_card_state == 1) {
                            g_card_state = 2;
                            std::fprintf(stdout, "spyro-mp: host's memory card received\n");
                            std::fflush(stdout);
                        }
                    }
                } else if (type == MODINFO && g_mods_ask && r.ok(4)) {
                    const int rev = r.u16(), i = r.u8(), count = r.u8();
                    if (rev != g_mods_rev || count != (int)g_mods.size() || g_mods_told.size() != g_mods.size()) {
                        g_mods.assign((size_t)count, Mod{});
                        g_mods_told.assign((size_t)count, false);
                        g_mods_rev = g_mods_seen = rev;
                    }
                    if (count && i < count && r.ok(kModInfo - 4)) {
                        openpete_session_mod_t& o = g_mods[i].row;
                        r.raw(o.id, 64); r.raw(o.name, 64); r.raw(o.same, 65); r.raw(o.sum, 65); o.size = r.u32();
                        o.id[63] = o.name[63] = o.same[64] = o.sum[64] = 0;
                        g_mods_told[i] = true;
                    }
                    if (std::find(g_mods_told.begin(), g_mods_told.end(), false) == g_mods_told.end()) {
                        g_mods_listed = true;
                        g_mods_ask = false;
                    }
                } else if (type == MODDATA && g_mod_get >= 0 && r.ok(5)) {
                    const int rev = r.u16(), m = r.u8(), c = r.u16();
                    if (rev != g_mods_rev || m != g_mod_get || c >= (int)g_mod_asked.size() || g_mod_asked[c] < 0) continue;
                    std::vector<uint8_t>& pack = g_mods[m].pack;
                    const size_t at = (size_t)c * kCardChunk, len = std::min(pack.size() - at, (size_t)kCardChunk);
                    if (!r.ok(len)) continue;
                    r.raw(pack.data() + at, len);
                    g_mod_asked[c] = -1;
                    ++g_mod_got;
                } else if (type == MSG && r.ok(3)) {
                    int from = r.u8();
                    size_t len = r.u16();
                    if (len <= SPYRO_MP_MSG_MAX && r.ok(len)) push_in(from, r.d + r.i, len);
                } else if (type == NAMES && r.ok(1)) {
                    int k = r.u8();
                    if (k > SPYRO_MP_MAX_PLAYERS || !r.ok(k * (1 + SPYRO_MP_NAME_LEN))) continue;
                    uint16_t roster = 0;
                    for (int j = 0; j < k && r.ok(1 + SPYRO_MP_NAME_LEN); ++j) {
                        int slot = r.u8();
                        char nm[SPYRO_MP_NAME_LEN]; r.raw(nm, SPYRO_MP_NAME_LEN); nm[SPYRO_MP_NAME_LEN - 1] = 0;
                        if (slot >= SPYRO_MP_MAX_PLAYERS) continue;
                        roster |= 1u << slot;
                        Slot& sl = g_slots[slot];
                        sl.used = true;
                        sl.peer.slot = (uint8_t)slot;
                        std::memcpy(sl.peer.name, nm, SPYRO_MP_NAME_LEN);
                    }
                    for (int i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i)
                        if (!(roster & (1u << i))) g_slots[i] = Slot{};
                    if (r.ok(2)) g_mods_seen = r.u16();
                }
            }
        }
        double t = now_s();
        if (joined && t - last_heard > kTimeout) {
            joined = false;
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_gen != gen) break;
            disconnect_guest("lost the host");
            notice(spyro_mp_tr("Lost the connection to the host"));
        }
        if (!joined && !g_guest_exit && t >= next_hello) {
            next_hello = t + 1.0;
            if (!g_cfg.room.empty()) {   /* the room may have been opened again, elsewhere */
                std::lock_guard<std::mutex> lk(g_mu);
                const std::string at = g_cfg.address + ":" + std::to_string(g_cfg.port);
                if (!room_at.empty() && at != room_at) to_addr(g_cfg.address, g_cfg.port, host, hlen);
                room_at = at;
            }
            Buf b; b.head(HELLO);
            char nm[SPYRO_MP_NAME_LEN] = {};
            std::snprintf(nm, sizeof(nm), "%s", g_cfg.name.c_str());
            b.raw(nm, sizeof(nm));
            send_to(s, b, host, hlen);
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_gen != gen) break;
            if (g_my_slot < 0) g_status = "asking the host at " + g_cfg.address + ":" + std::to_string(g_cfg.port);
            if (t - asking > 15) {
                asking = t;
                notice(spyro_mp_tr("Found the room, but its host doesn't answer. If it stays like this, host the room yourself"));
            }
        }
        if (joined) asking = t;
        if (joined && g_card_state == 1 && t >= next_card) {   /* ask for missing card chunks */
            next_card = t + 0.25;
            std::lock_guard<std::mutex> lk(g_mu);
            Buf b; b.head(CARDREQ); size_t cpos = b.n; b.u16(0); uint16_t k = 0;
            for (int c = 0; c < kCardChunks && k < 32; ++c)
                if (!g_card_have[c]) { b.u16((uint16_t)c); ++k; }
            std::memcpy(b.d + cpos, &k, 2);
            send_to(s, b, host, hlen);
        }
        if (joined && t >= next_mods) {   /* the list of mods, or more of a pack */
            std::lock_guard<std::mutex> lk(g_mu);
            next_mods = t + (g_mods_ask ? .25 : .04);
            Buf b; b.head(MODREQ);
            uint16_t k = 0;
            if (g_mods_ask) {
                b.u8(0xFF); b.u16(0);
                send_to(s, b, host, hlen);
            } else if (g_mod_get >= 0 && g_mod_got < (int)g_mod_asked.size()) {
                b.u8((uint8_t)g_mod_get);
                const size_t cpos = b.n; b.u16(0);
                for (size_t c = 0; c < g_mod_asked.size() && k < kModWindow; ++c)
                    if (g_mod_asked[c] >= 0 && t - g_mod_asked[c] > .5) { b.u16((uint16_t)c); g_mod_asked[c] = t; ++k; }
                std::memcpy(b.d + cpos, &k, 2);
                if (k) send_to(s, b, host, hlen);
            }
        }
        if (joined) {   /* our game messages, through the host */
            std::lock_guard<std::mutex> lk(g_mu);
            pump_chat(t);
            while (!g_out.empty()) {
                const Msg& m = g_out.front();
                Buf b; b.head(MSG); b.u8((uint8_t)g_my_slot); b.u16((uint16_t)m.data.size()); b.raw(m.data.data(), m.data.size());
                send_to(s, b, host, hlen);
                g_out.pop_front();
            }
        }
        if (joined && t >= next_send) {
            next_send = t + kSendInterval;
            std::lock_guard<std::mutex> lk(g_mu);
            /* Closing the room clears the slot and status under this lock. */
            if (g_gen != gen) break;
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
    /* A cancelled join already owns a slot while the card is in transit.
     * Release it on the original socket before a retry opens a new one. */
    if (joined) {
        Buf bye;
        bye.head(BYE);
        send_to(s, bye, host, hlen);
    }
}

void net_main(int gen) {
    ThreadMark mark;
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
    bool bound = false;
    for (int tries = 0; tries < 20 && !bound && g_gen == gen; ++tries) {   /* a restart's old socket may linger */
        bound = bind(s, (sockaddr*)&bind_addr, sizeof(bind_addr)) == 0;
        if (!bound) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!bound) {
        std::lock_guard<std::mutex> lk(g_mu);
        g_status = "cannot bind UDP port " + std::to_string(g_cfg.port);
        notice(spyro_mp_tr("Couldn't open the room. Is another game already hosting on this PC?"));
        std::fprintf(stdout, "spyro-mp: %s\n", g_status.c_str());
        sock_close(s);
        return;
    }
    sockaddr_in me{}; socklen_t mlen = sizeof(me);
    getsockname(s, (sockaddr*)&me, &mlen);
    const int local_port = ntohs(me.sin_port);
    g_public = g_cfg.room.empty() ? std::string() : public_address(s);
    g_router_done = 0;
    { std::lock_guard<std::mutex> lk(g_mu); g_router_address.clear(); }
    if (host || !g_cfg.room.empty()) std::thread(router_main, local_port, gen).detach();
    if (host) {
        std::fprintf(stdout, "spyro-mp: hosting on UDP %d, max %d players\n", g_cfg.port, g_cfg.max_players);
        if (!g_cfg.room.empty()) std::thread(host_room_main, gen).detach();
        else {
            std::lock_guard<std::mutex> lk(g_mu);
            notice(spyro_mp_tr("Room open! Your friends can join now"));
        }
        host_loop(s, gen);
        sock_close(s);
        return;
    }
    if (!g_cfg.room.empty()) {
        settle_address(gen);
        sockaddr_storage h{};
        socklen_t hlen = 0;
        for (;;) {
            {
                std::lock_guard<std::mutex> lk(g_mu);
                if (g_gen == gen) g_status = "looking for the host";
            }
            if (join_room(local_port)) {
                std::lock_guard<std::mutex> lk(g_mu);
                if (to_addr(g_cfg.address, g_cfg.port, h, hlen)) break;
                /* an older version of the game behind a VPN registers an IPv6 */
                g_status = "cannot use " + g_cfg.address;
                notice(spyro_mp_tr("The host needs the latest version of the game, or to turn off a VPN"));
            }
            if (!nap(5, gen)) { sock_close(s); return; }
        }
        /* Until the host lets us in, keep telling the Worker so it keeps punching. */
        std::thread([local_port, gen] {
            ThreadMark mark;
            while (nap(8, gen)) {
                bool in;
                { std::lock_guard<std::mutex> lk(g_mu); in = g_my_slot >= 0; }
                if (!in) join_room(local_port);
            }
        }).detach();
        client_loop(s, h, hlen, gen);
        sock_close(s);
        return;
    }
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    std::string port = std::to_string(g_cfg.port);
    if (getaddrinfo(g_cfg.address.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
        std::lock_guard<std::mutex> lk(g_mu);
        g_status = "cannot resolve " + g_cfg.address;
        notice(spyro_mp_tr("Couldn't find the host. Check the address"));
        sock_close(s);
        return;
    }
    sockaddr_storage h{};
    std::memcpy(&h, res->ai_addr, res->ai_addrlen);
    socklen_t hlen = (socklen_t)res->ai_addrlen;
    freeaddrinfo(res);
    std::fprintf(stdout, "spyro-mp: joining %s:%d\n", g_cfg.address.c_str(), g_cfg.port);
    client_loop(s, h, hlen, gen);
    sock_close(s);
}

}  // namespace

extern "C" void spyro_mp_net_configure(const char* mode, const char* name, const char* room,
                                       const char* address, int port, int max_players) {
    std::lock_guard<std::mutex> lk(g_mu);
    Config c;
    if (mode && *mode) c.mode = mode;
    if (name && *name) c.name = name;
    if (room) c.room = room;
    if (address && *address) c.address = address;
    if (port > 0) c.port = port;
    if (max_players > 0) c.max_players = max_players;
    g_given = c;
    g_given_set = true;
}

static int close_transport(const char* status) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_host_socket != SOCK_BAD) {
        Buf bye;
        bye.head(BYE);
        for (int i = 1; i < SPYRO_MP_MAX_PLAYERS; ++i) {
            const Slot& slot = g_slots[i];
            if (slot.used) send_to(g_host_socket, bye, slot.addr, slot.addr_len);
        }
    }
    const int gen = ++g_gen;
#ifdef _WIN32
    if (g_ws) WinHttpWebSocketShutdown(g_ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
#endif
    for (auto& sl : g_slots) sl = Slot{};
    g_my_slot = -1;
    g_local_valid = false;
    g_card_state = 0;
    g_card_exported = -1e9;
    g_card_offer = false;
    g_card_wanted = false;
    g_punch.clear();
    g_room_status.clear();
    g_notices.clear();
    g_last_notice.clear();
    reset_chat();
    g_in.clear();
    g_out.clear();
    g_guest_exit = false;
    g_status = status;
    return gen;
}

extern "C" void spyro_mp_net_close_room(void) {
    close_transport("off");
}

/* A guest in a level: close the session and have the menu return to the title. */
extern "C" void spyro_mp_net_leave_game(void) {
    close_transport("off");
    g_guest_exit = true;
}

/* End the session and wait, up to 3 s, for its threads. */
extern "C" void spyro_mp_net_stop(void) {
    spyro_mp_net_close_room();
    for (int i = 0; i < 60 && g_threads > 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

/* Stop the current session (rooms are closed) and start again from
 * multiplayer.ini. Returns at once; the new session starts on its own
 * thread once the old threads are gone. */
extern "C" void spyro_mp_net_restart(void) {
    const int gen = close_transport("restarting");
    std::thread([gen] {
        for (int i = 0; i < 100 && g_threads > 0; ++i)   /* HTTP calls time out within 5 s */
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_gen != gen) return;
        g_cfg = load_config();
        if (g_cfg.mode != "host" && g_cfg.mode != "join") { g_status = "off"; return; }
        g_status = "starting";
        std::thread(net_main, gen).detach();
    }).detach();
}

extern "C" void spyro_mp_net_publish(const SpyroMpSnapshot* snap) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_local = *snap;
    g_local_valid = true;
    if (snap->game_state == 0x0B) g_guest_exit = false;
}

extern "C" int spyro_mp_room_cheats(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_my_slot == 0) return g_local_valid ? g_local.cheats : 0;
    const auto& host = g_slots[0];
    return g_my_slot > 0 && host.used && host.has_state ? host.peer.cur.cheats : 0;
}

extern "C" int spyro_mp_net_peers(SpyroMpPeer* out, int max) {
    std::lock_guard<std::mutex> lk(g_mu);
    int n = 0;
    for (int i = 0; i < SPYRO_MP_MAX_PLAYERS && n < max; ++i)
        if (i != g_my_slot && g_slots[i].used && g_slots[i].has_state) out[n++] = g_slots[i].peer;
    return n;
}

extern "C" int spyro_mp_net_roster(SpyroMpPeer* out, int max) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_my_slot < 0) return 0;
    int n = 0;
    for (int i = 0; i < SPYRO_MP_MAX_PLAYERS && n < max; ++i) {
        if (i == g_my_slot) {
            out[n] = SpyroMpPeer{};
            out[n].slot = (uint8_t)i;
            out[n].cur = g_local;
            std::snprintf(out[n++].name, SPYRO_MP_NAME_LEN, "%s", g_cfg.name.c_str());
        } else if (g_slots[i].used) {
            out[n++] = g_slots[i].peer;
        }
    }
    return n;
}

extern "C" int spyro_mp_take_command(char* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_command[0]) return 0;
    std::strcpy(out, g_command);
    g_command[0] = 0;
    return 1;
}

extern "C" void spyro_mp_feedback(const char* text) {
    std::lock_guard<std::mutex> lk(g_mu);
    add_chat(spyro_mp_tr("Cheats"), text, std::min(std::strlen(text), (size_t)SPYRO_MP_CHAT_CAP - 1), now_s());
}

extern "C" int spyro_mp_net_chat_send(const char* line) {
    const size_t len = std::strlen(line);
    if (!valid_chat(line, len)) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!std::strcmp(line, "/complete") || !std::strcmp(line, "/allgems") ||
        !std::strcmp(line, "/allorbs") ||
        (!std::strncmp(line, "/tp", 3) && (!line[3] || line[3] == ' ')) ||
        (!std::strncmp(line, "/speed", 6) && (!line[6] || line[6] == ' ')) ||
        (!std::strncmp(line, "/ff", 3) && (!line[3] || line[3] == ' ')) ||
        (!std::strncmp(line, "/fc", 3) && (!line[3] || line[3] == ' '))) {
        if (g_my_slot < 0 || g_command[0] || len >= sizeof g_command) return 0;
        std::memcpy(g_command, line, len + 1);
        return 1;
    }
    const double t = now_s();
    if (g_my_slot < 0 || t - g_chat_last[g_my_slot] < 0.75) return 0;
    g_chat_last[g_my_slot] = t;
    if (!g_chat_id) g_chat_id = (uint32_t)std::chrono::system_clock::now().time_since_epoch().count();
    const uint32_t id = ++g_chat_id;
    ChatPending pending{{kChat, 0, 0, 0, 0}, 0, t, t + 5.0};
    std::memcpy(pending.data.data() + 1, &id, sizeof id);
    pending.data.insert(pending.data.end(), line, line + len);
    for (int i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i)
        if (i != g_my_slot && g_slots[i].used) pending.waiting |= 1u << i;
    if (pending.waiting) g_chat_pending.push_back(std::move(pending));
    add_chat(g_cfg.name.c_str(), line, len, t);
    return 1;
}

extern "C" int spyro_mp_net_chat_lines(SpyroMpChatLine* out, int max) {
    std::lock_guard<std::mutex> lk(g_mu);
    const int n = std::min(max, (int)g_chat.size());
    std::copy(g_chat.end() - n, g_chat.end(), out);
    return n;
}

extern "C" double spyro_mp_net_now(void) { return now_s(); }

extern "C" void spyro_mp_net_status(char* out, int cap) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_room_status.empty()) std::snprintf(out, (size_t)cap, "%s", g_status.c_str());
    else std::snprintf(out, (size_t)cap, "%s | %s", g_room_status.c_str(), g_status.c_str());
}

extern "C" void spyro_mp_net_summary(char* out, int cap) {
    std::lock_guard<std::mutex> lk(g_mu);
    int players = g_my_slot >= 0;
    for (int i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i) players += i != g_my_slot && g_slots[i].used;
    const char* s = players == 1 ? "" : "s";
    const bool es = spyro_mp_spanish();
    if (es) s = players == 1 ? "" : "es";
    if (g_my_slot == 0) std::snprintf(out, (size_t)cap, es ? "Sala abierta, %d jugador%s" : "Room open, %d player%s", players, s);
    else if (g_my_slot > 0 && g_slots[0].peer.name[0])
        std::snprintf(out, (size_t)cap, es ? "En la sala de %s, %d jugador%s" : "In %s's room, %d player%s", g_slots[0].peer.name, players, s);
    else if (g_status == "off") std::snprintf(out, (size_t)cap, "%s",
        spyro_mp_tr(spyro_mp_net_is_join() ? "Not connected. Use Join to Server on the title screen" : "Not connected"));
    else std::snprintf(out, (size_t)cap, "%s", g_last_notice.empty() ? spyro_mp_tr("Connecting...") : g_last_notice.c_str());
}

/* Arrivals and departures come from the slots, the only state that both the
 * host and its guests keep. A slot counts once its name and state are in. */
extern "C" int spyro_mp_net_notice(char* out, int cap) {
    static std::string known[SPYRO_MP_MAX_PLAYERS];
    static int room = -1;   /* our slot when the room was announced */
    std::lock_guard<std::mutex> lk(g_mu);
    const bool entered = g_my_slot > 0 && room != g_my_slot;
    if (g_my_slot < 0 || g_my_slot != room) for (auto& name : known) name.clear();
    if (entered) {
        if (g_slots[0].has_state && g_slots[0].peer.name[0]) {
            room = g_my_slot;
            notice(spyro_mp_spanish() ? "Has entrado en la sala de " + std::string(g_slots[0].peer.name)
                                      : "Joined " + std::string(g_slots[0].peer.name) + "'s room");
        }
    } else {
        room = g_my_slot;
    }
    if (room >= 0) for (int i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i) {
        const Slot& sl = g_slots[i];
        const bool here = i != g_my_slot && sl.used && sl.has_state && sl.peer.name[0];
        if (here && known[i].empty()) {
            known[i] = sl.peer.name;
            if (!entered) { g_last_notice.clear(); notice(known[i] + spyro_mp_tr(" joined")); }
        } else if (!here && !known[i].empty() && !sl.used) {
            g_last_notice.clear();
            notice(known[i] + spyro_mp_tr(" left"));
            known[i].clear();
        }
    }
    if (g_notices.empty()) return 0;
    std::snprintf(out, (size_t)cap, "%s", g_notices.front().c_str());
    g_notices.pop_front();
    return 1;
}

extern "C" int spyro_mp_net_send_msg(const void* data, int len) {
    if (len <= 0 || len > SPYRO_MP_MSG_MAX) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_my_slot < 0 || g_out.size() >= kMsgQueue) return 0;
    const uint8_t* d = (const uint8_t*)data;
    g_out.push_back(Msg{g_my_slot, std::vector<uint8_t>(d, d + len)});
    return 1;
}

extern "C" int spyro_mp_net_recv_msg(void* out, int cap, int* from_slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    while (!g_in.empty()) {
        Msg m = std::move(g_in.front());
        g_in.pop_front();
        if ((int)m.data.size() > cap) continue;
        std::memcpy(out, m.data.data(), m.data.size());
        if (from_slot) *from_slot = m.from;
        return (int)m.data.size();
    }
    return 0;
}

extern "C" int spyro_mp_net_my_slot(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_my_slot;
}

/* Emulation thread, once a frame (spyro_mp.c): loads the host's card once it
 * is complete, or binds the player's own card back after leaving. */
static bool g_guest_card_bound;

extern "C" int spyro_mp_net_is_join(void) {
    const char* mode = std::getenv("SPYRO_MP_MODE");
    return mode ? std::strcmp(mode, "join") == 0 : g_given.mode == "join";
}

extern "C" int spyro_mp_net_is_host(void) {
    const char* mode = std::getenv("SPYRO_MP_MODE");
    return mode ? std::strcmp(mode, "host") == 0 : g_given.mode == "host";
}

extern "C" int spyro_mp_net_guest_exit_requested(void) {
    return g_guest_exit;
}

extern "C" int spyro_mp_net_guest_card(void) {
    return g_guest_card_bound;
}

extern "C" int spyro_mp_net_mods_wanted(void) { return g_mods_wanted.exchange(false); }

extern "C" void spyro_mp_net_mods_offer(const openpete_session_mod_t* rows, int n) {
    std::lock_guard<std::mutex> lk(g_mu);
    bool same = g_mods_offered && (int)g_mods.size() == n;
    for (int i = 0; same && i < n; ++i) same = !std::strcmp(g_mods[i].row.id, rows[i].id) && !std::strcmp(g_mods[i].row.sum, rows[i].sum);
    if (same) return;
    g_mods.assign((size_t)n, Mod{});
    for (int i = 0; i < n; ++i) {
        g_mods[i].row = rows[i];
        g_mods[i].row.pack = nullptr;
        g_mods[i].pack.assign(rows[i].pack, rows[i].pack + rows[i].size);
    }
    g_mods_rev = (g_mods_rev + 1) & 0xFFFF;
    g_mods_offered = true;
}

extern "C" void spyro_mp_net_mods_ask(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_mods.clear();
    g_mods_told.clear();
    g_mods_offered = g_mods_listed = false;
    g_mods_ask = true;
    g_mods_rev = g_mods_seen = -1;
    g_mod_get = -1;
}

extern "C" int spyro_mp_net_mods_list(openpete_session_mod_t* out, int cap) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_mods_listed) return -1;
    for (int i = 0; i < (int)g_mods.size() && i < cap; ++i) out[i] = g_mods[i].row;
    return (int)g_mods.size();
}

extern "C" int spyro_mp_net_mods_changed(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_mods_listed && g_mods_seen != g_mods_rev;
}

extern "C" int spyro_mp_net_mod_get(int i) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_mods_listed || i < 0 || i >= (int)g_mods.size() || !g_mods[i].row.size || g_mods[i].row.size > 64u << 20) return -1;
    g_mods[i].pack.assign(g_mods[i].row.size, 0);
    g_mod_asked.assign((size_t)mod_chunks(g_mods[i].row.size), 0.);
    g_mod_got = 0;
    g_mod_get = i;
    return 0;
}

extern "C" int spyro_mp_net_mod_here(int* chunks) {
    std::lock_guard<std::mutex> lk(g_mu);
    *chunks = g_mod_got;
    return g_mod_get >= 0 && g_mod_got == (int)g_mod_asked.size();
}

/* Once spyro_mp_net_mod_here says 1, no other thread touches the pack. */
extern "C" const uint8_t* spyro_mp_net_mod_pack(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_mod_get >= 0 ? g_mods[g_mod_get].pack.data() : nullptr;
}

extern "C" void spyro_mp_net_request_card(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_card_state == 1) return;
    std::fill(g_card_have.begin(), g_card_have.end(), false);
    g_card_count = 0;
    g_card_file = -1;
    g_card_state = 1;
}

extern "C" int spyro_mp_net_card_ready(void) {
    return g_card_state.load() == 3 && spyro_mp_net_my_slot() > 0;
}

extern "C" int spyro_mp_net_card_file(void) {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_card_file;
}

extern "C" void spyro_mp_net_card_tick(int safe_to_restore, int host_file) {
    if (spyro_mp_net_is_join() && !g_guest_card_bound &&
        spyro_mp_card_bind("@session", nullptr) == 0) {
        g_guest_card_bound = true;
    }
    const bool offer = !spyro_mp_net_is_join() && !g_guest_card_bound
                    && (!safe_to_restore || host_file != -1);
    if (!offer) g_card_offer = false;
    if (offer && g_card_wanted.load()) {
        const double t = spyro_mp_net_now();
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_card_offer || host_file != g_card_file || t - g_card_exported > 5.0) {
            g_card_file = host_file;
            if (host_file == SPYRO_MP_CARD_NEW_GAME)
                std::fill(g_card.begin(), g_card.end(), 0);
            else if (host_file == SPYRO_MP_CARD_COMPLETE_GAME)
                spyro_mp_save_complete_card(g_card.data());
            else if (spyro_mp_card_copy(g_card.data()) != 0) {
                g_card_offer = false;
                g_card_exported = -1e9;
                return;
            }
            g_card_exported = t;
            g_card_offer = true;
        }
        g_card_wanted = false;
    }
    if (g_card_state == 2) {
        std::lock_guard<std::mutex> lk(g_mu);
        const char* blank = std::getenv("SPYRO_MP_CARD_TEST_BLANK");
        const uint8_t* image = (blank && *blank) || g_card_file == SPYRO_MP_CARD_NEW_GAME
                             ? nullptr : g_card.data();
        if (spyro_mp_card_bind("@session", image) == 0) {
            g_guest_card_bound = true;
            g_card_state = 3;
            std::fprintf(stdout, "spyro-mp: playing on the host's read-only session card\n");
        }
    }
    if (safe_to_restore && !spyro_mp_net_is_join() && g_guest_card_bound) {
        if (spyro_mp_card_bind("@local", nullptr) == 0) {
            g_guest_card_bound = false;
            std::fprintf(stdout, "spyro-mp: own memory cards back\n");
        }
    }
}
