# Mods

Each folder here is a mod: any number of `.emote` files with new phrases, pieces (keyframed animations) and behaviours (combinations of actions). The format is documented at the top of `data/emote/base.emote`, which is the base vocabulary, so it doubles as a big set of examples.

`emote_mods_reload()` reads `data/emote/base.emote` first, then every mod in folder-name order. A mod's phrases go in front of the ones read before it, so they win ties; a mod's piece or behaviour replaces one of the same name.

- `example/` is a small working mod. Copy it to start your own.
- A folder whose name starts with `_` is skipped (rename `example` to `_example` to switch it off).
- Problems (an unknown bone, a phrase that plays a piece that doesn't exist) end up in `emote_vocab_messages()`. `emote_test --mods --text "..."` prints them too.
