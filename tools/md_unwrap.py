"""Join hard-wrapped Markdown lines, so each paragraph and list item is one line.

    python tools/md_unwrap.py FILE...          # rewrite the files in place
    python tools/md_unwrap.py --check FILE...  # list the files that would change

The viewer wraps the text; a newline in the middle of a sentence only makes diffs noisier. Code
blocks, tables, HTML, headings and hard breaks (two trailing spaces or a backslash) are left alone,
and nothing is joined that would render differently. tools/coverage.py runs docs/COVERAGE.md
through this before writing it.
"""
import re
import sys

FENCE = re.compile(r'^\s*(```|~~~)')
LIST = re.compile(r'^(\s*)([-*+]|\d+[.)])(\s+)')
BREAKS_BLOCK = re.compile(r'^\s*(#{1,6}(\s|$)|\||<|>|([-*_])(\s*\3){2,}\s*$)')


def starts_block(line):
    """True if this line can't be the continuation of a paragraph above it."""
    return not line.strip() or FENCE.match(line) or LIST.match(line) or BREAKS_BLOCK.match(line)


def hard_break(line):
    return line.endswith('  ') or line.endswith('\\')


def unwrap(text):
    lines = text.split('\n')
    out, i = [], 0
    while i < len(lines):
        line = lines[i]
        if FENCE.match(line):                       # copy a fenced block as it is
            mark = FENCE.match(line).group(1)
            out.append(line)
            i += 1
            while i < len(lines):
                out.append(lines[i])
                i += 1
                if lines[i - 1].strip().startswith(mark):
                    break
            continue
        if line.lstrip().startswith('>'):           # a block quote: unwrap what's inside it
            j = i
            while j < len(lines) and lines[j].lstrip().startswith('>'):
                j += 1
            pre = re.match(r'^\s*>\s?', line).group(0)
            inner = [re.sub(r'^\s*>\s?', '', l) for l in lines[i:j]]
            out += [(pre + l).rstrip() if l else pre.rstrip() for l in unwrap('\n'.join(inner)).split('\n')]
            i = j
            continue
        if (not line.strip() or BREAKS_BLOCK.match(line) or
                (line.startswith('    ') and (not out or not out[-1].strip()))):  # indented code
            out.append(line)
            i += 1
            continue
        cur = line                                  # a paragraph or a list item: join its lines
        i += 1
        while i < len(lines) and not starts_block(lines[i]) and not hard_break(cur):
            cur = cur.rstrip() + ' ' + lines[i].strip()
            i += 1
        out.append(cur)
    return '\n'.join(out)


def main(argv):
    check = '--check' in argv
    changed = []
    for path in [a for a in argv if a != '--check']:
        text = open(path, encoding='utf-8').read()
        new = unwrap(text)
        if new != text:
            changed.append(path)
            if not check:
                open(path, 'w', encoding='utf-8', newline='\n').write(new)
    for p in changed:
        print(('would change ' if check else 'unwrapped ') + p)
    return 1 if check and changed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
