#!/usr/bin/env python3
# The interface's language table against the code that asks for its texts (lang.h):
# every text the code holds in Russian must have all four languages, no key twice
# (the same words for two different things can only be translated one way), and
# no %-conversion may be lost. Run by ctest ("language_table"); takes the source
# tree as its argument, or finds it from this file.
import os
import re
import sys

_SCRIPT = os.path.abspath(__file__)
if '\\' in _SCRIPT and os.sep != '\\':
    _SCRIPT = _SCRIPT.replace('\\', os.sep)
HERE = os.path.dirname(_SCRIPT)


def decode(literal):
    """The bytes of a C string literal, as the compiler reads them."""
    out = bytearray()
    i = 0
    while i < len(literal):
        c = literal[i]
        if c != '\\':
            out.extend(c.encode('utf-8'))
            i += 1
            continue
        i += 1
        if i >= len(literal):
            break
        e = literal[i]
        if e == 'x':
            j = i + 1
            while j < len(literal) and literal[j] in '0123456789abcdefABCDEF':
                j += 1
            if j == i + 1:
                out.extend(b'\\x')
            else:
                out.append(int(literal[i + 1:j], 16) & 0xFF)
            i = j
        elif e in '01234567':
            j = i
            while j < len(literal) and j < i + 3 and literal[j] in '01234567':
                j += 1
            out.append(int(literal[i:j], 8) & 0xFF)
            i = j
        else:
            escapes = {'n': 10, 't': 9, 'r': 13, '\\': 92, '"': 34, "'": 39, '0': 0}
            out.append(escapes.get(e, ord(e)))
            i += 1
    return out.decode('utf-8', 'replace')


def without_comments(source):
    """The source with // and comments blanked, string literals untouched (offsets stay)."""
    out = list(source)
    i, n = 0, len(source)
    while i < n:
        c = source[i]
        if c in '"\'':
            quote = c
            i += 1
            while i < n:
                if source[i] == '\\':
                    i += 2
                    continue
                if source[i] == quote:
                    i += 1
                    break
                i += 1
        elif c == '/' and i + 1 < n and source[i + 1] == '/':
            while i < n and source[i] != '\n':
                out[i] = ' '
                i += 1
        elif c == '/' and i + 1 < n and source[i + 1] == '*':
            out[i] = out[i + 1] = ' '
            i += 2
            while i + 1 < n and not (source[i] == '*' and source[i + 1] == '/'):
                if source[i] != '\n':
                    out[i] = ' '
                i += 1
            if i + 1 < n:
                out[i] = out[i + 1] = ' '
            i += 2
        else:
            i += 1
    return ''.join(out)


ROW = re.compile(
    r'\{\{("(?:[^"\\]|\\.)*")\s*,\s*("(?:[^"\\]|\\.)*")\s*,\s*'
    r'("(?:[^"\\]|\\.)*")\s*,\s*("(?:[^"\\]|\\.)*")\}\}')
LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')
CYRILLIC = re.compile(r'[\u0400-\u04FF]')
CONVERSION = re.compile(r'%(?:%|[-+ #0-9.*]*[sdliufxX])')


def conversions(text):
    return CONVERSION.findall(text)


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(HERE)
    engine = os.path.join(root, 'engine')
    problems = []

    table = open(os.path.join(engine, 'lang_table.inc'), encoding='utf-8').read()
    keys = {}
    for m in ROW.finditer(table):
        row = [decode(m.group(i)[1:-1]) for i in range(1, 5)]
        key = row[0]
        if key in keys:
            problems.append('key twice in the table: %r' % key)
            continue
        keys[key] = row
        for lang, text in zip(('Russian', 'English', 'Polish', 'German'), row):
            if not text:
                problems.append('no %s text for %r' % (lang, key))
        for lang, text in zip(('English', 'Polish', 'German'), row[1:]):
            if text and conversions(text) != conversions(key):
                problems.append('%s text of %r loses a %%-conversion: %r' % (lang, key, text))

    files = sorted(f for f in os.listdir(engine) if f.endswith(('.cpp', '.h')))
    for name in files:
        if name == 'lang_table.inc':
            continue
        path = os.path.join(engine, name)
        lines = without_comments(open(path, encoding='utf-8').read()).split('\n')
        for number, line in enumerate(lines, 1):
            for m in LITERAL.finditer(line):
                text = decode(m.group(1))
                if not CYRILLIC.search(text) or text in keys:
                    continue
                problems.append('%s:%d: no translation for %r' % (name, number, text))

    if problems:
        for p in problems:
            print(p)
        print('%d problem%s in the language table' % (len(problems), '' if len(problems) == 1 else 's'))
        return 1
    print('language table: %d texts, all four languages, every text in the code' % len(keys))
    return 0


if __name__ == '__main__':
    sys.exit(main())
