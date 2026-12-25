# Using bonneteer

Building it, trying it from the command line and the viewer, calling it from C, adding it to your build, and putting the stage on a web page. [COMMANDS.md](COMMANDS.md) is the reference for what the parser gives you, and [INTEGRATING.md](INTEGRATING.md) covers playing it in your own engine.

## Quick start

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/emote_cli parse --speaker Mira '"Hello William!" *She waves at him and sits on the crate.*'
```

```
[1] Mira wave t=William once
[1] Mira look t=William hold +
[1] Mira sit t=crate hold
```

Add `--json` for JSON, `--clauses` to see how each clause was read, `--chunks` for each clause's chunks and the phrases matched in it. Run tools from the repository root, or pass `--root DIR` (where `data/` and `mods/` are).

The first configure downloads raylib 5.5 for the stage. For just the parser (no download, no graphics), configure with `-DBONNETEER_STAGE=OFF`.

### The 3D viewer

```sh
./build/bonneteer_viewer
```

A room with a table, a bench, crates, a barrel, a chest and a few small things, and three people: William, Mira and you. Type a line and press Enter; `Tab` picks who's speaking (or the narrator), `Up`/`Down` steps through examples, drag turns the camera, a middle-button drag pans it and scroll zooms, `Esc` puts everyone back. Everyone babbles their lines in a voice of their own, and the narrator tells its descriptions in a low one (`--mute` for silence). `--play TEXT --as NAME` plays a line at start (repeat it for several, played one after another), `--record SECONDS --fps N` saves every frame as `frame_0001.png`... into the current folder and quits (the README's GIF is made this way), `--screenshot FILE --after SECONDS` saves a picture (into the current folder) and quits (neither shows a window), and `--camera YAW,PITCH,DIST[,X,Y,Z]` (degrees, metres) sets where the camera looks from and at (`--follow NAME` keeps it on one person as they move). `--setup "Ada she player; Brann he"` picks the people, `--looks "seed=7;race=elf|seed=12"` gives them generated looks (one per person, in order), and `--preview LOOK` shows one look alone. `--scene bedroom` or `--scene outside` (a meadow with a tree, a log and rocks, by a lake) moves it all somewhere else; `room` is the stone room, and `--room "two stools, a crate and a table"` furnishes it with a game log's room instead, set out as `stage_test` sets it, with everyone starting where `stage_test` starts them. `--chat CHAT.jsonl` plays a SillyTavern chat through, one message after another, the way the plug-in plays them, with `--setup` naming the persona as the player (`--setup "Dorian player he; Wren she"`). It plays a game's log the same way (`NARRATOR:` and `YOU:` over each message, as the low-poly dungeon game records an encounter), and a `stage_test` case (`tools/st_chat.py view` sets up the room, the people and their looks from its header). `--from N` starts at the Nth message (the ones before are played at once, unseen), and `--fixes` also plays what was put right by hand after a message (the plug-in's Fix bar). In the window, `Right` plays the next message now, `Left` the one before again, `Space` pauses (everything stops where it is), `F` plays it faster (1x, 2x, 4x, 8x and round again; no voices past 2x). Faster is the same play run on more quickly, step by step as at 1x, with nothing skipped or cut short and `Esc` starts over; the buttons at the bottom right do the same (back one, pause / play, faster, next).

## From C

The C API is prefixed `emote_` (the parser was called emote before the project got its name).

```c
#include "emote/emote.h"
#include "emote/emote_mods.h"

emote_mods_reload(NULL, true, NULL);           /* once: data/emote/base.emote + mods/ */

EmoteCast cast;                                /* when the scene changes */
emote_cast_init(&cast);
emote_cast_add_actor(&cast, "You", "adventurer", EMOTE_THEY, true);    /* the player */
emote_cast_add_actor(&cast, "Mira", "the elf", EMOTE_SHE, false);
emote_cast_add_actor(&cast, "William", "the guard", EMOTE_HE, false);
emote_cast_add_prop(&cast, "mug", "cup,tankard", EMOTE_PROP_HOLD);

EmoteContext ctx;                              /* one per conversation */
emote_context_init(&ctx);

static EmoteScript script;                     /* every message, in order */
cast.speaker = 1;                              /* Mira wrote it; -1 for a narrator */
emote_parse_in("*She grins and offers him the mug.*", &cast, &ctx, &script);
for (int i = 0; i < script.count; i++)
    play(&script.cmds[i]);                     /* your animation code, or the stage */
