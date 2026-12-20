#!/usr/bin/env python3
"""st_chat.py - SillyTavern chats as stage tests: import one, score them all, watch one play.

    python tools/st_chat.py import CHAT.jsonl [--out CASE.txt] [--name OLD=NEW]... [--player "Dorian he"] [--people "Wren she"]...
    python tools/st_chat.py run [CASE.txt...] [--no-record]
    python tools/st_chat.py history [CASE.txt...] [--last N]
    python tools/st_chat.py view CHAT.jsonl [--from N] [--fixes] [--mute]

The SillyTavern plug-in (bonneteer-sillytavern) acts a chat out on bonneteer's stage. A chat played
there is the best test there is: real prose, a long run of messages, and the plug-in's Fix bar and
flags marking where the stage got it wrong. This turns one into a stage_test case.

import reads a chat (SillyTavern's data/<user>/chats/<card>/<chat>.jsonl, or a group chat) and the
rest of what the plug-in plays it with, from SillyTavern's own files: the persona's pronoun and look
(the plug-in's settings), the card's people, pronouns and looks (the card, and the plug-in's
"This chat" settings), the scene, and the fixes and flags kept with each message. It writes the
case into tests/chats/local/, which git ignores, so a chat of your own never leaves your machine.
Speech in quotes is replaced with "-"; the actions and descriptions stay, as they're what the stage
acts out. A fix made after a message (the plug-in's Fix bar) is written under it as a comment, as
it says what should have happened. stage_test plays the case where the plug-in played the chat
("# Scene: bedroom") and builds everyone from their looks ("# Look of Wren: ..."), as the viewer
does, so their size and build are the ones that played.

Write the expectations by hand after each message (stage_test.c documents them):

    ? Wren sitting (bench)              posture, as stage_test prints it
    ? Dorian near Wren 0.8              hips within 0.8 m
    ? - Wren stand                      no such command

Importing the same chat again (once it's longer) keeps the expectations already written: each
message is marked "-- #N", and the "?" lines after it are carried over.

--name OLD=NEW renames someone everywhere in the case (the cast, the messages, the fixes): to give a
case invented names before it's shared (see tests/chats/README.md).

run plays the cases (tests/chats/*.txt, the shared ones, and tests/chats/local/*.txt, yours) with
stage_test and prints, for each, the expectations that hold, the messages whose expectations all
hold, the problems and the messages where bodies went into each other, with the change since the
last run. Each run is added to tests/chats/local/history.tsv (ignored too), so you can see how
bonneteer does on your chats as it changes: history prints that.

view plays the chat itself through in bonneteer's viewer (bonneteer_viewer --chat), message after
message as the plug-in plays it, speech and all. --from N starts at the Nth message (the ones
before are played at once, unseen); --fixes also plays what was put right by hand after a message.
In the window: Right the next message now, Left the one before again, Space pause, F faster (1x,
2x, 4x, 8x), Esc from the start; or the buttons at the bottom right.

Build bonneteer first (build/stage_test and build/bonneteer_viewer).
"""
import argparse
import base64
import datetime
import glob
import json
import os
import re
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHATS = os.path.join(ROOT, 'tests', 'chats')
LOCAL = os.path.join(CHATS, 'local')
HISTORY = os.path.join(LOCAL, 'history.tsv')

# speech: straight, curly and angle quotes, on one line
SPEECH = re.compile(r'"[^"\n]*"|“[^”\n]*”|«[^»\n]*»')
PRONOUN = {'he': 'he/him', 'she': 'she/her', 'they': 'they/them'}
SCENES = ('room', 'bedroom', 'outside')


# ------------------------------------------------------------------ SillyTavern's files

def read_rows(chat_path):
    return [json.loads(l) for l in open(chat_path, encoding='utf-8') if l.strip()]


def messages(rows):
    """the messages the plug-in plays: not the header, not system notes"""
    return [r for r in rows[1:] if 'mes' in r and not r.get('is_system')]


def read_card(png):
    """a card's data (the character card JSON) from its PNG, or {}"""
    try:
        data = open(png, 'rb').read()
    except OSError:
        return {}
    i, found = 8, {}
    while i + 8 <= len(data):
        n, = struct.unpack('>I', data[i:i + 4])
        kind, body = data[i + 4:i + 8], data[i + 8:i + 8 + n]
        i += 12 + n
        if kind != b'tEXt' or b'\0' not in body:
            continue
        key, val = body.split(b'\0', 1)
        if key in (b'chara', b'ccv3'):
            try:
                found = json.loads(base64.b64decode(val)) or found
            except ValueError:
                continue
            if key == b'ccv3':
                break
    return found


