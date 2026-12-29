#!/usr/bin/env python3
"""st_chat.py - SillyTavern chats and the dungeon game's logs as stage tests: import one, score them all, watch one play.

    python tools/st_chat.py import CHAT.jsonl [--out CASE.txt] [--name OLD=NEW]... [--player "Dorian he"] [--people "Wren she"]...
    python tools/st_chat.py import GAME_LOG.txt [--out CASE.txt] [--name OLD=NEW]... [--player he] [--flags DIR]
    python tools/st_chat.py run [CASE.txt...] [--no-record] [--fails] [--lower]
    python tools/st_chat.py history [CASE.txt...] [--last N]
    python tools/st_chat.py view CHAT.jsonl [--from N] [--fixes] [--mute] [--screenshot FILE [--after S]]
    python tools/st_chat.py view GAME_LOG.txt|CASE.txt [--from N] [--mute] [--screenshot FILE [--after S]]

The SillyTavern plug-in (bonneteer-sillytavern) acts a chat out on bonneteer's stage. A chat played
there is the best test there is: real prose, a long run of messages, and the plug-in's Fix bar and
flags marking where the stage got it wrong. This turns one into a stage_test case.

import reads a chat (SillyTavern's data/<user>/chats/<card>/<chat>.jsonl, or a group chat) and the
rest of what the plug-in plays it with, from SillyTavern's own files: the persona's pronoun and look
(the plug-in's settings), the card's people, pronouns and looks (the card, and the plug-in's
"This chat" settings), the scene, and the fixes and flags kept with each message. It writes the
case into tests/chats/local/, which git ignores, so a chat of your own never leaves your machine.
Speech in quotes is replaced with "-" (in the quote marks it was typed with, and as "*-*" when a
word in it was stressed with asterisks, since both change how the rest is read); the actions and descriptions stay, as they're what the stage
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

import also takes a log of the low-poly dungeon game (bonneteer's sibling repo), which records each
encounter as a text log: NARRATOR: and YOU: messages under a header of the room and the people. The
case keeps the header (the room's furniture, the adventurer, the people and their roles), blanks the
speech, numbers the messages ("-- #N") and writes the game's events as comments. The game saves each
message flagged in it, with the player's comment, in build/logs/flags/: the flags of the same
encounter (same day, floor and room) are found there and written under the message they flagged,
with the commands the game played for it, and their header fills in a log that has lost its own.
If none has, the room and the people are guessed from the narration (check them). Cases go to
tests/chats/local/dungeon-<log>.txt. A flag report can be imported by itself too.

The game builds everyone with bonneteer's character generator. Its newer logs write each
description ("# Look of Mira: seed=...", the adventurer as "You"), which the case keeps; an older
log describes them only in prose ("a tall, lean, muscular man with spiky chestnut hair... An elf...
Dressed as an Adventurer..."), and the import guesses a "# Look of" from that: the race, the frame,
height and build (each word the middle of the range it stands for), the figure, the hair, horns,
tail and wings, the outfit and its colour. stage_test builds them from it, about the size they were
(its report says who is built from a look). A log with no header takes the adventurer's look from
the latest flag report.

--name OLD=NEW renames someone everywhere in the case (the cast, the messages, the fixes): to give a
case invented names before it's shared (see tests/chats/README.md).

run plays the cases (tests/chats/*.txt, the shared ones, and tests/chats/local/*.txt, yours) with
stage_test and prints, for each, the expectations that hold, the messages whose expectations all
hold, the problems and the messages where bodies went into each other, with the change since the
last run. Each run is added to tests/chats/local/history.tsv (ignored too), so you can see how
bonneteer does on your chats as it changes: history prints that. It also lists the expectations that
held last time and fail now (a score can hide them, when others began to hold), and keeps the most
that ever held of each case in tests/chats/local/minimum.tsv: ctest's stage_chats_local fails when a
case holds fewer. It only goes up by itself. When you've taken out an expectation that was wrong,
run --lower sets it to what holds now.

view plays the chat itself through in bonneteer's viewer (bonneteer_viewer --chat), message after
message as the plug-in plays it, speech and all. --from N starts at the Nth message (the ones
before are played at once, unseen); --fixes also plays what was put right by hand after a message.
In the window: Right the next message now, Left the one before again, Space pause, F faster (1x,
2x, 4x, 8x), Esc from the start; or the buttons at the bottom right. It plays a dungeon game's log
or flag report (speech and all), or a case (a dungeon one, or any stage_test case: "-" for the
speech), the same way: the room, the people and their looks from the header (a log's as import
makes it), in the stone room furnished as stage_test furnishes it ("# In the room:"), everyone
starting where stage_test starts them, and the messages numbered as the case numbers them. The
messages flagged are listed first. --screenshot FILE takes a picture --after S seconds (default 3)
into the message, with no window, and quits.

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
import tempfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHATS = os.path.join(ROOT, 'tests', 'chats')
LOCAL = os.path.join(CHATS, 'local')
HISTORY = os.path.join(LOCAL, 'history.tsv')
MINIMUM = os.path.join(LOCAL, 'minimum.tsv')   # the most of each case's expectations that ever held
FAILS = os.path.join(LOCAL, 'fails.tsv')       # which ones failed in the last run that was kept

# speech: straight, curly and angle quotes, on one line
SPEECH = re.compile(r'"[^"\n]*"|“[^”\n]*”|«[^»\n]*»')


def hush(m):
    """What's said, hidden: its quote marks as they were typed, and the asterisks of a stressed word
    ('"That is *very* good"' becomes '"*-*"'), as the stage has to tell those from an action's."""
    said = m.group(0)
    return said[0] + ('*-*' if re.search(r'\*[^*\n]+\*', said) else '-') + said[-1]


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
    t = SPEECH.sub(hush, t)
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


