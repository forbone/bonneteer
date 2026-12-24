# Integrating emote

Three parts make an LLM-driven character move: a model writes the reply, emote reads it into commands, and your engine plays them. This page covers the last two, and a few things about the first.

```mermaid
flowchart TD
    model["<b>Any chat model</b><br/>prose as usual:<br/>*actions*, #quot;speech#quot;"]
    cast["<b>Your cast and props</b><br/>names, pronouns,<br/>what's in the room"]
    vocab["<b>Vocabulary</b><br/>base.emote + mods<br/>~900 phrase patterns"]
    ctx[("<b>Conversation so far</b><br/>who was named,<br/>who touches whom")]

    subgraph parser ["<b>Parser</b> · plain C11 · ~0.5 ms a message · no network"]
        direction LR
        split["<b>Split</b><br/>actions,<br/>speech,<br/>speakers"]
        chunks["<b>Nouns</b><br/>people,<br/>body parts,<br/>props"]
        who["<b>Who's who</b><br/>her, him,<br/>the elf, you"]
        clauses["<b>Clauses</b><br/>a tree: what's<br/>in what, what<br/>isn't done"]
        match["<b>Match</b><br/>against the<br/>phrase<br/>patterns"]
        fill["<b>Fill in</b><br/>implied looks,<br/>targets,<br/>order"]
        split --> chunks --> who --> clauses --> match --> fill
    end

    model --> parser
    cast --> parser
    vocab --> parser
    ctx <--> parser

    script["<b>Commands</b><br/>closed vocabulary,<br/>no coordinates<br/><code>Mira place<br/>t=William.shoulder</code><br/>C · text · JSON · wasm"]
    parser --> script

    subgraph stage ["<b>Stage</b> · the reference realizer (raylib)"]
        direction LR
        channels["<b>Channels</b><br/>walking, posture,<br/>gaze, face, arms"]
        body["<b>Body</b><br/>two-bone IK, clips,<br/>gestures, props"]
        channels --> body
    end
    engine["<b>Your own engine</b><br/>its own realizer<br/>(docs/INTEGRATING.md)"]
    chars["<b>Characters</b><br/>20-bone skeleton,<br/>faces, generator"]
    room["<b>Room</b><br/>seats, surfaces,<br/>walls"]

    script --> stage
    script --> engine
    chars --> stage
    room --> stage
    stage --> screen["<b>On screen</b><br/>native viewer · any web page · SillyTavern"]
```

## 1. Loading the vocabulary

```c
#include "emote/emote_mods.h"

EmoteModsReport rep;
if (!emote_mods_reload(exeDir, true, &rep)) { /* data/emote/base.emote not found */ }
if (emote_vocab_messages()[0]) log("%s", emote_vocab_messages());   /* a mod with a mistake */
```

It looks for `data/emote/base.emote` and `mods/` under the folder you pass, one folder up from it, and in the working folder. Call it again to reload after editing a mod: it's quick (about 10 ms) and safe between messages.

Files somewhere `fopen()` can't reach (an asset bundle, a browser): skip `emote_mods.c` and load the text yourself:

```c
emote_vocab_clear();
emote_vocab_load_text(baseText, "base", "base.emote");
emote_vocab_load_text(modText, "my_mod", "gestures.emote");   /* any number, in order */
emote_vocab_finish();
```

## 2. Describing the scene

An `EmoteCast` is who's there and what kinds of things are around. Build it when the scene changes, not per message.

```c
EmoteCast cast;
emote_cast_init(&cast);
emote_cast_add_actor(&cast, "You", "adventurer,the adventurer", EMOTE_THEY, true);
emote_cast_add_actor(&cast, "Mira", "the elf,warden", EMOTE_SHE, false);
emote_cast_add_prop(&cast, "bench", "pew,seat", EMOTE_PROP_SEAT | EMOTE_PROP_LIE);
```

- **Aliases** are the other ways the text may name someone: a role ("the guard"), a description ("the elf"). Short forms of names work without them ("Dor" for Dorian).
- **Gender** decides which pronouns point at whom. `EMOTE_THEY` is followed by "they" and "them".
- **The player** is "you" when a narrator writes. Mark one actor `player`.
- **Props** are kinds of thing, not instances: one "crate" entry covers every crate. Which crate "the crate" means is the realizer's choice (the nearest is a good rule). The flags say what a prop is good for: `SEAT`, `SURFACE` (a hand or a thing can go on it), `LEAN` (tall enough to put your back against), `HOLD` (one hand), `CARRY` (two hands), `LIE`. `emote_cast_add_props_text()` reads a list like [examples/props.txt](../examples/props.txt).
- Walls, the floor, the door and the ceiling are always there; they're not props.

## 3. Parsing messages

```c
EmoteContext ctx;
emote_context_init(&ctx);           /* when a conversation starts */

static EmoteScript script;          /* ~12 KB: keep it off the stack */
cast.speaker = speakerIndex;        /* who wrote it, or -1 for a narrator */
cast.listener = -1;                 /* who "you" is when a character talks (-1: guess) */
emote_parse_in(text, &cast, &ctx, &script);
```

Pass every message of a conversation through the same context, in order: the player's too, and the narrator's. That's how "her" in the player's reply means whoever the narrator just sat next to them. If a message is regenerated, parse the new one with a copy of the context from before the old one.

**Who wrote it.** A character's own message (`speaker` = that actor) has unlabelled actions: `*waves*` is that character waving, and "I" is them. A narrator's message (`speaker = -1`) names who does what, and voices everyone except the player.

## 4. Playing the commands: the realizer

