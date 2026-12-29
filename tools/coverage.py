#!/usr/bin/env python3
"""How much English the parser understands: grammar and everyday LLM prose, graded by hand.

Reads tests/coverage/grammar.txt (one probe per grammar feature) and tests/coverage/everyday.txt
(everyday body language as roleplay prose writes it), parses every line with emote_test --text,
and compares what comes out with the commands that were graded. Writes docs/COVERAGE.md.

A line whose commands changed since it was graded is listed as "to regrade": look at it, then
update its verdict, note and graded commands in the .txt file.

    python tools/coverage.py                      # report to the console
    python tools/coverage.py --write              # also rewrite docs/COVERAGE.md, its charts
                                                  # (docs/img/), tests/coverage/history.txt and growth.txt
    python tools/coverage.py --changed            # just the lines that need regrading
    python tools/coverage.py --exe build/emote_test.exe

Run from the repository root after building emote_test.
"""
import argparse
import glob
import concurrent.futures
import datetime
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import charts  # noqa: E402
from md_unwrap import unwrap  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COV = os.path.join(ROOT, 'tests', 'coverage')
VERDICTS = ('correct', 'partial', 'wrong', 'none')
DOMAINS = {
    'intimate': 'Affectionate touch', 'forceful': 'Grabbing and force', 'gaze': 'Gaze and eyes',
    'face': 'Face', 'gesture': 'Gestures', 'posture': 'Posture', 'locomotion': 'Walking and moving',
    'props': 'Handling props',
}


def find_exe(given):
    if given:
        return given
    for rel in ('build/emote_test.exe', 'build/emote_test', 'build/Release/emote_test.exe'):
        p = os.path.join(ROOT, rel)
        if os.path.exists(p):
            return p
    sys.exit('emote_test not found: build it, or pass --exe')


def read_rows(name, fields):
    rows = []
    path = os.path.join(COV, name)
    for n, line in enumerate(open(path, encoding='utf-8'), 1):
        line = line.rstrip('\n')
        if not line.strip() or line.startswith('#'):
            continue
        parts = [p.strip() for p in line.split(' | ')]
        if len(parts) != len(fields):
            sys.exit(f'{name}:{n}: expected {len(fields)} fields, got {len(parts)}')
        row = dict(zip(fields, parts))
        row['line'] = n
        if row['verdict'] not in VERDICTS:
            sys.exit(f'{name}:{n}: verdict must be one of {VERDICTS}')
        rows.append(row)
    return rows


def graded_date(name):
    for line in open(os.path.join(COV, name), encoding='utf-8'):
        m = re.match(r'#\s*graded (.+)', line)
        if m:
            return m.group(1)
    return '?'


def parse(exe, text):
    out = subprocess.run([exe, '--text', text, '--speaker', 'Mira'], cwd=ROOT, capture_output=True,
                         text=True, encoding='utf-8', errors='replace').stdout
    cmds = [re.sub(r'^\[\d+\] ', '', l.strip()) for l in out.splitlines() if re.match(r'^\[\d+\] ', l)]
    return '; '.join(cmds) or '(nothing)'


def run_all(exe, rows, key):
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        for row, got in zip(rows, pool.map(lambda r: parse(exe, r[key]), rows)):
            row['now'] = got
            row['changed'] = got != row['commands']


def bar(n, total, width=20):
    filled = round(width * n / total) if total else 0
    return '█' * filled + '░' * (width - filled)


def pct(n, total):
    return f'{100 * n / total:.0f}%' if total else '-'


def tally(rows):
    c = {v: 0 for v in VERDICTS}
    for r in rows:
        c[r['verdict']] += 1
    return c


def table(groups, label):
    """groups: [(name, rows)] -> markdown table with correct / partial / wrong / nothing and a bar."""
    out = [f'| {label} | Correct | Partial | Wrong | Nothing | Of | |',
           '|---|---:|---:|---:|---:|---:|---|']
    every = []
    for name, rows in groups:
        c = tally(rows)
        every += rows
        out.append(f'| {name} | {c["correct"]} | {c["partial"]} | {c["wrong"]} | {c["none"]} | {len(rows)} | '
                   f'`{bar(c["correct"], len(rows))}` {pct(c["correct"], len(rows))} |')
    c = tally(every)
    out.append(f'| **All** | **{c["correct"]}** | **{c["partial"]}** | **{c["wrong"]}** | **{c["none"]}** | '
               f'**{len(every)}** | `{bar(c["correct"], len(every))}` **{pct(c["correct"], len(every))}** |')
    return out