# ------------------------------------------------------------------ the dungeon game's logs

# bonneteer's sibling, the low-poly dungeon game, records each encounter as a log stage_test reads
# as it is ("# People:", NARRATOR: / YOU:), and saves the messages flagged in the game, with the
# player's comment, beside it
DUNGEON_FLAGS = os.path.join(os.path.dirname(ROOT), 'low-poly-dungeon-crawler', 'build', 'logs', 'flags')
LOG_NAME = re.compile(r'(\d{4}-\d\d-\d\d)_(\d\d-\d\d-\d\d)_(floor\d+_room\d+)')
# furniture a narrator mentions, for a log whose header is gone: (the room line's word, the words
# that mean it; a body's "chest" doesn't count, a "treasure chest" does)
FURNITURE = [('bench', r'bench(?:es)?'), ('stool', r'stools?'), ('table', r'tables?'), ('crate', r'crates?'),
             ('barrel', r'barrels?'), ('treasure chest', r'treasure chests?|chests? of treasure|trunks?|coffers?'),
             ('bed', r'beds?|cots?|bedrolls?'), ('shelf', r'shel(?:f|ves)|bookshel(?:f|ves)'),
             ('pillar', r'pillars?|columns?'), ('coffin', r'coffins?|sarcophag(?:us|i)'), ('statue', r'statues?'),
             ('brazier', r'braziers?'), ('sack', r'sacks?'), ('cauldron', r'cauldrons?'), ('counter', r'counters?')]
NUMBER = {'two': 2, 'three': 3, 'four': 4, 'pair of': 2}
NOT_NAMES = {'I', 'You', 'Your', 'Yours', 'She', 'He', 'Her', 'His', 'Him', 'They', 'Them', 'Their', 'It', 'Its',
             'The', 'A', 'An', 'And', 'But', 'Or', 'Then', 'When', 'While', 'As', 'With', 'For', 'At', 'In', 'On',
             'Of', 'To', 'From', 'Into', 'This', 'That', 'There', 'Here', 'What', 'Who', 'Now', 'Still', 'Just',
             'NARRATOR', 'YOU', 'Victory', 'Narrator', 'No', 'Not', 'Yes', 'Oh', 'Ah', 'Good', 'One', 'Two',
             'Both', 'Each', 'Every', 'Something', 'Someone', 'Behind', 'Before', 'After', 'Across', 'Over',
             'Under', 'Up', 'Down', 'Without', 'Instead', 'Somewhere', 'For', 'If', 'So', 'Too', 'Again', 'Even',
             'Another', 'Other', 'Others', 'Either', 'Neither', 'Some', 'Any', 'All', 'Few', 'Many', 'Most', 'Several',
             'Nothing', 'Everything', 'Nobody', 'Everyone', 'Everybody', 'Anyone', 'Three', 'Four', 'Once', 'Only',
             'Slowly', 'Suddenly', 'Finally', 'Almost', 'Nearly', 'Perhaps', 'Maybe', 'Beneath', 'Between', 'Beyond',
             'Above', 'Below', 'Against', 'Around', 'Toward', 'Towards', 'Through', 'Until', 'Outside', 'Inside',
             'Where', 'Why', 'How', 'Which', 'Nor', 'Yet', 'Because', 'Though', 'Although', 'Since', 'Despite', 'Silence'}


# The game describes each person in prose, from the CharacterDesc it built them with (its
# persona_describe_looks, the same words as bonneteer's chargen_desc.c): a log before the game
# wrote "# Look of" lines has only that. look_from_prose turns it back into a description the
# character generator reads, near enough that the stage builds a body of about that size: the
# race, the frame, height and build (each word stands for a range: the middle of it), the figure,
# the hair, horns, tail and wings, the outfit and its colour, the face.
LOOK_HEIGHT = {'very tall': 1.90, 'tall': 1.79, 'medium-height': 1.67, 'short': 1.54}
LOOK_BUILD = {'heavyset': 0.80, 'sturdy': 0.52, 'lean': 0.26, 'slender': 0.06}
LOOK_MUSCLE = {'muscular': 0.75, 'athletic': 0.50, '': 0.20}
LOOK_HAIR = [('long, wild spiky', 'wild'), ('very long, straight half-up', 'half_up'), ('very long, straight', 'half_up'),
             ('long twin-ponytailed', 'twin_ponytails'), ('long hime-cut blunt bangs and side locks', 'hime'),
             ('long hime-cut', 'hime'), ('long, flowing', 'long'), ('messy, tousled', 'messy'), ('buzz-cut', 'buzz'),
             ('spiky', 'spiky'), ('bobbed', 'bob'), ('ponytailed', 'ponytail'), ('twin-tailed', 'twintails'),
             ('double-bun', 'buns'), ('long', 'long')]
