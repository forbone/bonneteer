/* fuzz_parse.c - libFuzzer target: any bytes as a message, read alone and as part of a
 * conversation, then the command text form and JSON. Looks for crashes, out-of-bounds reads and
 * undefined behaviour (built with ASan + UBSan).
 *
 *   cmake -S . -B build-fuzz -DCMAKE_C_COMPILER=clang -DBONNETEER_FUZZ=ON -DBONNETEER_STAGE=OFF
 *   cmake --build build-fuzz --target fuzz_parse
 *   ./build-fuzz/fuzz_parse -max_total_time=600 fuzz/corpus     (run from the repository root)
 *
 * fuzz/make_seeds.py fills fuzz/corpus with the texts from the test files.
 */
#include "emote/emote.h"
#include "emote/emote_corpus.h"
#include "emote/emote_json.h"
#include "emote/emote_mods.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static EmoteCast g_cast;
static EmoteContext g_ctx;
static int g_msgs;

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc;
    (void)argv;
    emote_mods_reload(NULL, true, NULL);
    emote_cast_init(&g_cast);
    emote_cast_from_spec(&g_cast, "You player they aliases=adventurer; William he aliases=the guard; Mira she aliases=the elf|warden");
    char *props = emote_read_file("examples/props.txt");
    if (props) emote_cast_add_props_text(&g_cast, props);
    free(props);
    emote_context_init(&g_ctx);
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 8192) return 0;
    char *text = malloc(size + 1);
    memcpy(text, data, size);
    text[size] = 0;

    static EmoteScript s, back;
    static char out[1 << 16], json[1 << 17];
    /* the first byte picks who wrote it */
    g_cast.speaker = size ? (int)(data[0] % 4) - 1 : -1;
    emote_parse(text, &g_cast, &s);
    emote_format(&s, &g_cast, out, sizeof out);
    emote_parse_commands(out, &g_cast, &back);
    emote_script_json(&s, &g_cast, json, sizeof json);
    /* and as the next message of a long conversation (restarted now and then) */
    if (++g_msgs % 64 == 0) emote_context_init(&g_ctx);
    emote_parse_in(text, &g_cast, &g_ctx, &s);
    /* the text form is input too: a model writes it in the LLM fallback */
    emote_parse_commands(text, &g_cast, &back);

    free(text);
    return 0;
}
