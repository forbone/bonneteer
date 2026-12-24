# Commands

The parser turns text into an `EmoteScript`: a list of `EmoteCmd`s, plus how each clause of the text was read. This page is the reference for both, for anyone writing the code that plays them. The C definitions are in [src/emote/emote.h](../src/emote/emote.h).

## The script

| Field | Meaning |
|---|---|
| `cmds[0..count)` | The commands, in order. |
| `groups` | How many steps there are. Each command has a `group`: step 0 plays first, then step 1, and so on. Commands in one step start together. |
| `delay[g]` | A pause before step `g` starts, in seconds ("a beat", "for a moment"), not counting the words said before it. |
| `clauses[0..clauseCount)` | How each piece of the text was read (below). Quotes are clauses too: `said` marks them, and their `group` is the step they come before. |
| `narr[0..narrCount)` | The sentences of description, for a narrator's voice: which steps each goes with, or that it's told on its own ("Torchlight flickers."). |

**Steps and speech.** `*stands up* "I'm done here." *walks away*` is two steps with the words between them: stand up, say it, then walk away once it's said. A quote's clause has `said = true` and `group = 1`: it comes before step 1. A quote after the last step has `group == groups`.

## A command

| Field | Text form | Meaning |
|---|---|---|
| `actor` | first word | Who does it: an index into the cast's actors. |
| `action` | second word | What they do: a built-in action (below), or a piece or behaviour from the vocabulary files (`EA_PIECE` / `EA_BEHAVIOUR`, with `ext` saying which). |
| `expr` | after `express` | The face, for `express`. |
| `arms` | after `arms` | The arm pose, for `arms`. |
| `target` | `t=` | What it's aimed at: a person (optionally a part of them, and a side), a prop, a surface (`wall`, `floor`, `door`, `ceiling`, `window`) or a direction (`dir:` and `up` `down` `away` `forward` `back` `left` `right` `around` `closer` `aside`, or `middle`: the middle of the room). `t=William.shoulder.l`, `t=crate`, `t=wall`, `t=dir:up`. A side of the whole body is a place beside them: `move t=William.body.l rel=next_to` stands at his left. `t=bench.other` is "the other bench", not the one somebody is at. |
| `obj` | `obj=` | The thing involved when it isn't the target: what's handed over (`give`), put down (`release`), thrown (`throw`), poured from (`pour`), sat on next to someone (`sit t=William obj=bench rel=next_to`), or beside which (`lean t=wall obj=door`: the wall by the door). |
| `eff`, `effSide` | `eff=hand.r`, `side=l` | What does it: a hand, a foot, the head... and which side. None means the realizer picks. |
| `rel` | `rel=` | Where, relative to the target: `to`, `next_to`, `behind`, `front`, `away`, `around`, `between`, `past` (`move t=door rel=past` leaves the room), `on` (sit on someone; `stand t=table rel=on` climbs up onto it), `against` (push against the wall behind them), `down`, `up`. |
| `axis` | `axis=` | Which way something shakes or slides: `fwd_back`, `side`, `up_down`. |
| `intensity` | `i=` | 1 is normal; 0.5 slight, 1.5 vigorous. From adverbs ("firmly", "gently") and verbs ("slams"). |
| `speed` | `spd=` | 1 is normal; 0.6 slow, 1.5 quick. From adverbs and verbs (someone who sprints is quicker than someone who walks). |
| `near` | `near=` | For `approach` and `move`: how far from the person to stop, in metres for a 1.7 m body. 0 means the action's own (talking distance); 0.35 is chest to chest. |
| `count` | `n=` | Repetitions; 0 means the action's own default. |
| `mode` | last word | `once` (a wave), `hold` (it stays until something replaces it: sitting, arms crossed), `loop` (pacing, tapping a foot; a realizer should cap it), `stop` (end something already going: "stops pacing"). |
| `implied` | trailing `+` | Added by the parser, not written: the look that goes with a wave, the face that goes with "waves happily". Play it, but it's fine to drop. |
| `clause` | | The clause it came from, so a UI can link the two. |

### The text form

One command per line: `[step] actor action [face or pose] key=value... mode [+]`. It's what the tests compare, what `emote_format()` writes, what `emote_parse_commands()` reads back, and what the optional LLM fallback asks a model to write. Lines without a `[step]` each start a new step, unless they begin with `&`, which joins the step before.