```

[examples/minimal.c](../examples/minimal.c) is this as a complete program, and [viewer/viewer.c](../viewer/viewer.c) is the same with the stage playing the script.

### Add to your build

```cmake
add_subdirectory(bonneteer)                              # tools are off when it isn't the top project
target_link_libraries(your_game PRIVATE bonneteer)       # the parser
target_link_libraries(your_game PRIVATE bonneteer_stage) # ... and the stage (uses your raylib target, if any)
target_link_libraries(your_game PRIVATE bonneteer_chargen) # ... and generated characters
```

`bonneteer` is the `.c` files in `src/emote/` minus the stage. It has no dependencies beyond the C standard library (and `<dirent.h>` or Win32 to list mod folders; skip `emote_mods.c` and call `emote_vocab_load_text()` if your files live in an asset bundle). Without CMake, copy those files and `data/emote/base.emote`.

`bonneteer_stage` adds the stage (`src/emote/emote_stage*.c`), the characters (`src/character/`), props (`src/world/`), the toon renderer (`src/render/`) and `src/core/`. It needs raylib 5.5. `bonneteer_chargen` is the character generator (`src/character/chargen.c`) on top of it (`-DBONNETEER_CHARGEN=OFF` leaves it out).

### Working on bonneteer from a game

A game that builds bonneteer with `add_subdirectory` from a checkout gets that checkout's code, and its data too: programs look for `data/` next to themselves first, then in the bonneteer checkout they were built from. So switching the checkout to a branch or a pull request and rebuilding the game is all it takes to try a change in the game, and vocabulary changes reload without even a rebuild. Point the game at the checkout with a CMake variable:

```cmake
set(BONNETEER_DIR "${CMAKE_SOURCE_DIR}/../bonneteer" CACHE PATH "The bonneteer checkout")
add_subdirectory(${BONNETEER_DIR} ${CMAKE_BINARY_DIR}/bonneteer)
target_link_libraries(game PRIVATE bonneteer_stage)
```

## Web demo

`web/` is a one-screen page: the 3D stage with a message box under it, and the conversation beside it, showing how each clause was read and which commands it made. Pick an example or type a message as Mira, William, You or the narrator, and watch it acted out.

Nothing to install for whoever opens it: it's the live 3D stage (drag to turn the camera, scroll to zoom) and the parser, both compiled to WebAssembly.

- **As a static site:** with [Emscripten](https://emscripten.org/) installed, `sh web/build.sh --dist` writes `web/dist/`, a page that runs entirely in the browser (the stage needs WebGL 2). The GitHub Actions workflow in `.github/workflows/pages.yml` builds and publishes it to GitHub Pages.
- **Locally:** `cmake --build build --target emote_webhost`, then `node web/dev_server.mjs` and open <http://localhost:8642>. With the WebAssembly build in `web/` (`sh web/build.sh`), that's the whole page, live stage included. Without it, the parser runs natively through the server and the stage shows a picture (`build/bonneteer_viewer` is the stage as a desktop window). Serve the page through this server rather than a generic one: it gives `.mjs` and `.wasm` the types browsers insist on.

### On your own page

`web/bonneteer.mjs` is the stage for any web page (the demo and the [SillyTavern extension](https://github.com/forbone/bonneteer-sillytavern) both use it). Put it next to `viewer.mjs` and `viewer.wasm` from `sh web/build.sh`:

```js
import { createStage } from "./bonneteer.mjs";

const stage = await createStage(document.querySelector("canvas"));
stage.setup([
  { name: "Ada", pronoun: "she", player: true },   // "you" in narration
  { name: "Brann", pronoun: "he", aliases: ["the smith"] },
  { name: "Corin", pronoun: "they", look: "seed=7;race=catfolk;outfit=rogue" },
  { name: "Dagny", pronoun: "she", body: "mira" },   // one of the saved bodies: you, william, mira
]);
stage.play('*Brann waves at you.* "Morning!"', "Brann");
stage.play("Corin sits on the bench and folds her arms.", "narrator");
```

Messages play one after another, and the stage remembers the conversation ("she", what's being carried) until the next `setup()` or `reset()`. When a message is waiting, the one playing cuts its speech short so the stage keeps up with a chat (`{ catchUp: false }` plays each out in full).

Each line is babbled in the speaker's own voice, game style, through Web Audio (browsers allow it once the page has been clicked or typed in); `stage.volume = 0` silences it, `{ voices: false }` turns it off. A narrator's descriptions are told in a dark bubble as they're acted out; `stage.play(text, name, { tell: true })` tells a character's own descriptions the same way. `{ labels: false }` hides the names over the heads.

`stage.restore(messages)` catches the room up with a conversation at once, unseen and unsaid: after a reload, or to go back to before a message and play a different one in its place (a regenerated reply). It plays each message to its end without drawing it, about 2 ms a message.

When a message plays wrong, `stage.direct("Brann sits on the bench next to you")` puts it right by hand: the direction is read as narration ("you" is the player) and acted out at once over whatever was playing, untold, and it returns `{ commands, unknown }` (no commands: nothing changed). `stage.resetPoses()` has everyone stand up where they are. To keep them across a `restore()`, put them in its list where they happened: `{ direct: "..." }`, `{ resetPoses: true }` or `{ reset: true }`.

`status()`, `pause()`, `clear()` and the parser on its own (`createParser()`, commands as JSON) are documented at the top of the file.

A look is a generated character as text. Leave it out and a person gets one made from their name (the same name, the same person). `stage.chargen` is what an editor needs: `schema()` lists every field with its range, options and colour swatches, `read(look)` fills a look out in full, `restyle(look, race, outfit)` swaps race or outfit and keeps what was changed by hand, and `summary(look)` sums it up in a line, and `describe(look, name, pronoun)` writes it out in plain English. `stage.preview(look)` shows one look alone in the room while it's being edited, and `stage.preview(null)` puts the scene back.