Your engine needs code that turns commands into motion. If it's raylib, link `bonneteer_stage` and you're done (see [viewer/viewer.c](../viewer/viewer.c)). Your characters come in as `CharacterParts` ([src/character/parts.h](../src/character/parts.h)): a body mesh skinned to the humanoid skeleton, how the face looks, and a few body measurements. Fill one from your own character generator or model, generate them with `bonneteer_chargen` (`chargen_random(seed)` or an edited `CharacterDesc`, then `chargen_parts()`; see [src/character/chargen.h](../src/character/chargen.h)), or start from the three in `data/characters/`. To keep your own data in every `Character`, set `BONNETEER_CHARACTER_USER_H` (see `character.h`). Otherwise, the stage ([src/emote/emote_stage.c](../src/emote/emote_stage.c)) is the reference to port, and this is its design:

- **Channels.** Give each body a set of channels: locomotion, posture, gaze, head, face, left arm, right arm, torso, legs. Each action claims the channels it needs (a wave: gaze + one arm; sit: locomotion + posture + legs; a hug: everything but the face). A new command takes its channels and fades out whatever had them, so "sits on the crate, arms crossed" layers and "stands up" replaces.
- **Steps.** Start all commands of step 0 together. Start step 1 when step 0's `once` commands have finished and its moves have arrived (holds don't block), after any words said between them (`EmoteClause.said` with that `group`) and any `delay`.
- **Modes.** `once` plays and ends. `hold` stays until a later command takes its channels. `loop` repeats; cap it (a few seconds, or a few repetitions) so nobody fidgets forever. `stop` ends a running loop or hold of that action.
- **Targets, never coordinates.** Resolve targets in your world: a person's `shoulder` is a bone, a prop name is the nearest instance, `wall` is the nearest wall. Walk into reach first when a touch needs it. Pick spots clear of people and furniture, so the text can never put anyone inside anything. With `bonneteer_stage`, the level is four callbacks in `EmoteStageWorld`, all optional: `wall`, `blocked`, `door` and `window` (without a window, looking out of one looks at the nearest wall).
- **Leaving.** `move t=door rel=past` takes someone out of the room. `emote_stage_gone()` says who is out: don't draw them, or what they hold. They come back in by the same door for the next thing they do.
- **Two-bone IK** for hands and feet reaching points; procedural poses for arm poses (`crossed`, `hips`); short clips or procedural motion for gestures (wave, nod, shrug, bow).
- **Faces** have intensity; ramp them in and let `once` faces decay.
- **Implied commands** (`implied = true`) can be dropped if a channel is busy.
- **Pieces** (`EA_PIECE`) are keyframed clips from the vocabulary files: `emote_piece_get(cmd.ext)` gives the bone keys. Map the 20 bones to your rig. **Behaviours** are expanded before you see them.

Start small: looks, faces, a few gestures, sit and stand, walking to a target, and hand-on-target touches with IK cover most of what models write. Add the rest as you go. Commands you don't implement yet can be ignored.

## 5. From other languages

| Route | How |
|---|---|
| C or C++ | Link the library (`add_subdirectory` + `target_link_libraries(... bonneteer)`). |
| C# (Unity), Python, Rust, Go... | Build it as a shared library and call the C API, or call one function: `emote_script_json()` and read the JSON ([COMMANDS.md](COMMANDS.md#json)). A small C wrapper taking `(castSpec, text)` and returning JSON is the easiest FFI surface; [web/emote_wasm.c](../web/emote_wasm.c) is exactly that. |
| JavaScript | The WebAssembly build: `sh web/build.sh` makes `emote.mjs`; see [web/app.js](../web/app.js) for calling it. |
| Anything | `emote_cli parse --json --cast "..." --speaker Mira "text"` in a subprocess. Fine for tools and prototypes; slow for a game loop. |
| Godot (GDExtension), Unreal | Compile `src/emote/*.c` except `emote_stage*.c` (the raylib stage) into your module; it's plain C with no global constructors. |

## 6. The model's side

emote reads what models write naturally, but you'll get better body language if the system prompt asks for it:

- Ask for actions between asterisks and speech in quotes, in the third person for a narrator.
- Ask for physical, specific actions: gestures, faces, touching people or things, moving about, sitting, leaning, picking things up. "She feels nervous" gives the parser less to work with than "she wrings her hands".
- List the people and props present, so the model uses names the cast knows.

`emote_prompt_write_system()` in [emote_prompt.h](../src/emote/emote_prompt.h) is a working example of such a prompt.

**The LLM fallback.** For text the parser misses, `emote_prompt_translate_system()` builds a prompt that asks a model to write the commands itself, in the text form, and `emote_parse_commands()` reads its answer. It costs a model call, so use it as an explicit option (a button, a debug tool), not on every message.

## Threads and memory

- The vocabulary is global. Load it before parsing, and don't reload it while another thread parses. Parsing itself only reads it, and its working state lives in your `EmoteScript` and `EmoteContext`, plus some static scratch buffers in the parser: run one parse at a time (a mutex around `emote_parse_in`, or one parsing thread).
- An `EmoteScript` is about 12 KB, an `EmoteCast` about 8.5 KB, an `EmoteContext` 240 bytes. Keep a script static or on the heap.
- Fixed limits per message: 12 actors, 32 kinds of prop, 96 commands, 64 clauses (`EMOTE_MAX_*` in `emote.h`).
- Loading the vocabulary allocates, and so does the first parse after it, which compiles the patterns (a few ms; parse something at start-up to get it out of the way). After that, parsing allocates nothing that outlives the call.