def card_name(card, fallback):
    return (card.get('data') or {}).get('name') or card.get('name') or fallback


def card_bonneteer(card):
    """what the plug-in keeps in a card (pronoun, look)"""
    return ((card.get('data') or {}).get('extensions') or {}).get('bonneteer') or {}


def guess_pronoun(card):
    """'she' or 'he' from how the card talks about its character, else 'they' (as the plug-in does)"""
    d = card.get('data') or {}
    text = ' '.join(str(x) for x in (card.get('description'), card.get('personality'), card.get('first_mes'),
                                     d.get('description')) if x)
    she = len(re.findall(r'\b(she|her|hers|herself)\b', text, re.I))
    he = len(re.findall(r'\b(he|him|his|himself)\b', text, re.I))
    if she > he * 1.5 and she >= 2:
        return 'she'
    if he > she * 1.5 and he >= 2:
        return 'he'
    return 'they'


def extras(text):
    """the plug-in's "other people in the story": 'Name [she|he|they]', one per line"""
    out = []
    for line in str(text or '').split('\n'):
        words = line.split()
        if not words:
            continue
        pronoun = 'they'
        while len(words) > 1 and words[-1].lower() in PRONOUN:
            pronoun = words.pop().lower()
        out.append((' '.join(words), pronoun))
    return out


def st_setup(chat_path):
    """How the plug-in sets the room up for this chat: {'cast': [(name, pronoun, look)], the player
    first; 'scene': room, bedroom or outside; 'flags_dir': where the plug-in saves flag reports}"""
    chat_path = os.path.abspath(chat_path)
    folder = os.path.dirname(chat_path)
    # <user>/chats/<card>/<chat>.jsonl, or <user>/group chats/<chat>.jsonl (one folder less)
    group_chat = os.path.basename(folder).lower() == 'group chats'
    user_dir = os.path.dirname(folder) if group_chat else os.path.dirname(os.path.dirname(folder))
    rows = read_rows(chat_path)
    head = rows[0] if rows else {}
    try:
        conf = json.load(open(os.path.join(user_dir, 'settings.json'), encoding='utf-8'))
        conf = conf.get('extension_settings', {}).get('bonneteer', {}) or {}
    except (OSError, ValueError):
        conf = {}

    # the persona: the name on most of your messages (the chat's own user_name can be a stand-in,
    # "unused"); its pronoun and look from the plug-in's settings, under that name or, if the persona
    # was renamed during the chat, under another name your messages carry
    counts = {}
    for r in rows[1:]:
        if r.get('is_user') and r.get('name'):
            counts[r['name']] = counts.get(r['name'], 0) + 1
    names = sorted(counts, key=lambda k: -counts[k])
    user = names[0] if names else (head.get('user_name') if head.get('user_name') not in (None, '', 'unused') else 'You')
    personas = conf.get('personas') or {}
    persona = next((personas[n] for n in [user] + names if (personas.get(n) or {}).get('pronoun')), {})
    cast = [(user, persona.get('pronoun') or 'they', persona.get('look') or '')]

    # the card (or the group's cards), and what the plug-in keeps for it under "This chat"
    cards, key = [], ''
    if group_chat:
        stem = os.path.splitext(os.path.basename(chat_path))[0]
        for g in glob.glob(os.path.join(user_dir, 'groups', '*.json')):
            try:
                group = json.load(open(g, encoding='utf-8'))
            except (OSError, ValueError):
                continue
            if stem in (group.get('chats') or []) or group.get('chat_id') == stem:
                key = 'group:' + str(group.get('id', ''))
                off = group.get('disabled_members') or []
                cards = [av for av in group.get('members') or [] if av not in off]
                break
    else:
        avatar = os.path.basename(folder) + '.png'
        key, cards = 'char:' + avatar, [avatar]
    here = (conf.get('cards') or {}).get(key, {}) or {}
    people = here.get('people') or {}
    if key.startswith('char:') and here.get('narrator'):
        cards = []   # a narrator card tells the story: it isn't someone in the room
    for avatar in cards:
        card = read_card(os.path.join(user_dir, 'characters', avatar))
        name = card_name(card, os.path.splitext(avatar)[0])
        b = card_bonneteer(card)
        pronoun = b.get('pronoun') or (people.get(name) or {}).get('pronoun') or guess_pronoun(card)
        cast.append((name, pronoun, b.get('look') or ''))
    looks = here.get('looks') or {}
    for name, pronoun in extras(here.get('extras')):
        cast.append((name, pronoun, looks.get(name) or ''))
    seen, kept = set(), []
    for c in cast:
        if c[0] and c[0].lower() not in seen:
            seen.add(c[0].lower())
            kept.append(c)
    scene = here.get('scene') if here.get('scene') in SCENES else 'room'
    return {'cast': kept, 'scene': scene, 'flags_dir': os.path.join(user_dir, 'user', 'files')}


