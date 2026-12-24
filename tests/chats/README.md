# Chats

Whole chats played with the [SillyTavern plug-in](https://github.com/forbone/bonneteer-sillytavern), turned into stage tests. Where `tests/scenes/` holds short conversations written to probe one weakness each, these are real play: long, written by a model, with everything a story throws at the stage. They are the closest measure of how bonneteer does for someone actually using it.

## Your own chats

Your chats stay yours. Import one, and the case goes into `tests/chats/local/`, which git ignores:

```sh
python tools/st_chat.py import "<SillyTavern>/data/default-user/chats/<card>/<chat>.jsonl"
```

It reads the rest of what the plug-in plays the chat with from SillyTavern's own files: who's in the room (the persona, the card or the group, and the plug-in's *other people in the story*), their pronouns and looks, the scene, and the fixes made with the Fix bar and the flags raised. Speech in quotes becomes `"-"`. What's left is the actions and descriptions, which are what the stage acts out. The case is played where the chat was (`# Scene: bedroom`), with everyone built from their looks (`# Look of Wren: ...`), so the bodies that bump into things are the ones you saw.

Then say what should be true after each message, under it, the way `tests/scenes/` does (the forms are at the top of `tests/stage_test.c`):

```
-- #12 Wren
WREN:
Wren sinks onto the bench and pulls her cloak around her.
# put right by hand after it: "Wren sits on the bench"
? Wren sitting (bench)
? Dorian near Wren 1.2
? - Wren lie
```

A fix after a message is a good place to start: it says what the stage should have done. The plug-in's flags are marked too (`# flagged in SillyTavern`).

Import the same chat again once it has gone on, and the new messages are added; the expectations already written are kept.

## The dungeon game's logs

bonneteer's sibling, a low-poly dungeon game, records each encounter as a text log (a header of the room's furniture, the adventurer and the people, then `NARRATOR:` and `YOU:` messages), which `stage_test` plays as it is. Import one the same way:

```sh
python tools/st_chat.py import "<game>/build/logs/conversations/<log>.txt"
```

The case lands in `tests/chats/local/dungeon-<log>.txt`, with the speech blanked and the messages numbered. The messages flagged in the game are saved, with your comment, in the game's `build/logs/flags/` (`--flags DIR` to look elsewhere): those of the same encounter are written under the message they flagged (`# flagged in the game: ...`), with the commands the game played for it. A flag report can be imported by itself too: it holds the conversation up to the flagged message. If a log has lost its header, a flag report from the same room fills it in; failing that, the furniture and the people are guessed from the narration (the case says so: check them).

The game builds everyone with bonneteer's character generator, and newer logs write each description (`# Look of Mira: seed=...`, the adventurer as `You`): the case keeps them, and `stage_test` builds everyone as they were. An older log describes them only in prose ("a tall, lean, muscular man with spiky chestnut hair ... An elf ... Dressed as an Adventurer ..."), with the generator's own words, so the import turns that back into a `# Look of` near enough to build a body of about that size: the race, the frame, height and build, the figure, the hair, horns, tail and wings, the outfit and its colour (the case says they're guessed). The full report of `stage_test` says who was built from a look.

Import a log again (after the import has changed, say) and the expectations already written are kept. The game's flag reports carry the header the log may have lost, so import a flag report by itself when the encounter has no log:

```sh
python tools/st_chat.py import "<game>/build/logs/flags/<flag report>.txt"
```

## Scoring them

```sh
python tools/st_chat.py run             # every case: the shared ones and yours
python tools/st_chat.py run --fails     # ...listing the expectations that fail
python tools/st_chat.py history         # how each case scored, run by run
```

`run` prints, for each case, the expectations that hold, the messages whose expectations all hold, the problems `stage_test` finds without being told (someone inside a crate, two bodies merged, a body through a wall) and the messages where bodies went into each other on the way, each with the change since the last run. Every run is added to `tests/chats/local/history.tsv`, with the bonneteer commit it ran on (`+` when `src/`, `data/`, `mods/` or `viewer/` had changes not yet committed), so you can see what a change did to your chats, and how they do over time.

`ctest` plays them too: `stage_chats` scores the shared cases against a floor, and `stage_chats_local` scores yours, each against the most of its expectations that ever held (`tests/chats/local/minimum.tsv`, which `run` keeps and only raises): it fails if any of them holds fewer. `run` also names every expectation that held last time and doesn't now, which a total can hide. After taking out an expectation that was wrong, `run --lower` sets the minimums to what holds now. Run CMake again after adding a case, so `ctest` sees it.

To watch a chat play instead, message by message as the plug-in plays it:

```sh
python tools/st_chat.py view "<SillyTavern>/data/default-user/chats/<card>/<chat>.jsonl" --from 20
python tools/st_chat.py view tests/chats/local/dungeon-<log>.txt --from 48          # a case
python tools/st_chat.py view "<game>/build/logs/conversations/<log>.txt" --from 48  # a log, speech and all
```

A case or a game's log plays with the people and their looks from its header, in the stone room furnished the way `stage_test` furnishes it (the `# In the room:` line), everyone starting where `stage_test` starts them, so what you watch is what the case scores. The flagged messages are listed before it starts. In the window, `Right` plays the next message now, `Left` the one before again, `Space` pauses, `F` plays faster and `Esc` starts over. `--screenshot FILE --after 5` takes a picture five seconds into the message instead, with no window.

## Sharing a case

A case in `tests/chats/` itself (not in `local/`) is in the repository: everyone's changes are scored on it. To share one of yours:

1. Give everyone invented names: `python tools/st_chat.py import CHAT.jsonl --name "Selene=Wren" --name "Tobias=Dorian" --out tests/chats/<something>.txt`. The names change everywhere, in the cast, the messages, the fixes and the expectations.
2. Read the whole case through. The speech is gone but the actions and descriptions are word for word: take out anything that says who you are or where you are, and anything you'd rather not publish. Explicit chats stay in `local/`.
3. Write the expectations, and check they're right: a shared case is a promise that this is what should happen.
4. Run `python tools/st_chat.py run tests/chats/<something>.txt`, and raise the floor of `stage_chats` in `CMakeLists.txt` if the share of checks that hold went up.
