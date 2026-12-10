# Coverage: how much English bonneteer understands

Two hand-graded sets, re-read by the parser every time this page is rebuilt (`python tools/coverage.py --write`):

- **Grammar**: one probe for each grammar feature a roleplay reply uses (tense, negation, conditionals, who does what, order in time...). Does the reading do what the sentence means?
- **Everyday prose**: everyday body language, the way LLM roleplay prose writes it: 278 sentences across eight kinds of action, one verb each.

Each line is read with speaker Mira and the cast You, William (he) and Mira (she), in a room with the props from `examples/props.txt`, and graded **correct**, **partial** (the gist, with something missing or off), **wrong** (does something the sentence doesn't say) or **nothing** (no command came out: safe, but nothing moves). The sentences were written for the first grading (2026-11-22), not taken from the tests the parser was developed against. Parser work since then has seen these results, so the gains on regraded lines are not a blind test; the held-out runs in [EVALUATION.md](EVALUATION.md#held-out-text-across-models) are.

> **This is the easy half.** These are single sentences in an empty room. In real play, read a whole message at a time on the stage, most narrator messages still play something visibly wrong: see [On the stage](EVALUATION.md#on-the-stage-what-you-see) and the scenes in [tests/scenes](../tests/scenes/).

| | Correct | Correct or partial |
|---|---:|---:|
| Grammar features (68) | 87% | 94% |
| Everyday prose (278 sentences) | 86% | 95% |

<picture><source media="(prefers-color-scheme: dark)" srcset="img/coverage-summary-dark.svg"><img src="img/coverage-summary.svg" alt="Correct, partial, wrong and nothing, for the grammar and everyday sets"></picture>

<picture><source media="(prefers-color-scheme: dark)" srcset="img/coverage-history-dark.svg"><img src="img/coverage-history.svg" alt="Share of readings graded correct at each grading, for both sets"></picture>

## Grammar

Graded 2026-11-22; the lines that read differently by 2026-12-07 were regraded then. Source: [tests/coverage/grammar.txt](../tests/coverage/grammar.txt).

<picture><source media="(prefers-color-scheme: dark)" srcset="img/coverage-grammar-dark.svg"><img src="img/coverage-grammar.svg" alt="Grammar probes by feature group: correct, partial, wrong, nothing"></picture>

| Feature group | Correct | Partial | Wrong | Nothing | Of | |
|---|---:|---:|---:|---:|---:|---|
| Tense and aspect | 7 | 0 | 0 | 0 | 7 | `████████████████████` 100% |
| Intention and modals | 5 | 0 | 0 | 0 | 5 | `████████████████████` 100% |
| Start, stop, keep | 4 | 0 | 0 | 0 | 4 | `████████████████████` 100% |
| Negation | 5 | 0 | 0 | 0 | 5 | `████████████████████` 100% |
| Conditionals | 2 | 2 | 0 | 0 | 4 | `██████████░░░░░░░░░░` 50% |
| Order in time | 4 | 1 | 0 | 0 | 5 | `████████████████░░░░` 80% |
| At the same time | 4 | 0 | 0 | 0 | 4 | `████████████████████` 100% |
| Clauses inside clauses | 0 | 2 | 0 | 0 | 2 | `░░░░░░░░░░░░░░░░░░░░` 0% |
| Who does it | 7 | 0 | 2 | 0 | 9 | `████████████████░░░░` 78% |
| States and light verbs | 4 | 0 | 0 | 0 | 4 | `████████████████████` 100% |
| Adverbs | 5 | 0 | 0 | 0 | 5 | `████████████████████` 100% |
| Where | 5 | 0 | 1 | 0 | 6 | `█████████████████░░░` 83% |
| Sentence types | 7 | 0 | 1 | 0 | 8 | `██████████████████░░` 88% |
| **All** | **59** | **5** | **4** | **0** | **68** | `█████████████████░░░` **87%** |

### What it gets wrong or half right

| Feature | Sentence | Read as | Verdict | Why |
|---|---|---|---|---|
| conditional when | *When William sits, she stands.* | `William sit hold; Mira stand hold` | partial | both happen at once, not one after the other |
| unless | *She smiles unless William frowns.* | `Mira express smile once` | partial | smiles; the unless-clause is dropped rather than checked |
| before | *Before leaving, she waves at William.* | `Mira retreat i=2 once; Mira wave t=William once; Mira look t=William hold +` | partial | waves and leaves at the same time |
| purpose to-infinitive | *She walks to the door to leave.* | `Mira move t=door rel=to hold; Mira retreat i=2 once` | partial | walks to the door and leaves in the same beat |
| relative clause | *She hugs the man who is sitting on the crate.* | `Mira hug t=William once; Mira sit t=crate hold` | partial | hugs William, but Mira also sits on the crate |
| plural subject | *They kiss.* | `(nothing)` | wrong | not understood with three people present, even after context |
| ellipsis too | *William sits. Mira does too.* | `William sit hold` | wrong | "does too" not understood |
| distance phrase | *She stands inches from William's face.* | `Mira stand hold` | wrong | stands where she is |
| metaphor | *Her gaze is a knife.* | `(nothing)` | wrong | read as nothing to act out |

<details><summary>Every probe</summary>

| # | Group | Feature | Sentence | Read as | Verdict |
|---:|---|---|---|---|---|
| 1 | Tense and aspect | present simple | *She sits on the crate.* | `Mira sit t=crate hold` | correct |
| 2 | Tense and aspect | past simple | *She sat on the crate.* | `Mira sit t=crate hold` | correct |
| 3 | Tense and aspect | present progressive | *She is pacing the room.* | `Mira pace loop` | correct |
| 4 | Tense and aspect | past progressive | *She was leaning against the wall.* | `Mira lean t=wall rel=against hold` | correct |
| 5 | Tense and aspect | present perfect | *She has crossed her arms.* | `Mira arms crossed hold` | correct |
| 6 | Tense and aspect | past perfect | *She had knelt beside William.* | `Mira kneel t=William rel=next_to hold; Mira look t=William hold +` | correct |
| 7 | Tense and aspect | future will | *She will hug William.* | `(nothing)` | correct |
| 8 | Intention and modals | going to | *She is going to slap William.* | `(nothing)` | correct |
| 9 | Intention and modals | about to | *She is about to slap William.* | `(nothing)` | correct |
| 10 | Intention and modals | modal could | *She could hug William, but doesn't.* | `(nothing)` | correct |
| 11 | Intention and modals | want to | *She wants to hug William.* | `(nothing)` | correct |
| 12 | Intention and modals | try to | *She tries to hug William.* | `Mira hug t=William once` | correct |
| 13 | Start, stop, keep | start to | *She starts to cry.* | `Mira express sad hold` | correct |
| 14 | Start, stop, keep | begin -ing | *She begins pacing.* | `Mira pace loop` | correct |
| 15 | Start, stop, keep | stop -ing | *She stops pacing.* | `Mira pace stop` | correct |
| 16 | Start, stop, keep | keep -ing | *She keeps tapping her foot.* | `Mira tap_foot loop` | correct |
| 17 | Negation | negation not | *She doesn't smile.* | `(nothing)` | correct |
| 18 | Negation | negation never | *She never looks at William.* | `(nothing)` | correct |
| 19 | Negation | refuse | *She refuses to look at William.* | `(nothing)` | correct |
| 20 | Negation | without | *She walks past William without looking at him.* | `Mira move t=William rel=past once` | correct |
| 21 | Negation | instead of | *She sits instead of standing.* | `Mira sit hold` | correct |
| 22 | Conditionals | conditional if-then | *If William moves, she slaps him.* | `(nothing)` | correct |
| 23 | Conditionals | conditional when | *When William sits, she stands.* | `William sit hold; Mira stand hold` | partial |
| 24 | Conditionals | unless | *She smiles unless William frowns.* | `Mira express smile once` | partial |
| 25 | Conditionals | as if | *She smiles as if nothing happened.* | `Mira express smile once` | correct |
| 26 | Order in time | sequence then | *She stands up, then walks to the door.* | `Mira stand hold; Mira move t=door rel=to hold` | correct |
| 27 | Order in time | before | *Before leaving, she waves at William.* | `Mira retreat i=2 once; Mira wave t=William once; Mira look t=William hold +` | partial |
| 28 | Order in time | after | *After a moment, she nods.* | `Mira nod t=You once; Mira look t=You hold +` | correct |
| 29 | Order in time | until | *She stares at William until he looks away.* | `Mira look t=William i=1.2 hold; William look_away hold` | correct |
| 30 | At the same time | simultaneous while | *She smiles while waving at William.* | `Mira express smile once; Mira wave t=William once; Mira look t=William hold +` | correct |
| 31 | At the same time | simultaneous as | *She waves as she walks to the door.* | `Mira wave t=You once; Mira look t=You hold +; Mira move t=door rel=to hold` | correct |
| 32 | At the same time | participle lead | *Smiling, she waves at William.* | `Mira express smile once; Mira wave t=William once; Mira look t=William hold +` | correct |
| 33 | At the same time | participle trail | *She walks to the door, glancing back at William.* | `Mira move t=door rel=to hold; Mira glance t=William once` | correct |
| 34 | Clauses inside clauses | purpose to-infinitive | *She walks to the door to leave.* | `Mira move t=door rel=to hold; Mira retreat i=2 once` | partial |
| 35 | Clauses inside clauses | relative clause | *She hugs the man who is sitting on the crate.* | `Mira hug t=William once; Mira sit t=crate hold` | partial |
| 36 | Who does it | passive | *William is hugged by Mira.* | `Mira hug t=William once` | correct |
| 37 | Who does it | reciprocal each other | *William and Mira hug each other.* | `William hug t=Mira once; Mira hug t=William once` | correct |
| 38 | Who does it | plural subject | *They kiss.* | `(nothing)` | wrong |
| 39 | Who does it | coordination two actors | *William sits and Mira stands.* | `William sit hold; Mira stand hold` | correct |
| 40 | Who does it | ellipsis too | *William sits. Mira does too.* | `William sit hold` | wrong |
| 41 | Who does it | pronoun resolution | *Mira looks at William. He smiles at her.* | `Mira look t=William hold; William express smile t=Mira once; William look t=Mira hold +` | correct |
| 42 | Who does it | possessive chain | *She touches William's left shoulder.* | `Mira touch t=William.shoulder.l once; Mira look t=William hold +` | correct |
| 43 | Who does it | body-part subject | *Her eyes narrow.* | `Mira express narrow hold` | correct |
| 44 | Who does it | body-part chain it | *She closes her eyes, then opens them.* | `Mira express closed hold; Mira express neutral once` | correct |
| 45 | States and light verbs | adjective state | *She looks nervous.* | `Mira arms clasped loop; Mira express scared i=0.45 hold; Mira look_away i=0.6 once; Mira swallow once` | correct |
| 46 | States and light verbs | copula state | *She is furious.* | `Mira express angry hold` | correct |
| 47 | States and light verbs | noun-phrase action | *She gives William a quick nod.* | `Mira nod t=William spd=1.4 once; Mira look t=William hold +` | correct |
| 48 | States and light verbs | light verb | *She flashes William a grin.* | `Mira express grin t=William once; Mira look t=William hold +` | correct |
| 49 | Adverbs | count | *She knocks on the door three times.* | `Mira knock t=door n=3 once` | correct |
| 50 | Order in time | duration | *She stares at William for a long moment.* | `Mira look t=William i=1.2 hold` | correct |
| 51 | Adverbs | manner adverb known | *She slowly walks to the door.* | `Mira move t=door rel=to spd=0.6 hold` | correct |
| 52 | Adverbs | manner adverb emotional | *She waves happily at William.* | `Mira wave t=William once; Mira look t=William hold +; Mira express smile i=0.8 once` | correct |
| 53 | Adverbs | manner adverb angrily | *She walks angrily to the door.* | `Mira move t=door rel=to hold; Mira express angry i=0.8 once` | correct |
| 54 | Adverbs | degree adverb | *She smiles slightly.* | `Mira express smile i=0.5 once` | correct |
| 55 | Where | comparative | *She steps closer to William.* | `Mira move t=William rel=to hold; Mira look t=William hold +` | correct |
| 56 | Where | distance phrase | *She stands inches from William's face.* | `Mira stand hold` | wrong |
| 57 | Where | spatial behind | *She stands behind William.* | `Mira move t=William rel=behind hold` | correct |
| 58 | Where | spatial between | *She stands between William and the door.* | `Mira move t=William rel=between hold` | correct |
| 59 | Where | spatial in front | *She kneels in front of William.* | `Mira kneel t=William rel=front hold; Mira look t=William hold +` | correct |
| 60 | Where | spatial on top | *She climbs on top of the table.* | `Mira sit t=table hold` | correct |
| 61 | Sentence types | question | *Does she smile?* | `(nothing)` | correct |
| 62 | Sentence types | imperative in speech | "Sit down, William." | `(nothing)` | correct |
| 63 | Sentence types | quoted speech mixed | *stands up* "I'm done here." *walks away* | `Mira stand hold; Mira retreat i=2 once` | correct |
| 64 | Sentence types | simile | *She moves like a cat toward William.* | `Mira move t=William rel=to hold; Mira look t=William hold +` | correct |
| 65 | Sentence types | metaphor | *Her gaze is a knife.* | `(nothing)` | wrong |
| 66 | Sentence types | compound sentence 3 verbs | *She stands, crosses her arms, and glares at William.* | `Mira stand hold; Mira arms crossed hold; Mira look t=William hold; Mira express angry hold` | correct |
| 67 | Sentence types | first person | *I sit on the crate.* | `Mira sit t=crate hold` | correct |
| 68 | Sentence types | second person | *You sit on the crate.* | `You sit t=crate hold` | correct |

</details>

## Everyday prose

Graded 2026-11-22; the lines that read differently by 2026-12-07 were regraded then. Source: [tests/coverage/everyday.txt](../tests/coverage/everyday.txt).

<picture><source media="(prefers-color-scheme: dark)" srcset="img/coverage-everyday-dark.svg"><img src="img/coverage-everyday.svg" alt="Everyday sentences by kind of action: correct, partial, wrong, nothing"></picture>

| Kind of action | Correct | Partial | Wrong | Nothing | Of | |
|---|---:|---:|---:|---:|---:|---|
| Affectionate touch | 33 | 5 | 0 | 2 | 40 | `████████████████░░░░` 82% |
| Grabbing and force | 27 | 4 | 0 | 2 | 33 | `████████████████░░░░` 82% |
| Gaze and eyes | 26 | 1 | 0 | 3 | 30 | `█████████████████░░░` 87% |
| Face | 27 | 3 | 0 | 0 | 30 | `██████████████████░░` 90% |
| Gestures | 33 | 1 | 0 | 1 | 35 | `███████████████████░` 94% |
| Posture | 31 | 4 | 0 | 0 | 35 | `██████████████████░░` 89% |
| Walking and moving | 33 | 6 | 0 | 4 | 43 | `███████████████░░░░░` 77% |
| Handling props | 29 | 0 | 0 | 3 | 32 | `██████████████████░░` 91% |
| **All** | **239** | **24** | **0** | **15** | **278** | `█████████████████░░░` **86%** |

### What it gets wrong, half right or misses

| Kind | Sentence | Read as | Verdict | Why |
|---|---|---|---|---|
| Affectionate touch | She cups William's cheek. | `Mira stroke t=William.cheek once; Mira look t=William hold +` | partial | strokes his cheek rather than cupping it |
| Affectionate touch | She tickles William. | `(nothing)` | none |  |
| Affectionate touch | She wipes a tear from William's cheek. | `Mira place t=William.forehead once` | partial | touches his forehead, not his cheek |
| Affectionate touch | She licks William's ear. | `Mira kiss t=William.ear once; Mira look t=William hold +` | partial | a kiss on the ear; no licking |
| Affectionate touch | She nibbles William's ear. | `Mira kiss t=William.ear once; Mira look t=William hold +` | partial | a kiss on the ear; no nibbling |
| Affectionate touch | She presses herself against William. | `Mira hold t=William once` | partial | holds onto him rather than pressing against him (was a lean) |
| Affectionate touch | She carries William. | `(nothing)` | none |  |
| Grabbing and force | She pulls William toward the door. | `Mira pull t=William once; Mira look t=William hold +` | partial | pulls him, but not toward the door |
| Grabbing and force | She tugs at William's sleeve. | `Mira stroke t=William.arm n=1 once; Mira look t=William hold +` | partial | strokes his arm instead of tugging (was a pull) |
| Grabbing and force | She drags William across the floor. | `Mira pull t=William once; Mira look t=William hold +` | partial | pulls him; no dragging across the floor |
| Grabbing and force | She pinches William's arm. | `(nothing)` | none |  |
| Grabbing and force | She restrains William. | `(nothing)` | none |  |
| Grabbing and force | She twists William's arm behind his back. | `Mira pull t=William.arm i=0.7 once; Mira look t=William hold +` | partial | pulls his arm; no twist behind his back |
| Gaze and eyes | She scans the room. | `(nothing)` | none |  |
| Gaze and eyes | She ogles William. | `(nothing)` | none |  |
| Gaze and eyes | She blinks. | `Mira express wide i=0.6 once` | partial | eyes widen instead of a blink |
| Gaze and eyes | She notices William. | `(nothing)` | none |  |
| Face | She sobs. | `Mira express sad hold` | partial | sad face only, no sobbing |
| Face | She bites her lip. | `Mira express pout hold` | partial | a pout instead of a lip bite |
| Face | She licks her lips. | `Mira express smirk once` | partial | a smirk instead |
| Gestures | She motions for William to sit. | `Mira beckon t=William once; Mira look t=William hold +` | partial | beckons him; William doesn't sit |
| Gestures | She snaps her fingers. | `(nothing)` | none |  |
| Posture | She hunches over the table. | `Mira slump hold` | partial | slumps, but not over the table |
| Posture | She curls up on the floor. | `Mira sit t=floor hold` | partial | sits on the floor |
| Posture | She relaxes. | `Mira express neutral once` | partial | neutral face only, body unchanged |
| Posture | She rocks back and forth. | `Mira hip_roll loop` | partial | a hip roll, not the whole body rocking |
| Walking and moving | She sneaks up behind William. | `(nothing)` | none |  |
| Walking and moving | She limps to the bench. | `Mira move t=bench rel=to spd=0.55 hold; Mira look t=bench hold +` | partial | walks slowly, but without a limp |
| Walking and moving | She stumbles. | `(nothing)` | none |  |
| Walking and moving | She follows William. | `Mira look t=William hold` | partial | only looks at him |
| Walking and moving | She leads William to the door. | `Mira pull t=William once; Mira look t=William hold +` | partial | pulls him; neither of them goes to the door |
| Walking and moving | She enters the room. | `(nothing)` | none |  |
| Walking and moving | She exits through the door. | `(nothing)` | none |  |
| Walking and moving | She jumps. | `Mira flinch once` | partial | a flinch, not a jump |
| Walking and moving | She hops onto the crate. | `Mira move t=crate rel=to hold; Mira look t=crate hold +` | partial | walks to the crate, doesn't get on it |
| Walking and moving | She turns away from William. | `Mira turn t=dir:around once` | partial | turns around, not away from William |
| Handling props | She eats. | `(nothing)` | none |  |
| Handling props | She raises her mug. | `(nothing)` | none |  |
| Handling props | She wipes the table. | `(nothing)` | none |  |

<details><summary>Every sentence</summary>

| Kind | Verb | Sentence | Read as | Verdict |
|---|---|---|---|---|
| Affectionate touch | hug | She hugs William. | `Mira hug t=William once` | correct |
| Affectionate touch | embrace | She embraces William tightly. | `Mira hug t=William i=1.2 once` | correct |
| Affectionate touch | cuddle | She cuddles up to William. | `Mira hug t=William once` | correct |
| Affectionate touch | snuggle | She snuggles against William's chest. | `Mira lean t=William.chest hold` | correct |
| Affectionate touch | nuzzle | She nuzzles William's neck. | `Mira place eff=cheek t=William.neck hold` | correct |
| Affectionate touch | kiss | She kisses William on the cheek. | `Mira kiss t=William.cheek once; Mira look t=William hold +` | correct |
| Affectionate touch | peck | She pecks William on the lips. | `Mira kiss t=William.mouth once; Mira look t=William hold +` | correct |
| Affectionate touch | caress | She caresses William's face. | `Mira stroke t=William.face once; Mira look t=William hold +` | correct |
| Affectionate touch | stroke | She strokes William's hair. | `Mira stroke t=William.hair once; Mira look t=William hold +` | correct |
| Affectionate touch | pat | She pats William on the back. | `Mira pat t=William.back once; Mira look t=William hold +` | correct |
| Affectionate touch | rub | She rubs William's shoulders. | `Mira stroke t=William.shoulder.both once; Mira look t=William hold +` | correct |
| Affectionate touch | massage | She massages William's neck. | `Mira stroke t=William.neck loop; Mira look t=William hold +` | correct |
| Affectionate touch | squeeze | She squeezes William's hand. | `Mira hold t=William.hand i=0.8 once; Mira look t=William hold +` | correct |
| Affectionate touch | hold hands | She holds William's hand. | `Mira hold t=William.hand hold` | correct |
| Affectionate touch | cradle | She cradles William's face in her hands. | `Mira hold eff=hand.both t=William.face hold; Mira look t=William hold +` | correct |
| Affectionate touch | cup | She cups William's cheek. | `Mira stroke t=William.cheek once; Mira look t=William hold +` | partial |
| Affectionate touch | brush | She brushes William's arm with her fingertips. | `Mira stroke eff=finger t=William.arm once; Mira look t=William hold +` | correct |
| Affectionate touch | trace | She traces William's jaw with a finger. | `Mira stroke eff=finger t=William.chin i=0.45 once; Mira look t=William hold +` | correct |
| Affectionate touch | tickle | She tickles William. | `(nothing)` | none |
| Affectionate touch | ruffle | She ruffles William's hair. | `Mira stroke t=William.hair once; Mira look t=William hold +` | correct |
| Affectionate touch | tuck | She tucks a strand of hair behind William's ear. | `Mira stroke t=William.hair once` | correct |
| Affectionate touch | wipe | She wipes a tear from William's cheek. | `Mira place t=William.forehead once` | partial |
| Affectionate touch | lick | She licks William's ear. | `Mira kiss t=William.ear once; Mira look t=William hold +` | partial |
| Affectionate touch | nibble | She nibbles William's ear. | `Mira kiss t=William.ear once; Mira look t=William hold +` | partial |
| Affectionate touch | fondle | She fondles William's hair. | `Mira stroke t=William.hair once; Mira look t=William hold +` | correct |
| Affectionate touch | lace fingers | She laces her fingers with William's. | `Mira hold eff=finger t=William.hand hold` | correct |
| Affectionate touch | link arms | She links arms with William. | `Mira hold eff=arm.both t=William.arm hold` | correct |
| Affectionate touch | rest head | She rests her head on William's shoulder. | `Mira place eff=head t=William.shoulder hold` | correct |
| Affectionate touch | lean into | She leans into William. | `Mira lean t=William once; Mira look t=William hold +` | correct |
| Affectionate touch | press | She presses herself against William. | `Mira hold t=William once` | partial |
| Affectionate touch | wrap arms | She wraps her arms around William's waist. | `Mira place eff=arm.both t=William.waist hold; Mira look t=William hold +` | correct |
| Affectionate touch | straddle | She straddles William. | `Mira sit t=William rel=on hold` | correct |
| Affectionate touch | sit on lap | She sits on William's lap. | `Mira sit t=William rel=on hold` | correct |
| Affectionate touch | lift | She lifts William's chin. | `Mira hold t=William.chin rel=up hold; Mira look t=William hold +` | correct |
| Affectionate touch | carry | She carries William. | `(nothing)` | none |
| Affectionate touch | forehead | She presses her forehead to William's. | `Mira place eff=forehead t=William hold` | correct |
| Affectionate touch | hand on chest | She lays a hand on William's chest. | `Mira place eff=hand t=William.chest hold; Mira look t=William hold +` | correct |
| Affectionate touch | kiss hand | She kisses William's hand. | `Mira kiss t=William.hand once; Mira look t=William hold +` | correct |
| Affectionate touch | take hand | She takes William's hand. | `Mira hold t=William.hand hold; Mira look t=William hold +` | correct |
| Affectionate touch | pull close | She pulls William close. | `Mira pull t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | grab | She grabs William's arm. | `Mira hold t=William.arm hold; Mira look t=William hold +` | correct |
| Grabbing and force | grip | She grips William's shoulder. | `Mira hold t=William.shoulder hold; Mira look t=William hold +` | correct |
| Grabbing and force | clutch | She clutches William's sleeve. | `Mira hold t=William.arm hold; Mira look t=William hold +` | correct |
| Grabbing and force | seize | She seizes William by the collar. | `Mira hold t=William.neck hold; Mira look t=William hold +` | correct |
| Grabbing and force | pull | She pulls William toward the door. | `Mira pull t=William once; Mira look t=William hold +` | partial |
| Grabbing and force | tug | She tugs at William's sleeve. | `Mira stroke t=William.arm n=1 once; Mira look t=William hold +` | partial |
| Grabbing and force | yank | She yanks William's arm. | `Mira pull t=William.arm i=0.7 once; Mira look t=William hold +` | correct |
| Grabbing and force | drag | She drags William across the floor. | `Mira pull t=William once; Mira look t=William hold +` | partial |
| Grabbing and force | push | She pushes William away. | `Mira push t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | shove | She shoves William. | `Mira push t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | nudge | She nudges William with her elbow. | `Mira push t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | poke | She pokes William in the chest. | `Mira poke t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | prod | She prods William. | `Mira poke t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | jab | She jabs a finger at William's chest. | `Mira point eff=finger t=William.chest once; Mira look t=William hold +` | correct |
| Grabbing and force | pinch | She pinches William's arm. | `(nothing)` | none |
| Grabbing and force | slap | She slaps William. | `Mira strike eff=hand t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | punch | She punches William in the stomach. | `Mira strike eff=fist t=William.stomach once; Mira look t=William hold +` | correct |
| Grabbing and force | hit | She hits William. | `Mira strike eff=hand t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | strike | She strikes William across the face. | `Mira strike eff=hand t=William.face once; Mira look t=William hold +` | correct |
| Grabbing and force | kick | She kicks William. | `Mira kick t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | shake | She shakes William by the shoulders. | `Mira shake eff=shoulder.both t=William.shoulder axis=fwd_back once` | correct |
| Grabbing and force | pin | She pins William against the wall. | `Mira push t=William obj=wall rel=against hold; Mira look t=William hold +` | correct |
| Grabbing and force | restrain | She restrains William. | `(nothing)` | none |
| Grabbing and force | steady | She steadies William with a hand on his back. | `Mira hold t=William hold; Mira look t=William hold +; Mira place eff=hand t=William.back hold` | correct |
| Grabbing and force | catch | She catches William's wrist. | `Mira hold t=William.forearm hold; Mira look t=William hold +` | correct |
| Grabbing and force | release | She releases William's arm. | `Mira release t=William.arm once` | correct |
| Grabbing and force | let go | She lets go of William. | `Mira release t=William once` | correct |
| Grabbing and force | elbow | She elbows William. | `Mira push t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | headbutt | She headbutts William. | `Mira strike eff=head t=William once; Mira look t=William hold +` | correct |
| Grabbing and force | twist | She twists William's arm behind his back. | `Mira pull t=William.arm i=0.7 once; Mira look t=William hold +` | partial |
| Grabbing and force | choke | She grabs William by the throat. | `Mira hold t=William.neck hold; Mira look t=William hold +` | correct |
| Grabbing and force | shake hands | She shakes William's hand. | `Mira handshake t=William once` | correct |
| Grabbing and force | knock down | She knocks William to the floor. | `Mira push t=William rel=down once; Mira look t=William hold +` | correct |
| Gaze and eyes | look | She looks at William. | `Mira look t=William hold` | correct |
| Gaze and eyes | glance | She glances at the door. | `Mira glance t=door once` | correct |
| Gaze and eyes | stare | She stares at William. | `Mira look t=William i=1.2 hold` | correct |
| Gaze and eyes | gaze | She gazes into William's eyes. | `Mira look t=William.eyes hold` | correct |
| Gaze and eyes | glare | She glares at William. | `Mira look t=William hold; Mira express angry hold` | correct |
| Gaze and eyes | peer | She peers at William. | `Mira look t=William hold` | correct |
| Gaze and eyes | peek | She peeks at William. | `Mira glance t=William once` | correct |
| Gaze and eyes | squint | She squints at William. | `Mira look t=William hold; Mira express narrow hold` | correct |
| Gaze and eyes | watch | She watches William. | `Mira look t=William hold` | correct |
| Gaze and eyes | eye | She eyes William warily. | `Mira look t=William spd=0.8 hold; Mira express narrow i=0.7 once` | correct |
| Gaze and eyes | study | She studies William's face. | `Mira look t=William.face hold` | correct |
| Gaze and eyes | scan | She scans the room. | `(nothing)` | none |
| Gaze and eyes | observe | She observes William. | `Mira look t=William hold` | correct |
| Gaze and eyes | ogle | She ogles William. | `(nothing)` | none |
| Gaze and eyes | gape | She gapes at William. | `Mira look t=William hold; Mira express surprised hold` | correct |
| Gaze and eyes | look away | She looks away. | `Mira look_away hold` | correct |
| Gaze and eyes | look down | She looks down at the floor. | `Mira look t=floor hold` | correct |
| Gaze and eyes | look up | She looks up at William. | `Mira look t=William hold` | correct |
| Gaze and eyes | avert | She averts her eyes. | `Mira look_away hold` | correct |
| Gaze and eyes | roll eyes | She rolls her eyes. | `Mira express eyeroll once` | correct |
| Gaze and eyes | narrow eyes | She narrows her eyes at William. | `Mira express narrow t=William hold; Mira look t=William hold +` | correct |
| Gaze and eyes | widen eyes | Her eyes widen. | `Mira express wide once` | correct |
| Gaze and eyes | meet eyes | She meets William's eyes. | `Mira look t=William hold` | correct |
| Gaze and eyes | wink | She winks at William. | `Mira express wink t=William once; Mira look t=William hold +` | correct |
| Gaze and eyes | blink | She blinks. | `Mira express wide i=0.6 once` | partial |
| Gaze and eyes | close eyes | She closes her eyes. | `Mira express closed hold` | correct |
| Gaze and eyes | notice | She notices William. | `(nothing)` | none |
| Gaze and eyes | look over shoulder | She looks over her shoulder. | `Mira look t=dir:back once` | correct |
| Gaze and eyes | look up and down | She looks William up and down. | `Mira look t=William hold` | correct |
| Gaze and eyes | turn to face | She turns to face William. | `Mira turn t=William hold; Mira look t=William hold +` | correct |
| Face | smile | She smiles. | `Mira express smile once` | correct |
| Face | grin | She grins at William. | `Mira express grin t=William once; Mira look t=William hold +` | correct |
| Face | smirk | She smirks. | `Mira express smirk once` | correct |
| Face | frown | She frowns. | `Mira express frown once` | correct |
| Face | scowl | She scowls at William. | `Mira express angry t=William once; Mira look t=William hold +` | correct |
| Face | pout | She pouts. | `Mira express pout hold` | correct |
| Face | sneer | She sneers at William. | `Mira express disgust t=William once; Mira look t=William hold +` | correct |
| Face | grimace | She grimaces. | `Mira express pain once; Mira flinch once` | correct |
| Face | wince | She winces. | `Mira express pain once; Mira flinch once` | correct |
| Face | beam | She beams at William. | `Mira express smile t=William once; Mira look t=William hold +` | correct |
| Face | blush | She blushes. | `Mira express blush hold` | correct |
| Face | flush | Her cheeks flush. | `Mira express blush hold` | correct |
| Face | laugh | She laughs. | `Mira laugh once` | correct |
| Face | giggle | She giggles. | `Mira laugh i=0.75 once` | correct |
| Face | chuckle | She chuckles. | `Mira laugh i=0.55 once` | correct |
| Face | snicker | She snickers. | `Mira laugh i=0.55 once` | correct |
| Face | cry | She cries. | `Mira express sad hold` | correct |
| Face | sob | She sobs. | `Mira express sad hold` | partial |
| Face | weep | She weeps. | `Mira express sad hold` | correct |
| Face | tear up | Her eyes fill with tears. | `Mira express sad hold` | correct |
| Face | gasp | She gasps. | `Mira express surprised once` | correct |
| Face | sigh | She sighs. | `Mira sigh once` | correct |
| Face | yawn | She yawns. | `Mira stretch i=0.7 once; Mira express closed once` | correct |
| Face | bite lip | She bites her lip. | `Mira express pout hold` | partial |
| Face | purse lips | She purses her lips. | `Mira express frown i=0.7 hold` | correct |
| Face | raise eyebrow | She raises an eyebrow. | `Mira express brow once` | correct |
| Face | furrow brow | She furrows her brow. | `Mira express frown hold` | correct |
| Face | clench jaw | She clenches her jaw. | `Mira express angry i=0.8 hold` | correct |
| Face | lick lips | She licks her lips. | `Mira express smirk once` | partial |
| Face | jaw drop | Her jaw drops. | `Mira express surprised once` | correct |
| Gestures | nod | She nods. | `Mira nod t=You once; Mira look t=You hold +` | correct |
| Gestures | shake head | She shakes her head. | `Mira shake_head once` | correct |
| Gestures | shrug | She shrugs. | `Mira shrug t=You once; Mira look t=You hold +` | correct |
| Gestures | wave | She waves at William. | `Mira wave t=William once; Mira look t=William hold +` | correct |
| Gestures | point | She points at the door. | `Mira point t=door once` | correct |
| Gestures | beckon | She beckons William over. | `Mira beckon t=William once; Mira look t=William hold +` | correct |
| Gestures | bow | She bows to William. | `Mira bow t=William once; Mira look t=William hold +` | correct |
| Gestures | curtsy | She curtsies. | `Mira curtsy t=You once; Mira look t=You hold +` | correct |
| Gestures | salute | She salutes. | `Mira salute t=You once; Mira look t=You hold +` | correct |
| Gestures | clap | She claps. | `Mira clap once` | correct |
| Gestures | applaud | She applauds. | `Mira clap once` | correct |
| Gestures | cheer | She cheers. | `Mira cheer once` | correct |
| Gestures | facepalm | She facepalms. | `Mira facepalm once` | correct |
| Gestures | gesture | She gestures toward the table. | `Mira point t=table once; Mira look t=table hold +` | correct |
| Gestures | motion | She motions for William to sit. | `Mira beckon t=William once; Mira look t=William hold +` | partial |
| Gestures | tilt head | She tilts her head. | `Mira tilt_head once` | correct |
| Gestures | cross arms | She crosses her arms. | `Mira arms crossed hold` | correct |
| Gestures | throw up hands | She throws up her hands. | `Mira arms raised i=0.8 once; Mira express eyeroll once; Mira sigh once` | correct |
| Gestures | snap fingers | She snaps her fingers. | `(nothing)` | none |
| Gestures | drum fingers | She drums her fingers on the table. | `Mira pat eff=finger t=table i=0.4 loop` | correct |
| Gestures | tap foot | She taps her foot. | `Mira tap_foot loop` | correct |
| Gestures | scratch head | She scratches her head. | `Mira scratch_head once` | correct |
| Gestures | rub chin | She rubs her chin. | `Mira think once` | correct |
| Gestures | stretch | She stretches. | `Mira stretch once` | correct |
| Gestures | flex | She flexes her arm. | `Mira flex once` | correct |
| Gestures | cover mouth | She covers her mouth. | `Mira place t=Mira.mouth once` | correct |
| Gestures | thumbs up | She gives William a thumbs up. | `Mira thumbs_up t=William once; Mira look t=William hold +` | correct |
| Gestures | fidget | She fidgets. | `Mira sway i=0.5 loop` | correct |
| Gestures | wring hands | She wrings her hands. | `Mira arms clasped loop` | correct |
| Gestures | clench fist | She clenches her fists. | `Mira arms fists hold` | correct |
| Gestures | hands on hips | She puts her hands on her hips. | `Mira arms hips hold` | correct |
| Gestures | blow kiss | She blows William a kiss. | `Mira blow_kiss t=William once; Mira look t=William hold +` | correct |
| Gestures | shush | She raises a finger to her lips. | `Mira place eff=finger t=Mira.mouth once` | correct |
| Gestures | offer hand | She holds out her hand to William. | `Mira offer_hand eff=hand t=William once; Mira look t=William hold +` | correct |
| Gestures | raise hand | She raises her hand. | `Mira raise_hand eff=hand once` | correct |
| Posture | sit | She sits down. | `Mira sit hold` | correct |
| Posture | stand | She stands up. | `Mira stand hold` | correct |
| Posture | kneel | She kneels. | `Mira kneel hold` | correct |
| Posture | crouch | She crouches. | `Mira crouch hold` | correct |
| Posture | squat | She squats. | `Mira crouch hold` | correct |
| Posture | lie | She lies down on the floor. | `Mira lie t=floor hold` | correct |
| Posture | lean | She leans against the wall. | `Mira lean t=wall rel=against hold` | correct |
| Posture | slump | She slumps in her seat. | `Mira sit t=bench hold` | correct |
| Posture | slouch | She slouches. | `Mira slump hold` | correct |
| Posture | sprawl | She sprawls on the bench. | `Mira lie t=bench hold` | correct |
| Posture | recline | She reclines on the bench. | `Mira lie t=bench hold` | correct |
| Posture | perch | She perches on the edge of the table. | `Mira sit t=table hold` | correct |
| Posture | lounge | She lounges on the bench. | `Mira sit t=bench hold` | correct |
| Posture | hunch | She hunches over the table. | `Mira slump hold` | partial |
| Posture | stoop | She stoops. | `Mira crouch hold` | correct |
| Posture | bend | She bends down. | `Mira lean t=dir:forward once` | correct |
| Posture | straighten | She straightens up. | `Mira stand hold` | correct |
| Posture | rise | She rises from the bench. | `Mira stand t=bench hold` | correct |
| Posture | get up | She gets up. | `Mira stand hold` | correct |
| Posture | sit up | She sits up. | `Mira sit hold` | correct |
| Posture | curl up | She curls up on the floor. | `Mira sit t=floor hold` | partial |
| Posture | cower | She cowers. | `Mira cower hold` | correct |
| Posture | cringe | She cringes. | `Mira flinch once` | correct |
| Posture | flinch | She flinches. | `Mira flinch once` | correct |
| Posture | recoil | She recoils. | `Mira flinch once` | correct |
| Posture | tense | She tenses. | `Mira tense once` | correct |
| Posture | relax | She relaxes. | `Mira express neutral once` | partial |
| Posture | stiffen | She stiffens. | `Mira tense once` | correct |
| Posture | freeze | She freezes. | `Mira flinch i=0.35 once` | correct |
| Posture | tremble | She trembles. | `Mira tremble loop` | correct |
| Posture | shiver | She shivers. | `Mira shudder once` | correct |
| Posture | sway | She sways. | `Mira sway once` | correct |
| Posture | rock | She rocks back and forth. | `Mira hip_roll loop` | partial |
| Posture | bounce | She bounces on her heels. | `Mira sway axis=up_down i=0.6 loop` | correct |
| Posture | kneel one | She drops to one knee. | `Mira kneel eff=knee.r hold` | correct |
| Walking and moving | walk | She walks to the door. | `Mira move t=door rel=to hold` | correct |
| Walking and moving | step | She steps toward William. | `Mira move t=William rel=to hold; Mira look t=William hold +` | correct |
| Walking and moving | run | She runs to the door. | `Mira move t=door rel=to spd=2.2 hold` | correct |
| Walking and moving | stride | She strides across the room. | `Mira move t=dir:forward spd=1.25 once` | correct |
| Walking and moving | stroll | She strolls over to William. | `Mira move t=William rel=to spd=0.75 hold; Mira look t=William hold +` | correct |
| Walking and moving | saunter | She saunters toward William. | `Mira move t=William rel=to spd=0.7 hold; Mira look t=William hold +` | correct |
| Walking and moving | march | She marches to the door. | `Mira move t=door rel=to spd=1.15 hold` | correct |
| Walking and moving | pace | She paces. | `Mira pace loop` | correct |
| Walking and moving | wander | She wanders around the room. | `Mira pace spd=0.7 loop` | correct |
| Walking and moving | creep | She creeps toward the door. | `Mira move t=door rel=to spd=0.45 hold` | correct |
| Walking and moving | sneak | She sneaks up behind William. | `(nothing)` | none |
| Walking and moving | tiptoe | She tiptoes to the door. | `Mira move t=door rel=to spd=0.5 hold` | correct |
| Walking and moving | limp | She limps to the bench. | `Mira move t=bench rel=to spd=0.55 hold; Mira look t=bench hold +` | partial |
| Walking and moving | stagger | She staggers backward. | `Mira retreat spd=0.7 once` | correct |
| Walking and moving | stumble | She stumbles. | `(nothing)` | none |
| Walking and moving | hurry | She hurries to William. | `Mira move t=William rel=to spd=1.6 hold; Mira look t=William hold +` | correct |
| Walking and moving | rush | She rushes to William. | `Mira move t=William rel=to spd=2 hold; Mira look t=William hold +` | correct |
| Walking and moving | dash | She dashes to the door. | `Mira move t=door rel=to spd=2.6 hold` | correct |
| Walking and moving | sprint | She sprints to the door. | `Mira move t=door rel=to spd=2.8 hold` | correct |
| Walking and moving | jog | She jogs over to William. | `Mira move t=William rel=to spd=1.7 hold; Mira look t=William hold +` | correct |
| Walking and moving | approach | She approaches William. | `Mira move t=William rel=to hold; Mira look t=William hold +` | correct |
| Walking and moving | retreat | She retreats. | `Mira retreat once` | correct |
| Walking and moving | back away | She backs away from William. | `Mira move t=William rel=away hold` | correct |
| Walking and moving | circle | She circles William. | `Mira circle t=William once; Mira look t=William hold +` | correct |
| Walking and moving | follow | She follows William. | `Mira look t=William hold` | partial |
| Walking and moving | lead | She leads William to the door. | `Mira pull t=William once; Mira look t=William hold +` | partial |
| Walking and moving | enter | She enters the room. | `(nothing)` | none |
| Walking and moving | leave | She leaves the room. | `Mira retreat i=2 once` | correct |
| Walking and moving | exit | She exits through the door. | `(nothing)` | none |
| Walking and moving | cross | She crosses to the table. | `Mira move t=table rel=to hold; Mira look t=table hold +` | correct |
| Walking and moving | climb | She climbs onto the table. | `Mira sit t=table hold` | correct |
| Walking and moving | jump | She jumps. | `Mira flinch once` | partial |
| Walking and moving | hop | She hops onto the crate. | `Mira move t=crate rel=to hold; Mira look t=crate hold +` | partial |
| Walking and moving | spin | She spins around. | `Mira turn t=dir:around once` | correct |
| Walking and moving | turn | She turns away from William. | `Mira turn t=dir:around once` | partial |
| Walking and moving | dance | She dances. | `Mira sway i=1.4 loop` | correct |
| Walking and moving | crawl | She crawls toward William. | `Mira crawl t=William hold` | correct |
| Walking and moving | slide | She slides off the bench. | `Mira stand t=bench hold` | correct |
| Walking and moving | edge | She edges closer to William. | `Mira move t=William rel=to spd=0.6 hold; Mira look t=William hold +` | correct |
| Walking and moving | sidle | She sidles up to William. | `Mira move t=William rel=to spd=0.7 hold; Mira look t=William hold +` | correct |
| Walking and moving | step behind | She steps behind William. | `Mira move t=William rel=behind hold` | correct |
| Walking and moving | stand between | She stands between William and you. | `Mira move t=William rel=between hold` | correct |
| Walking and moving | move next to | She moves next to William. | `Mira move t=William rel=next_to hold` | correct |
| Handling props | pick up | She picks up the mug. | `Mira hold t=mug hold` | correct |
| Handling props | put down | She puts the mug down. | `Mira release obj=mug once` | correct |
| Handling props | set on | She sets the mug on the table. | `Mira release t=table obj=mug once` | correct |
| Handling props | drink | She drinks from the mug. | `Mira drink t=mug once` | correct |
| Handling props | sip | She sips her ale. | `Mira drink t=mug once` | correct |
| Handling props | eat | She eats. | `(nothing)` | none |
| Handling props | give | She gives the mug to William. | `Mira give t=William obj=mug once; Mira look t=William hold +` | correct |
| Handling props | hand | She hands William the bottle. | `Mira give t=William obj=bottle once; Mira look t=William hold +` | correct |
| Handling props | offer | She offers William the mug. | `Mira give t=William obj=mug once; Mira look t=William hold +` | correct |
| Handling props | take | She takes the bottle from William. | `Mira hold t=bottle hold` | correct |
| Handling props | toss | She tosses the bottle to William. | `Mira give t=William obj=bottle once; Mira look t=William hold +` | correct |
| Handling props | throw | She throws the mug at the wall. | `Mira throw t=wall obj=mug once` | correct |
| Handling props | catch | She catches the bottle. | `Mira hold t=bottle hold; Mira look t=bottle hold +` | correct |
| Handling props | open | She opens the chest. | `Mira open t=chest once; Mira look t=chest hold +` | correct |
| Handling props | close | She closes the chest. | `Mira close t=chest once; Mira look t=chest hold +` | correct |
| Handling props | raise | She raises her mug. | `(nothing)` | none |
| Handling props | toast | She raises her mug in a toast. | `Mira drink once` | correct |
| Handling props | carry | She carries the box to the table. | `Mira hold t=box hold; Mira move t=table rel=to spd=0.85 hold; Mira look t=table hold +; Mira release t=table obj=box once` | correct |
| Handling props | drop | She drops the mug. | `Mira release t=mug once` | correct |
| Handling props | pour | She pours wine into the mug. | `Mira pour t=mug obj=bottle once; Mira look t=mug hold +` | correct |
| Handling props | shake | She shakes the bottle. | `Mira shake t=bottle once` | correct |
| Handling props | examine | She examines the skull. | `Mira look t=skull hold` | correct |
| Handling props | knock | She knocks on the door. | `Mira knock t=door once` | correct |
| Handling props | lean on table | She leans on the table. | `Mira lean t=table hold` | correct |
| Handling props | sit on crate | She sits on the crate. | `Mira sit t=crate hold` | correct |
| Handling props | push crate | She pushes the crate aside. | `Mira push t=crate axis=side once; Mira look t=crate hold +` | correct |
| Handling props | kick crate | She kicks the barrel. | `Mira kick t=barrel once; Mira look t=barrel hold +` | correct |
| Handling props | draw sword | She draws her sword. | `Mira arms hilt i=1.3 hold` | correct |
| Handling props | sheathe | She sheathes her sword. | `Mira arms hilt stop` | correct |
| Handling props | hand on hilt | She rests a hand on her hilt. | `Mira arms hilt side=r hold` | correct |
| Handling props | slam | She slams the mug on the table. | `Mira release t=table obj=mug i=1.6 once` | correct |
| Handling props | wipe table | She wipes the table. | `(nothing)` | none |

</details>

## Vocabulary

How many words of the [Oxford 5000](https://www.oxfordlearnersdictionaries.com/about/wordlists/oxford3000-5000) (by CEFR level, A1 easiest) the parser acts on. A body-language verb counts when `She VERBs ...` gives a command; an emotion adjective when `She looks ADJ` does; a body part when it can be touched or looked at; an -ly adverb when it changes the command. Most everyday verbs (buy, explain, believe) have no body language, so "all verbs" stays low on purpose.

_A snapshot from 2026-11-22, before the regrade above: refreshing it needs the Oxford 5000 list and WordNet, which aren't in this repository. Some gaps have been filled since._

<picture><source media="(prefers-color-scheme: dark)" srcset="img/vocabulary-dark.svg"><img src="img/vocabulary.svg" alt="Oxford 5000 words the parser acts on, by CEFR level"></picture>

| Kind of word | A1 | A2 | B1 | B2 | C1 | All | |
|---|---:|---:|---:|---:|---:|---:|---|
| Body-language verbs | 31/54 | 30/61 | 27/57 | 31/90 | 42/95 | 161/357 | `█████████░░░░░░░░░░░` 45% |
| All verbs | 47/163 | 45/183 | 41/206 | 52/370 | 54/325 | 239/1247 | `████░░░░░░░░░░░░░░░░` 19% |
| Emotion adjectives | 12/26 | 9/22 | 18/33 | 13/44 | 6/21 | 58/146 | `████████░░░░░░░░░░░░` 40% |
| Visible body parts | 14/14 | 6/8 | 6/7 | 8/10 | 3/5 | 37/44 | `█████████████████░░░` 84% |
| -ly adverbs | 1/6 | 4/29 | 1/38 | 10/71 | 0/28 | 16/172 | `██░░░░░░░░░░░░░░░░░░` 9% |

## To regrade

Nothing: every line reads the way it did when it was graded.

## How to add to this

- Add a line to either file with your verdict and the commands it was read as (run `build/emote_test --text "*...*" --speaker Mira`). Keep sentences you write *before* changing the parser: lines written to pass don't measure anything.
- After a parser change, `python tools/coverage.py --changed` lists the lines that read differently. Regrade them (verdict, note, commands) and rebuild this page with `--write`.

_Built 2026-12-09 by tools/coverage.py._