LOOK_HAIR_COL = {'black': '#221e28', 'dark brown': '#462e24', 'chestnut': '#80482a', 'blonde': '#f0cc78',
                 'platinum': '#eeeade', 'silver': '#bcc4d6', 'red': '#c42c30', 'orange': '#ec7a2c', 'pink': '#f290b8',
                 'lavender': '#ac8ce0', 'blue': '#3e6cde', 'sky blue': '#7cbef2', 'teal': '#2ca8a8',
                 'green': '#5caa54', 'white': '#f6f6fa', 'purple': '#7a3ea0'}
LOOK_EYES = {'green': '#38b060', 'emerald': '#188c60', 'blue': '#3a76e2', 'sky': '#6eb8f4', 'red': '#d02834',
             'amber': '#ec9628', 'gold': '#e2c03c', 'violet': '#9050d6', 'pink': '#e86caa', 'brown': '#804a28',
             'teal': '#28acac', 'grey': '#848ea2'}
LOOK_SKIN = {'pale': '#ffeada', 'fair': '#f2c8aa', 'light tan': '#e0b08c', 'tan': '#c6926c', 'brown': '#a06e4e',
             'dark brown': '#5c3e2e', 'green': '#769254', 'olive-green': '#868c50', 'grey-green': '#76846e',
             'dark green': '#546e42', 'crimson': '#c6585e', 'lavender': '#b69cda', 'pale blue': '#9eacd6',
             'ash-grey': '#9e969e', 'deep purple': '#7e5894'}
# the names the game gives a colour (its color_name), each as one colour of that name
LOOK_COLOUR = {'black': '#24222c', 'white': '#f0f0f2', 'grey': '#9a9aa4', 'charcoal': '#4a4a54', 'brown': '#6e4a2e',
               'crimson': '#8c1e2c', 'red': '#c8323a', 'tan': '#c8a078', 'orange': '#d8782c', 'olive': '#6e6a34',
               'cream': '#e8e0c0', 'gold': '#d8b040', 'dark green': '#2c5c38', 'green': '#4c9c50', 'teal': '#26808a',
               'navy': '#2a3670', 'blue': '#3a64c0', 'purple': '#6a3c9c', 'plum': '#6c2c58', 'pink': '#e078ac'}
LOOK_OUTFITS = ('blademaster', 'mage', 'knight', 'rogue', 'adventurer', 'villager', 'barbarian', 'dancer',
                'gladiator', 'ranger', 'corsair')


