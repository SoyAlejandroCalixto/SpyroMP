/* spyro_mp_page.cpp -- the "Multiplayer" page, opened on its own from the
 * title screen's "Multiplayer" entry (it is not in the Settings list).
 *
 * Rows: mode (Off / Host / Join), room key, player name, max players (not
 * shown when joining), and Apply. Apply writes multiplayer.ini (other keys in it are kept) and
 * restarts the network session (spyro_mp_net_restart), so the change takes
 * effect at once. The room key is shown masked unless it is being edited, so
 * it does not leak on a stream.
 *
 * Text rows are edited with the keyboard (Accept, type, Accept again; Esc
 * cancels). The rows are drawn by spyro_menu_ui.cpp (spyro_menu_add_page);
 * input comes first to this file through spyro_menu.cpp's event hook (main
 * thread).
 */
#if defined(RECOMP_LAUNCHER) && defined(__has_include)
#if __has_include("psx_menu_host.h") && __has_include("recomp_runtime_ui_internal.h")
#define SPYRO_MP_PAGE 1
#endif
#endif

#if defined(SPYRO_MP_PAGE)
#include "psx_menu_host.h"
#include "recomp_runtime_ui_internal.h"
#include "spyro_mp_net.h"
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

struct SpyroMenuExtraPage {
    const char *section;
    int (*row_count)(void);
    int (*row)(int i, char *label, size_t label_cap, char *value, size_t value_cap);
    const char *(*note)(void);
};
extern "C" {
extern const void *spyro_menu_raw_event;
extern RecompRuntimeUi *spyro_menu_model;
void spyro_menu_add_direct_page(const SpyroMenuExtraPage *page,
                                int (*event)(const void *sdl_event, const PsxMenuHost *host));
int spyro_menu_page_is_open(const SpyroMenuExtraPage *page);
void spyro_menu_close_page(void);
}

namespace {

enum Row { kMode, kRoom, kName, kMax, kApply, kRowCount };
const char *const kModes[] = {"off", "host", "join"};
const char *const kModeLabels[] = {"Off", "Host", "Join"};
constexpr size_t kRoomMax = 32, kNameMax = SPYRO_MP_NAME_LEN - 1;
constexpr int kMaxPlayers = SPYRO_MP_MAX_PLAYERS;

std::mutex g_lock;
bool g_loaded = false;
int g_row = 0;
int g_mode = 0, g_max = 8;
std::string g_room, g_name = "Spyro";
bool g_editing = false;
std::string g_edit;
bool g_dirty = false;   /* changed since the last Apply */

std::string ini_path() {
    const char *base = SDL_GetBasePath();
    return std::string(base ? base : "") + "multiplayer.ini";
}

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n\""), b = s.find_last_not_of(" \t\r\n\"");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string key_of(const std::string &line) {
    if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') return "";
    size_t eq = line.find('=');
    return eq == std::string::npos ? "" : trim(line.substr(0, eq));
}

void load() {
    std::ifstream f(ini_path());
    std::string line;
    while (std::getline(f, line)) {
        const std::string k = key_of(line);
        if (k.empty()) continue;
        std::string v = line.substr(line.find('=') + 1);
        size_t hash = v.find_first_of("#;");
        if (hash != std::string::npos) v.erase(hash);
        v = trim(v);
        if (k == "mode") {
            for (int i = 0; i < 3; ++i) if (v == kModes[i]) g_mode = i;
        } else if (k == "room") g_room = v;
        else if (k == "name") g_name = v;
        else if (k == "max_players") g_max = std::atoi(v.c_str());
    }
    if (g_max < 2) g_max = 2;
    if (g_max > kMaxPlayers) g_max = kMaxPlayers;
    g_loaded = true;
}

