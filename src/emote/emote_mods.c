/* emote_mods.c - see emote_mods.h. */
#include "emote/emote_mods.h"
#include "emote/emote_vocab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

/* ------------------------------------------------------------------ listing folders */

typedef struct Names { char **v; int n, cap; } Names;

static void names_push(Names *l, const char *s)
{
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 16;
        l->v = realloc(l->v, sizeof *l->v * (size_t)l->cap);
    }
    size_t n = strlen(s);
    l->v[l->n] = malloc(n + 1);
    memcpy(l->v[l->n++], s, n + 1);
}

static void names_free(Names *l)
{
    for (int i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    memset(l, 0, sizeof *l);
}

static int cmp_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static bool is_dir(const char *path)
{
#ifdef _WIN32
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

/* The entries of a folder (names only, without "." and ".."), sorted. */
static void list_dir(const char *dir, Names *out)
{
#ifdef _WIN32
    char pat[1100];
    snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (strcmp(fd.cFileName, ".") && strcmp(fd.cFileName, "..")) names_push(out, fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e = readdir(d); e; e = readdir(d))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names_push(out, e->d_name);
    closedir(d);
#endif
    if (out->n > 1) qsort(out->v, (size_t)out->n, sizeof *out->v, cmp_name);
}

static bool ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s), k = strlen(suffix);
    return n >= k && !strcmp(s + n - k, suffix);
}

/* Every file under dir with the extension, sorted by path within each folder. */
static void files_in(const char *dir, const char *ext, Names *out)
{
    Names here = { 0 };
    list_dir(dir, &here);
    for (int i = 0; i < here.n; i++) {
        char path[1100];
        snprintf(path, sizeof path, "%s/%s", dir, here.v[i]);
        if (is_dir(path)) files_in(path, ext, out);
        else if (ends_with(here.v[i], ext)) names_push(out, path);
    }
    names_free(&here);
}

int emote_mods_for_each(const char *modsDir, const char *ext, EmoteModsFileFn fn, void *user, char *modNames, int namesSize)
{
    if (modNames && namesSize > 0) modNames[0] = 0;
    if (!modsDir || !modsDir[0]) return 0;
    Names mods = { 0 };
    list_dir(modsDir, &mods);
    int total = 0;
    for (int m = 0; m < mods.n; m++) {
        const char *name = mods.v[m];
        if (name[0] == '_' || name[0] == '.') continue;
        char dir[1100];
        snprintf(dir, sizeof dir, "%s/%s", modsDir, name);
        if (!is_dir(dir)) continue;
        Names files = { 0 };
        files_in(dir, ext, &files);
        for (int i = 0; i < files.n; i++) fn(files.v[i], name, user);
        if (files.n && modNames) {
            size_t l = strlen(modNames);
            snprintf(modNames + l, (size_t)namesSize - l, "%s%s", l ? ", " : "", name);
        }
        total += files.n;
        names_free(&files);
    }
    names_free(&mods);
    return total;
}

int emote_list_files(const char *dir, const char *ext, EmoteModsFileFn fn, void *user)
{
    if (!dir || !dir[0] || !is_dir(dir)) return 0;
    Names files = { 0 };
    files_in(dir, ext, &files);
    for (int i = 0; i < files.n; i++) fn(files.v[i], dir, user);
    int n = files.n;
    names_free(&files);
    return n;
}

/* ------------------------------------------------------------------ loading */

static bool find_mods_dir(const char *root, char *out, int size)
{
    const char *fmts[] = { "%smods", "%s../mods" };
    if (root && root[0]) {
        for (int i = 0; i < 2; i++) {
            snprintf(out, (size_t)size, fmts[i], root);
            if (is_dir(out)) return true;
        }
    }
    snprintf(out, (size_t)size, "mods");
    return is_dir(out);
}

static void load_one(const char *path, const char *mod, void *user)
{
    int *n = user;
    if (emote_vocab_load_file(path, mod)) (*n)++;
}

bool emote_mods_reload(const char *root, bool withMods, EmoteModsReport *rep)
{
    EmoteModsReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    emote_vocab_clear();

    /* the vocabulary wants the root with a trailing separator ("bin/") */
    char r[1024] = "";
    if (root && root[0]) {
        size_t n = strlen(root);
        snprintf(r, sizeof r, "%s%s", root, (root[n - 1] == '/' || root[n - 1] == '\\') ? "" : "/");
    }
    emote_vocab_set_root(r);
    bool ok = emote_vocab_load_base();
    if (ok) rep->files++;

    if (withMods && find_mods_dir(r, rep->modsDir, sizeof rep->modsDir)) {
        int n = 0;
        emote_mods_for_each(rep->modsDir, ".emote", load_one, &n, rep->modNames, sizeof rep->modNames);
        for (const char *p = rep->modNames; *p; p++) rep->mods += *p == ',';
        if (rep->modNames[0]) rep->mods++;
        rep->files += n;
    } else {
        rep->modsDir[0] = 0;
    }
    emote_vocab_finish();
    rep->phrases = emote_phrase_count(NULL);
    rep->pieces = emote_piece_count();
    rep->behaviours = emote_behaviour_count();
    return ok;
}
