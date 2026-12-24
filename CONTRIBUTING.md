# Contributing

bonneteer is a proof of concept. The approach works; what it needs now is breadth, and that's more work than one person can do. Any help is much appreciated.

## Where help is needed

- **Vocabulary**: phrases for things models write that the parser doesn't understand yet. No C needed. [docs/COVERAGE.md](docs/COVERAGE.md) lists the everyday sentences it misses and the Oxford 5000 words it doesn't know yet, by CEFR level.
- **Grammar**: sentence shapes it reads wrong or not at all, from the grammar probes on the same page (plural "they", "does too", distances, one-after-the-other clauses).
- **Behaviour**: things the stage can't play yet, or plays badly: new postures, gestures, props, two-person contact. This is C, in `src/emote/emote_stage*.c`.
- **Flags from your own play**: a message that played wrong, cut from your log and turned into a check ([below](#on-the-stage)). Send the scene if you can share it, or rewrite it with made-up names so it fails the same way.
- **Text to test against**: replies from more models, collected with `tools/harvest.py`.

## Working with a coding agent

Most of this was written with an AI coding agent, and that's a good way to contribute. Use a strong one: at least an Opus-grade model. The stage is spatial reasoning (where a hand goes when someone sits on a bed against a wall) and the parser is large and interlocked, and in practice weaker models break more than they fix. Point the agent at this file and [docs/INTEGRATING.md](docs/INTEGRATING.md), and have it run the tests and `tools/coverage.py` before and after.

## The loop

1. **Find what's missing.** `./build/emote_test --coverage` lists the clauses in the recorded replies that weren't understood, most common first. For more text, collect replies from a model (`python tools/harvest.py --model <id> --count 50 --out my_replies.txt`) and run `./build/emote_test --coverage --corpus my_replies.txt`.
2. **See how a line is read.** `./build/emote_test --text "*She drums her fingers on the table.*" --speaker Mira` prints each clause, its status, and the phrase that matched. `--chunks` adds the noun phrases it found.
3. **Add a phrase** to `data/emote/base.emote` (or, for something only your game needs, a mod in `mods/<name>/`). The format is documented at the top of `base.emote`, and the file itself is nearly 1,200 examples. Put specific phrases before general ones: earlier phrases win ties.
4. **Add a case** to `tests/emote_cases.txt` with the text and the commands it should give. A phrase is a cross product: `run|trail|drag ... along @P` reads every verb with every preposition, including pairs nobody meant. `python tools/lint_pairs.py --logs <your logs>` lists the verb + preposition pairs your real prose uses that no test text reaches, with an example of each: add a case for the right ones, split the phrase for the wrong ones.
5. **Check what changed.** `./build/emote_test` prints every case and snapshot that changed. If the snapshot changes in `emote_golden.txt` are improvements, accept them with `./build/emote_test --update` and include that diff in your change.
6. **Regrade the coverage.** `python tools/coverage.py --changed` lists the graded sentences that now read differently. Update their verdicts in `tests/coverage/`, then `python tools/coverage.py --write` rewrites docs/COVERAGE.md and redraws the charts.

### On the stage

A sentence that reads right can still play wrong: the right words, the wrong person, someone standing up who should stay seated. Steps 1 to 6 don't see that; these do.

7. **Play a conversation.** `./build/stage_test my_log.txt` plays each message in a furnished room and prints where everyone ends up, with anything plainly broken (someone inside a crate, two bodies merged). The log format is at the top of `tests/stage_test.c`; the files in `tests/scenes/` are short examples.
8. **Say what should be true.** After a message, add lines starting with `?`: `? Hale sitting (bench)`, `? Ilse near You 0.6`, `? You upright`, `? - Hale place t=You`. `stage_test` prints each one as ok or FAIL.
9. **Keep it.** A scene that's safe to publish goes in `tests/scenes/` (made-up names, mostly safe for work); `ctest` plays them all and fails if the share of checks that hold drops below its floor. When a change makes more of them hold, raise the floor in `CMakeLists.txt`.
10. **Or play a whole chat.** A chat played with the SillyTavern plug-in is the most real test there is. `python tools/st_chat.py import CHAT.jsonl` turns it into a case in `tests/chats/local/` (kept out of git), with the plug-in's fixes and flags marked under the messages they followed; write checks under the messages, and `python tools/st_chat.py run` scores it after every change. [tests/chats](tests/chats/README.md) says how to share one.

Word lists (body parts, adverbs, directions, words for people) are in `src/emote/emote_lexicon.c`. Grammar that phrases can't express (new kinds of references, new sentence shapes) is in `src/emote/emote_parse.c`.

## Rules of thumb

- **A wrong reading is worse than none.** If a phrase would also match things it shouldn't, make it more specific or leave it out.
- **Commands, not coordinates.** Everything a phrase produces must be playable anywhere: name targets and relations, never positions.
- **Keep the key-clause score up.** `emote_key_cases.txt` has a floor; a change that drops the score needs a reason.
- **Don't tune on held-out sets.** Files in `tests/heldout/` are for measuring. Use the corpus and your own collections for development.

## Code

C11, no dependencies, warning-free with `-Wall -Wextra`. CI builds it with GCC, Clang and MSVC. Run `ctest --test-dir build` before sending a change; CI also runs the tests under sanitizers.

## Tests

`ctest --test-dir build --output-on-failure` runs them all:

- **`emote_test`**: the parser against hand-written cases (`tests/emote_cases.txt`), snapshots of how it reads every recorded model reply (`emote_golden.txt` from `emote_corpus.txt`), the tree of clauses it reads in a sentence (`tests/tree_cases.txt`; `--tree` prints one), the example mod's cases, and the key clauses of whole scenes (`emote_key_cases.txt`), each message read with the ones before it, scored against a floor. `--coverage` lists what it didn't understand, most common first; `--text "..." --speaker Mira` shows how one text is read; `--update` rewrites the snapshots after a change you're happy with. [docs/EVALUATION.md](docs/EVALUATION.md) has the rest.
- **`api_test`**: the public API, from loading to JSON.
- **`stage_test LOG...`** plays conversations on the stage in a furnished room (the log's own `# In the room:` line, if it has one, or one of the viewer's places: `# Scene: bedroom`), headless, with anyone given a look (`# Look of Mira: seed=7;race=elf`) built from it, and prints where everyone ends up after each message: posture, what they're on, where they stand. `--check` prints only the problems: someone on the floor inside a bed's footprint, two people on the same spot, a pair in a position more than 1.6 m apart, a hip, chest, head, shin or foot sunk into a solid prop, or a body through a wall. The test plays `tests/stage_bed.txt`, a scene around a bed.
- **`motion_test`** watches the bodies frame by frame: held poses hold still, loops run on, feet stay on the floor and step instead of sliding, and people walk round the furniture.
- **`stage_scenes`** plays [tests/scenes](tests/scenes/) and checks what each message should leave true (`? Tamsin sitting (bench)`, `? Ilse near You 0.6`, `? You upright`, `? - Hale place t=You`), then scores them: currently 99% of checks, 98% of messages. The ones that fail are bugs still to fix; the test fails only if the score drops below its floor.
- **`stage_chats`**, **`stage_chats_local`** do the same for whole chats played with the SillyTavern plug-in ([tests/chats](tests/chats/README.md)): `stage_chats` the shared ones, against a floor, and `stage_chats_local` your own, from `tests/chats/local/` (ignored by git), each against the most that ever held. `python tools/st_chat.py import CHAT.jsonl` makes a case from a chat, `run` scores them all with the change since last time, and `history` shows how they've done run by run. They're there only when there are cases (rerun CMake after adding one).
- **`clip_test`**, **`clip_test_seated`** generate hundreds of characters and check that no torso or leg vertex pokes through a garment (skirts, robes, coat tails, capes) by more than 2 mm in the bind pose and through the idle animation, or 5 cm seated. `--seeds N`, `--start SEED`, `--outfit KIND` and `--verbose` dig into a failure.
- **`chargen_desc_test`**: the text form of a character. Writing and reading back 300 generated people gives the same people, `seed=N` alone is the same as `chargen_random(N)`, and restyling, `frame=` and junk input behave. Every race and outfit, in each pronoun, comes out as a well-formed description (`--show` prints some).
- **`emote_bench_smoke`**, **`emote_fuzz_smoke`**, **`example_minimal`**: the benchmark, the fuzzer and the example each run once.

`export_characters data/characters` rewrites the viewer's three people from the generator; run it after changing how they're generated.

The stage tests open a hidden window, so they need OpenGL 3.3 (on a headless Linux machine, run them under `xvfb-run`); `ctest -LE stage` skips them.

## What's where

```
src/emote/           the parser (and the stage, emote_stage*.c)
  emote.h            the API: the cast, the commands, parse, format
  emote_parse.c      noun phrases, clauses, references, pattern matching
  emote_tree.c       a sentence's clauses as a tree: what each hangs from, whether it happens, who does it, when
  emote_lexicon.c    word lists: body parts, people, directions, adverbs
  emote_vocab.c      phrases, pieces and behaviours from .emote files
  emote_mods.c       finds and loads data/ and mods/ from disk
  emote_format.c     the commands' text form, both ways
  emote_json.c       a parsed script as JSON
  emote_prompt.c     prompts for the optional LLM side (translation fallback, harvesting replies)
  emote_corpus.c     the test-case file format
  emote_stage.c      plays commands on characters: walking, postures, IK, gaze, faces, props
  emote_stage_rig.c  model-space bone helpers and two-bone IK
  emote_stage_feet.c the feet: which one steps, when, and where to; the legs follow
  emote_stage_path.c the way round the furniture
src/character/       skeleton, animation, skinning, faces, jiggle; parts.h: what a character is made of;
                     chargen: the character generator; chargen_desc: a character as text
data/characters/     the viewer's three people (You, William, Mira), generated and saved as CharacterParts
src/world/props.c    furniture and small props: sizes, what they're for, meshes
src/render/          toon shader and ink-outline pass, floor, blob shadow
src/core/            random numbers, finding data/ and mods/
data/emote/base.emote  the vocabulary, in the format mods use (its header documents the format)
data/jiggle.cfg      how strong, stiff and damped the jiggle is
mods/example/        a small working mod
viewer/viewer.c      the 3D viewer (natively, and the stage in the web demo)
viewer/demo_room.h   its room: walls, furniture, where everyone starts (stage_test plays the demo's examples in it)
viewer/bubbles.c     speech and narration bubbles: wrapped, said a few words at a time
examples/            minimal.c, and props.txt (a fantasy scene's props)
tests/               regression cases, recorded model replies and their snapshots, key clauses,
                     the stage test; coverage/: the hand-graded grammar and everyday sentences;
                     scenes/: conversations with what should be true on the stage after each message
tools/               emote_cli, coverage.py (docs/COVERAGE.md), charts.py (the charts in
                     docs/img/), and Python tools to collect replies and evaluate models
bench/ fuzz/         the benchmark, and fuzzers (libFuzzer, and a portable one)
web/                 the demo page, and bonneteer.mjs: the stage for any web page
```