def look_from_prose(text, seed_from=''):
    """the game's prose look ("Mira is a tall, lean woman (she/her) with ...") as a description
    ("seed=...;race=elf;height=1.79;..."), or None if it isn't one"""
    t = ' '.join(text.replace('(', '').replace(')', '').split())
    m = re.search(r'\bis an? (very tall|tall|medium-height|short), (heavyset|sturdy|lean|slender)(?:, (muscular|athletic))? '
                  r'(.+?) (she/her|he/him|they/them|\w+/\w+) with (.+?) hair(?: one stubborn strand sticking up)?, '
                  r'([a-z ]+?) eyes and ([a-z -]+?) skin\.', t)
    if not m:
        return None
    height, build, muscle, noun, pronouns, hair, eyes, skin = m.groups()
    fem = pronouns == 'she/her' or noun in ('woman', 'futa', 'maiden', 'girl', 'lady')
    masc = not fem and (pronouns == 'he/him' or noun in ('man', 'boy'))
    keys = {'seed': str(zlib.crc32((seed_from or t).encode('utf-8')) % 100000)}
    rest = t[m.end():]
    race = ('demon' if re.search(r'\b(succubus|incubus)\b', rest) else 'elf' if re.search(r'^ ?An elf\b', rest)
            else 'orc' if re.search(r'^ ?An orc\b', rest) else 'catfolk' if 'catfolk' in rest else 'human')
    keys['race'] = race
    o = re.search(r'Dressed as an? (\w+):', rest)
    if o and o.group(1).lower() in LOOK_OUTFITS:
        keys['outfit'] = o.group(1).lower()
    if fem or masc:
        keys['frame'] = 'fem' if fem else 'masc'
    keys['femininity'] = '0.8' if fem else '0.15' if masc else '0.5'
    keys['height'] = f'{LOOK_HEIGHT[height]:g}'
    keys['build'] = f'{LOOK_BUILD[build]:g}'
    keys['muscle'] = f'{LOOK_MUSCLE[muscle or ""]:g}'
    fig = re.search(r'Figure: ([^.]*)\.', rest)
    fig = fig.group(1) if fig else ''
    keys['bust'] = ('2.2' if 'a very large bust' in fig else '1.4' if 'a large bust' in fig
                    else '0.8' if 'a modest bust' in fig else '0.35' if fem else '0')
    keys['hips'] = '1.22' if 'wide hips' in fig else '1.05' if fem else '0.95'
    keys['glutes'] = '2.3' if 'a very full rear' in fig else '1.65' if 'a full rear' in fig else '1.1'
    keys['shoulders'] = '1.2' if 'broad shoulders' in fig else '0.92' if fem else '1.02'
    for words, style in LOOK_HAIR:
        if hair.startswith(words + ' ') or hair == words:
            keys['hairStyle'] = style
            hair = hair[len(words):].strip(' ,')
            break
    if hair in LOOK_HAIR_COL:
        keys['hair'] = keys['brows'] = LOOK_HAIR_COL[hair]
    keys['ahoge'] = '1' if 'one stubborn strand sticking up' in t[:m.end()] else '0'
    if eyes in LOOK_EYES:
        keys['eyes'] = LOOK_EYES[eyes]
    if skin in LOOK_SKIN:
        keys['skin'] = LOOK_SKIN[skin]
    f = re.search(r'\b(?:He|She|They|It) ha(?:s|ve) an? (mustache|goatee|full beard|long beard)\.', rest)
    keys['facialHair'] = f.group(1).replace(' ', '_') if f else 'none'
    if race == 'demon':
        h = re.search(r'([a-z ]+?) horns sweeping', rest)
        keys['horns'] = keys['tail'] = '1'
        if h and h.group(1).split(', ')[-1].strip() in LOOK_COLOUR:
            keys['hornCol'] = keys['tailCol'] = LOOK_COLOUR[h.group(1).split(', ')[-1].strip()]
        w = re.search(r'a pair of ([a-z ]+?) bat wings', rest)
        keys['wings'] = '1' if w else '0'
        if w and w.group(1) in LOOK_COLOUR:
            keys['wingCol'] = LOOK_COLOUR[w.group(1)]
    elif race == 'catfolk':
        keys['catEars'] = keys['tail'] = '1'
    c = re.search(r'the main colour is ([a-z ]+?)(?:,|\.)', rest)
    if c and c.group(1) in LOOK_COLOUR:
        keys['top'] = LOOK_COLOUR[c.group(1)]
    cape = re.search(r'with an? ([a-z ]+?) cape\b', rest)
    if cape:
        keys['cape'] = '1'
        if cape.group(1) in LOOK_COLOUR:
            keys['capeCol'] = LOOK_COLOUR[cape.group(1)]
    keys['expression'] = ('smile' if 'easy smile' in rest else 'surprised' if 'wide-eyed' in rest else 'neutral')
    return ';'.join(f'{k}={v}' for k, v in keys.items())


def is_dungeon_log(path):
    if path.lower().endswith('.jsonl'):
        return False
    try:
        head = open(path, encoding='utf-8', errors='replace').read(4096)
    except OSError:
        return False
    return 'NARRATOR:' in head or '# Encounter conversation' in head or '# FLAGGED' in head or \
        'NARRATOR is the LLM' in head


def parse_log(text):
    """[(speaker, text, [events before it])], header lines, index of the flagged message or None"""
    header, out, flagged, below = [], [], None, False
    cur, body, pending, played = None, [], [], []
    def end():
        nonlocal cur, body, pending
        if cur is not None:
            out.append({'who': cur, 'text': '\n'.join(body).strip(), 'events': pending, 'played': []})
            pending = []
        cur, body = None, []
    lines = [l.rstrip('\r') for l in text.split('\n')]
    i = 0
    while i < len(lines):
        ln = lines[i]
        i += 1
        if not below:
            if ln.startswith('# Below:'):
                below = True
            elif ln.startswith('#'):
                header.append(ln)
            elif ln.strip().startswith(('NARRATOR:', 'YOU:')):
                below = True   # a log with no header at all
                i -= 1
            continue
        if ln.startswith('>>>>>>>>>> FLAGGED'):
            end()
            flagged = len(out)
        elif ln.startswith('<<<<<<<<<< END FLAGGED'):
            end()
        elif ln.startswith('How the grammar read it'):
            end()
            while i < len(lines) and not lines[i].startswith('<<<<<<<<<<'):
                m = re.match(r'\s+(\[\d+\] .*)', lines[i])
                if m and '"' not in m.group(1) and out:
                    out[-1]['played'].append(m.group(1).strip())
                i += 1
        elif ln in ('NARRATOR:', 'YOU:'):
            end()
            cur = ln[:-1]
        elif ln.startswith('-- ') and ln.rstrip().endswith('--'):
            end()
            pending.append(ln.strip().strip('-').strip())
        elif cur is not None and (body or ln.strip()):
            body.append(ln)
    end()
    return out, header, flagged


