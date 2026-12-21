# Stage scenes

Short conversations with what should be true after each message, played on the stage by `stage_test`. They measure what you'd actually see (who is sitting where, who is touching whom, whether anyone is bent in half) rather than whether the grammar matched a phrase.

```sh
./build/stage_test tests/scenes/*.txt --score
```

Each scene is written to catch one way things go wrong in real play: the patterns below come from messages that played wrong in a game built on bonneteer. These scenes were written for this repository, in plain words, with made-up people; the game's own conversations stay private. Most are everyday; a few stage intimate scenes, because that's where bodies are closest and mistakes are most visible.

| Scene | What it catches |
|---|---|
| `seated.txt` | Leaning back, or forward, on a seat is still sitting. Small gestures don't stand a seated person up. |
| `absolute.txt` | Descriptions that aren't actions: "arms loose at his sides", "eyes bright with challenge", "chest heaving". |
| `second_person.txt` | Narration that says "you": whose hand, whose hair. "Giving you room" isn't you stepping back. |
| `stillness.txt` | "He doesn't move", "stays where she is", "returns his gaze to you": nobody should walk. |
| `contact.txt` | Touching that should stay close: an arm around someone who then walks off, a head on a shoulder, clinging. |
| `ongoing.txt` | "Starts rubbing", "keeps stroking": things that go on, not once. |
| `words.txt` | Words with two meanings in a furnished room: chest, entrance, edge, a mug in "sits up". |
| `lying.txt` | Lying back, sitting up, kneeling over someone on a bed or a chest. |
| `crowd.txt` | Four people and furniture: who's where after everyone moves at once. |
| `intimate.txt` | Close staging: straddling, kneeling in front of someone, from behind. |
| `kneeling.txt` | Someone seated with another kneeling at their feet, then astride them: leaning in, straightening and sinking back stay seated; crawling over to take a hand ends up on the knees in front; "a low cry", "drinks it all in", "until she reaches his ear" move nobody. With a named player (`# The player: Dorian (he/him)`), as the SillyTavern plug-in has it. |
| `group.txt` | A group chat: three women and a named player in a bedroom, each woman writing her own messages. In her message "you" is the player; "she" follows the sentence's subject past "the other woman"; "the woman standing near the bookshelf" is the one standing; eyes that "return to" someone and a gaze that "drifts" look, nobody walks; "her other hand" and "the short hairs above your collar" are the right person's; "one step nearer" is one step; "kneels on the rug there" kneels where she went; someone already sitting who reaches for you, or "settles onto the mattress", stays seated; "kneels at her side" goes to her; a boot rested on a chest comes off it when she sits down, and "one boot nudges it aside" is a nudge; "her fingers tighten in your hair" is the speaker's, not the woman last named across the room; "working them loose" after "the laces" is the laces; "sets down her book" puts it down. |
| `bookshelf.txt` | "The book" from someone at a bookshelf is one of its books: touching or closing it doesn't send her across the room to the one on the table. |
| `leaning.txt` | Leaning on a seat: forward toward someone kneeling in front brings the head well over to them, "sits back" takes it back, and "leans closer" for a moment returns to how she sat; all of it still sitting. |
| `company.txt` | Two at a table and the player: a tail that lashes and wraps round a wrist, wings that shiver and fold in, a giggle that leaves her, eyes that go dark move nobody; sprawling on a stool sits on it, the second to sit takes the other stool, and a hand on a table out of reach isn't worth getting up for; a jaw propped in one's own palm; "so you can see ..." is what you'd see, not you doing it; "forcing you to meet her eyes" is you looking; the tip of a tail pulling away is the tail, clapping a shoulder is a hand on it, a step back a pace is backing off. |
| `tabletop.txt` | Small things on the furniture: the room line's mug and bottle stand on the table, a skull on the floor. Taking the bottle from the table takes the bottle, not the table; a sip from a stool at the table leans for the mug, one from a seat across the room doesn't get up for it; turning a mug in one's fingers holds it, and stepping close after goes to someone, not the mug; "and drinks" drinks, "from the neck" is the bottle's; "takes the other stool" sits on it; reaching across the table for the bottle takes the bottle; a boot propped on the table comes down when she walks off; tapping the bottle against the table knocks it there. |
| `closeness.txt` | Close up, standing and kneeling: walking up close to someone faces them ("next to" is side by side); fingers threaded through someone's hair stay there, one's own hair is a stroke; fingers tightening in his hair "enough to keep him near" is that hand, not a hold of all of him; a table set with a mug isn't shoved aside for someone to step in front of you. |
| `bent.txt` | Bent over a table, someone close behind and someone at the head: bending right over it is from a long side (a stool there nudged aside); pressing up close behind is from behind, and the one bent over stays so; "stands at his head" is across the table at the head (the hand in the hair doesn't reach yet: the head isn't far enough over the table); "the wood of the table" is the table; feeling her is no one's hand; with two men, "one hand tangled in his hair" stays the sentence's subject's. |
| `two_hands.txt` | A hand on each of two people: "On one, Brann lies back" (one of the crates just named) sits him on a crate, and shifting there sways the body, not the legs into the crate; the first hand stays on when the other goes to someone else, the player standing where both are in reach; moving both hands works both, faster too; kneeling down where he is keeps them there; "Wren harder and Brann harder too" strokes Brann as well; hands under "their" clothes gripping "them" hold those two, not himself. |
| `steadying_hands.txt` | Hands that steady and hold: after a hand, "cups his jaw" is what the hand does (not cups on a table); a hand "clamping onto" a shoulder holds it; catching herself "with a hand on" a crate puts the hand there; a chest "rising and falling" is breathing hard, not a fall. |
| `header.txt` | A header the way the dungeon game writes it, each person's looks, personality, attitude and weak spot indented under them (with brackets in them): only the people's own lines are people. |
| `demo_*.txt` | The web demo's examples (`web/app.js`) in the demo's own room (`viewer/demo_room.h`): they should play the way they read. Change one with the other. |

The format is a conversation log (see `stage_test.c`): a header with the room and the people, `NARRATOR:` and `YOU:` messages (or a person's own, under their name in capitals: `MIRA:`), and `?` lines after a message for what should hold. Write what *should* happen; a failing expectation is a bug to fix, not a line to change.
