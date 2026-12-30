/* core/mods/mod_pack.h - a mod folder as one block of bytes, for the guests of a room.
 *
 * The player's own files never go in: data/ is left out whole, since mods keep
 * there what they read from the player's discs. */
#ifndef OPENPETE_MOD_PACK_H
#define OPENPETE_MOD_PACK_H

#include <stddef.h>
#include <stdint.h>

#define MOD_PACK_MOST (64u * 1024 * 1024)

/** @brief Pack a mod folder: its files, and of .build/ only the game's object and its stamp.
 *
 * @param dir The mod's folder.
 * @param game The running game's id.
 * @param id The mod id.
 * @param out Receives the malloc'd block, or NULL to compute only @p same.
 * @param size Receives its size, or NULL.
 * @param same Receives a hash of what the mod is: equal in two copies of the
 *             same mod even if each one compiled it.
 * @return 0, or -1 when it cannot be read or passes MOD_PACK_MOST. */
int mod_pack_build(const char* dir, const char* game, const char* id, uint8_t** out, size_t* size, char same[65]);

/** @brief Write a packed mod to a folder that does not exist yet.
 *
 * Refuses the whole block if a path in it would leave @p dir or write in data/.
 * @return 0, or -1. What was written before a failure stays. */
int mod_pack_write(const uint8_t* pack, size_t size, const char* dir);

/** @brief The SHA-256 of a block, in hex. */
void mod_pack_sum(const uint8_t* pack, size_t size, char out[65]);

#endif
