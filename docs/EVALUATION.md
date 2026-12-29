# Evaluation

What's measured, how, and how to reproduce it. Every number in the README comes from a command on this page, run on a Release build from the repository root. The hand-graded grammar and everyday-prose coverage has its own page, [COVERAGE.md](COVERAGE.md) (`python tools/coverage.py`).

## The test data

| File | What it is | Size |
|---|---|---|
| `tests/emote_cases.txt` | Hand-written texts with the exact commands they must give. Each pins down one piece of grammar. | 816 cases |
| `tests/tree_cases.txt` | Sentences with the tree of clauses they must be read as: what hangs from what, and what happens. | 92 |
| `tests/emote_corpus.txt` | Real replies recorded from a cheap model (deepseek/deepseek-v4-flash), prompted the way a game would. No expected output. | 48 replies |
| `tests/emote_golden.txt` | Snapshots of how the parser reads every corpus reply, so a grammar change shows exactly what it changed. | 48 |
| `tests/emote_key_cases.txt` | Whole scenes paraphrased from play logs, read as conversations. Each lists the key clauses that must be acted (`+ Mira kneel t=William`) and what mustn't be (`- Mira hold t=Nyra`), checked by hand. The adult scenes are in `emote_key_cases_nsfw.txt`, kept out of the repository; `emote_test` scores it too when it's there. | 53 cases, 132 checks (20 cases and 44 checks in the repository) |
| `tests/emote_mod_cases.txt` | The example mod on top of the base vocabulary. | 10 |
| `tests/scenes/*.txt` | Conversations in a furnished room, with what should be true on the stage after each message: postures, distances, readings. Written for this repository to catch the failures seen in real play. | 52 scenes, 346 messages, 887 checks |
| `tests/scenes/realplay.txt` | Counts from a hand grading of real play (the conversations themselves are private). | 80 messages |
| `tests/chats/*.txt` | Whole chats played with the SillyTavern plug-in, imported with `tools/st_chat.py`, with checks written after the messages. Your own go in `tests/chats/local/`, which git ignores, and are scored the same way. See [tests/chats](../tests/chats/README.md). | none shared yet |

## On the stage: what you see

The numbers further down score the grammar, a sentence or a clause at a time. A player sees something else: the bodies after a whole message, in a room with furniture, with everyone where the conversation before left them. Two measures look at that.

**Real play.** 80 messages were drawn at random (a fixed seed) from the 148 with something to act out in six sessions of a game built on bonneteer, none of them ever worked through as a whole chat. Each was replayed with `stage_test`, in its own room, after the conversation that came before it, and graded by hand by what a player would see:

- *right*: everything visible played, nothing wrong;
- *minor*: small misses only (a nod, an expression), nothing wrong;
- *wrong*: something visibly wrong (the wrong person, posture or target, people apart who should be touching, a glitch), or the main action missing.

A message is graded on what it should change; a mistake left over from an earlier message isn't counted again. Result (2026-12-24): **45 right (56%), 9 minor (11%), 26 wrong (33%)**. Split by who wrote it, the narrator's messages (long, several people, told to "you") came out 22 right, 6 minor, 22 wrong; the player's (short, first person) 23, 3 and 4. A narrator message usually has two or three different things wrong, so it takes several fixes before one becomes fully right.

How far to trust the change from the gradings before it (18, 6 and 16 of 40 on 2026-12-09; 13, 6 and 21 on 2026-12-07): not far. Those were other messages, from 22 sessions, and fixes since were made with them open, so they couldn't be graded again. The new ones were graded in two batches of 40, each before anything was fixed for it, and came out at 48% and 65% fully right; but the version from before that round reads 38 of the second 40 the same, so most of that gap is the luck of the draw. What does compare two versions is the same unseen messages on both: of 60, 11 read differently, 8 of them better, 2 worse (both fixed since) and 1 neither. The six sessions are a player's own, so only the counts are published (`tests/scenes/realplay.txt`); the grading was done with the game's `tools/realplay.py`, which samples, replays and scores.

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

Currently 897 of 902 checks hold (99%), and 347 of 352 messages have all their checks holding (99%). (The first ten scenes began at 92 of 138 checks and 25 of 59 messages.) The ctest `stage_scenes` fails below a floor of 85%.

Distances are allowed 1 cm of rounding. After the checks, `stage_test` counts three things nobody has to write a check for: messages in which bodies went into each other, heads that jerked, and **jumps** (a hip, chest, head or limb that is somewhere else in the next frame; the scenes have 4).

**Chats.** A chat played with the SillyTavern plug-in is real play too, and a long run of it: the cast, the furniture and everyone's posture carry through dozens of messages, and the plug-in's Fix bar and flags mark where the stage got it wrong. `tools/st_chat.py import` turns one into a `stage_test` case (speech left out), and checks are written under the messages, as in the scenes. Chats are personal, so they're kept in `tests/chats/local/`, out of the repository, and scored there; one shared with invented names goes in `tests/chats/` and counts for everyone. The 13 kept privately while developing (313 messages, 1,155 checks) hold 1,137 checks (98%), with 297 messages fully right (95%); like the scenes, they have been worked through. `run` keeps a history of the scores, run by run, with the commit each ran on:

