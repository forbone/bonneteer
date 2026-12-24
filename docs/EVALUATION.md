# Evaluation

What's measured, how, and how to reproduce it. Every number in the README comes from a command on this page, run on a Release build from the repository root. The hand-graded grammar and everyday-prose coverage has its own page, [COVERAGE.md](COVERAGE.md) (`python tools/coverage.py`).

## The test data

| File | What it is | Size |
|---|---|---|
| `tests/emote_cases.txt` | Hand-written texts with the exact commands they must give. Each pins down one piece of grammar. | 660 cases |
| `tests/tree_cases.txt` | Sentences with the tree of clauses they must be read as: what hangs from what, and what happens. | 92 |
| `tests/emote_corpus.txt` | Real replies recorded from a cheap model (deepseek/deepseek-v4-flash), prompted the way a game would. No expected output. | 48 replies |
| `tests/emote_golden.txt` | Snapshots of how the parser reads every corpus reply, so a grammar change shows exactly what it changed. | 48 |
| `tests/emote_key_cases.txt` | Whole scenes paraphrased from play logs, read as conversations. Each lists the key clauses that must be acted (`+ Mira kneel t=William`) and what mustn't be (`- Mira hold t=Nyra`), checked by hand. The adult scenes are in `emote_key_cases_nsfw.txt`, kept out of the repository; `emote_test` scores it too when it's there. | 53 cases, 132 checks (20 cases and 44 checks in the repository) |
| `tests/emote_mod_cases.txt` | The example mod on top of the base vocabulary. | 10 |
| `tests/scenes/*.txt` | Conversations in a furnished room, with what should be true on the stage after each message: postures, distances, readings. Written for this repository to catch the failures seen in real play. | 47 scenes, 316 messages, 820 checks |
| `tests/scenes/realplay.txt` | Counts from a hand grading of real play (the conversations themselves are private). | 40 messages |
| `tests/chats/*.txt` | Whole chats played with the SillyTavern plug-in, imported with `tools/st_chat.py`, with checks written after the messages. Your own go in `tests/chats/local/`, which git ignores, and are scored the same way. See [tests/chats](../tests/chats/README.md). | none shared yet |

## On the stage: what you see

The numbers further down score the grammar, a sentence or a clause at a time. A player sees something else: the bodies after a whole message, in a room with furniture, with everyone where the conversation before left them. Two measures look at that.

**Real play.** 40 messages were drawn at random (a fixed seed) from the 731 messages with something to act out in 22 sessions of a game built on bonneteer. Each was replayed with `stage_test`, in its own room, after the conversation that came before it, and graded by hand by what a player would see:

- *right*: everything visible played, nothing wrong;
- *minor*: small misses only (a nod, an expression), nothing wrong;
- *wrong*: something visibly wrong (the wrong person, posture or target, people apart who should be touching, a glitch), or the main action missing.

A message is graded on what it should change; a mistake left over from an earlier message isn't counted again. Result (2026-12-09, after fixes to the main verb of a sentence, weak moves by seated people, posture words and verb + preposition pairs): **18 right (45%), 6 minor (15%), 16 wrong (40%)**, up from 13, 6 and 21 on 2026-12-07 (and 12, 5 and 23 before the who-is-who, seated-posture and contact fixes). Split by who wrote it, the narrator's messages (long, several people, told to "you") came out 7 right, 4 minor, 11 wrong (from 2, 4, 16); the player's (short, first person) 11, 2 and 5, unchanged. A narrator message usually has two or three different things wrong, so it takes several fixes before one becomes fully right. Some of the sessions had been read while the grammar was written, which if anything flatters it. The conversations are a player's own, so only the counts are published (`tests/scenes/realplay.txt`); the grading was done with the game's `tools/realplay.py`, which samples, replays and scores. It hasn't been graded again since sentences are read as trees of clauses, and the fixes made since then used these same conversations: grading it again needs a fresh draw.

What went wrong in the first grading, roughly in order of how often:

