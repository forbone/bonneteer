/* export_characters - writes the bonneteer viewer's three people to <dir>/{you,william,mira}.chr.
 *
 * The viewer loads them as saved CharacterParts (character/parts.h), so it starts without generating
 * anyone. Usage: export_characters data/characters
 */
#include <stdio.h>
#include <string.h>

#include "character/chargen.h"
#include "character/parts.h"

/* the first seed from `from` that's clearly a man / a woman */
static uint32_t find_seed(uint32_t from, bool fem)
{
    for (uint32_t s = from; s < from + 2000; s++) {
        CharacterDesc d;
        chargen_random(s, &d);
        if (fem ? d.femininity > 0.78f : d.femininity < 0.22f) return s;
    }
    return from;
}

static void make_character(uint32_t seed, CharacterDesc *d)
{
    chargen_random(seed, d);
    if (d->race != RACE_ELF) chargen_random_race(seed, RACE_HUMAN, d);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: export_characters <dir>\n");
        return 2;
    }
    static const char *const NAMES[3] = { "you", "william", "mira" };
    CharacterDesc d[3];
    make_character(7u, &d[0]);
    make_character(find_seed(4100u, false), &d[1]);
    make_character(find_seed(5200u, true), &d[2]);
    d[1].facialHair = FACIAL_FULL_BEARD;
    d[2].facialHair = FACIAL_NONE;

    for (int i = 0; i < 3; i++) {
        CharacterParts p;
        chargen_parts(&d[i], &p);
        char path[1024];
        snprintf(path, sizeof path, "%s/%s.chr", argv[1], NAMES[i]);
        if (!character_parts_save(&p, path)) {
            fprintf(stderr, "export_characters: can't write %s\n", path);
            return 1;
        }
        char outfit[256];
        chargen_outfit_summary(&d[i].outfit, outfit, sizeof outfit);
        printf("%s: seed %u, %s, %d vertices, %s\n", path, d[i].seed, chargen_race_title(&d[i]), p.body.count, outfit);
        character_parts_free(&p);
    }
    return 0;
}
