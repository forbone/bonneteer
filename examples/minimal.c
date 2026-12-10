/* minimal.c - the smallest useful program: load the vocabulary, describe the scene, parse a
 * conversation, walk the commands. Build: cmake --build build --target minimal; run it from the
 * repository root. */
#include "emote/emote.h"
#include "emote/emote_mods.h"

#include <stdio.h>

int main(void)
{
    /* 1. the vocabulary: data/emote/base.emote and any mods (once, at start-up) */
    if (!emote_mods_reload(NULL, true, NULL)) {
        fprintf(stderr, "data/emote/base.emote not found\n");
        return 1;
    }

    /* 2. who and what is in the scene (when the scene changes) */
    EmoteCast cast;
    emote_cast_init(&cast);
    emote_cast_add_actor(&cast, "You", "adventurer", EMOTE_THEY, true);   /* the player */
    emote_cast_add_actor(&cast, "Mira", "the elf", EMOTE_SHE, false);
    emote_cast_add_actor(&cast, "William", "the guard", EMOTE_HE, false);
    emote_cast_add_prop(&cast, "bench", "pew,seat", EMOTE_PROP_SEAT | EMOTE_PROP_LIE);
    emote_cast_add_prop(&cast, "mug", "cup,tankard", EMOTE_PROP_HOLD);

    /* 3. every chat message, in order, with the same context */
    const char *messages[] = {
        "Mira sits on the bench and picks up her mug. William leans against the wall.",
        "*She grins and offers him the mug.* \"To the road!\"",
    };
    const int speakers[] = { -1, 1 };   /* -1: a narrator; else the actor who wrote it */
    EmoteContext ctx;
    emote_context_init(&ctx);
    static EmoteScript script;
    for (int m = 0; m < 2; m++) {
        cast.speaker = speakers[m];
        emote_parse_in(messages[m], &cast, &ctx, &script);
        printf("%s\n", messages[m]);
        /* 4. hand each command to your animation code; groups play one after another */
        for (int i = 0; i < script.count; i++) {
            const EmoteCmd *c = &script.cmds[i];
            char line[256];
            emote_format_cmd(c, &cast, line, sizeof line);
            printf("  step %d: %s\n", c->group + 1, line);
        }
    }
    return 0;
}