1. **Confident wrong readings**: a phrase matched, so the sentence counts as understood, but it means something else here ("arms loose at his sides" as arms on someone's waist, "the adventurer's entrance" as the door, "sits up" as sitting down on the floor, "feeling the stretch" as a stretch).
2. **The wrong body**: second-person narration ("his thumb grazes your ear", "the hand on his breastplate") assigns the action to the wrong person. *Mostly fixed since.*
3. **Posture lost or reversed**: "leans back on the bench" bends over it; someone sitting who does anything else stands up; who kneels and who stands gets swapped. *The first two fixed since.*
4. **Distance**: people in contact end up 0.7 to 3 m apart; one walks into another. *Contact now lets go when the other walks away; the rest remains.*

After those fixes, confident wrong readings (1) are most of what's left, each its own phrase.

**Scenes.** `tests/scenes` turns those failure kinds into public, plainly worded conversations with checks after each message. They are written to probe weaknesses, so they aren't a sample of anything; they're a measure that can rise as the failures are fixed. Since they were drawn from the same failures that were then fixed, a high score here says the fixes hold, not that new text plays right.

```sh
./build/stage_test tests/scenes/*.txt --score
```

Currently 815 of 820 checks hold (99%), and 311 of 316 messages have all their checks holding (98%). (The first ten scenes began at 92 of 138 checks and 25 of 59 messages.) The ctest `stage_scenes` fails below a floor of 85%.

Distances are allowed 1 cm of rounding. After the checks, `stage_test` counts three things nobody has to write a check for: messages in which bodies went into each other, heads that jerked, and **jumps** (a hip, chest, head or limb that is somewhere else in the next frame; the scenes have 6).

**Chats.** A chat played with the SillyTavern plug-in is real play too, and a long run of it: the cast, the furniture and everyone's posture carry through dozens of messages, and the plug-in's Fix bar and flags mark where the stage got it wrong. `tools/st_chat.py import` turns one into a `stage_test` case (speech left out), and checks are written under the messages, as in the scenes. Chats are personal, so they're kept in `tests/chats/local/`, out of the repository, and scored there; one shared with invented names goes in `tests/chats/` and counts for everyone. `run` keeps a history of the scores, run by run, with the commit each ran on:

```sh
python tools/st_chat.py run
python tools/st_chat.py history
```

The ctest `stage_chats` scores the shared chats against a floor; `stage_chats_local` scores your own, each against the most of its expectations that ever held.

## Correctness

```sh
./build/emote_test
```

Runs the cases, the trees, the snapshots and the mod cases (all must pass: currently 810), then scores the key clauses: **98%** (130 of 132; the 44 in the repository all hold). That score has a floor in the file (85%) below which the test fails, so it can rise but not silently fall. A wrong reading counts against it as much as a missed one: for a game, a character doing the wrong thing is worse than one standing still.

## Coverage of real model output

```sh
./build/emote_test --coverage
```

For every action clause in the recorded replies: understood, not understood, about scenery, or correctly left out (negated or not happening). Currently **92%** understood (155 of 169), 4% not understood. The list after the numbers is the work queue: the most common words in the clauses it missed.

**Caveat.** The corpus was used while developing the grammar, so these numbers are optimistic. The next section is the fix.

## Sentences it hasn't seen

A sentence that was wrong gets fixed, so the sets above drift toward 100% whatever the parser would do with new text. To see that, 180 everyday sentences were written in three batches of 60, each with what it should do, and read once by the parser as it stood before anything was fixed for that batch: **143 right (79%)**: 45, 50 and 48 of 60. The version from before that round of work, run on the same sentences with its own vocabulary, got 134 (74%), and the one before clause trees 121 (67%).

Two cautions. The same hand wrote the sentences and the fixes, so they are plainer and more alike than what a model writes. And once a batch has been looked at it's worked through like everything else (172 of the 180 are right now), so the next measurement needs new sentences.

When comparing two versions of the parser, give each its own copy of the repository to run in: `emote_test` reads `data/emote/base.emote` from the folder it's run in, and an old program with today's vocabulary scores better than the old version did.

## Held-out text, across models

```sh
export OPENROUTER_API_KEY=...            # or EMOTE_API_BASE=http://localhost:8080/v1 for a local server
python tools/eval_models.py --harvest 60 deepseek/deepseek-v4-flash meta-llama/llama-3.3-70b-instruct \
    mistralai/mistral-small-3.2-24b-instruct qwen/qwen3-235b-a22b-2507 google/gemma-3-27b-it
```

(The model names are examples: use any ids your endpoint serves.) Collects 60 new replies from each model with the same prompts ([tools/harvest.py](../tools/harvest.py)), saves them to `tests/heldout/`, and prints a table of how much of each model's writing the parser understood. Rules that keep this honest:

- Collect a fresh set for each release, and don't read it while changing the grammar.
- Report every model you ran, including the bad ones.
- Coverage is recall. To check the readings were also right, label a sample by hand: copy some replies into a file with `@key` lines, like `emote_key_cases.txt`, and score it with `emote_test --dir`.

At ~60 replies per model, the cost on OpenRouter is a few cents for small models.

## Against an LLM doing the same job

```sh
python tools/llm_baseline.py deepseek/deepseek-v4-flash openai/gpt-4.1-mini anthropic/claude-haiku-4.5
```

The alternative to a parser is a second model call that translates the reply into commands. This gives each model the parser's own translation prompt (the full command vocabulary, the cast, the props, and the conversation so far), at temperature 0, for every key case, then scores its commands with the same key-clause checks. It prints accuracy, time per message and cost per thousand messages, next to the parser's. ([tools/llm_baseline.py](../tools/llm_baseline.py))

The key cases were written while developing the parser, so this comparison favours it; run it on a held-out labelled set too.

## Speed

```sh
./build/emote_bench --rounds 30
```

Parses every text in the test files 30 times, timing each parse (the cast is built beforehand, as a game would build it once per scene). On a desktop CPU (MinGW-w64 GCC 15, -O3, Windows 11):

| | |
|---|---|
| Vocabulary load + pattern compile | 9 ms, once |
| Per message: mean / median / p99 / max | 0.37 / 0.29 / 1.4 / 3.0 ms |
| Throughput | ~2,700 messages per second on one thread |

## Robustness

```sh
./build/emote_fuzz --iterations 200000
```

A mutation fuzzer that runs anywhere: it takes every test text and feeds the parser mutated copies (flipped bytes, spliced pieces of other texts, stray asterisks and quotes, invalid UTF-8), each as a single message, as part of a long conversation, and as model-written commands. 200,000 inputs, no crashes (MinGW build, without sanitizers); another 40,000 with GCC's UndefinedBehaviorSanitizer in trap mode, and no undefined behaviour. CI runs it under AddressSanitizer and UndefinedBehaviorSanitizer on Linux, and runs libFuzzer for a few minutes with Clang ([fuzz/fuzz_parse.c](../fuzz/fuzz_parse.c)).

## Vocabulary reached by the tests

```sh
./build/emote_test --phrases          # --list prints the phrases no test reaches
```

How many of the vocabulary's phrases the test texts actually make the parser use: **43%** (513 of 1,197; 41%, 487, from the tests in the repository). A phrase no test reaches can break without anything noticing, so this is a number to raise: one short case per unreached phrase in `emote_cases.txt`.

A phrase that is reached can still be reached with words nobody tested: its verbs and prepositions are a cross product. `tools/lint_pairs.py --logs DIR` lists, phrase by phrase, the verb + preposition pairs real conversations use that no test text does. On the recorded conversations of a game built on it (December 2026) it found 478 pairs in use, 364 untested; reviewing them turned up a dozen wrong readings (a hand slid into someone's hair read as stroking their groin, "forcing him to follow" as a push to the floor, "her voice drops near his ear" as sitting down beside him), now fixed and tested.
