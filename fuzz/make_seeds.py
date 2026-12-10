#!/usr/bin/env python3
"""make_seeds.py - fills fuzz/corpus/ with every text in the test files, one per file, as
libFuzzer's starting corpus. Run from anywhere."""
from pathlib import Path

root = Path(__file__).resolve().parent.parent
out = root / "fuzz" / "corpus"
out.mkdir(parents=True, exist_ok=True)
n = 0
for name in ("emote_cases.txt", "emote_corpus.txt", "emote_key_cases.txt", "emote_key_cases_nsfw.txt", "emote_mod_cases.txt"):
    if not (root / "tests" / name).exists():   # the _nsfw one is kept out of the repository
        continue
    text, inside = [], False
    for line in (root / "tests" / name).read_text(encoding="utf-8").splitlines():
        if line == "@text":
            inside, text = True, []
        elif line.startswith("@") and inside:
            inside = False
            (out / f"seed{n:04d}").write_text("\n".join(text), encoding="utf-8")
            n += 1
        elif inside:
            text.append(line)
print(f"{n} seeds in {out}")