def vocabulary():
    """The Oxford 5000 / CEFR snapshot in tests/coverage/vocabulary.txt, as a table."""
    path = os.path.join(COV, 'vocabulary.txt')
    if not os.path.exists(path):
        return []
    when, rows = '?', []
    for line in open(path, encoding='utf-8'):
        m = re.match(r'#\s*snapshot (\S+)', line)
        if m:
            when = m.group(1)
        if line.startswith('#') or not line.strip():
            continue
        parts = [p.strip() for p in line.split('|')]
        rows.append((parts[0], [tuple(int(x) for x in p.split('/')) for p in parts[1:]]))
    out = ['## Vocabulary', '',
           'How many words of the [Oxford 5000](https://www.oxfordlearnersdictionaries.com/about/wordlists/oxford3000-5000)',
           '(by CEFR level, A1 easiest) the parser acts on. A body-language verb counts when `She VERBs ...`',
           'gives a command; an emotion adjective when `She looks ADJ` does; a body part when it can be',
           'touched or looked at; an -ly adverb when it changes the command. Most',
           'everyday verbs (buy, explain, believe) have no body language, so "all verbs" stays low on',
           'purpose.', '',
           f'_A snapshot from {when}, before the regrade above: refreshing it needs the Oxford 5000 list',
           'and WordNet, which aren\'t in this repository. Some gaps have been filled since._', '',
           ] + picture('vocabulary', 'Oxford 5000 words the parser acts on, by CEFR level') + [
           '| Kind of word | A1 | A2 | B1 | B2 | C1 | All | |', '|---|---:|---:|---:|---:|---:|---:|---|']
    for name, cells in rows:
        hit, n = sum(c[0] for c in cells), sum(c[1] for c in cells)
        out.append(f'| {name} | ' + ' | '.join(f'{c[0]}/{c[1]}' for c in cells) +
                   f' | {hit}/{n} | `{bar(hit, n)}` {pct(hit, n)} |')
    return out + ['']


def picture(name, alt, prefix='img/'):
    """A chart in markdown: the -dark version when the reader's theme is dark (GitHub honours this)."""
    return [f'<picture><source media="(prefers-color-scheme: dark)" srcset="{prefix}{name}-dark.svg">'
            f'<img src="{prefix}{name}.svg" alt="{alt}"></picture>', '']


def grammar_groups(grammar):
    groups = {}
    for r in grammar:
        groups.setdefault(r['group'], []).append(r)
    return list(groups.items())


def everyday_groups(everyday):
    return [(name, [r for r in everyday if r['domain'] == key]) for key, name in DOMAINS.items()
            if any(r['domain'] == key for r in everyday)]


def read_history():
    rows = []
    for line in open(os.path.join(COV, 'history.txt'), encoding='utf-8'):
        if line.startswith('#') or not line.strip():
            continue
        d, g, e = [p.strip() for p in line.split('|')]
        rows.append((d, [int(x) for x in g.split('/')], [int(x) for x in e.split('/')]))
    return rows


def update_history(grammar, everyday):
    """Today's counts as the last row (replacing a row from today; nothing new if nothing changed)."""
    path = os.path.join(COV, 'history.txt')
    head = [l for l in open(path, encoding='utf-8') if l.startswith('#') or not l.strip()]
    rows = read_history()
    g, e = tally(grammar), tally(everyday)
    now = ([g[k] for k in VERDICTS[:3]] + [g['none']], [e[k] for k in VERDICTS[:3]] + [e['none']])
    today = datetime.date.today().isoformat()
    if rows and rows[-1][0] == today:
        rows.pop()
    if not rows or (rows[-1][1], rows[-1][2]) != (now[0], now[1]):
        rows.append((today, now[0], now[1]))
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.writelines(head)
        for d, gg, ee in rows:
            f.write(f'{d} | {"/".join(map(str, gg))} | {"/".join(map(str, ee))}\n')
    return rows


def count_vocabulary():
    """What's in the base vocabulary: [phrases, movements, behaviours] (see growth.txt)."""
    kinds = {'phrase': 0, 'manner': 0, 'piece': 1, 'behaviour': 2, 'behavior': 2, 'position': 2}
    n = [0, 0, 0]
    for line in open(os.path.join(ROOT, 'data', 'emote', 'base.emote'), encoding='utf-8'):
        kind = line.split(' ', 1)[0]
        if kind in kinds:
            n[kinds[kind]] += 1
    return n


