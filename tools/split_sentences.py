"""split_sentences.py - every sentence of action and description in recorded conversations, with
the talking taken out, one per line in random order.

Reads the game's conversation files (F8 recordings, or tools/simulate_encounters.ps1 output): the
NARRATOR and YOU messages, nothing from the headers, notes or game events. Quoted speech ("..." and
curly quotes) is removed, and so are the bits left that only say someone spoke ("she says.",
"he asks quietly,"). What's left is split at *asterisk* boundaries, line breaks and sentence ends.

    python tools/split_sentences.py build/logs/simulated/2026-11-24_18-57-11
    python tools/split_sentences.py DIR1 DIR2 file.txt --source narrator --out sentences.txt
    python tools/split_sentences.py DIR --tag            # each line starts with narrator / player

Options:
    --source narrator|player|both   whose messages (default both)
    --out FILE                      write here (default: sentences.txt in the first directory given,
                                    or stdout with "-")
    --seed N                        the shuffle's seed (default: random)
    --keep-duplicates               keep sentences that come up more than once (default: once each)
    --tag                           prefix each sentence with who wrote it and a tab
"""
import argparse
import os
import random
import re
import sys

HEADERS = ("NARRATOR:", "YOU:")


def read_messages(path):
    """(who, text) for each NARRATOR / YOU message in a conversation file."""
    with open(path, encoding="utf-8", errors="replace") as f:
        lines = [l.rstrip("\r\n") for l in f]
    out, who, buf = [], None, []

    def flush():
        if who and any(b.strip() for b in buf):
            out.append((who, "\n".join(buf).strip()))

    for l in lines:
        s = l.strip()
        if s in HEADERS:
            flush()
            who, buf = ("narrator" if s == "NARRATOR:" else "player"), []
        elif s.startswith("#") or s.startswith("-- ") or s.startswith("(the narrator suggested"):
            flush()
            who, buf = None, []
        elif who:
            buf.append(l)
    flush()
    return out


# quoted speech: straight or curly double quotes, up to the closing quote or the end of the line
# (models forget to close them now and then)
QUOTE = re.compile(r'"[^"\n]*(?:"|$)|“[^”\n]*(?:”|$)', re.M)

SPEECH_VERBS = (
    "says|said|asks|asked|replies|replied|answers|murmurs|whispers|mutters|calls|shouts|yells|cries|purrs|growls|hisses|"
    "snaps|drawls|adds|continues|repeats|declares|announces|offers|insists|admits|breathes|sighs|laughs|chuckles|giggles|"
    "teases|grumbles|grunts|muses|notes|observes|exclaims|stammers|stutters|whimpers|coos|croons|sings|booms|barks|bellows|"
    "rumbles|intones|corrects|counters|protests|demands|begs|pleads|warns|agrees|concedes|finishes|begins|starts|tries|"
    "say|ask|reply|answer|murmur|whisper|mutter|call|shout|tell|tells|told"
)
# what's left of a sentence that was only speech: "she says.", "Dorran asks, quietly.", "I tell him."
SPEECH_TAG_ONLY = re.compile(
    r"^(?:and |then )?(?:[A-Z][\w'-]*|he|she|they|it|i|you|we)(?: [A-Z][\w'-]*)?"
    r"(?: (?:" + SPEECH_VERBS + r"))"
    r"(?: (?:him|her|them|me|you|us|it|softly|quietly|loudly|again|finally|sweetly|flatly|dryly|coldly|slowly|lightly|"
    r"brightly|at last|to (?:him|her|them|me|you|us|herself|himself|themselves|myself|no one|nobody)|"
    r"(?:with|in) (?:a|an) \w+(?: \w+)?))*[\s.,!?;:…-]*$",
    re.I,
)

SENT_END = re.compile(r"(?<=[.!?…])[\"'”’)]*\s+(?=[\"'(“‘*A-Z])")


def tidy(s):
    s = re.sub(r"\s+", " ", s).strip()
    s = re.sub(r"\s+([,.;:!?…])", r"\1", s)        # "she says ," -> "she says,"
    s = re.sub(r"([,;:])(?:\s*[,;:])+", r"\1", s)       # ", ," -> ","
    s = re.sub(r"^[\s,.;:!?…—–-]+", "", s)  # leading punctuation from a removed quote
    s = re.sub(r"[\s,;:—–-]+$", "", s)        # a dangling comma or dash at the end
    s = s.strip(" *_")
    return s


def sentences(text):
    """The action and description sentences of one message, speech removed."""
    out = []
    # the speech goes first (quotes can have *emphasis* in them), then each run between asterisks
    # or parentheses (both are used to mark actions) is its own piece, as is each line
    text = QUOTE.sub(" ", text)
    for piece in re.split(r"\*+|[()]|\n+", text):
        if not piece.strip():
            continue
        for s in SENT_END.split(piece):
            s = tidy(s)
            if not s or not re.search(r"[A-Za-z]", s):
                continue
            if SPEECH_TAG_ONLY.match(s):
                continue
            if len(s.split()) < 2 and not s.endswith((".", "!", "?")):
                continue   # a stray word left over from around a quote
            out.append(s)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("paths", nargs="+", help="conversation files or directories of them")
    ap.add_argument("--source", choices=("narrator", "player", "both"), default="both")
    ap.add_argument("--out")
    ap.add_argument("--seed", type=int)
    ap.add_argument("--keep-duplicates", action="store_true")
    ap.add_argument("--tag", action="store_true")
    a = ap.parse_args()

    files = []
    for p in a.paths:
        if os.path.isdir(p):
            files += sorted(os.path.join(p, n) for n in os.listdir(p) if n.endswith(".txt") and n != "summary.txt"
                            and n != "sentences.txt")
        elif os.path.isfile(p):
            files.append(p)
        else:
            sys.exit(f"no such file or directory: {p}")

    rows, seen = [], set()
    msgs = 0
    for path in files:
        for who, text in read_messages(path):
            if a.source != "both" and who != a.source:
                continue
            msgs += 1
            for s in sentences(text):
                if not a.keep_duplicates:
                    if s in seen:
                        continue
                    seen.add(s)
                rows.append((who, s))

    random.Random(a.seed).shuffle(rows)
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    out = a.out
    if out is None:
        first_dir = next((p for p in a.paths if os.path.isdir(p)), None)
        out = os.path.join(first_dir, "sentences.txt") if first_dir else "-"
    f = sys.stdout if out == "-" else open(out, "w", encoding="utf-8", newline="\n")
    for who, s in rows:
        f.write(f"{who}\t{s}\n" if a.tag else f"{s}\n")
    if f is not sys.stdout:
        f.close()
    by = {w: sum(1 for r in rows if r[0] == w) for w in ("narrator", "player")}
    print(f"{len(files)} files, {msgs} messages -> {len(rows)} sentences "
          f"({by['narrator']} narrator, {by['player']} player)" + ("" if out == "-" else f", written to {out}"),
          file=sys.stderr)


if __name__ == "__main__":
    main()
