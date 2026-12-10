/* emote_mods.h - loads the emote vocabulary from disk: data/emote/base.emote, then every mod.
 *
 * A mod is a folder in mods/ holding .emote files: phrases, pieces and behaviours in the format
 * described at the top of data/emote/base.emote. Mods load in folder-name order; a folder whose
 * name starts with "_" or "." is skipped, so renaming one switches it off.
 *
 * Both folders are looked for under `root` (normally your executable's folder), then one folder
 * up from it, then in the working folder. If your engine keeps files somewhere a C program can't
 * fopen() (an asset bundle, a browser), skip this file and call emote_vocab_load_text() yourself.
 *
 * Plain C11 (plus <dirent.h> or the Win32 API to list folders).
 */
#ifndef EMOTE_EMOTE_MODS_H
#define EMOTE_EMOTE_MODS_H

#include <stdbool.h>

typedef struct EmoteModsReport {
    int mods, files;               /* mods and files read */
    int phrases, pieces, behaviours;
    char modNames[256];            /* "example, more_gestures" */
    char modsDir[1024];            /* where the mods were found ("" = no mods folder) */
} EmoteModsReport;

/* Forgets the current vocabulary and reads it all again: the base file, then the mods (unless
 * withMods is false). root may be NULL or "" (the working folder). Returns false if the base file
 * can't be found. Warnings stay in emote_vocab_messages(). report may be NULL. */
bool emote_mods_reload(const char *root, bool withMods, EmoteModsReport *report);

/* Calls fn for every file with this extension (".emote") in every mod under modsDir, mods in
 * folder-name order and files sorted within each (subfolders included). mod: the folder's name.
 * Returns how many files it found; modNames (optional) gets the mods that had any. */
typedef void (*EmoteModsFileFn)(const char *path, const char *mod, void *user);
int emote_mods_for_each(const char *modsDir, const char *ext, EmoteModsFileFn fn, void *user, char *modNames,
                        int namesSize);

/* Calls fn for every file with this extension in dir and its subfolders, sorted by path within
 * each folder (mod: the folder it's in). Returns how many. A portable folder listing for tools. */
int emote_list_files(const char *dir, const char *ext, EmoteModsFileFn fn, void *user);

#endif