/* Rewrite our four keys in multiplayer.ini; every other line stays. */
void save() {
    const std::pair<const char *, std::string> keys[] = {
        {"mode", kModes[g_mode]}, {"room", g_room}, {"name", g_name}, {"max_players", std::to_string(g_max)}};
    bool done[4] = {};
    std::vector<std::string> lines;
    {
        std::ifstream f(ini_path());
        std::string line;
        while (std::getline(f, line)) {
            const std::string k = key_of(line);
            for (int i = 0; i < 4; ++i)
                if (k == keys[i].first) { line = k + " = " + keys[i].second; done[i] = true; }
            lines.push_back(line);
        }
    }
    if (lines.empty()) lines.push_back("[multiplayer]");
    for (int i = 0; i < 4; ++i)
        if (!done[i]) lines.push_back(std::string(keys[i].first) + " = " + keys[i].second);
    std::ofstream o(ini_path(), std::ios::trunc);
    for (auto &l : lines) o << l << "\n";
}

/* Rows on screen: Max players only when hosting (or off). g_lock held. */
int visible_count() { return g_mode == 2 ? kRowCount - 1 : kRowCount; }
int row_id(int i) { return g_mode == 2 && i >= kMax ? i + 1 : i; }

int page_row_count(void) {
    std::lock_guard<std::mutex> lk(g_lock);
    if (!g_loaded) load();
    return visible_count();
}

int page_row(int i, char *label, size_t lcap, char *value, size_t vcap) {
    std::lock_guard<std::mutex> lk(g_lock);
    if (!g_loaded) load();
    const bool edit = g_editing && i == g_row;
    switch (row_id(i)) {
    case kMode:
        std::snprintf(label, lcap, "Mode");
        std::snprintf(value, vcap, "%s", kModeLabels[g_mode]);
        break;
    case kRoom:
        std::snprintf(label, lcap, "Room key");
        if (edit) std::snprintf(value, vcap, "%s_", g_edit.c_str());
        else if (g_room.empty()) std::snprintf(value, vcap, "-");
        else std::snprintf(value, vcap, "%.*s", (int)g_room.size(), "********************************");
        break;
    case kName:
        std::snprintf(label, lcap, "Name");
        std::snprintf(value, vcap, "%s%s", edit ? g_edit.c_str() : g_name.c_str(), edit ? "_" : "");
        break;
    case kMax:
        std::snprintf(label, lcap, "Max players");
        std::snprintf(value, vcap, "%d", g_max);
        break;
    default:
        std::snprintf(label, lcap, g_dirty ? "Apply (changed)" : "Apply");
        value[0] = 0;
        break;
    }
    return i == g_row;
}

const char *page_note(void) {
    static char buf[160];
    std::lock_guard<std::mutex> lk(g_lock);
    const char *help = "";
    switch (row_id(g_row)) {
    case kMode: help = "Host makes a room; Join enters one."; break;
    case kRoom: help = g_editing ? "Type the key, Accept to keep it, Esc to cancel." : "Same key for everyone in the room."; break;
    case kName: help = g_editing ? "Type a name, Accept to keep it, Esc to cancel." : "Shown to the other players."; break;
    case kMax: help = "Room size, when hosting."; break;
    default: help = "Saves and reconnects."; break;
    }
    char st[96];
    spyro_mp_net_status(st, sizeof st);
    std::snprintf(buf, sizeof buf, "%s  [%s]", help, st);
    return buf;
}

const SpyroMenuExtraPage kPage = {"Multiplayer", page_row_count, page_row, page_note};

bool page_open() { return spyro_menu_page_is_open(&kPage) != 0; }

void stop_editing(bool keep) {
    if (keep) {
        if (row_id(g_row) == kRoom) g_room = trim(g_edit);
        if (row_id(g_row) == kName && !trim(g_edit).empty()) g_name = trim(g_edit);
        g_dirty = true;
    }
    g_editing = false;
    if (SDL_Window *w = SDL_GetKeyboardFocus()) SDL_StopTextInput(w);
}

void start_editing() {
    g_editing = true;
    g_edit = row_id(g_row) == kRoom ? g_room : g_name;
    if (SDL_Window *w = SDL_GetKeyboardFocus()) SDL_StartTextInput(w);
}

