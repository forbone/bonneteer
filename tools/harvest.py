#!/usr/bin/env python3
"""harvest.py - collects roleplay replies from a model, for testing the parser on text it has
never seen.

  python tools/harvest.py --model deepseek/deepseek-v4-flash --count 60
      -> tests/heldout/deepseek_deepseek-v4-flash.txt

Each reply is asked for with the parser's own "write" prompt (emote_cli prompt write): a small
cast in a furnished room, a stock situation, and a speaker that rotates between two characters
and a narrator. The file is in the corpus format, so

  ./build/emote_test --coverage --corpus tests/heldout/<model>.txt

shows how much of it the parser understood. tools/eval_models.py does that for several models
and prints a table.

Keep held-out files out of development: don't read them while changing the grammar, or they stop
being held out. Collect a fresh set for each release instead.
"""
import argparse
import json
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import llm

CAST = "You player they aliases=adventurer|the_adventurer; William he aliases=the_guard; Mira she aliases=the_elf|warden"
SPEAKERS = ["Mira", "William", "narrator"]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--model", required=True)
    ap.add_argument("--count", type=int, default=60)
    ap.add_argument("--out", help="default tests/heldout/<model>.txt")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--temperature", type=float, default=0.95)
    args = ap.parse_args()

    cli = llm.find_tool("emote_cli")
    out = Path(args.out) if args.out else llm.ROOT / "tests" / "heldout" / f"{llm.slug(args.model)}.txt"
    out.parent.mkdir(parents=True, exist_ok=True)
    stamp = int(time.time())
    n_sit = int(llm.run([cli, "situations"]).strip())

    def one(i):
        speaker = SPEAKERS[i % len(SPEAKERS)]
        prompt = llm.run([cli, "prompt", "write", "--cast", CAST, "--speaker", speaker, "--situation", str((stamp + i * 7) % n_sit)])
        p = json.loads(prompt)
        text, secs, cost = llm.chat(args.model, p["system"], p["user"], temperature=args.temperature, max_tokens=400)
        return i, speaker, text, cost

    total_cost, got = 0.0, 0
    with ThreadPoolExecutor(args.jobs) as pool, out.open("a", encoding="utf-8", newline="\n") as f:
        for i, speaker, text, cost in pool.map(one, range(args.count)):
            if not text:
                continue
            llm.write_case(f, f"heldout-{stamp}-{i}", CAST, speaker, args.model, text)
            f.flush()
            got += 1
            total_cost += cost or 0.0
            print(f"[{got}/{args.count}] {speaker}: {text[:100]}")
    print(f"wrote {got} replies to {out}" + (f" (${total_cost:.4f})" if total_cost else ""))


if __name__ == "__main__":
    main()
