/* chargen_desc_test.c - character descriptions as text (character/chargen_desc.c).
 *
 * For many seeds: the text a description writes reads back into a description that writes the
 * same text; "seed=N" alone is the character chargen_random(N) makes; restyling into another race
 * keeps what was changed by hand; frame=fem / frame=masc pick that frame. */
#include <stdio.h>
#include <string.h>

#include "character/chargen.h"

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

int main(int argc, char **argv)
{
    static char a[8192], b[8192], c[8192];
    for (uint32_t seed = 1; seed <= 300; seed++) {
        CharacterDesc d, e, f;
        chargen_random(seed, &d);
        int n = chargen_desc_write(&d, a, sizeof a);
        CHECK(n > 0 && n < (int)sizeof a, "seed %u: %d bytes", seed, n);
        CHECK(chargen_desc_read(a, &e), "seed %u: read", seed);
        chargen_desc_write(&e, b, sizeof b);
        CHECK(!strcmp(a, b), "seed %u: round trip differs\n  %s\n  %s", seed, a, b);

        char s[32];
        snprintf(s, sizeof s, "seed=%u", seed);
        chargen_desc_read(s, &f);
        chargen_desc_write(&f, c, sizeof c);
        CHECK(!strcmp(a, c), "seed %u: seed=N isn't chargen_random(N)", seed);
    }

    /* restyle: a hand-made change survives a change of race; the clothes follow the outfit */
    CharacterDesc d, r;
    chargen_desc_read("seed=42;race=human;outfit=mage;hairStyle=twintails;height=1.6", &d);
    chargen_desc_restyle(&d, RACE_DEMON, -1, &r);
    CHECK(r.race == RACE_DEMON, "restyle: race");
    CHECK(r.hairStyle == HAIR_TWINTAILS, "restyle: kept the hairstyle");
    CHECK(r.height > 1.59f && r.height < 1.61f, "restyle: kept the height (%.2f)", (double)r.height);
    CHECK(r.horns, "restyle: a demon has horns");
    chargen_desc_restyle(&r, -1, OUTFIT_KNIGHT, &d);
    CHECK(d.outfit.kind == OUTFIT_KNIGHT && d.race == RACE_DEMON && d.hairStyle == HAIR_TWINTAILS, "restyle: outfit");

    /* frame */
    for (uint32_t s = 1; s < 40; s++) {
        char t[64];
        snprintf(t, sizeof t, "seed=%u;frame=fem", s * 101u);
        chargen_desc_read(t, &d);
        CHECK(d.femininity > 0.7f, "frame=fem from %u: %.2f", s * 101u, (double)d.femininity);
        snprintf(t, sizeof t, "seed=%u frame=masc", s * 101u);
        chargen_desc_read(t, &d);
        CHECK(d.femininity < 0.3f, "frame=masc from %u: %.2f", s * 101u, (double)d.femininity);
    }

    /* junk is ignored, not fatal */
    CHECK(chargen_desc_read("seed=5;nonsense=3;height=abc;hair=#zzzzzz;race=dragon", &d), "junk");
    const char *schema = chargen_desc_schema();
    CHECK(schema && strstr(schema, "\"key\":\"hem2.trimCol\"") && strstr(schema, "\"palettes\""), "schema");

    /* in plain English: every race and outfit, all three pronouns and none; --show prints some */
    const bool show = argc > 1 && !strcmp(argv[1], "--show");
    static const char *const PRONOUNS[] = { "she", "he", "they", NULL };
    static const char *const RACE_KEY[] = { "human", "elf", "orc", "demon", "catfolk" };
    static const char *const RACE_WORD[] = { "", "elf", "orc", "cubus", "catfolk" };   /* succubus / incubus */
    for (int race = 0; race < RACE_COUNT; race++)
        for (int outfit = 0; outfit < OUTFIT_COUNT; outfit++)
            for (int p = 0; p < 4; p++) {
                char t[96], line[1024];
                snprintf(t, sizeof t, "seed=%d;race=%s", 1000 + race * 37 + outfit * 7 + p, RACE_KEY[race]);
                chargen_desc_read(t, &d);
                CharacterDesc o;
                chargen_random_outfit(d.seed, race, outfit, &o);
                d.outfit = o.outfit;
                int n = chargen_describe(&d, "Ada", PRONOUNS[p], line, sizeof line);
                CHECK(n > 80 && n < (int)sizeof line, "describe %s: length %d", t, n);
                CHECK(!strncmp(line, "Ada is a", 8), "describe %s: starts with the name: %s", t, line);
                CHECK(!strstr(line, "(null)") && !strstr(line, "  ") && !strstr(line, " ,") && !strstr(line, " a a") &&
                      !strstr(line, " a e") && !strstr(line, " a o") && line[n - 1] == '.', "describe %s: %s", t, line);
                CHECK(!RACE_WORD[race][0] || strstr(line, RACE_WORD[race]), "describe %s: race: %s", t, line);
                CHECK(!PRONOUNS[p] || strstr(line, p == 0 ? " She " : p == 1 ? " He " : " They "),
                      "describe %s: pronoun: %s", t, line);
                CHECK(p != 2 || (!strstr(line, "They is") && !strstr(line, "They has") && !strstr(line, "They wears")),
                      "describe %s: they: %s", t, line);
                /* no name: it starts with the pronoun */
                chargen_describe(&d, NULL, PRONOUNS[p], line, sizeof line);
                const char *opening = p == 0 ? "She is a " : p == 1 ? "He is a " : p == 2 ? "They are a " : "";
                CHECK(!strncmp(line, opening, strlen(opening)), "describe %s: unnamed: %s", t, line);
                chargen_describe(&d, "Ada", PRONOUNS[p], line, sizeof line);
                if (show && outfit % 4 == 0 && p == race % 3) printf("%s\n  %s\n\n", t, line);
            }

    printf("%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
    return fails ? 1 : 0;
}
