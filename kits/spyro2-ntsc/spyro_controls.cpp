/* spyro_controls.cpp -- the "Controls" page of Spyro 2's options menu.
 *
 * One row per PS1 button with its keyboard key and controller button. Accept
 * on a row waits for the next key or controller button and binds it:
 *   - keys go to keybinds.ini (psx_keybinds_*, player 1; players count from 1),
 *   - controller buttons to input.ini's [mapping] (then the runtime reloads it).
 * The last row puts both back to the defaults.
 *
 * The rows are drawn by spyro_menu_ui.cpp (spyro_menu_add_page); input comes
 * first to this file through spyro_menu.cpp's event hook (main thread).
 */
#if defined(RECOMP_LAUNCHER) && defined(__has_include)
#if __has_include("psx_menu_host.h") && __has_include("recomp_runtime_ui_internal.h") && \
    __has_include("psx_keybinds.h")
#define SPYRO_CONTROLS 1
#endif
#endif

#if defined(SPYRO_CONTROLS)
#include "psx_menu_host.h"
#include "psx_keybinds.h"
#include "recomp_runtime_ui_internal.h"
#include <SDL3/SDL.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
void spyro_menu_add_page(const SpyroMenuExtraPage *page,
                         int (*event)(const void *sdl_event, const PsxMenuHost *host));
}

