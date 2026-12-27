/* openpete_language.h - the language of the host's own menus and notices.
 *
 * The strings are written in English where they are used. openpete_tr gives the
 * Spanish of one of them while the player has Spanish selected (the LANGUAGE
 * row), and the same pointer otherwise or when the table does not hold it. */
#ifndef OPENPETE_LANGUAGE_H
#define OPENPETE_LANGUAGE_H

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Set the language of the menus: 1 Spanish, 0 English. Any thread. */
void openpete_language_set_spanish(int on);

/** @brief Report whether the menus are in Spanish. Any thread. */
int openpete_language_spanish(void);

/** @brief Translate a string of the menus.
 *
 * @param english The exact English string, or NULL.
 * @return A static UTF-8 string, or @p english itself when there is nothing to translate. */
const char* openpete_tr(const char* english);

#ifdef __cplusplus
}
#endif

#endif