## The built-in actions

These are what a realizer implements in code. Everything else (pieces, behaviours, positions) is built from them in the vocabulary files.

| Group | Actions |
|---|---|
| Gaze and head | `look` `glance` `look_away` `turn` `turn_away` `nod` `shake_head` `tilt_head` `lower_head` `raise_head` |
| Face | `express` with a face: `neutral` `smile` `grin` `laugh` `smirk` `frown` `angry` `sad` `surprised` `scared` `disgust` `blush` `narrow` `wide` `brow` `closed` `wink` `eyeroll` `pout` `pain` `bite_lip` `tongue` `lick_lips` |
| Gestures | `wave` `point` `beckon` `shrug` `bow` `curtsy` `salute` `clap` `facepalm` `cheer` `raise_hand` `sigh` `laugh` `flinch` `tremble` `stretch` `stomp` `tap_foot` `think` `scratch_head` `offer_hand` `fist` `jump` `sway` `drink` |
| Arm poses | `arms` with a pose: `crossed` `hips` `behind` `clasped` `heart` `hilt` `raised` `spread` `fists` `hug_self` `cover_face` |
| Touching | `place` `touch` `pat` `stroke` `hold` `shake` `push` `pull` `hug` `poke` `strike` `kick` `handshake` `give` `release` `knock` `kiss` |
| Props | `open` `close` (a lid), `throw` (obj: what; target: at whom or where), `pour` (obj: from what; target: into what) |
| Postures | `stand` `sit` `kneel` `crouch` `lie` `crawl` `lean` `slump` `cower` |
| Moving | `move` `approach` `retreat` `pace` `circle` |

What each one means for a body, in short:

- **Looks** turn the eyes, then head, neck and chest toward the target. `look ... hold` keeps watching; `glance` comes back.
- **Touches** reach a hand (or `eff`) to the target: a part of a person, a prop, a wall. If it's out of reach, walk to it first. `hold` grips and keeps holding; holding a part of someone and moving it (`rel=up`, `rel=down`, `rel=behind` for an arm behind their back, `axis=`) moves them. `hug`, `kiss` and `handshake` involve the other person: a hug is hugged back, a handshake taken, and a free hand that's held or covered comes up to meet the other. `release` with nobody named lets go of whoever is held.
- **Props:** `hold t=mug` picks it up; `release obj=mug t=table` puts it down there; `give obj=mug t=William` hands it over; `push t=crate axis=side` slides it aside.
- **Postures** hold until replaced. `sit t=crate` sits on it; `sit t=William rel=next_to obj=bench` sits beside him on the bench; `sit t=William rel=on` sits astride him; `kneel eff=knee.r` (from "takes a knee") is on one knee, a plain `kneel` on both. With no target, sit, kneel or lie where they are, or on the prop they just walked to. `stand t=table rel=on` is up on the table, and `stand` after that is back down.
- **Moving:** `move t=X rel=behind` walks to that spot; `approach` closes in on a person (to `near`); `retreat` backs away; `pace` and `circle` loop. `move t=door rel=past` goes out through the door: they are gone until the next thing they do, which brings them back in by it. `move t=dir:middle` is the middle of the room.

## Clauses

Each `EmoteClause` covers bytes `[start, start + len)` of the text and has a `status`:

| Status | JSON | Meaning |
|---|---|---|
| `ECS_SPEECH` | `speech` | Words in quotes (`said = true`), or a clause about speaking ("she says"). |
| `ECS_MATCHED` | `ok` | Understood: it made commands. `pattern` is the phrase that matched. |
| `ECS_NO_ACTOR` | `no_actor` | About no one ("torchlight flickers", "her cloak sways"). |
| `ECS_NEGATED` | `negated` | "doesn't smile", "without looking". |
| `ECS_UNREAL` | `unreal` | Not happening now: "if he moves", "she could hug him", "wants to", a question, the order in "tells him to sit". |
| `ECS_UNKNOWN` | `unknown` | About someone, but nothing in the vocabulary matched. These are the to-do list. |

A sentence's clauses hang from each other. `parent` is the index of the clause one hangs from (-1 for the sentence's own), and `link` says how:

