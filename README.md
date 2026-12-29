# bonneteer

**Improve your LLM roleplay by having prose be automatically translated into character animations as you converse, with no second model call.** Bonneteer is a behaviour interpreter system inspired by Chomsky's recursive grammar approach. A puppeteer works strings, but bonneteer works bones! :D

> Try the **[web demo](https://forbone.github.io/bonneteer/)** (type a line and watch three people act it out), **[build it yourself](docs/USAGE.md)**, or use the **[example SillyTavern plug-in](https://github.com/forbone/bonneteer-sillytavern).**

![Three people in a stone room acting out four messages: William leans on the wall with his arms crossed and nods; Mira picks up a mug from the table and hands it to you; she sits on the bench and crosses her legs; then William pushes off the wall, waves and walks out through the door](docs/img/stage.gif)

Chat models that voice characters already describe what they do, between asterisks:

```
"William, I know you've had a hard time." *She places a hand on his shoulder and smiles.*
```

bonneteer reads that with a rule-based grammar, no model involved, and gives you commands from a closed vocabulary:

```
[1] Mira place eff=hand t=William.shoulder hold
[1] Mira look t=William hold +
[1] Mira express smile once
```

Who does what, aimed at whom or what (down to "his left shoulder" or "the edge of the table"), with which hand, how hard, how fast, and whether it plays once, holds or loops. Then a stage plays them on skinned characters: walking over (round the furniture, one real step at a time), sitting, leaning, climbing up on things, leaving by the door, reaching with IK, looking, faces, picking things up, carrying them and handing them over. The commands carry no coordinates, so a model can't put anyone inside a wall.

- **Fast and free.** About 0.7 ms per message on one CPU thread. No API calls, no GPU, no network.
- **Reads a conversation, not single lines.** "Her", "him", "the elf" and "keeps going" resolve against what earlier messages said. "William is hugged by Mira" is Mira hugging William.
- **Knows what isn't happening.** "She wants to hug him", "if you touch that chest", "doesn't smile", "tells him to sit": none of these are acted out.
- **Reads clauses inside clauses, as deep as they go.** In "The woman who hugged William before he left smiles", he leaves and she smiles ([how](#sentences-are-trees)).
- **Moddable.** The vocabulary is about 1,600 readable patterns in a text file (`"place|put|rest|lay @E on|upon|onto @T"`). Mods add phrases, keyframed animations and combinations without touching C.
- **Use the parser anywhere.** It's plain C11 with no dependencies: a static library, JSON output, a CLI, or WebAssembly. Your engine plays the commands, or you use the stage.

Batteries included kinda stuff:

- **A working realizer.** The stage (raylib) is the code a game ships: skinned characters, a skeleton with two-bone IK, postures on furniture, gaze, 23 facial expressions, ways of walking (limping, sneaking, strutting) and props in hand. Bring your own characters, or generate them.
- **A character generator.** Low-poly anime-style people from a description or a seed: height, build and proportions, face and eyes, ten hairstyles, facial hair, fantasy races (elf, orc, succubus or incubus, catfolk: ears, horns, tails, wings) and eleven outfits with every garment adjustable, from robes and armour to very little. A character is one short line of text (`seed=7;race=elf;height=1.8`): anything left out comes from the seed, and the same character can be written out in plain English for a prompt or a character card ("a tall, slender elf woman with long, flowing golden hair, green eyes and fair skin...").

## Goals

- **Cover the full set of human behaviour.** Keep building and accumulate completeness
- **Any model can move a character, however small or cheap.** Driving an animation system through tool calls takes a model smart enough to use the tools well, plan in 3D and stay consistent. bonneteer asks for nothing but the prose every chat model already writes, so a weak local model gets the same body language as a frontier one.
- **A framework for any game, not one setup**. The demo's stone room and the SillyTavern extension are just two places it runs. The parser knows nothing about rooms or characters: it gives commands against whatever cast and props you tell it about, so a game can play them in its own engine (from C or as JSON), on its own characters (`src/character/parts.h`), with its own furniture, and add its setting's actions and phrases as a mod. Fitting it to a new game is a few tweaks, not a rewrite.

## Benching

It works end to end, but it isn't reliable yet. **In real play, about a third of messages still play something visibly wrong**, and of the narrator's long messages, with several people in them, nearly half do (the numbers are [below](#how-well-it-works)). The parser understands most sentences on their own; what breaks is mostly readings that are confidently wrong, and the long tail of words and constructions nobody has written a phrase for yet.

Nothing in it looks hard in principle; what's left is breadth: going through English grammar, vocabulary and human behaviour exhaustively, one construction, word and movement at a time. A rough guess is that about a hundred times the work so far would make it really good.

So **contributions are very welcome**, from one phrase to a new behaviour on the stage. [CONTRIBUTING.md](CONTRIBUTING.md) has the loop; the failing scene checks in [tests/scenes](tests/scenes/) and the misses in [docs/COVERAGE.md](docs/COVERAGE.md) show where to start.

### What it covers so far

![Lines from 2026-11-22 to 2026-12-29, all rising: grammar features read right from 49 to 66 of 68; phrases from 509 to 1,696, movements from 13 to 82 and behaviours from 4 to 57, each on its own scale, most of the rise between 23 and 27 December](docs/img/growth.svg)

The vocabulary has **1,696 phrases, 82 movements** (keyframed animations) **and 57 behaviours** (combinations of several actions, like storming out), and **66 of the 68 grammar features** in the graded set are read right. The chart is redrawn with the others as that grows.

It shows how much bonneteer recognises, not how often it's right: in real play, **56%** of messages come out fully right ([below](#how-well-it-works)). The 68 grammar features have been worked through one by one; [sentences it hasn't seen](docs/EVALUATION.md#sentences-it-hasnt-seen) say more about the grammar still missing.

### How well it works

**Short version: single sentences mostly read right; a whole message comes out fully right a bit more than half the time.** The numbers that matter are measured on the stage, by what happens to the bodies, a whole message at a time. [docs/EVALUATION.md](docs/EVALUATION.md) has the method and how to reproduce every number.

![Stacked bars of messages played on the stage. Real play, narrator messages: 22 fully right, 6 small misses, 22 wrong of 50. Player messages: 23 right, 3 small misses, 4 wrong of 30. All real play: 45 right, 9 small misses, 26 wrong of 80 (56%). Stage scenes: 347 fully right, 5 with something wrong, of 352 (99%)](docs/img/stage-results.svg)

| What you see | |
|---|---|
| Real play: 80 messages drawn at random from a game built on bonneteer, replayed on the stage and graded by hand | **56%** fully right, 11% small misses, **33% something visibly wrong** |
| ...narrator messages (long, several people, told to "you") | 22 of 50 fully right |
| ...player messages (short, first person) | 23 of 30 fully right |
| Stage scenes ([tests/scenes](tests/scenes/)): 352 messages with 902 checks of posture, distance and reading | 99% of messages fully right; 99% of checks |
| Whole chats: 13 real conversations replayed from the first message to the last, 313 messages with 1,155 checks (private) | 95% of messages fully right; 98% of checks |

The scenes and the whole chats score far higher than real play because what failed in them was then fixed: they show the fixes hold, not how often a new message plays right. Real play is the honest number. It was graded on 2026-12-24, on conversations that had never been worked through as whole chats. The grading before it (2026-12-09) had 45% of 40 messages fully right, but on different messages, and luck of the draw is worth several points either way: of the two halves of the new draw, one came out at 48% and the other at 65%, and the version before read nearly all of that second half the same.

What goes wrong, most often first:

- **Readings that are wrong, not missing.** "Feeling the stretch" stretched, "her chest heaving" leaned on the treasure chest, "all of the bottles fall" made the speaker fall. The parser matched a phrase, so "understood" below counts readings like these too. Each is its own phrase to fix: those three are fixed, others like them are most of what's left, and each is rarer than the last.
- **The wrong person** (less often now). In narration that mixes "you", "his" and "her", an action can still go to the wrong body.
- **Posture.** Sitting, leaning and standing mostly hold now, across a whole conversation; lying down, sitting astride and some kneeling still go wrong.
- **Contact and distance.** Contact now lets go when the other person walks off, but people who should be touching still sometimes end up apart, or walk somewhere nobody asked them to.

The real-play conversations are not public -- no benchmaxxing here :)

### Four layers of testing

Each layer is harder than the one before, and closer to what a player sees:

1. **Grammar.** Is one sentence, on its own, read right? Graded sentences and regression cases ([below](#parsing-a-sentence-at-a-time)).
2. **The stage.** Played on the bodies, in a room, after everything before it: does it *look* right? Who's sitting on what, who's touching whom, who's still upright. Written scenes with checks after each message ([tests/scenes](tests/scenes/)).
3. **Flags.** A message that looked wrong in real play is cut out of its log, with everything before it, and gets the same checks, so it stays fixed. Anyone can do this with their own logs ([CONTRIBUTING](CONTRIBUTING.md#on-the-stage) has how).
4. **Whole chats.** A conversation is replayed from its first message to its last, with the speech left out, and checked after every message. Mistakes add up over a chat, so this is the hardest: whoever sat down wrongly in message 5 is still wrong in message 50. Import your own SillyTavern chats and score them the same way ([tests/chats](tests/chats/README.md)).

Until recently nearly all the development ran against the first layer, which is why it scores far higher than real play. A narrator message holds five to ten actions, and one wrong one spoils it: at 90% an action, a seven-action message comes out fully right less than half the time. The work now is on the layers after it.

### Parsing, a sentence at a time

These measure the grammar alone: one sentence, or one clause, with nobody already sitting anywhere. It's the easier half of the job. The two graded sets have been worked through: what they got wrong was looked at and fixed, so they now say what's covered, not how a new sentence fares. For that, see the unseen sentences.

![Stacked bars: grammar features 66 correct, 2 partial of 68 (97%); everyday prose 276 correct, 2 partial of 278 (99%)](docs/img/coverage-summary.svg)

| | |
|---|---|
| **Unseen sentences**, read once before anything was fixed for them ([how](docs/EVALUATION.md#sentences-it-hasnt-seen)) | **80%** right (80 of 100; the version before that round, on the same sentences: 65) |
| **Unseen narration**: 100 sentences drawn at random from simulated play, longer and with more people in them | **84%** right (the version before this round: 82) |
| Grammar probes, one per feature a roleplay reply uses, hand-graded, worked through ([COVERAGE](docs/COVERAGE.md)) | 97% correct, the rest partial (68) |
| Everyday body-language sentences, one at a time, hand-graded, worked through | 99% correct, the rest partial (278) |
| Action clauses in 48 recorded replies (deepseek-v4-flash) that matched a phrase | 94% (160 of 171): matched, not necessarily right |
| Hand-picked key clauses (who does what to whom) that hold, 53 scenes (20 in the repository) | 98% (130 of 132) |

The graded sentences are re-read every time the charts are rebuilt, and any that read differently since they were graded are flagged ([docs/EVALUATION.md](docs/EVALUATION.md)). Still missing even sentence by sentence: "they" with three people present when it isn't said which of them, "unless", most metaphor, reaching up on tiptoe, and stacking or hooking things ("hooks the stool with a boot").

### Engineering

| | |
|---|---|
| Regression cases | 1,129, all passing |
| Time per message (mean / median / p99, one thread, Release build) | 0.73 / 0.61 / 2.5 ms |
| Mutated inputs fuzzed without a crash (portable fuzzer, no sanitizers; CI adds ASan + UBSan) | 200,000 |
| Vocabulary phrases some sentence reaches (one is made up for each phrase and read back) | 1,692 of 1,696 |

The tools for a held-out comparison across models, and against an LLM doing the same translation job, are ready ([tools/eval_models.py](tools/eval_models.py), [tools/llm_baseline.py](tools/llm_baseline.py)); their results will go here.

## How it works

```mermaid
flowchart TD
    model["<b>Any chat model</b><br/>writes its reply as usual"]
    cast["<b>Your cast and props</b><br/>names, pronouns, furniture"]
    vocab["<b>Vocabulary</b><br/>base.emote + mods"]
    ctx[("<b>Conversation so far</b><br/>who's who, who's touching")]
    parser["<b>Parser</b><br/>splits speech from actions,<br/>works out who's who,<br/>reads sentences as trees of clauses,<br/>drops what isn't done,<br/>matches phrases"]
    cmds["<b>Commands</b><br/>closed vocabulary,<br/>no coordinates"]
    stage["<b>Stage</b><br/>walking, postures, IK,<br/>gaze, faces, props"]
    engine["<b>Your own engine</b>"]
    screen["<b>On screen</b><br/>viewer, web page,<br/>SillyTavern"]

    model -- "*She rests a hand on his shoulder.*" --> parser
    cast --> parser
    vocab --> parser
    ctx <--> parser
    parser --> cmds
    cmds -- "Mira place t=William.shoulder" --> stage
    cmds --> engine
    stage --> screen
```

The parser and the stage are separate, and only commands pass between them. The parser reads each message against the cast, the vocabulary and what the conversation has said so far; the stage, or your own engine, decides where everyone goes and how their bodies get there. [docs/COMMANDS.md](docs/COMMANDS.md) lists the commands, and [docs/INTEGRATING.md](docs/INTEGRATING.md) has the full picture, stage by stage, and how to play them in your own engine.

### Sentences are trees

A clause can hold another, which can hold another. The parser cuts a sentence into pieces with one verb each, then hangs every piece from the clause it belongs to:

```
$ emote_test --tree --text "*The woman who hugged William before he left smiles, then says that he should sit.*"
main: The woman  (ok 1)
  who: who hugged William  (ok 1)
    before: he left  (ok 2)
  on: smiles  (ok 2)
    and: says  (speech 3)
      that: that he should sit  (unreal 3)
```

Three things are then worked out down the tree, each by asking the clause above first: whether it happens (nothing under "says that", "if" or "refuses to" does), who does it, and when. The words of each clause are matched against the vocabulary only after that, so a new phrase works at any depth without anyone writing it for "who", "before" or "says that". The links are listed in [docs/COMMANDS.md](docs/COMMANDS.md#clauses), and the code is [emote_tree.c](src/emote/emote_tree.c).

### The skeleton it drives

The stage plays everything on one humanoid rig: 20 bones, two-bone IK in each arm and leg, and a face built from parameters rather than bones. Characters of your own need these bones; the mesh, proportions and face are yours.

![Front view of the 20-bone humanoid skeleton over a body silhouette: root, pelvis, spine, chest, neck, head, and on each side shoulder, upperarm, forearm, hand, thigh, shin and foot](docs/img/skeleton.svg)

## Limits

- **English only**, and tuned on fantasy roleplay. Modern settings work, but the props and the word lists lean medieval.
- **What it doesn't understand, it leaves out.** A missed action is a character standing still, which is usually better than a wrong one. `emote_test --coverage` lists the misses.
- **Up to 12 people in a scene**, and 96 commands a message.
- **The stage is raylib's.** It's the reference realizer, written against raylib and its own character rig. In another engine, use the parser and write the realizer there.

## Documentation

- [docs/USAGE.md](docs/USAGE.md): for LLMs, you're not really going to code this by hand right? :) - building it, the command line and the viewer, the C API, adding it to your build, and the stage on a web page.
- [docs/COMMANDS.md](docs/COMMANDS.md): every command the parser gives, its text form and its JSON.
- [docs/INTEGRATING.md](docs/INTEGRATING.md): how it works stage by stage, and playing the commands in your own engine.
- [docs/EVALUATION.md](docs/EVALUATION.md) and [docs/COVERAGE.md](docs/COVERAGE.md): how every number above is measured, and the graded sentences.
- [CONTRIBUTING.md](CONTRIBUTING.md): growing the vocabulary from what models write, the tests, and what's where.

## Support

If bonneteer is useful to you, you can support it on [Ko-fi](https://ko-fi.com/forbone).

## License

MIT. See [LICENSE](LICENSE).