def update_growth():
    """growth.txt with today's counts as the last row, the way update_history does it."""
    path = os.path.join(COV, 'growth.txt')
    lines = open(path, encoding='utf-8').read().splitlines()
    head = [l for l in lines if l.startswith('#') or not l.strip()]
    rows = []
    for line in lines:
        if line not in head:
            d, *n = [p.strip() for p in line.split('|')]
            rows.append((d, [int(x) for x in n]))
    now, today = count_vocabulary(), datetime.date.today().isoformat()
    if rows and rows[-1][0] == today:
        rows.pop()
    if not rows or rows[-1][1] != now:
        rows.append((today, now))
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(head + [' | '.join([d] + [str(x) for x in n]) for d, n in rows]) + '\n')
    return rows


def draw_growth(history, rows):
    """How much it covers over time. The counts are of very different sizes (1,700 phrases, 60
    behaviours), so each is drawn as a share of what it is now; the grammar as a share of its probes."""
    last = max(rows[-1][0], history[-1][0])
    grammar = [(d, 100 * g[0] / sum(g), f'{g[0]} of {sum(g)}') for d, g, _ in history]
    if grammar[-1][0] != last:   # (re-read since, and the same)
        grammar.append((last,) + grammar[-1][1:])
    series = [('Grammar', grammar)]
    for i, label in enumerate(('Phrases', 'Movements', 'Behaviours')):
        pts = [(d, 100 * n[i] / rows[-1][1][i], f'{n[i]:,}') for d, n in rows]
        if pts[-1][0] != last:
            pts.append((last,) + pts[-1][1:])
        series.append((label, pts))
    charts.growth('growth', 'What bonneteer covers, over time',
                  'How many of each there are. Each line has its own scale, from zero; the counts are at its ends.',
                  series)


def read_realplay():
    """tests/scenes/realplay.txt: the latest hand grading of real play, as counts."""
    rows = []
    for line in open(os.path.join(ROOT, 'tests', 'scenes', 'realplay.txt'), encoding='utf-8'):
        if line.startswith('#') or not line.strip():
            continue
        p = [x.strip() for x in line.split('|')]
        rows.append((p[0], [tuple(int(v) for v in x.split('/')) for x in p[1:]]))
    return rows[-1] if rows else None


def stage_scenes():
    """Plays tests/scenes on the stage: -> (messages all right, messages, checks holding, checks), or None."""
    exe = None
    for rel in ('build/stage_test.exe', 'build/stage_test', 'build/Release/stage_test.exe'):
        if os.path.exists(os.path.join(ROOT, rel)):
            exe = os.path.join(ROOT, rel)
    if not exe:
        print('stage_test not built: the scenes chart is skipped')
        return None
    scenes = sorted(glob.glob(os.path.join(ROOT, 'tests', 'scenes', '*.txt')))
    out = subprocess.run([exe, '--score'] + scenes, cwd=ROOT, capture_output=True, text=True, encoding='utf-8',
                         errors='replace').stdout
    m = re.search(r'expectations: (\d+) of (\d+) hold.*?: (\d+) of (\d+)', out)
    return (int(m.group(3)), int(m.group(4)), int(m.group(1)), int(m.group(2))) if m else None


def draw_stage(real, scenes):
    rows = []
    if real:
        _, (nar, ply) = real
        for label, (r, mi, w) in (('Real play: narrator', nar), ('Real play: player', ply)):
            rows.append((f'{label} ({r + mi + w})', {'correct': r, 'partial': mi, 'wrong': w}))
        r, mi, w = (a + b for a, b in zip(nar, ply))
        rows.append((f'Real play: all ({r + mi + w})', {'correct': r, 'partial': mi, 'wrong': w}))
    if scenes:
        ok, n, _, _ = scenes
        rows.append((f'Stage scenes ({n})', {'correct': ok, 'wrong': n - ok}))
    if rows:
        charts.verdict_bars('stage-results', 'What you see: messages played on the stage',
                            'Graded by what happens to the bodies, a whole message at a time',
                            rows, legend=[('correct', 'Fully right'), ('partial', 'Small misses only'),
                                          ('wrong', 'Something visibly wrong')])