# ------------------------------------------------------------------ import

def clean(text):
    """The message as the plug-in plays it (no reasoning, code or HTML), with speech hidden."""
    t = re.sub(r'<(think|thinking|reasoning)>[\s\S]*?</\1>', ' ', text or '', flags=re.I)
    t = re.sub(r'```[\s\S]*?```', ' ', t)
    t = re.sub(r'<[^>]+>', ' ', t).replace('&nbsp;', ' ')
    t = SPEECH.sub('"-"', t)
    # a line starting with '#', '?' or '-- ' would end the message in stage_test's log
    lines = []
    for ln in t.split('\n'):
        ln = ln.rstrip()
        if not ln.strip():
            continue
        if ln.lstrip().startswith(('#', '?', '-- ')):
            ln = '. ' + ln.lstrip()
        lines.append(ln)
    return '\n'.join(lines).strip()


def person(arg):
    """'Dorian he' -> ('Dorian', 'he')"""
    parts = arg.split()
    if len(parts) >= 2 and parts[-1] in PRONOUN:
        return ' '.join(parts[:-1]), parts[-1]
    return arg.strip(), 'they'


def renamer(pairs):
    """--name OLD=NEW, as a function over text (whole words, and OLD in capitals too)"""
    subs = []
    for p in pairs:
        if '=' not in p:
            sys.exit(f'--name {p}: give OLD=NEW')
        old, new = (s.strip() for s in p.split('=', 1))
        if old and new:
            subs.append((re.compile(r'\b' + re.escape(old) + r'\b'), new))
            # the message labels: "WREN:", "OLD_NAME:"
            subs.append((re.compile(r'\b' + re.escape(old.upper().replace(' ', '_')) + r'\b'),
                         new.upper().replace(' ', '_')))
            subs.append((re.compile(r'\b' + re.escape(old.upper()) + r'\b'), new.upper()))
    def rename(text):
        for pat, new in subs:
            text = pat.sub(new, text)
        return text
    return rename


def kept_expectations(path):
    """{message number: ['? ...', ...]} from a case written before"""
    out = {}
    if not os.path.exists(path):
        return out
    n = None
    for ln in open(path, encoding='utf-8'):
        ln = ln.rstrip('\n')
        m = re.match(r'-- #(\d+)\b', ln)
        if m:
            n = int(m.group(1))
        elif ln.startswith('?') and n is not None:
            out.setdefault(n, []).append(ln)
    return out


def flag_comment(flags_dir, flag):
    """what the flag said was wrong: the "comment:" line of the report the plug-in saved"""
    try:
        note = os.path.join(flags_dir, os.path.basename(str(flag.get('file', ''))))
        for ln in open(note, encoding='utf-8'):
            if ln.lower().startswith('comment:'):
                return ' '.join(ln.split(':', 1)[1].split())
    except (OSError, AttributeError):
        pass
    return ''


def label(name):
    return name.upper().replace(' ', '_') + ':'