```sh
python tools/st_chat.py run
python tools/st_chat.py history
```

The ctest `stage_chats` scores the shared chats against a floor; `stage_chats_local` scores your own, each against the most of its expectations that ever held.

## Correctness

```sh
./build/emote_test
```

Runs the cases, the trees, the snapshots and the mod cases (all must pass: currently 1,129), then scores the key clauses: **98%** (130 of 132; the 44 in the repository all hold). That score has a floor in the file (85%) below which the test fails, so it can rise but not silently fall. A wrong reading counts against it as much as a missed one: for a game, a character doing the wrong thing is worse than one standing still.

## Coverage of real model output

```sh
./build/emote_test --coverage
```

For every action clause in the recorded replies: understood, not understood, about scenery, or correctly left out (negated or not happening). Currently **94%** understood (160 of 171), 2% not understood. The list after the numbers is the work queue: the most common words in the clauses it missed.

**Caveat.** The corpus was used while developing the grammar, so these numbers are optimistic. The next section is the fix.

## Sentences it hasn't seen

A sentence that was wrong gets fixed, so the sets above drift toward 100% whatever the parser would do with new text. To see that, everyday sentences are written in batches, each with what it should do, and read once by the parser as it stands before anything is fixed for that batch. A sentence counts only if everything in it is right. The version from before the round of work is run on the same sentences with its own vocabulary:

| Batch | Before the round | When first read |
|---|---|---|
| 180 sentences, in three batches of 60 | 134 (74%) | 143 (79%) |
| 101 sentences | 69 (68%) | 75 (74%) |
| 100 sentences | 62 (62%) | 69 (69%) |
| 100 sentences | 65 (65%) | **80 (80%)** |
| 100 sentences of narration, not written for this but drawn at random from simulated play | 82 (82%) | **84 (84%)** |

(The batches differ in how hard they are, so compare across a row, not down a column.)

The last row is the closest to what a model writes, and it moved least: the 139 phrases that round added fixed two sentences in a hundred of it, which is how rare each remaining phrase is. Sentences with nothing to act out count as right when nothing is acted out. Explicit ones were left out of the draw. No one had graded these 100, but the whole pool they came from had been used to spot readings that changed, so call them nearly unseen.

Two cautions. The same hand wrote the other sentences and the fixes, so they are plainer and more alike than what a model writes. And once a batch has been looked at it's worked through like everything else, so the next measurement needs new sentences.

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
| Vocabulary load + pattern compile | 22 ms, once |
| Per message: mean / median / p99 / max | 0.73 / 0.61 / 2.5 / 6.7 ms |
| Throughput | ~1,350 messages per second on one thread |

## Robustness

```sh
./build/emote_fuzz --iterations 200000
```

A mutation fuzzer that runs anywhere: it takes every test text and feeds the parser mutated copies (flipped bytes, spliced pieces of other texts, stray asterisks and quotes, invalid UTF-8), each as a single message, as part of a long conversation, and as model-written commands. It earns its keep: in December 2026 it found a read past the end of a sentence cut off after "All but one of" (fixed, and a case now). Since then 200,000 inputs on five seeds, no crashes (MinGW build, without sanitizers); another 45,000 with GCC's UndefinedBehaviorSanitizer in trap mode, and no undefined behaviour. CI runs it under AddressSanitizer and UndefinedBehaviorSanitizer on Linux, and runs libFuzzer for a few minutes with Clang ([fuzz/fuzz_parse.c](../fuzz/fuzz_parse.c)).

## What it covers over time

```sh
python tools/coverage.py --write      # also adds today's row to the two files below
```

The line chart in the README draws two files: `tests/coverage/growth.txt`, the phrases, movements and behaviours in `data/emote/base.emote` by date, and `tests/coverage/history.txt`, the grading of the 68 grammar features. The counts are of very different sizes, so each line has its own scale, from zero up to today's count (for the grammar, up to the number of features tested), and only the shapes can be compared; the counts are written at both ends. The first date, 2026-11-22, is that of the first grading. It counts what there is to match, which says nothing about how often the match is right; the rest of this page is about that.

## Vocabulary that can be reached

```sh
./build/emote_test --every-phrase     # the ctest emote_phrases
./build/emote_test --phrases          # which phrases the test texts use; --list prints the rest
```

A phrase can be dead: an earlier one, or a word the parser reads another way, takes everything it was written for, and nothing notices. So the first command makes up a sentence for every phrase in the vocabulary and checks that it's read as that phrase: **1,692 of 1,696** are. The ones it can't make up a sentence for have one in `tests/phrase_cases.txt`, where the four that nothing reaches are listed too; a new unreachable phrase fails the test. That says a phrase works at all, not that it's right in every sentence. The test texts themselves use 44% of the phrases (741).

A phrase that is reached can still be reached with words nobody tested: its verbs and prepositions are a cross product. `tools/lint_pairs.py --logs DIR` lists, phrase by phrase, the verb + preposition pairs real conversations use that no test text does. On the recorded conversations of a game built on it (December 2026) it found 478 pairs in use, 364 untested; reviewing them turned up a dozen wrong readings (a hand slid into someone's hair read as stroking their groin, "forcing him to follow" as a push to the floor, "her voice drops near his ear" as sitting down beside him), now fixed and tested.
