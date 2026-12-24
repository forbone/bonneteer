# bonneteer

**Improve your LLM roleplay by having prose be automatically translated into character animations as you converse, with no second model call.** Bonneteer is a behaviour interpreter system inspired by Chomsky's recursive grammar approach. A puppeteer works strings, but bonneteer works bones! :D

> Try the **[web demo](https://forbone.github.io/bonneteer/)** (type a line and watch three people act it out), **[build it yourself](docs/USAGE.md)**, or use the **[example SillyTavern plug-in](https://github.com/forbone/bonneteer-sillytavern).**

![Three people in a stone room acting out three messages: William leans on the wall with his arms crossed and nods; Mira picks up a mug from the table and hands it to you; then she sits on the bench and crosses her legs](docs/img/stage.gif)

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

Who does what, aimed at whom or what (down to "his left shoulder" or "the edge of the table"), with which hand, how hard, how fast, and whether it plays once, holds or loops. Then a stage plays them on skinned characters: walking over, sitting, leaning, reaching with IK, looking, faces, picking things up and handing them over. The commands carry no coordinates, so a model can't put anyone inside a wall.

- **Fast and free.** About 0.5 ms per message on one CPU thread. No API calls, no GPU, no network.
- **Reads a conversation, not single lines.** "Her", "him", "the elf" and "keeps going" resolve against what earlier messages said. "William is hugged by Mira" is Mira hugging William.
- **Knows what isn't happening.** "She wants to hug him", "if you touch that chest", "doesn't smile", "tells him to sit": none of these are acted out.
- **Reads clauses inside clauses, as deep as they go.** In "The woman who hugged William before he left smiles", he leaves and she smiles ([how](#sentences-are-trees)).
- **Moddable.** The vocabulary is nearly 1,200 readable patterns in a text file (`"place|put|rest|lay @E on|upon|onto @T"`). Mods add phrases, keyframed animations and combinations without touching C.
- **Use the parser anywhere.** It's plain C11 with no dependencies: a static library, JSON output, a CLI, or WebAssembly. Your engine plays the commands, or you use the stage.

Batteries included kinda stuff:

- **A working realizer.** The stage (raylib) is the code a game ships: skinned characters, a skeleton with two-bone IK, postures on furniture, gaze, twenty facial expressions and props in hand. Bring your own characters, or generate them.
- **A character generator.** Low-poly anime-style people from a description or a seed: height, build and proportions, face and eyes, ten hairstyles, facial hair, fantasy races (elf, orc, succubus or incubus, catfolk: ears, horns, tails, wings) and eleven outfits with every garment adjustable, from robes and armour to very little. A character is one short line of text (`seed=7;race=elf;height=1.8`): anything left out comes from the seed, and the same character can be written out in plain English for a prompt or a character card ("a tall, slender elf woman with long, flowing golden hair, green eyes and fair skin...").

## Goals

- **Cover the full set of human behaviour.** Keep building and accumulate completeness
- **Any model can move a character, however small or cheap.** Driving an animation system through tool calls takes a model smart enough to use the tools well, plan in 3D and stay consistent. bonneteer asks for nothing but the prose every chat model already writes, so a weak local model gets the same body language as a frontier one.
- **A framework for any game, not one setup**. The demo's stone room and the SillyTavern extension are just two places it runs. The parser knows nothing about rooms or characters: it gives commands against whatever cast and props you tell it about, so a game can play them in its own engine (from C or as JSON), on its own characters (`src/character/parts.h`), with its own furniture, and add its setting's actions and phrases as a mod. Fitting it to a new game is a few tweaks, not a rewrite.

## Benching

It works end to end, but it isn't reliable yet. **In real play, about half of messages still play something visibly wrong**, and the narrator's long messages, with several people in them, almost always do (the numbers are [below](#how-well-it-works)). The parser understands most sentences on their own; what breaks is mostly readings that are confidently wrong, and the long tail of words and constructions nobody has written a phrase for yet.

Nothing in it looks hard in principle; what's left is breadth: going through English grammar, vocabulary and human behaviour exhaustively, one construction, word and movement at a time. A rough guess is that about a hundred times the work so far would make it really good.

So **contributions are very welcome**, from one phrase to a new behaviour on the stage. [CONTRIBUTING.md](CONTRIBUTING.md) has the loop; the failing scene checks in [tests/scenes](tests/scenes/) and the misses in [docs/COVERAGE.md](docs/COVERAGE.md) show where to start.

### How well it works

**Short version: single sentences mostly read right; whole scenes mostly don't, yet.** The numbers that matter are measured on the stage, by what happens to the bodies, a whole message at a time. [docs/EVALUATION.md](docs/EVALUATION.md) has the method and how to reproduce every number.

![Stacked bars of messages played on the stage. Real play, narrator messages: 7 fully right, 4 small misses, 11 wrong of 22. Player messages: 11 right, 2 small misses, 5 wrong of 18. All real play: 18 right, 6 small misses, 16 wrong of 40 (45%). Stage scenes: 311 fully right, 5 with something wrong, of 316 (98%)](docs/img/stage-results.svg)

| What you see | |
|---|---|
| Real play: 40 messages drawn at random from a game built on bonneteer, replayed on the stage and graded by hand | **45%** fully right, 15% small misses, **40% something visibly wrong** |
| ...narrator messages (long, several people, told to "you") | 7 of 22 fully right |
| ...player messages (short, first person) | 11 of 18 fully right |
| Stage scenes ([tests/scenes](tests/scenes/)): 316 messages with 820 checks of posture, distance and reading | 98% of messages fully right; 99% of checks |

The scenes score far higher than real play because they were written from real play's failures and those failures were then fixed: they show the fixes hold, not how often a new message plays right. Real play is the honest number. It was graded on 2026-12-09, before sentences were read as trees of clauses, before feet took steps and before the fixes since, so it says nothing yet about any of them.

What goes wrong, most often first:

- **Readings that are wrong, not missing.** "Feeling the stretch" stretched, "her chest heaving" leaned on the treasure chest, "all of the bottles fall" made the speaker fall. The parser matched a phrase, so "understood" below counts readings like these too. Each is its own phrase to fix: those three are fixed, others like them are most of what's left.
- **The wrong person** (less often since the latest fixes). In narration that mixes "you", "his" and "her", an action can still go to the wrong body.
- **Posture.** "Leans back on the bench" and someone seated who gestures are fixed; lying down, sitting astride and some kneeling still go wrong.
- **Contact and distance.** Contact now lets go when the other person walks off, but people who should be touching still sometimes end up apart, or walk somewhere nobody asked them to.

The real-play conversations are not public -- no benchmaxxing here :)

### Three layers of testing

Each layer is harder than the one before, and closer to what a player sees:

1. **Grammar.** Is one sentence, on its own, read right? Graded sentences and regression cases ([below](#parsing-a-sentence-at-a-time)).
2. **The stage.** Played on the bodies, in a room, after everything before it: does it *look* right? Who's sitting on what, who's touching whom, who's still upright. Written scenes with checks after each message ([tests/scenes](tests/scenes/)).
3. **Flags.** A message that looked wrong in real play is cut out of its log, with everything before it, and gets the same checks, so it stays fixed. Anyone can do this with their own logs ([CONTRIBUTING](CONTRIBUTING.md#on-the-stage) has how).

Until recently nearly all the development ran against the first layer, which is why it scores far higher than real play. A narrator message holds five to ten actions, and one wrong one spoils it: at 90% an action, a seven-action message comes out fully right less than half the time. The work now is on layers two and three.

### Parsing, a sentence at a time

These measure the grammar alone: one sentence, or one clause, with nobody already sitting anywhere. It's the easier half of the job. The two graded sets have been worked through: what they got wrong was looked at and fixed, so they now say what's covered, not how a new sentence fares. For that, see the unseen sentences.

![Stacked bars: grammar features 66 correct, 2 partial of 68 (97%); everyday prose 275 correct, 3 partial of 278 (99%)](docs/img/coverage-summary.svg)

| | |
|---|---|
| **Unseen sentences**, read once before anything was fixed for them ([how](docs/EVALUATION.md#sentences-it-hasnt-seen)) | **79%** right (143 of 180) |
| Grammar probes, one per feature a roleplay reply uses, hand-graded, worked through ([COVERAGE](docs/COVERAGE.md)) | 97% correct, the rest partial (68) |
| Everyday body-language sentences, one at a time, hand-graded, worked through | 99% correct, the rest partial (278) |
| Action clauses in 48 recorded replies (deepseek-v4-flash) that matched a phrase | 92% (155 of 169): matched, not necessarily right |
| Hand-picked key clauses (who does what to whom) that hold, 53 scenes (20 in the repository) | 98% (130 of 132) |

The graded sentences are re-read every time the charts are rebuilt, and any that read differently since they were graded are flagged ([docs/EVALUATION.md](docs/EVALUATION.md)). Still missing even sentence by sentence: "they" with three people present when it isn't said which of them, "everyone but Mira", "unless", metaphor, and things the vocabulary has no word for (a window, a fire, a cloak).

### Engineering

| | |
|---|---|
| Regression cases | 810, all passing |
| Time per message (mean / median / p99, one thread, Release build) | 0.37 / 0.29 / 1.4 ms |
| Mutated inputs fuzzed without a crash (portable fuzzer, no sanitizers; CI adds ASan + UBSan) | 200,000 |
| Vocabulary phrases the tests reach | 43% (513 of 1,197; 41% from the tests in the repository) |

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
