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
| `demo_*.txt` | The web demo's examples (`web/app.js`) in the demo's own room (`viewer/demo_room.h`): they should play the way they read. Change one with the other. |

The format is a conversation log (see `stage_test.c`): a header with the room and the people, `NARRATOR:` and `YOU:` messages (or a person's own, under their name in capitals: `MIRA:`), and `?` lines after a message for what should hold. Write what *should* happen; a failing expectation is a bug to fix, not a line to change.