def draw_charts(grammar, everyday, history):
    def counts(rows):
        return tally(rows)
    g, e = tally(grammar), tally(everyday)
    charts.verdict_bars('coverage-summary', 'How much of it bonneteer gets right',
                        'Hand-graded readings: grammar probes and everyday body-language sentences',
                        [(f'Grammar features ({len(grammar)})', g), (f'Everyday prose ({len(everyday)})', e)])
    charts.verdict_bars('coverage-grammar', 'Grammar features, by group',
                        'One probe per feature; does the reading do what the sentence means?',
                        [(name, counts(rows)) for name, rows in grammar_groups(grammar)])
    charts.verdict_bars('coverage-everyday', 'Everyday prose, by kind of action',
                        'Body language the way LLM roleplay writes it, one verb per sentence',
                        [(name, counts(rows)) for name, rows in everyday_groups(everyday)])
    def share(c):
        return 100 * c[0] / sum(c)
    charts.history('coverage-history', 'Correct readings over time', 'Share graded correct at each grading',
                   [('Grammar', [(d, share(gg)) for d, gg, _ in history]),
                    ('Everyday prose', [(d, share(ee)) for d, _, ee in history])])
    charts.vocabulary()
    charts.skeleton()
    draw_stage(read_realplay(), stage_scenes())


def md_escape(s):
    return s.replace('|', '\\|')


