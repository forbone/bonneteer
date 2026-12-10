/* api_test.c - the public API, the way an engine uses it: load the vocabulary, build a cast,
 * parse a conversation, read the commands back from their text form and as JSON. Small on
 * purpose: tests/emote_test.c checks what the grammar understands. */
#include "emote/emote.h"
#include "emote/emote_corpus.h"
#include "emote/emote_json.h"
#include "emote/emote_mods.h"
#include "emote/emote_vocab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fails, g_checks;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_fails++;                                                                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                     \
        }                                                                                                              \
    } while (0)

static bool has_cmd(const EmoteScript *s, const EmoteCast *cast, const char *want)
{
    char line[512];
    for (int i = 0; i < s->count; i++) {
        emote_format_cmd(&s->cmds[i], cast, line, sizeof line);
        if (strstr(line, want)) return true;
    }
    return false;
}

int main(void)
{
    /* the vocabulary from disk, without and with mods */
    EmoteModsReport rep;
    CHECK(emote_mods_reload(NULL, false, &rep));
    CHECK(rep.phrases > 400);
    CHECK(rep.mods == 0);
    int basePhrases = rep.phrases;
    CHECK(emote_mods_reload(NULL, true, &rep));
    CHECK(rep.mods == 1 && !strcmp(rep.modNames, "example"));
    CHECK(rep.phrases > basePhrases);
    CHECK(emote_piece_find("fist_pump") >= 0);
    CHECK(emote_vocab_messages()[0] == 0);

    /* a cast built by hand */
    EmoteCast cast;
    emote_cast_init(&cast);
    int you = emote_cast_add_actor(&cast, "You", "adventurer", EMOTE_THEY, true);
    int william = emote_cast_add_actor(&cast, "William", "the guard", EMOTE_HE, false);
    int mira = emote_cast_add_actor(&cast, "Mira", "the elf", EMOTE_SHE, false);
    CHECK(you == 0 && william == 1 && mira == 2);
    CHECK(emote_cast_add_prop(&cast, "crate", "box", EMOTE_PROP_SEAT | EMOTE_PROP_SURFACE) == 0);
    CHECK(emote_cast_add_props_text(&cast, "mug | tankard,cup | hold\n# a comment\n\nbench | pew | seat lie\n") == 2);
    CHECK(emote_cast_find_prop(&cast, "bench") == 2);
    CHECK(emote_cast_find_actor(&cast, "mira") == mira);
    cast.speaker = mira;

    /* one message */
    static EmoteScript s;
    emote_parse("\"Hello!\" *She waves at William and sits on the crate.*", &cast, &s);
    CHECK(has_cmd(&s, &cast, "Mira wave t=William"));
    CHECK(has_cmd(&s, &cast, "Mira sit t=crate"));
    CHECK(s.clauseCount >= 2);
    bool said = false;
    for (int i = 0; i < s.clauseCount; i++) said |= s.clauses[i].said;
    CHECK(said);

    /* things that aren't happening aren't acted out */
    emote_parse("*She doesn't wave.*", &cast, &s);
    CHECK(!has_cmd(&s, &cast, "wave"));
    emote_parse("*She wants to hug him.*", &cast, &s);
    CHECK(!has_cmd(&s, &cast, "hug"));

    /* a conversation: "him" in the second message is the one from the first */
    EmoteContext ctx;
    emote_context_init(&ctx);
    cast.speaker = -1;
    emote_parse_in("William leans against the wall.", &cast, &ctx, &s);
    CHECK(has_cmd(&s, &cast, "William lean"));
    cast.speaker = mira;
    emote_parse_in("*I walk over and pat him on the shoulder.*", &cast, &ctx, &s);
    CHECK(has_cmd(&s, &cast, "Mira pat"));
    CHECK(has_cmd(&s, &cast, "t=William"));

    /* the text form reads back to the same commands */
    emote_parse("*She smiles and crosses her arms.*", &cast, &s);
    static char text[4096], again[4096];
    emote_format(&s, &cast, text, sizeof text);
    static EmoteScript back;
    CHECK(emote_parse_commands(text, &cast, &back) == s.count);
    emote_format(&back, &cast, again, sizeof again);
    CHECK(!strcmp(text, again));

    /* JSON, and the size it needs */
    static char json[1 << 16];
    int need = emote_script_json(&s, &cast, json, sizeof json);
    CHECK(need > 0 && need < (int)sizeof json);
    CHECK(json[0] == '{' && json[need - 1] == '}');
    CHECK(strstr(json, "\"expression\":\"smile\"") != NULL);
    char small[16];
    CHECK(emote_script_json(&s, &cast, small, sizeof small) == need);
    CHECK(strlen(small) == sizeof small - 1);

    /* a vocabulary from text, the way a browser or an asset bundle loads it */
    emote_vocab_clear();
    char *base = emote_read_file("data/emote/base.emote");
    CHECK(base != NULL);
    if (base) {
        CHECK(emote_vocab_load_text(base, "base", "base.emote"));
        CHECK(emote_vocab_load_text("phrase moonwalk ?backwards  =>  move dir=back loop\n", "inline", "inline.emote"));
        emote_vocab_finish();
        CHECK(emote_phrase_count("inline") == 1);
        CHECK(emote_vocab_messages()[0] == 0);
        emote_parse("*Mira moonwalks.*", &cast, &s);
        CHECK(has_cmd(&s, &cast, "Mira move"));
        free(base);   /* the vocabulary keeps its own copy of what it needs */
    }

    printf("%s: %d of %d checks failed\n", g_fails ? "FAILED" : "ok", g_fails, g_checks);
    return g_fails ? 1 : 0;
}
