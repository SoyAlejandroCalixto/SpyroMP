/* openpete_state_keys.h - the switch for the save-state keys.
 *
 * The quick-save, quick-load and slot keys (savestate_save / _load / _cycle)
 * and the rewind key are a development aid here: off by default, so a player
 * pressing 1, 2 or 3 does nothing, and turned on from the menu's ADVANCED
 * page. While on, a timeline jump is also allowed with a mod that declares
 * no state posture (the online mod): the tester accepts the desync. The
 * scripted save and load (--state-save-on-frame, --state-load-on-frame) are
 * not affected. Session only, not saved. */
#ifndef OPENPETE_STATE_KEYS_H
#define OPENPETE_STATE_KEYS_H
#ifdef __cplusplus
extern "C" {
#endif

/** @brief Report whether the save-state keys act; any thread. */
int openpete_dev_state_keys_enabled(void);

/** @brief Turn the save-state keys on or off; any thread. */
void openpete_dev_state_keys_set(int on);

#ifdef __cplusplus
}
#endif
#endif