namespace {

/* The buttons Spyro 2 uses, in the order shown; ini names as in both files. */
struct Button { const char *ini, *label, *pad_default; };
const Button kButtons[] = {
    {"up", "Up", "dpup"},          {"down", "Down", "dpdown"},
    {"left", "Left", "dpleft"},    {"right", "Right", "dpright"},
    {"cross", "Cross (jump)", "a"}, {"circle", "Circle (flame)", "b"},
    {"square", "Square (charge)", "x"}, {"triangle", "Triangle (look)", "y"},
    {"l1", "L1", "leftshoulder"},  {"r1", "R1", "rightshoulder"},
    {"l2", "L2", "lefttrigger"},   {"r2", "R2", "righttrigger"},
    {"start", "Start", "start"},   {"select", "Select", "back"},
};
constexpr int kButtonCount = (int)(sizeof kButtons / sizeof kButtons[0]);
constexpr int kRowReset = kButtonCount;  /* "Reset to defaults" */

std::mutex g_lock;            /* rows read on the GL thread, changed on the main one */
int g_row = 0;
bool g_capturing = false;
std::string g_pad[kButtonCount];  /* input.ini [mapping] values */
bool g_loaded = false;

std::string exe_dir() {
    const char *base = SDL_GetBasePath();
    return base ? std::string(base) : std::string("./");
}
std::string input_ini() { return exe_dir() + "input.ini"; }

int keybind_index(const char *ini) {
    const int n = psx_keybinds_button_count();
    for (int i = 0; i < n; ++i)
        if (const char *name = psx_keybinds_button_name(i)) if (std::strcmp(name, ini) == 0) return i;
    return -1;
}

std::vector<std::string> read_lines(const std::string &path) {
    std::vector<std::string> out;
    if (std::FILE *f = std::fopen(path.c_str(), "rb")) {
        std::string cur;
        int c;
        while ((c = std::fgetc(f)) != EOF) {
            if (c == '\n') { out.push_back(cur); cur.clear(); }
            else if (c != '\r') cur += (char)c;
        }
        if (!cur.empty()) out.push_back(cur);
        std::fclose(f);
    }
    return out;
}

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

/* [mapping] entries of input.ini, defaults where missing. */
void load_pad() {
    for (int i = 0; i < kButtonCount; ++i) g_pad[i] = kButtons[i].pad_default;
    bool in_mapping = false;
    for (const std::string &raw : read_lines(input_ini())) {
        const std::string l = trim(raw);
        if (l.empty() || l[0] == ';' || l[0] == '#') continue;
        if (l[0] == '[') { in_mapping = l == "[mapping]"; continue; }
        if (!in_mapping) continue;
        const size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(l.substr(0, eq)), val = trim(l.substr(eq + 1));
        for (int i = 0; i < kButtonCount; ++i) if (k == kButtons[i].ini) g_pad[i] = val;
    }
    g_loaded = true;
}

/* Rewrites input.ini's [mapping] lines for our buttons, keeping the rest. */
void save_pad() {
    std::vector<std::string> lines = read_lines(input_ini());
    bool written[kButtonCount] = {};
    int mapping_end = -1;
    bool in_mapping = false;
    for (size_t li = 0; li < lines.size(); ++li) {
        const std::string l = trim(lines[li]);
        if (!l.empty() && l[0] == '[') {
            if (in_mapping) mapping_end = (int)li;
            in_mapping = l == "[mapping]";
            continue;
        }
        if (!in_mapping) continue;
        const size_t eq = l.find('=');
        if (eq == std::string::npos || l[0] == ';') continue;
        const std::string k = trim(l.substr(0, eq));
        for (int i = 0; i < kButtonCount; ++i)
            if (k == kButtons[i].ini) { lines[li] = k + " = " + g_pad[i]; written[i] = true; }
    }
    if (in_mapping) mapping_end = (int)lines.size();
    std::vector<std::string> add;
    for (int i = 0; i < kButtonCount; ++i)
        if (!written[i]) add.push_back(std::string(kButtons[i].ini) + " = " + g_pad[i]);
    if (!add.empty()) {
        if (mapping_end < 0) { lines.push_back("[mapping]"); mapping_end = (int)lines.size(); }
        lines.insert(lines.begin() + mapping_end, add.begin(), add.end());
    }
    if (std::FILE *f = std::fopen(input_ini().c_str(), "wb")) {
        for (const std::string &l : lines) { std::fputs(l.c_str(), f); std::fputc('\n', f); }
        std::fclose(f);
    }
}

/* Short names for controller sources (Xbox layout, as SDL names them). */
std::string pad_label(const std::string &src) {
    static const struct { const char *src, *label; } kNames[] = {
        {"a", "A"}, {"b", "B"}, {"x", "X"}, {"y", "Y"}, {"back", "Back"}, {"start", "Start"},
        {"leftshoulder", "LB"}, {"rightshoulder", "RB"}, {"lefttrigger", "LT"}, {"righttrigger", "RT"},
        {"leftstick", "LS click"}, {"rightstick", "RS click"}, {"dpup", "D-pad up"},
        {"dpdown", "D-pad down"}, {"dpleft", "D-pad left"}, {"dpright", "D-pad right"},
        {"guide", "Guide"}, {"misc1", "Share"},
    };
    std::string first = src.substr(0, src.find(','));
    first = trim(first);
    while (!first.empty() && (first.back() == '+' || first.back() == '-')) first.pop_back();
    for (const auto &n : kNames) if (first == n.src) return n.label;
    return first.empty() ? std::string("-") : first;
}

std::string key_label(int bind_index) {
    if (bind_index < 0) return "-";
    const SDL_Scancode sc = psx_keybinds_get_button(1, bind_index);
    if (sc == SDL_SCANCODE_UNKNOWN) return "-";
    const char *name = SDL_GetScancodeName(sc);
    return name && name[0] ? name : "?";
}

/* ---------------------------------------------------------------- page */
int page_row_count(void) { return kButtonCount + 1; }

int page_row(int i, char *label, size_t label_cap, char *value, size_t value_cap) {
    std::lock_guard<std::mutex> lk(g_lock);
    if (!g_loaded) load_pad();
    if (i == kRowReset) {
        std::snprintf(label, label_cap, "%s", "Reset to defaults");
        value[0] = '\0';
    } else if (i >= 0 && i < kButtonCount) {
        std::snprintf(label, label_cap, "%s", kButtons[i].label);
        if (g_capturing && i == g_row) std::snprintf(value, value_cap, "%s", "...");
        else std::snprintf(value, value_cap, "%s  /  %s", key_label(keybind_index(kButtons[i].ini)).c_str(),
                           pad_label(g_pad[i]).c_str());
    }
    return i == g_row;
}

const char *page_note(void) {
    std::lock_guard<std::mutex> lk(g_lock);
    if (g_capturing) return "Press a key or a controller button. Escape cancels.";
    if (g_row == kRowReset) return "Puts every key and controller button back to the defaults.";
    return "Keyboard key / controller button. Accept, then press the new one.";
}

const SpyroMenuExtraPage kPage = {"Controls", page_row_count, page_row, page_note};

bool page_open() {
    RecompRuntimeUi *ui = spyro_menu_model;
    return ui && ui->open && ui->in_section && ui->section_index < ui->section_count &&
           std::strcmp(ui->sections[ui->section_index], kPage.section) == 0;
}

void bind_key(SDL_Scancode sc, const PsxMenuHost *host) {
    const int bi = keybind_index(kButtons[g_row].ini);
    if (bi < 0) return;
    psx_keybinds_set_button(1, bi, sc);
    psx_keybinds_save();
    if (host && host->reload_bindings) host->reload_bindings();
}

void bind_pad(const char *src, const PsxMenuHost *host) {
    g_pad[g_row] = src;
    save_pad();
    if (host && host->reload_bindings) host->reload_bindings();
}

void reset_all(const PsxMenuHost *host) {
    psx_keybinds_reset_player(1);
    psx_keybinds_save();
    for (int i = 0; i < kButtonCount; ++i) g_pad[i] = kButtons[i].pad_default;
    save_pad();
    if (host && host->reload_bindings) host->reload_bindings();
}

void leave_page() {
    if (RecompRuntimeUi *ui = spyro_menu_model) recomp_runtime_ui_leave_section(ui);
}

int page_event(const void *raw, const PsxMenuHost *host) {
    if (!page_open()) {
        std::lock_guard<std::mutex> lk(g_lock);
        g_capturing = false;
        return 0;
    }
    const SDL_Event *ev = static_cast<const SDL_Event *>(raw);
    std::lock_guard<std::mutex> lk(g_lock);
    if (!g_loaded) load_pad();
    if (g_capturing) {
        if (spyro_menu_raw_event) ev = static_cast<const SDL_Event *>(spyro_menu_raw_event);  /* the real key */
        switch (ev->type) {
        case SDL_EVENT_KEY_DOWN:
            if (ev->key.repeat) return 1;
            if (ev->key.scancode != SDL_SCANCODE_ESCAPE) bind_key(ev->key.scancode, host);
            g_capturing = false;
            return 1;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
            const char *src = SDL_GetGamepadStringForButton((SDL_GamepadButton)ev->gbutton.button);
            if (src) bind_pad(src, host);
            g_capturing = false;
            return 1;
        }
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if ((ev->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ||
                 ev->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) && ev->gaxis.value > 16000) {
                bind_pad(ev->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? "lefttrigger" : "righttrigger", host);
                g_capturing = false;
            }
            return 1;
        case SDL_EVENT_KEY_UP:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            return 1;
        default:
            return 0;
        }
    }
    int dir = 0, accept = 0, back = 0;
    if (ev->type == SDL_EVENT_KEY_DOWN) {
        switch (ev->key.scancode) {
        case SDL_SCANCODE_UP: dir = -1; break;
        case SDL_SCANCODE_DOWN: dir = 1; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
            accept = !ev->key.repeat; break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: back = !ev->key.repeat; break;
        default: return 0;
        }
    } else if (ev->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        switch (ev->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: dir = -1; break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: dir = 1; break;
        case SDL_GAMEPAD_BUTTON_SOUTH: accept = 1; break;
        case SDL_GAMEPAD_BUTTON_EAST: back = 1; break;
        default: return 1;
        }
    } else if (ev->type == SDL_EVENT_KEY_UP || ev->type == SDL_EVENT_GAMEPAD_BUTTON_UP ||
               ev->type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        return 1;  /* the page owns the input while it is open */
    } else {
        return 0;
    }
    if (dir) g_row = (g_row + dir + page_row_count()) % page_row_count();
    if (accept) {
        if (g_row == kRowReset) reset_all(host);
        else g_capturing = true;
    }
    if (back) leave_page();
    return 1;
}

struct Install {
    Install() {
        spyro_menu_add_page(&kPage, page_event);
    }
} g_install;

}  // namespace
#endif
