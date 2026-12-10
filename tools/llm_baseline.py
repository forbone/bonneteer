#!/usr/bin/env python3
"""llm_baseline.py - the parser against an LLM doing the same job.

  python tools/llm_baseline.py deepseek/deepseek-v4-flash [another/model ...]

The other way to get body language out of roleplay text is to ask a second model to translate it.
This does exactly that for every case in tests/emote_key_cases.txt: it sends the parser's own
translation prompt (emote_cli prompt translate: the whole command vocabulary, the cast, the
props), with the earlier messages of the conversation for context, at temperature 0. Then it
scores the model's commands with the same hand-checked key clauses the parser is scored on
(emote_test --score-llm), and prints both, with how long each took and what the model cost.

The key cases were written while developing the parser, so they favour it a little: read the
parser's number as an upper bound, and see tools/eval_models.py for unseen text.
"""
import argparse
import json
import re
import statistics
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import llm


def score(test, extra):
    out = llm.run([test] + extra)
    m = re.search(r"(\d+)% of key checks hold \((\d+)/(\d+) in (\d+) cases", out)
    return (int(m.group(2)), int(m.group(3))) if m else (0, 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("models", nargs="+")
    ap.add_argument("--jobs", type=int, default=4)
    args = ap.parse_args()

    cli, test, bench = llm.find_tool("emote_cli"), llm.find_tool("emote_test"), llm.find_tool("emote_bench")
    cases = [c for c in llm.read_cases(llm.ROOT / "tests" / "emote_key_cases.txt") if c["key"]]
    default_cast = "You player they; William he; Mira she"

    def prompt_for(i):
        c = cases[i]
        cast = c["cast"] or default_cast
        p = json.loads(llm.run([cli, "prompt", "translate", "--cast", cast, "--speaker", c["speaker"], c["text"]]))
        # the conversation so far, as the parser has it
        before = [b for b in cases[:i] if c["conv"] and b["conv"] == c["conv"]]
        if before:
            hist = "\n\n".join(f"{b['speaker']}: {b['text']}" for b in before)
            p["user"] = f"Earlier in the conversation (already acted out):\n{hist}\n\nNow act out only this message.\n{p['user']}"
        return p

    prompts = [prompt_for(i) for i in range(len(cases))]
    held, checks = score(test, [])
    b = json.loads(llm.run([bench, "--rounds", "3", "--json"]))
    print(f"{len(cases)} key cases, {checks} checks\n")
    print("| Translator | Key checks that hold | Time per message | Cost per 1,000 messages |")
    print("|---|---:|---:|---:|")
    print(f"| emote parser | **{100 * held // checks}%** ({held}/{checks}) | {b['meanUs'] / 1000:.2f} ms | $0 |")

    out_dir = llm.ROOT / "tests" / "heldout"
    out_dir.mkdir(parents=True, exist_ok=True)
    for model in args.models:
        def one(i):
            p = prompts[i]
            try:
                text, secs, cost = llm.chat(model, p["system"], p["user"], temperature=0.0, max_tokens=600)
            except RuntimeError as e:
                print(f"  {cases[i]['id']}: {e}")
                return i, "", None, None
            text = re.sub(r"```[a-z]*", "", text)
            return i, text, secs, cost

        with ThreadPoolExecutor(args.jobs) as pool:
            results = list(pool.map(one, range(len(cases))))
        path = out_dir / f"llm_baseline_{llm.slug(model)}.raw.txt"
        with path.open("w", encoding="utf-8", newline="\n") as f:
            for i, text, _, _ in results:
                c = cases[i]
                llm.write_case(f, c["id"], c["cast"], c["speaker"], model, c["text"], expect=text or "")
        held, checks = score(test, ["--score-llm", str(path)])
        times = [s for _, _, s, _ in results if s]
        costs = [c for _, _, _, c in results if c is not None]
        answered = sum(1 for _, t, _, _ in results if t)
        t = f"{statistics.median(times) * 1000:.0f} ms (median)" if times else "-"
        cost = f"${1000 * sum(costs) / len(costs):.2f}" if costs else "?"
        note = "" if answered == len(cases) else f" ({len(cases) - answered} unanswered)"
        print(f"| {model}{note} | **{100 * held // checks}%** ({held}/{checks}) | {t} | {cost} |")


if __name__ == "__main__":
    main()