def narration(text):
    """the words outside the speech"""
    return SPEECH.sub(' ', text)


def guess_room(msgs):
    """"# In the room:" for a log whose header is gone: the furniture the narration names"""
    text = ' '.join(narration(m['text']) for m in msgs if m['who'] == 'NARRATOR').lower()
    items = []
    for word, pat in FURNITURE:
        found = re.findall(r'\b(?:(two|three|four|pair of)\s+(?:\w+\s+)?)?(' + pat + r')\b', text)
        if not found:
            continue
        n = max([NUMBER.get(num, 0) for num, _ in found] + [1])
        if n == 1 and any(w.endswith('s') and not w.endswith('ss') for _, w in found) and word != 'treasure chest':
            n = 2
        plural = {'bench': 'benches', 'shelf': 'shelves', 'treasure chest': 'treasure chests'}.get(word, word + 's')
        items.append(f'{["", "a", "two", "three", "four"][min(n, 4)]} {plural if n > 1 else word}')
    if not items:
        return ''
    return ', '.join(items[:-1]) + (' and ' if len(items) > 1 else '') + items[-1]


def guess_people(msgs):
    """[(name, pronoun)] for a log whose header is gone: the names the narration keeps using
    (capitalised, never written in lower case, as "Wren:" before a line or in the actions)"""
    text = '\n'.join(m['text'] for m in msgs if m['who'] == 'NARRATOR')
    plain = narration(text)
    counts = {}
    for w in re.findall(r"\b([A-Z][a-z]{2,})\b(?!')", plain):
        counts[w] = counts.get(w, 0) + 1
    for w in re.findall(r"^\*?([A-Z][a-z]+):", text, re.M):
        counts[w] = counts.get(w, 0) + 3
    for w in re.findall(r"\*([A-Z][a-z]{2,}),? [a-z]", text):   # "*Wren straightens"
        counts[w] = counts.get(w, 0) + 1
    lower = set(re.findall(r'\b[a-z]+\b', plain))
    names = [w for w, c in sorted(counts.items(), key=lambda kv: -kv[1])
             if c >= 2 and w not in NOT_NAMES and w.lower() not in lower]
    people = []
    for name in names[:6]:
        she = he = 0
        last = False
        for sent in re.split(r'(?<=[.!?*])\s+', plain):
            if name in sent:
                she += len(re.findall(r'\b(she|her|hers|herself)\b', sent, re.I))
                he += len(re.findall(r'\b(he|him|his|himself)\b', sent, re.I))
            elif last:   # "Wren hops off the chest. He snickers."
                she += bool(re.match(r'\W*(she|her)\b', sent, re.I))
                he += bool(re.match(r'\W*(he|his)\b', sent, re.I))
            if re.search(r'\w', sent):
                last = name in sent and not any(n in sent for n in names if n != name)
        people.append((name, 'she' if she > he else 'he' if he > she else 'they'))
    return people


def flags_for(log_path, flags_dir, any_time=False):
    """the game's flag reports for this encounter: same day, floor and room, made after it began
    (import_dungeon keeps those of the same run)"""
    m = LOG_NAME.search(os.path.basename(log_path))
    if not m or not flags_dir or not os.path.isdir(flags_dir):
        return []
    found = []
    for f in sorted(glob.glob(os.path.join(flags_dir, '*.txt'))):
        g = LOG_NAME.search(os.path.basename(f))
        if g and g.group(1) == m.group(1) and g.group(3) == m.group(3) and (any_time or g.group(2) >= m.group(2)):
            found.append(f)
    return found


def same_text(a, b):
    return ' '.join(clean(a).split()) == ' '.join(clean(b).split())