def import_chat(chat_path, out_path, player, people, names):
    setup = st_setup(chat_path)
    cast = setup['cast']
    looks = {n: look for n, _, look in cast}
    if player:
        cast[0] = (player[0], player[1], looks.get(player[0], ''))
    if people:
        cast[1:] = [(n, pro, looks.get(n, '')) for n, pro in people]
    rename = renamer(names)
    kept = kept_expectations(out_path)
    pname = cast[0][0]
    others = {n for n, _, _ in cast[1:]}
    lines = ['# A SillyTavern chat, imported by tools/st_chat.py (speech replaced with "-")',
             # where the plug-in played it: the viewer's stone room, bedroom or meadow (demo_room.h)
             '# In the room: the demo room' if setup['scene'] == 'room' else f'# Scene: {setup["scene"]}']
    lines.append(f'# The player: {pname} ({PRONOUN[cast[0][1]]})')
    for name, pro, _ in cast[1:]:
        lines.append(f'#   {name} ({PRONOUN[pro]})')
    for name, _, look in cast:
        if look:
            lines.append(f'# Look of {name}: {" ".join(look.split())}')
    lines.append('')
    n = 0
    for m in messages(read_rows(chat_path)):
        n += 1
        text = clean(m['mes'])
        name = pname if m.get('is_user') else m.get('name', '')
        lines.append(f'-- #{n} {name}' + (' (the player)' if m.get('is_user') else ''))
        if text:
            # someone not in the room (a narrator card) narrates
            lines.append(label(name) if m.get('is_user') or name in others else 'NARRATOR:')
            lines.append(text)
        extra = m.get('extra') or {}
        for f in extra.get('bonneteer_fixes') or []:
            if isinstance(f, dict) and f.get('direct'):
                lines.append(f'# put right by hand after it: "{f["direct"]}"')
            elif isinstance(f, dict) and f.get('resetPoses'):
                lines.append('# put right by hand after it: everyone stood up')
        if extra.get('bonneteer_flag'):
            note = flag_comment(setup['flags_dir'], extra['bonneteer_flag'])
            lines.append('# flagged in SillyTavern' + (f': {note}' if note else ''))
        lines.extend(kept.get(n, []))
        lines.append('')
    # the expectations kept are renamed too: they were written with the names the case had
    text = rename('\n'.join(lines))
    os.makedirs(os.path.dirname(out_path) or '.', exist_ok=True)
    with open(out_path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    held = sum(len(v) for v in kept.values())
    shown = os.path.relpath(out_path)
    print(f'{os.path.abspath(out_path) if shown.startswith("..") else shown}: {n} messages, {held} expectations kept')
    if os.path.abspath(out_path).startswith(os.path.abspath(CHATS) + os.sep) and \
            not os.path.abspath(out_path).startswith(os.path.abspath(LOCAL) + os.sep):
        print('  (tests/chats/ is shared: read it through before it goes in, see tests/chats/README.md)')


def default_case(chat_path):
    """tests/chats/local/<card>-<chat>.txt: the same chat always lands in the same case"""
    chat = os.path.splitext(os.path.basename(chat_path))[0]
    card = os.path.basename(os.path.dirname(os.path.abspath(chat_path)))
    stem = chat if card.lower() == 'group chats' or chat.startswith(card) else card + '-' + chat
    stem = re.sub(r'[^A-Za-z0-9_-]+', '_', stem).strip('_').lower()
    return os.path.join(LOCAL, stem + '.txt')


# ------------------------------------------------------------------ run, history

def tool(name):
    for p in (name + '.exe', name):
        exe = os.path.join(ROOT, 'build', p)
        if os.path.exists(exe):
            return exe
    sys.exit(f'no {name} in {os.path.join(ROOT, "build")}: build bonneteer first')


def cases(paths):
    if paths:
        return [os.path.abspath(p) for p in paths]
    return sorted(glob.glob(os.path.join(CHATS, '*.txt'))) + sorted(glob.glob(os.path.join(LOCAL, '*.txt')))


def case_name(path):
    rel = os.path.relpath(os.path.abspath(path), CHATS)
    return rel.replace(os.sep, '/') if not rel.startswith('..') else os.path.basename(path)


def score(stage_test, path):
    """{'held', 'checks', 'msgs_ok', 'msgs', 'problems', 'into'} for one case"""
    # stage_test finds data/ from where it runs: bonneteer's checkout
    r = subprocess.run([stage_test, '--score', path], cwd=ROOT, capture_output=True, text=True,
                       encoding='utf-8', errors='replace')
    out = r.stdout
    s = {'held': 0, 'checks': 0, 'msgs_ok': 0, 'msgs': 0, 'problems': 0, 'into': 0, 'fails': []}
    m = re.search(r'expectations: (\d+) of (\d+) hold.*?: (\d+) of (\d+)', out)
    if m:
        s['held'], s['checks'], s['msgs_ok'], s['msgs'] = map(int, m.groups())
    m = re.search(r'^(\d+) problems?$', out, re.M)
    if m:
        s['problems'] = int(m.group(1))
    m = re.search(r'bodies into each other in (\d+) message', out)
    if m:
        s['into'] = int(m.group(1))
    s['fails'] = [ln.strip() for ln in out.splitlines() if ln.lstrip().startswith('FAIL')]
    if r.returncode != 0 or not m:
        s['error'] = (r.stderr or out).strip().splitlines()[-1:] or ['stage_test failed']
    return s


def git_state():
    try:
        rev = subprocess.run(['git', 'rev-parse', '--short', 'HEAD'], cwd=ROOT, capture_output=True,
                             text=True).stdout.strip()
        dirty = subprocess.run(['git', 'status', '--porcelain', '--', 'src', 'data', 'mods', 'viewer'], cwd=ROOT,
                               capture_output=True, text=True).stdout.strip()
        return (rev or '?') + ('+' if dirty else '')
    except OSError:
        return '?'


HEADER = ['when', 'bonneteer', 'case', 'held', 'checks', 'msgs_ok', 'msgs', 'problems', 'into']


def read_history():
    rows = []
    if os.path.exists(HISTORY):
        for ln in open(HISTORY, encoding='utf-8'):
            parts = ln.rstrip('\n').split('\t')
            if len(parts) == len(HEADER) and parts[0] != 'when':
                row = dict(zip(HEADER, parts))
                for k in HEADER[3:]:
                    row[k] = int(row[k])
                rows.append(row)
    return rows


def pct(a, b):
    return f'{100.0 * a / b:.0f}%' if b else '-'


def change(now, before, key, good_up=True):
    if before is None or now == before[key]:
        return ''
    d = now - before[key]
    better = (d > 0) == good_up
    return f' ({"+" if d > 0 else ""}{d}{"" if better else " worse"})'


def run(paths, record, verbose):
    paths = cases(paths)
    if not paths:
        sys.exit('no cases: import a chat first (python tools/st_chat.py import CHAT.jsonl)')
    stage_test = tool('stage_test')
    last = {}
    for row in read_history():
        last[row['case']] = row
    when = datetime.datetime.now().strftime('%Y-%m-%d %H:%M')
    state = git_state()
    total = {'held': 0, 'checks': 0, 'msgs_ok': 0, 'msgs': 0, 'problems': 0, 'into': 0}
    rows, bad = [], 0
    for p in paths:
        name = case_name(p)
        s = score(stage_test, p)
        if 'error' in s:
            bad += 1
            print(f'{name}: {s["error"][0]}')
            continue
        before = last.get(name)
        print(f'{name}: {s["held"]} of {s["checks"]} expectations hold ({pct(s["held"], s["checks"])})'
              f'{change(s["held"], before, "held")}; {s["msgs_ok"]} of {s["msgs"]} messages'
              f'{change(s["msgs_ok"], before, "msgs_ok")}; {s["problems"]} problems'
              f'{change(s["problems"], before, "problems", False)}; bodies into each other in {s["into"]} messages'
              f'{change(s["into"], before, "into", False)}')
        for f in s['fails'] if verbose else []:
            print('    ' + f)
        for k in total:
            total[k] += s[k]
        rows.append([when, state, name] + [str(s[k]) for k in HEADER[3:]])
    if len(rows) > 1:
        print(f'all: {total["held"]} of {total["checks"]} expectations hold ({pct(total["held"], total["checks"])}); '
              f'{total["msgs_ok"]} of {total["msgs"]} messages; {total["problems"]} problems; '
              f'bodies into each other in {total["into"]} messages')
    if record and rows:
        os.makedirs(LOCAL, exist_ok=True)
        new = not os.path.exists(HISTORY)
        with open(HISTORY, 'a', encoding='utf-8', newline='\n') as f:
            if new:
                f.write('\t'.join(HEADER) + '\n')
            for r in rows:
                f.write('\t'.join(r) + '\n')
        print(f'(added to {os.path.relpath(HISTORY)}, bonneteer {state})')
    return 1 if bad else 0


def history(paths, last_n):
    rows = read_history()
    if not rows:
        sys.exit('no history yet: run python tools/st_chat.py run')
    want = {case_name(p) for p in paths} if paths else None
    names = []
    for r in rows:
        if r['case'] not in names and (want is None or r['case'] in want):
            names.append(r['case'])
    for name in names:
        mine = [r for r in rows if r['case'] == name][-last_n:]
        print(name)
        print(f'  {"when":16}  {"bonneteer":10}  {"expectations":>18}  {"messages":>14}  {"problems":>8}  {"into":>4}')
        for r in mine:
            exp = f'{r["held"]}/{r["checks"]} {pct(r["held"], r["checks"]):>4}'
            msg = f'{r["msgs_ok"]}/{r["msgs"]} {pct(r["msgs_ok"], r["msgs"]):>4}'
            print(f'  {r["when"]:16}  {r["bonneteer"]:10}  {exp:>18}  {msg:>14}  {r["problems"]:>8}  {r["into"]:>4}')
    return 0


# ------------------------------------------------------------------ view

def view(chat_path, player, people, start, fixes, mute):
    setup = st_setup(chat_path)
    cast = setup['cast']
    looks = {name: look for name, _, look in cast}
    if player:
        cast[0] = (player[0], player[1], looks.get(player[0], ''))
    if people:
        cast[1:] = [(n, pro, looks.get(n, '')) for n, pro in people]
    spec = '; '.join(f'{n} player {pro}' if i == 0 else f'{n} {pro}' for i, (n, pro, _) in enumerate(cast))
    args = [tool('bonneteer_viewer'), '--chat', os.path.abspath(chat_path), '--setup', spec, '--from', str(start)]
    if setup['scene'] != 'room':
        args += ['--scene', setup['scene']]
    if any(look for _, _, look in cast):
        args += ['--looks', '|'.join(look.replace('|', ' ') for _, _, look in cast)]
    if fixes:
        args.append('--fixes')
    if mute:
        args.append('--mute')
    print('room:', spec, f'({setup["scene"]})')
    print('flags raised in this chat (the window marks those messages "flagged"):')
    n = 0
    for r in messages(read_rows(chat_path)):
        n += 1
        flag = (r.get('extra') or {}).get('bonneteer_flag')
        if flag:
            print(f'  #{n}: {flag_comment(setup["flags_dir"], flag) or flag.get("file", "")}')
    sys.stdout.flush()
    return subprocess.call(args, cwd=ROOT)


# ------------------------------------------------------------------ main

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    imp = sub.add_parser('import', help='turn a SillyTavern chat into a stage_test case')
    imp.add_argument('chat', help="the chat: SillyTavern's data/<user>/chats/<card>/<chat>.jsonl")
    imp.add_argument('--out', help='the case to write (default tests/chats/local/<card>-<chat>.txt)')
    imp.add_argument('--name', action='append', default=[], metavar='OLD=NEW', help='rename someone (repeat)')
    imp.add_argument('--player', help='the player and their pronoun, instead of SillyTavern\'s: "Dorian he"')
    imp.add_argument('--people', action='append', default=[], help='someone else in the room: "Wren she" (repeat)')
    r = sub.add_parser('run', help='play the cases and score them')
    r.add_argument('cases', nargs='*', help='the cases (default tests/chats/*.txt and tests/chats/local/*.txt)')
    r.add_argument('--no-record', action='store_true', help="don't add this run to the history")
    r.add_argument('--fails', action='store_true', help='list the expectations that fail')
    h = sub.add_parser('history', help='how the cases scored, run by run')
    h.add_argument('cases', nargs='*')
    h.add_argument('--last', type=int, default=20, help='this many runs of each (default 20)')
    v = sub.add_parser('view', help="play a chat through in bonneteer's viewer, to watch")
    v.add_argument('chat')
    v.add_argument('--from', dest='start', type=int, default=1, help='start at this message')
    v.add_argument('--fixes', action='store_true', help='also play what was put right by hand')
    v.add_argument('--mute', action='store_true', help='no voices')
    v.add_argument('--player', help='the player and their pronoun: "Dorian he"')
    v.add_argument('--people', action='append', default=[], help='someone else in the room: "Wren she" (repeat)')
    a = ap.parse_args()
    if a.cmd == 'import':
        import_chat(a.chat, a.out or default_case(a.chat), person(a.player) if a.player else None,
                    [person(p) for p in a.people], a.name)
    elif a.cmd == 'run':
        sys.exit(run(a.cases, not a.no_record, a.fails))
    elif a.cmd == 'history':
        sys.exit(history(a.cases, a.last))
    else:
        sys.exit(view(a.chat, person(a.player) if a.player else None, [person(p) for p in a.people], a.start,
                      a.fixes, a.mute))


if __name__ == '__main__':
    main()
