#!/usr/bin/env python3
"""eval_models.py - how much of what each model writes the parser understands.

  python tools/eval_models.py --harvest 60 deepseek/deepseek-v4-flash meta-llama/llama-3.3-70b-instruct ...
  python tools/eval_models.py                       (just the table, from tests/heldout/*.txt)

With --harvest N it first collects N new replies from each model (tools/harvest.py). Then it runs
`emote_test --coverage` on every file in tests/heldout/ and prints a Markdown table: for each
model, how many action clauses there were, and what share were understood, not understood, about
scenery, or correctly left out (negated or not happening).

This measures recall on unseen text. It doesn't check that what was understood was understood
correctly: for that, label a sample by hand with @key lines (see tests/emote_key_cases.txt) and
score it with `emote_test --dir`.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

import llm


def coverage(test, path):
    out = llm.run([test, "--coverage", "--corpus", str(path)])
    m = re.search(r"(\d+) texts, (\d+) action clauses: (\d+) understood .*?, (\d+) unknown, (\d+) about something else, "
                  r"(\d+) negated, (\d+) not happening", out)
    if not m:
        sys.exit(f"unexpected output from emote_test:\n{out}")
    texts, clauses, ok, unknown, other, neg, unreal = map(int, m.groups())
    model = ""
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("@model "):
            model = line[7:].strip()
            break
    return dict(model=model or path.stem, texts=texts, clauses=clauses, ok=ok, unknown=unknown, other=other, left=neg + unreal)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("models", nargs="*")
    ap.add_argument("--harvest", type=int, default=0, help="collect this many new replies per model first")
    ap.add_argument("--dir", default=str(llm.ROOT / "tests" / "heldout"))
    args = ap.parse_args()

    if args.harvest:
        for m in args.models:
            subprocess.run([sys.executable, str(llm.ROOT / "tools" / "harvest.py"), "--model", m, "--count", str(args.harvest)],
                           check=True)

    test = llm.find_tool("emote_test")
    files = sorted(Path(args.dir).glob("*.txt"))
    if args.models:
        want = {llm.slug(m) for m in args.models}
        files = [f for f in files if f.stem in want]
    if not files:
        sys.exit(f"no held-out files in {args.dir}: collect some with --harvest N or tools/harvest.py")

    rows = [coverage(test, f) for f in files]
    pct = lambda n, d: f"{100 * n / d:.0f}%" if d else "-"
    print("| Model | Replies | Action clauses | Understood | Not understood | Scenery | Correctly not acted |")
    print("|---|---:|---:|---:|---:|---:|---:|")
    for r in rows:
        print(f"| {r['model']} | {r['texts']} | {r['clauses']} | **{pct(r['ok'], r['clauses'])}** | {pct(r['unknown'], r['clauses'])} | "
              f"{pct(r['other'], r['clauses'])} | {pct(r['left'], r['clauses'])} |")


if __name__ == "__main__":
    main()
