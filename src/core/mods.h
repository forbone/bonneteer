/* mods.h - finding data files and mods.
 *
 * data/ and mods/ sit next to the executable, or one folder up (so build/game.exe uses the
 * repository's), or in the working folder. A mod is a folder in mods/; mods are read in
 * folder-name order, and a folder whose name starts with "_" (or ".") is skipped, so renaming one
 * switches it off. Each kind of moddable thing has its own file extension (.emote, or a game's own).
 * Built as part of bonneteer, data files are also looked for in the bonneteer checkout itself
 * (BONNETEER_DATA_DIR), so a game built against one reads its data.
 */
#ifndef CORE_MODS_H
#define CORE_MODS_H

#include <stdbool.h>

/* The path of data/<rel> that exists, e.g. mods_data_path("jiggle.cfg", ...). */
bool mods_data_path(const char *rel, char *out, int size);
/* The mods folder, or false when there is none. */
bool mods_dir(char *out, int size);

/* Calls fn for every file with this extension (".gender") in every mod, mods in folder-name
 * order and files sorted within each. mod: the folder's name. Returns how many files it found;
 * modNames (optional) gets the mods that had any, comma separated. */
typedef void (*ModsFileFn)(const char *path, const char *mod, void *user);
int mods_for_each(const char *ext, ModsFileFn fn, void *user, char *modNames, int namesSize);

/* A whole file, NUL-terminated (free it), or NULL. */
char *mods_read_file(const char *path);

#endif