void step_value(int dir) {
    if (row_id(g_row) == kMode) g_mode = (g_mode + dir + 3) % 3;
    else if (row_id(g_row) == kMax) g_max = g_max + dir < 2 ? kMaxPlayers : g_max + dir > kMaxPlayers ? 2 : g_max + dir;
    else return;
    g_dirty = true;
}

void apply() {
    save();
    g_dirty = false;
    spyro_mp_net_restart();
}

int page_event(const void *raw, const PsxMenuHost *) {
    std::lock_guard<std::mutex> lk(g_lock);
    if (!page_open()) {
        if (g_editing) stop_editing(false);
        return 0;
    }
    if (!g_loaded) load();
    const SDL_Event *ev = static_cast<const SDL_Event *>(raw);
    if (g_editing) {
        if (spyro_menu_raw_event) ev = static_cast<const SDL_Event *>(spyro_menu_raw_event);  /* the real key */
        const size_t cap = row_id(g_row) == kRoom ? kRoomMax : kNameMax;
        switch (ev->type) {
        case SDL_EVENT_TEXT_INPUT:
            for (const char *c = ev->text.text; *c; ++c)
                if (*c >= 0x20 && *c < 0x7F && *c != '"' && *c != '\\' && g_edit.size() < cap) g_edit += *c;
            return 1;
        case SDL_EVENT_KEY_DOWN:
            switch (ev->key.scancode) {
            case SDL_SCANCODE_BACKSPACE: if (!g_edit.empty()) g_edit.pop_back(); break;
            case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: stop_editing(true); break;
            case SDL_SCANCODE_ESCAPE: stop_editing(false); break;
            default: break;
            }
            return 1;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            if (ev->gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) stop_editing(true);
            if (ev->gbutton.button == SDL_GAMEPAD_BUTTON_EAST) stop_editing(false);
            return 1;
        case SDL_EVENT_KEY_UP: case SDL_EVENT_GAMEPAD_BUTTON_UP: case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            return 1;
        default:
            return 0;
        }
    }
    int dir = 0, side = 0, accept = 0, back = 0;
    if (ev->type == SDL_EVENT_KEY_DOWN) {
        switch (ev->key.scancode) {
        case SDL_SCANCODE_UP: dir = -1; break;
        case SDL_SCANCODE_DOWN: dir = 1; break;
        case SDL_SCANCODE_LEFT: side = -1; break;
        case SDL_SCANCODE_RIGHT: side = 1; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
            accept = !ev->key.repeat; break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: back = !ev->key.repeat; break;
        default: return 0;
        }
    } else if (ev->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        switch (ev->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: dir = -1; break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: dir = 1; break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: side = -1; break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: side = 1; break;
        case SDL_GAMEPAD_BUTTON_SOUTH: accept = 1; break;
        case SDL_GAMEPAD_BUTTON_EAST: back = 1; break;
        default: return 1;
        }
    } else if (ev->type == SDL_EVENT_KEY_UP || ev->type == SDL_EVENT_GAMEPAD_BUTTON_UP ||
               ev->type == SDL_EVENT_GAMEPAD_AXIS_MOTION || ev->type == SDL_EVENT_TEXT_INPUT) {
        return 1;  /* the page owns the input while it is open */
    } else {
        return 0;
    }
    if (dir) g_row = (g_row + dir + visible_count()) % visible_count();
    if (side) step_value(side);
    if (accept) {
        const int id = row_id(g_row);
        if (id == kRoom || id == kName) start_editing();
        else if (id == kApply) apply();
        else step_value(1);
    }
    if (g_row >= visible_count()) g_row = visible_count() - 1;   /* Max players went away */
    if (back) spyro_menu_close_page();
    return 1;
}

struct Install {
    Install() { spyro_menu_add_direct_page(&kPage, page_event); }
} g_install;

}  // namespace
#endif