def report(grammar, everyday, gdate, edate):
    g, e = tally(grammar), tally(everyday)
    lines = [
        '# Coverage: how much English bonneteer understands',
        '',
        'Two hand-graded sets, re-read by the parser every time this page is rebuilt',
        '(`python tools/coverage.py --write`):',
        '',
        '- **Grammar**: one probe for each grammar feature a roleplay reply uses (tense, negation,',
        '  conditionals, who does what, order in time...). Does the reading do what the sentence means?',
        '- **Everyday prose**: everyday body language, the way LLM roleplay prose writes it: 278',
        '  sentences across eight kinds of action, one verb each.',
        '',
        'Each line is read with speaker Mira and the cast You, William (he) and Mira (she), in a room with',
        'the props from `examples/props.txt`, and graded **correct**, **partial** (the gist, with',
        'something missing or off), **wrong** (does something the sentence doesn\'t say) or',
        '**nothing** (no command came out: safe, but nothing moves). The sentences were written for the',
        'first grading (2026-11-22), not taken from the tests the parser was developed against. Parser',
        'work since then has seen these results, so the gains on regraded lines are not a blind test;',
        'the held-out runs in [EVALUATION.md](EVALUATION.md#held-out-text-across-models) are.',
        '',
        '> **This is the easy half.** These are single sentences in an empty room. In real play, read',
        '> a whole message at a time on the stage, most narrator messages still play something visibly',
        '> wrong: see [On the stage](EVALUATION.md#on-the-stage-what-you-see) and the scenes in',
        '> [tests/scenes](../tests/scenes/).',
        '',
        f'| | Correct | Correct or partial |',
        f'|---|---:|---:|',
        f'| Grammar features ({len(grammar)}) | {pct(g["correct"], len(grammar))} | '
        f'{pct(g["correct"] + g["partial"], len(grammar))} |',
        f'| Everyday prose ({len(everyday)} sentences) | {pct(e["correct"], len(everyday))} | '
        f'{pct(e["correct"] + e["partial"], len(everyday))} |',
        '',
    ]
    lines += picture('coverage-summary', 'Correct, partial, wrong and nothing, for the grammar and everyday sets')
    lines += picture('coverage-history', 'Share of readings graded correct at each grading, for both sets')
    changed = [r for r in grammar + everyday if r['changed']]
    if changed:
        lines += [f'**{len(changed)} line(s) read differently since they were graded** and are counted with their '
                  'old verdict until someone regrades them; see [To regrade](#to-regrade).', '']

    lines += ['## Grammar', '', f'Graded {gdate}. Source: [tests/coverage/grammar.txt](../tests/coverage/grammar.txt).', '']
    lines += picture('coverage-grammar', 'Grammar probes by feature group: correct, partial, wrong, nothing')
    lines += table(grammar_groups(grammar), 'Feature group')
    lines += ['', '### What it gets wrong or half right', '',
              '| Feature | Sentence | Read as | Verdict | Why |', '|---|---|---|---|---|']
    for r in grammar:
        if r['verdict'] != 'correct':
            lines.append(f'| {r["feature"]} | {md_escape(r["text"])} | `{md_escape(r["now"])}` | {r["verdict"]} | '
                         f'{md_escape(r["note"])} |')
    lines += ['', '<details><summary>Every probe</summary>', '',
              '| # | Group | Feature | Sentence | Read as | Verdict |', '|---:|---|---|---|---|---|']
    for i, r in enumerate(grammar, 1):
        lines.append(f'| {i} | {r["group"]} | {r["feature"]} | {md_escape(r["text"])} | `{md_escape(r["now"])}` | '
                     f'{r["verdict"]} |')
    lines += ['', '</details>', '']

    lines += ['## Everyday prose', '', f'Graded {edate}. Source: [tests/coverage/everyday.txt](../tests/coverage/everyday.txt).', '']
    lines += picture('coverage-everyday', 'Everyday sentences by kind of action: correct, partial, wrong, nothing')
    lines += table(everyday_groups(everyday), 'Kind of action')
    lines += ['', '### What it gets wrong, half right or misses', '',
              '| Kind | Sentence | Read as | Verdict | Why |', '|---|---|---|---|---|']
    for r in everyday:
        if r['verdict'] != 'correct':
            lines.append(f'| {DOMAINS[r["domain"]]} | {md_escape(r["sentence"])} | `{md_escape(r["now"])}` | '
                         f'{r["verdict"]} | {md_escape(r["note"])} |')
    lines += ['', '<details><summary>Every sentence</summary>', '',
              '| Kind | Verb | Sentence | Read as | Verdict |', '|---|---|---|---|---|']
    for r in everyday:
        lines.append(f'| {DOMAINS[r["domain"]]} | {r["item"]} | {md_escape(r["sentence"])} | `{md_escape(r["now"])}` | '
                     f'{r["verdict"]} |')
    lines += ['', '</details>', '']

    lines += vocabulary()
    lines += ['## To regrade', '']
    if changed:
        lines += ['| File:line | Sentence | Graded as | Was read as | Now read as |', '|---|---|---|---|---|']
        for r in changed:
            src = 'grammar.txt' if 'feature' in r else 'everyday.txt'
            text = r.get('text') or r.get('sentence')
            lines.append(f'| {src}:{r["line"]} | {md_escape(text)} | {r["verdict"]} | `{md_escape(r["commands"])}` | '
                         f'`{md_escape(r["now"])}` |')
    else:
        lines.append('Nothing: every line reads the way it did when it was graded.')
    lines += ['', '## How to add to this', '',
              '- Add a line to either file with your verdict and the commands it was read as (run',
              '  `build/emote_test --text "*...*" --speaker Mira`). Keep sentences you write *before*',
              '  changing the parser: lines written to pass don\'t measure anything.',
              '- After a parser change, `python tools/coverage.py --changed` lists the lines that read',
              '  differently. Regrade them (verdict, note, commands) and rebuild this page with `--write`.',
              '',
              f'_Built {datetime.date.today().isoformat()} by tools/coverage.py._', '']
    return '\n'.join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--exe', help='emote_test executable (default: build/emote_test)')
    ap.add_argument('--write', action='store_true', help='rewrite docs/COVERAGE.md')
    ap.add_argument('--changed', action='store_true', help='print only the lines that need regrading')
    args = ap.parse_args()
    exe = find_exe(args.exe)

    grammar = read_rows('grammar.txt', ['group', 'feature', 'text', 'expected', 'verdict', 'note', 'commands'])
    everyday = read_rows('everyday.txt', ['domain', 'item', 'sentence', 'verdict', 'note', 'commands'])
    for r in everyday:
        if r['domain'] not in DOMAINS:
            sys.exit(f'everyday.txt:{r["line"]}: unknown domain {r["domain"]!r}')
        r['text_in'] = '*' + r['sentence'] + '*'
    run_all(exe, grammar, 'text')
    run_all(exe, everyday, 'text_in')

    changed = [r for r in grammar + everyday if r['changed']]
    for r in changed:
        src = 'grammar.txt' if 'feature' in r else 'everyday.txt'
        print(f'{src}:{r["line"]}: {r.get("text") or r.get("sentence")}\n'
              f'    graded {r["verdict"]}: {r["commands"]}\n    now: {r["now"]}')
    if not args.changed:
        for name, rows in (('grammar', grammar), ('everyday', everyday)):
            c = tally(rows)
            print(f'{name}: {c["correct"]} correct, {c["partial"]} partial, {c["wrong"]} wrong, {c["none"]} nothing '
                  f'of {len(rows)} ({pct(c["correct"], len(rows))} correct)')
        print(f'{len(changed)} line(s) to regrade')
    if args.write:
        history = update_history(grammar, everyday)
        draw_charts(grammar, everyday, history)
        draw_growth(history, update_growth())
        print('wrote docs/img/*.svg, tests/coverage/history.txt and growth.txt')
        path = os.path.join(ROOT, 'docs', 'COVERAGE.md')
        open(path, 'w', encoding='utf-8', newline='\n').write(
            unwrap(report(grammar, everyday, graded_date('grammar.txt'), graded_date('everyday.txt'))))
        print('wrote', os.path.relpath(path, ROOT))


if __name__ == '__main__':
    main()
