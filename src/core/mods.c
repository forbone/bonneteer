/* mods.c - see mods.h. */
#include "core/mods.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "raylib.h"

static bool first_existing(const char *rel, bool dir, char *out, int size)
{
    const char *app = GetApplicationDirectory();
    const char *fmts[] = { "%s%s", "%s../%s" };
    for (int i = 0; i < 2; i++) {
        snprintf(out, (size_t)size, fmts[i], app, rel);
        if (dir ? DirectoryExists(out) : FileExists(out)) return true;
    }
    snprintf(out, (size_t)size, "%s", rel);
    return dir ? DirectoryExists(out) : FileExists(out);
}

bool mods_data_path(const char *rel, char *out, int size)
{
    char r[512];
    snprintf(r, sizeof r, "data/%s", rel);
    if (first_existing(r, false, out, size)) return true;
#ifdef BONNETEER_DATA_DIR
    /* the bonneteer checkout this was built from (a game built against it) */
    snprintf(out, (size_t)size, "%s%s", BONNETEER_DATA_DIR, rel);
    if (FileExists(out)) return true;
    snprintf(out, (size_t)size, "%s", r);
#endif
    return false;
}

bool mods_dir(char *out, int size) { return first_existing("mods", true, out, size); }

static int cmp_path(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

int mods_for_each(const char *ext, ModsFileFn fn, void *user, char *modNames, int namesSize)
{
    if (modNames && namesSize > 0) modNames[0] = 0;
    char dir[1024];
    if (!mods_dir(dir, sizeof dir)) return 0;
    FilePathList list = LoadDirectoryFiles(dir);
    char **mods = malloc(sizeof(char *) * (list.count ? list.count : 1));
    int nm = 0, total = 0;
    for (unsigned i = 0; i < list.count; i++)
        if (DirectoryExists(list.paths[i])) mods[nm++] = list.paths[i];
    qsort(mods, (size_t)nm, sizeof *mods, cmp_path);
    for (int m = 0; m < nm; m++) {
        const char *name = GetFileName(mods[m]);
        if (name[0] == '_' || name[0] == '.') continue;
        FilePathList files = LoadDirectoryFilesEx(mods[m], ext, true);
        char **paths = malloc(sizeof(char *) * (files.count ? files.count : 1));
        for (unsigned i = 0; i < files.count; i++) paths[i] = files.paths[i];
        qsort(paths, files.count, sizeof *paths, cmp_path);
        for (unsigned i = 0; i < files.count; i++) fn(paths[i], name, user);
        if (files.count && modNames) {
            size_t l = strlen(modNames);
            snprintf(modNames + l, (size_t)namesSize - l, "%s%s", l ? ", " : "", name);
        }
        total += (int)files.count;
        free(paths);
        UnloadDirectoryFiles(files);
    }
    free(mods);
    UnloadDirectoryFiles(list);
    return total;
}

char *mods_read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)(n > 0 ? n : 0) + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)(n > 0 ? n : 0), f);
    fclose(f);
    buf[got] = 0;
    return buf;
}
