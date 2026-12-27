/* core/input/pad_search.c - which of SDL's gamepad searches the boot runs.
 * See openpete_host_input_choose_pad_search in openpete_host_input.h. */
#include "openpete_host_input.h"
#include "openpete_log.h"

#include <SDL3/SDL.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/** @brief Report whether a raw input device is a pad or stick only DirectInput reads.
 *
 * Asks the raw input list, which answers from the driver's data without
 * talking to the device.
 * @param dev The device.
 * @return 1 for one, else 0. */
static int needs_directinput(HANDLE dev) {
    RID_DEVICE_INFO info;
    UINT size = sizeof info;
    memset(&info, 0, sizeof info);
    info.cbSize = sizeof info;
    if (GetRawInputDeviceInfoA(dev, RIDI_DEVICEINFO, &info, &size) == (UINT)-1 || info.dwType != RIM_TYPEHID) return 0;
    /* Generic desktop page: joystick, gamepad, multi-axis controller. */
    if (info.hid.usUsagePage != 1 || (info.hid.usUsage != 4 && info.hid.usUsage != 5 && info.hid.usUsage != 8)) return 0;
    switch (info.hid.dwVendorId) {   /* SDL has its own drivers: Microsoft, Sony, Nintendo, Valve */
    case 0x045E: case 0x054C: case 0x057E: case 0x28DE: return 0;
    default: break;
    }
    char name[512] = "";
    size = sizeof name - 1;
    if (GetRawInputDeviceInfoA(dev, RIDI_DEVICENAME, name, &size) == (UINT)-1) return 1;
    return strstr(name, "IG_") == NULL && strstr(name, "ig_") == NULL;   /* the mark of an XInput pad */
}
#endif

void openpete_host_input_choose_pad_search(void)
{
#ifdef _WIN32
    static RAWINPUTDEVICELIST list[256];
    UINT count = sizeof list / sizeof list[0];
    const UINT n = GetRawInputDeviceList(list, &count, sizeof list[0]);
    if (n == (UINT)-1) return;   /* unknown: keep SDL's own search */
    for (UINT i = 0; i < n; i++)
        if (needs_directinput(list[i].hDevice)) {
            OPL_INFO_F("input", "a connected pad needs DirectInput: searching with it");
            return;
        }
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
#endif
}
