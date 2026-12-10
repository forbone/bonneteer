#!/usr/bin/env python3
"""lint_pairs.py - verb and preposition pairs that real prose uses and no test reaches.

A phrase in the vocabulary is a cross product: "lick|trace|drag|run ... along @P => kiss" also
reads "runs his thumb along her jaw" as a kiss, though only "licks along" was ever meant or
tested. This finds those pairs. It parses the test texts and some real prose (your conversation
logs, harvested replies) with emote_test --trace-matches, which reports the words each phrase
matched, and lists, phrase by phrase, the verb + preposition pairs the real prose used that no
test text did, with how often and an example. Each is either fine (add a case for it to
tests/emote_cases.txt) or wrong (split the phrase, or take the verb out of it).

    python tools/lint_pairs.py --logs DIR [--logs DIR ...] [--sentences FILE ...]
    python tools/lint_pairs.py --logs DIR --phrase 1096     only the phrase on that line
    python tools/lint_pairs.py --logs DIR --all             also the pairs the tests do reach
    python tools/lint_pairs.py --logs DIR --nouns           count the nouns too ("run + #thumb + along")
    python tools/lint_pairs.py --logs DIR --min 2           only pairs seen at least twice

--logs reads recorded conversations (the .txt or .log files in DIR: see emote_test --logs);
--sentences a file of tagged sentences (narrator|player, a tab, the text). The tests are
emote_cases.txt, emote_corpus.txt and emote_key_cases.txt (and emote_key_cases_nsfw.txt, if it's
there: what emote_test --phrases counts), and
the sentences of tests/coverage/everyday.txt and grammar.txt. Don't point it at tests/heldout:
that's for measuring, not for tuning against.

Run from the repository root after building emote_test.
"""
import argparse
import collections
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# words that place or direct a verb: prepositions, and the particles that change what a verb
# means ("slides over", "presses back")
PREPS = set('''
to toward towards into onto on upon at by beside behind before after under over above below
beneath underneath against along across around round through past between among from off of
in inside out outside within with without near nearer next_to close_to in_front_of ahead_of
away_from out_of up_to over_to across_to on_top_of alongside opposite across_from up down back
away aside forward forwards backward backwards closer apart together about
'''.split())


def find_exe():
    for rel in ('build/emote_test.exe', 'build/emote_test', 'build/Release/emote_test.exe'):
        p = os.path.join(ROOT, rel)
        if os.path.exists(p):
            return p
    sys.exit('emote_test not found: build it first')


def run(exe, args):
    out = subprocess.run([exe, '--trace-matches'] + args, cwd=ROOT, capture_output=True, text=True,
                         encoding='utf-8', errors='replace').stdout
    for line in out.splitlines():
        if line.startswith('MATCH\t'):
            _, where, words, text = (line.split('\t', 3) + [''])[:4]
            yield where, words.split('+') if words else [], text.strip()


def key_of(words, nouns):
    """the verb (the first word choice that isn't a preposition) and the prepositions"""
    verb, rest = None, []
    for w in words:
        if w == '-':
            continue
        if w.startswith('#'):
            if nouns:
                rest.append(w)
            continue
        if w in PREPS:
            rest.append(w)
        elif verb is None:
            verb = w
    if verb is None or not rest:
        return None   # nothing to pair
    return ' + '.join([verb] + rest)


def coverage_sentences():
    """tests/coverage/{everyday,grammar}.txt as a --sentences file"""
    lines = []
    for name, col in (('everyday.txt', 2), ('grammar.txt', 2)):
        for ln in open(os.path.join(ROOT, 'tests', 'coverage', name), encoding='utf-8'):
            if ln.startswith('#') or not ln.strip():
                continue
            parts = [p.strip() for p in ln.split(' | ')]
            if len(parts) > col:
                lines.append('narrator\t' + parts[col])
    f = tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False, encoding='utf-8')
    f.write('\n'.join(lines) + '\n')
    f.close()
    return f.name


def phrase_line(where):
    """the vocabulary line a phrase came from, for the report"""
    src, _, n = where.partition(':')
    path = os.path.join(ROOT, 'data', 'emote', 'base.emote') if src == 'base' else \
        os.path.join(ROOT, 'mods', src + '.emote')
    try:
        return open(path, encoding='utf-8').read().split('\n')[int(n) - 1].strip()
    except (OSError, ValueError, IndexError):
        return '(%s)' % where


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--logs', action='append', default=[], help='a folder of recorded conversations')
    ap.add_argument('--sentences', action='append', default=[], help='a file of tagged sentences')
    ap.add_argument('--phrase', type=int, help='only the phrase on this line of base.emote')
    ap.add_argument('--all', action='store_true', help='also list the pairs the tests reach')
    ap.add_argument('--nouns', action='store_true', help="count the phrase's nouns as part of a pair")
    ap.add_argument('--min', type=int, default=1, help='only pairs real prose used this often')
    a = ap.parse_args()
    if not a.logs and not a.sentences:
        ap.error('give some real prose: --logs DIR or --sentences FILE')
    for p in a.logs + a.sentences:
        if 'heldout' in p.replace('\\', '/').split('/'):
            sys.exit("tests/heldout is for measuring the parser, not for tuning it: leave it out")
    exe = find_exe()

    tested = collections.defaultdict(set)   # phrase -> pairs
    cov = coverage_sentences()
    try:
        for args in (['--phrases'], ['--sentences', cov]):
            for where, words, _ in run(exe, args):
                k = key_of(words, a.nouns)
                if k:
                    tested[where].add(k)
    finally:
        os.unlink(cov)

    seen = collections.defaultdict(lambda: collections.defaultdict(dict))   # phrase -> pair -> text -> 1
    jobs = [['--logs', d] for d in a.logs] + [['--sentences', f] for f in a.sentences]
    for args in jobs:
        for where, words, text in run(exe, args):
            k = key_of(words, a.nouns)
            if k:
                seen[where][k][text] = 1

    def line_no(w):
        src, _, n = w.partition(':')
        return (src != 'base', src, int(n) if n.isdigit() else 0)

    total = untested = 0
    report = []
    for where in sorted(seen, key=line_no):
        if a.phrase and where != 'base:%d' % a.phrase:
            continue
        rows = []
        for k, texts in sorted(seen[where].items(), key=lambda kv: (-len(kv[1]), kv[0])):
            if len(texts) < a.min:
                continue
            total += 1
            known = k in tested[where]
            untested += not known
            if known and not a.all:
                continue
            rows.append('    %-34s %3dx  %s  e.g. "%s"' % (k, len(texts), 'tested  ' if known else 'UNTESTED',
                                                         next(iter(texts))[:110]))
        if rows:
            report.append('%s  %s\n%s' % (where, phrase_line(where)[:150], '\n'.join(rows)))
    print('\n\n'.join(report))
    print('\n%d verb + preposition pairs in the prose given, %d of them in no test text (%d phrases)'
          % (total, untested, sum(1 for r in report)))


if __name__ == '__main__':
    main()