| Link | JSON | Example (the clause that hangs is in bold) |
|---|---|---|
| `EL_MAIN` | `main` | The sentence's own clause. |
| `EL_AND` | `and` | She smiles **and waves**. |
| `EL_ON` | `on` | The woman who hugged him **sits down**: the rest of a clause, after one inside it. |
| `EL_BIT` | `bit` | She waits, **arms crossed**: a few words with no verb. |
| `EL_WHILE`, `EL_BEFORE`, `EL_AFTER`, `EL_UNTIL` | `while`, `before`, `after`, `until` | She waves **before leaving**. |
| `EL_IF`, `EL_WHY` | `if`, `why` | She'll wave **if he sits**; she waits **because he asked**. |
| `EL_WITHOUT`, `EL_AS_IF` | `without`, `as if` | She waves **without looking**; she smiles **as though he'd sat**. |
| `EL_WHO`, `EL_WHERE` | `who`, `where` | She hugs the man **who is sitting on the crate**. |
| `EL_THAT`, `EL_TO` | `that`, `to` | She says **that he sat**; she refuses **to kneel**. |

Any of them can hold more of the same. What the clause above says goes for everything under it: in "She says that William sat down and that you waved" neither happens. `emote_test --tree --text "*...*"` prints a sentence's tree, and [tests/tree_cases.txt](../tests/tree_cases.txt) has more.

## Positions

Some behaviours (marked `position` in a vocabulary file) are for two people and last from one message to the next. Later messages carry them on ("keeps going", "faster", "slows down"), and they end when either person gets up or goes somewhere else. `EmoteContext` tracks them. The base vocabulary's positions are sexual ones so far (`oral`, `from_behind`, `riding`, `stroking`); the mechanism works for anything two people do together over time.

## JSON

`emote_script_json()` (in [emote_json.h](../src/emote/emote_json.h)), `emote_cli parse --json` and the WebAssembly build all write the same shape. For Mira's line `"William, I know you've had a hard time." *She places a hand on his shoulder and smiles.*`:

```json
{
  "groups": 1,
  "delays": [0],
  "commands": [
    { "group": 0, "actor": "Mira", "action": "place", "mode": "hold",
      "target": { "kind": "actor", "name": "William", "part": "shoulder" },
      "effector": "hand", "intensity": 1, "speed": 1, "implied": false, "clause": 1,
      "line": "Mira place eff=hand t=William.shoulder hold" }
  ],
  "clauses": [
    { "start": 1, "length": 37, "status": "speech", "actor": "Mira", "group": 0, "said": true },
    { "start": 41, "length": 33, "status": "ok", "actor": "Mira", "group": 0, "said": false,
      "pattern": "place|put|rest|lay|set|press|plant|settle|drape|clap|flatten|... #hand|palm|... on|upon|... @T ?@Q" },
    { "start": 79, "length": 6, "status": "ok", "actor": "Mira", "group": 0, "said": false,
      "parent": 1, "link": "and", "pattern": "smile|beam|simper" }
  ],
  "narration": [
    { "start": 41, "length": 45, "with": true, "group": 0, "lastGroup": 0, "actor": "Mira" }
  ]
}
```

Fields that don't apply are left out: `expression`, `arms`, `target`, `object`, `effector`, `side`, `relation`, `axis`, `near`, `count`, `kind` (`piece` or `behaviour` for vocabulary actions), `pattern`, `parent` and `link` (a sentence's own clause hangs from nothing). Target kinds are `actor`, `prop`, `surface` and `direction`; a target can have a `side` (`left`, `right`, `both`). `start` and `length` are byte offsets into the UTF-8 text.

## Pieces: the bones

A piece keys rotations on these bones, in degrees from the rest pose (arms hanging at the sides, facing +Z, left is +X): `root` `pelvis` `spine` `chest` `neck` `head`, and `shoulder` `upperarm` `forearm` `hand` `thigh` `shin` `foot` with `.l` or `.r`. A realizer maps them to its own rig. `emote_piece_get()` gives the keys; see the header of `data/emote/base.emote` for the axes.

Three pieces are only names, because where the legs go depends on what someone is sitting or leaning on: `cross_legs`, `cross_ankles` and `ankle_on_knee`. The stage poses them itself (`apply_cross` in [emote_stage.c](../src/emote/emote_stage.c)); a realizer of your own should too, or leave them out.