def import_dungeon(log_path, out_path, player, names, flags_dir):
    text = open(log_path, encoding='utf-8', errors='replace').read()
    msgs, header, flagged_at = parse_log(text)
    notes = {}    # message index -> [comment lines]
    own = os.path.abspath(log_path)
    reports = [own] if flagged_at is not None else []
    reports += [f for f in flags_for(log_path, flags_dir, flagged_at is not None) if os.path.abspath(f) != own]
    for f in reports:
        ftext = text if f == own else open(f, encoding='utf-8', errors='replace').read()
        fmsgs, fheader, fat = parse_log(ftext)
        # the same room has the same people and furniture, even played again
        if not header and fheader:
            header = [l for l in fheader if not l.startswith(('# FLAGGED', '# Comment:', '# The flagged'))]
        # the same run of the encounter: it opens the same way (a run played again opens anew)
        if not fmsgs or not msgs or not same_text(fmsgs[0]['text'], msgs[0]['text']):
            continue
        if not header and fheader:
            header = [l for l in fheader if not l.startswith(('# FLAGGED', '# Comment:', '# The flagged'))]
        # a flag report holds the conversation up to the flagged message: if the log stops
        # sooner (the recording was stopped), the report has the rest
        if len(fmsgs) > len(msgs):
            msgs.extend(fmsgs[len(msgs):])
        if fat is None or fat >= len(fmsgs):
            continue
        at = next((k for k, m in enumerate(msgs) if same_text(m['text'], fmsgs[fat]['text'])), None)
        if at is None:
            continue
        c = re.search(r'^# Comment: (.*)$', ftext, re.M)
        notes.setdefault(at, []).append('# flagged in the game' + (f': {c.group(1).strip()}' if c else ''))
        if not msgs[at]['played']:
            msgs[at]['played'] = fmsgs[fat]['played']

    rename = renamer(names)
    lines = ['# A dungeon game log, imported by tools/st_chat.py (speech replaced with "-")']
    keep = ('# In the room:', '# The adventurer', '# People:', '# Floor ', '# Look of ')
    # the game writes everyone's description ("# Look of Mira: seed=..."); an older log has only
    # the prose, and the description is guessed from it
    exact = {l[len('# Look of '):].split(':', 1)[0] for l in header if l.startswith('# Look of ')}
    guessed = False
    if header:
        who = None
        simulated = False
        for l in header:
            # a simulated run (dungeon.exe --simulate) says how its adventurer was played, indented
            # as the people are: those lines aren't people
            if l.startswith('# Simulated'):
                simulated = True
                lines.append(l)
                continue
            if simulated and re.match(r'#   \S', l):
                lines.append('# - ' + l[4:])
                continue
            if l.startswith(keep):
                lines.append(re.sub(r'\. Narrator model:.*', '', l))
                a = re.match(r'# The adventurer [^:]*: (.*)', l)
                look = a and 'You' not in exact and look_from_prose(a.group(1), 'You')
                if look:
                    lines.append(f'# Look of You: {look}')
                    guessed = True
            elif re.match(r'#   \S', l):
                lines.append(l)                        # "#   Mira (female, she/her), role"
                who = l[4:].split(' (', 1)[0]
            elif re.match(r'#     looks: ', l):
                # the look as prose, and a description guessed from it
                prose = l.split('looks: ', 1)[1]
                lines.append('#     described: ' + prose.replace('(', '').replace(')', ''))
                look = who and who not in exact and look_from_prose(prose, who)
                if look:
                    lines.append(f'# Look of {who}: {look}')
                    guessed = True
    else:
        room = guess_room(msgs)
        adventurer = None
        if not player:
            # the game's adventurer, as the latest flag report has them
            for f in sorted(glob.glob(os.path.join(flags_dir or '', '*.txt')), reverse=True):
                a = re.search(r'^# The adventurer .*?\b(she/her|he/him|they/them)\b.*?: (.*)$', open(f, encoding='utf-8',
                              errors='replace').read(), re.M)
                if a:
                    player = a.group(1).split('/')[0]
                    adventurer = look_from_prose(a.group(2), 'You')
                    break
        lines.append('# (the log had no header: the room and the people are guessed from the narration)')
        if room:
            lines.append(f'# In the room: {room}')
        lines.append('# The adventurer (the player, "You")' + (f', {PRONOUN[player]}' if player else ''))
        if adventurer:
            lines.append('# (their look as in the latest flag report, guessed from its description)')
            lines.append(f'# Look of You: {adventurer}')
        lines.append('# People:')
        for name, pro in guess_people(msgs):
            lines.append(f'#   {name} (person, {PRONOUN[pro]})')
    if player and header:
        lines = [re.sub(r'^(# The adventurer \(the player, "You"\))[^:]*', r'\1, ' + PRONOUN[player], l)
                 for l in lines]
    if guessed:
        lines.insert(1, '# (each "# Look of" is guessed from the game\'s description of them: about their size and build)')
    lines.append('')
    kept = kept_expectations(out_path)
    for n, m in enumerate(msgs, 1):
        for e in m['events']:
            if not e.startswith('the request failed'):
                lines.append('# game: ' + (e if len(e) < 160 else e[:157] + '...'))
        lines.append(f'-- #{n} {"You (the player)" if m["who"] == "YOU" else "narrator"}')
        body = clean(m['text'])
        if body:
            lines.append(m['who'] + ':')
            lines.append(body)
        lines.extend(notes.get(n - 1, []))
        if m['played'] and notes.get(n - 1):
            lines.append('# what the game played then:')
            lines.extend('#   ' + c for c in m['played'])
        lines.extend(kept.get(n, []))
        lines.append('')
    out = rename('\n'.join(lines))
    os.makedirs(os.path.dirname(out_path) or '.', exist_ok=True)
    with open(out_path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(out)
    held = sum(len(v) for v in kept.values())
    shown = os.path.relpath(out_path)
    print(f'{os.path.abspath(out_path) if shown.startswith("..") else shown}: {len(msgs)} messages, '
          f'{sum(len(v) for v in notes.values())} flags, {held} expectations kept'
          + ('' if header else ' (no header: cast and room guessed, check them)'))


def default_dungeon_case(log_path):
    stem = os.path.splitext(os.path.basename(log_path))[0]
    stem = re.sub(r'_msg\d+$', '', stem)
    return os.path.join(LOCAL, 'dungeon-' + re.sub(r'[^A-Za-z0-9_-]+', '_', stem).strip('_').lower() + '.txt')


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


def read_pairs(path):
    """{case: [text...]} from a file of 'case<tab>text' lines"""
    d = {}
    if os.path.exists(path):
        for ln in open(path, encoding='utf-8'):
            k, tab, v = ln.rstrip('\n').partition('\t')
            if tab:
                d.setdefault(k, []).append(v)
    return d


def write_pairs(path, d):
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        for k in sorted(d):
            f.writelines(f'{k}\t{v}\n' for v in d[k])


def expectation(fail):
    """'#8: ? Mira near William' of a FAIL line (without the case's name and what it was instead)"""
    m = re.search(r'(#\d+: \? .*?)(?:  \(.*)?$', fail)
    return m.group(1) if m else fail


def run(paths, record, verbose, lower=False):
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
    rows, bad, below = [], 0, 0
    minimum, failing = read_pairs(MINIMUM), read_pairs(FAILS)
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
        base = os.path.basename(p)
        most = int(minimum.get(base, ['0'])[0])
        if s['held'] < most and not lower:
            below += 1
            print(f'    BELOW ITS MINIMUM: {most} held once')
        was = failing.get(base)
        for f in s['fails']:
            new = was is not None and expectation(f) not in was
            if verbose or new:
                print(('    NEWLY ' if new else '    ') + f)
        if s['checks']:
            minimum[base] = [str(s['held'] if lower else max(most, s['held']))]
            failing[base] = [expectation(f) for f in s['fails']] or ['']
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
        write_pairs(MINIMUM, minimum)
        write_pairs(FAILS, failing)
        print(f'(added to {os.path.relpath(HISTORY)}, bonneteer {state})')
    return 1 if bad or below else 0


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

def run_viewer(args, shot):
    rc = subprocess.call(args, cwd=ROOT)
    if shot:
        # (raylib saves a screenshot under its name alone, in the folder it was started in)
        made, want = os.path.join(ROOT, os.path.basename(shot[0])), os.path.abspath(shot[0])
        if os.path.exists(made) and made != want:
            os.replace(made, want)
        print(want if os.path.exists(want) else 'no screenshot was made')
    return rc


def view(chat_path, player, people, start, fixes, mute, shot=None):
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
    if shot:
        args += ['--screenshot', os.path.basename(shot[0]), '--after', str(shot[1])]
    print('room:', spec, f'({setup["scene"]})')
    print('flags raised in this chat (the window marks those messages "flagged"):')
    n = 0
    for r in messages(read_rows(chat_path)):
        n += 1
        flag = (r.get('extra') or {}).get('bonneteer_flag')
        if flag:
            print(f'  #{n}: {flag_comment(setup["flags_dir"], flag) or flag.get("file", "")}')
    sys.stdout.flush()
    return run_viewer(args, shot)


def case_setup(text):
    """who's in the room of a case (or a game's log), as stage_test reads its header: the viewer's
    --setup, --looks (a line per person, in that order), --room and --scene"""
    player = 'You player they aliases=adventurer|the_adventurer'
    people, looks, room, scene = [], {}, None, None
    for l in text.split('\n'):
        l = l.rstrip('\r ')
        if l.startswith(('NARRATOR:', 'YOU:', '-- #')):
            break
        p = re.match(r'# The player: (.+?) \((.*)\)', l)
        a = re.match(r'# The adventurer.*?\b(she|he|they)/', l)
        n = re.match(r'#   (\S[^(]*?) \(([^)]*)\)(?:, (.*))?$', l)
        if p:
            pro = re.search(r'\b(she|he|they)/', p.group(2))
            player = f'{p.group(1).replace(" ", "_")} player {pro.group(1) if pro else "they"}'
        elif a:
            player = f'You player {a.group(1)} aliases=adventurer|the_adventurer'
        elif n:
            pro = re.search(r'\b(she|he|they)/', n.group(2))
            role = (n.group(3) or '').strip().replace(' ', '_')
            people.append(f'{n.group(1).replace(" ", "_")} {pro.group(1) if pro else "they"}'
                          + (f' aliases={role}|the_{role}' if role else ''))
        elif l.startswith('# Look of '):
            who, look = l[len('# Look of '):].split(': ', 1)
            looks[who.replace(' ', '_').lower()] = look.replace('|', ' ')
        elif l.startswith('# In the room: '):
            room = l[len('# In the room: '):].strip()
        elif l.startswith('# Scene: '):
            scene = l[len('# Scene: '):].strip()
    cast = [player] + people
    names = [c.split()[0].lower() for c in cast]
    return '; '.join(cast), [looks.get(n, '') for n in names], room, scene


def view_log(path, start, mute, shot=None):
    """a game's log, or a case (a dungeon game's or any other stage_test case), in the viewer"""
    text = open(path, encoding='utf-8', errors='replace').read()
    case = text
    if '\n-- #' not in text and not text.startswith('-- #'):
        # a log of the game's: its header as the import reads it (the looks guessed from the prose,
        # a flag report's header for a log without one), and the flags of the same run
        tmp = os.path.join(tempfile.mkdtemp(prefix='st_chat_view_'), 'case.txt')
        import_dungeon(path, tmp, None, [], DUNGEON_FLAGS)
        case = open(tmp, encoding='utf-8').read()
    spec, looks, room, scene = case_setup(case)
    args = [tool('bonneteer_viewer'), '--chat', os.path.abspath(path), '--setup', spec, '--from', str(start)]
    if scene and scene != 'room':
        args += ['--scene', scene]
    elif room != 'the demo room':
        args += ['--room', room or '']    # (none: stage_test's own room)
    if any(looks):
        args += ['--looks', '|'.join(looks)]
    if mute:
        args.append('--mute')
    if shot:
        args += ['--screenshot', os.path.basename(shot[0]), '--after', str(shot[1])]
    print('room:', spec, f'({scene or room or "the default room"})')
    flags = [(int(m.group(1)), m.group(2)) for m in
             re.finditer(r'^-- #(\d+)[^\n]*\n(?:(?!-- #)[^\n]*\n)*?# flagged in [^:\n]*:? ?([^\n]*)', case, re.M)]
    if flags:
        print('flagged (the window marks those messages "flagged"):')
        for n, c in flags:
            print(f'  #{n}: {c}')
    sys.stdout.flush()
    return run_viewer(args, shot)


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
    imp.add_argument('--flags', default=DUNGEON_FLAGS,
                     help="a dungeon log: where the game saved its flags (default the game's build/logs/flags)")
    r = sub.add_parser('run', help='play the cases and score them')
    r.add_argument('cases', nargs='*', help='the cases (default tests/chats/*.txt and tests/chats/local/*.txt)')
    r.add_argument('--no-record', action='store_true', help="don't add this run to the history")
    r.add_argument('--fails', action='store_true', help='list the expectations that fail')
    r.add_argument('--lower', action='store_true',
                   help='let the minimums go down to what holds now (after taking out expectations that were wrong)')
    h = sub.add_parser('history', help='how the cases scored, run by run')
    h.add_argument('cases', nargs='*')
    h.add_argument('--last', type=int, default=20, help='this many runs of each (default 20)')
    v = sub.add_parser('view', help="play a chat, a game's log or a case through in bonneteer's viewer, to watch")
    v.add_argument('chat', help="a SillyTavern chat (.jsonl), a dungeon game's log or flag report, or a case (.txt)")
    v.add_argument('--from', dest='start', type=int, default=1, help='start at this message')
    v.add_argument('--fixes', action='store_true', help='also play what was put right by hand')
    v.add_argument('--mute', action='store_true', help='no voices')
    v.add_argument('--player', help='the player and their pronoun: "Dorian he"')
    v.add_argument('--people', action='append', default=[], help='someone else in the room: "Wren she" (repeat)')
    v.add_argument('--screenshot', metavar='FILE', help='no window: a picture after --after seconds, then quit')
    v.add_argument('--after', type=float, default=3.0, help='seconds before the --screenshot (default 3)')
    a = ap.parse_args()
    shot = (a.screenshot, a.after) if getattr(a, 'screenshot', None) else None
    if a.cmd == 'import' and is_dungeon_log(a.chat):
        pro = (a.player or '').split()[-1:] or [None]
        if pro[0] is not None and pro[0] not in PRONOUN:
            sys.exit('--player: for a dungeon log give the pronoun of the adventurer ("he", "she" or "they")')
        import_dungeon(a.chat, a.out or default_dungeon_case(a.chat), pro[0], a.name, a.flags)
    elif a.cmd == 'import':
        import_chat(a.chat, a.out or default_case(a.chat), person(a.player) if a.player else None,
                    [person(p) for p in a.people], a.name)
    elif a.cmd == 'run':
        sys.exit(run(a.cases, not a.no_record, a.fails, a.lower))
    elif a.cmd == 'history':
        sys.exit(history(a.cases, a.last))
    elif a.cmd == 'view' and not a.chat.lower().endswith('.jsonl'):
        sys.exit(view_log(a.chat, a.start, a.mute, shot))
    else:
        sys.exit(view(a.chat, person(a.player) if a.player else None, [person(p) for p in a.people], a.start,
                      a.fixes, a.mute, shot))


if __name__ == '__main__':
    main()
