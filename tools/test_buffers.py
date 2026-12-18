"""Check that no fixed-size text buffer in the exporter can be overrun - because overrunning one
takes Automation down with it.

    python test_buffers.py

WHY. Crashed 2026-09-26, on the first export after the suspension work: the report line that
describes the swinging suspension was 230 characters of sentence formatted into a 220-character
buffer. The `_s` functions do not cut a line that is too long. swprintf_s, sprintf_s, strcpy_s,
strcat_s and their wide twins call the invalid-parameter handler instead, and inside Automation that
is "SECURE CRT: Invalid parameter detected" and the whole game closing - for a line of a text report
nobody reads during the export.

Nothing offline could catch it, because the report is only written inside Automation. So this reads
the source instead: every formatted write and every literal copy into a buffer of fixed size,
measured at its worst - every number at its widest - against the room it is given. A call that asks
for truncation (`_snwprintf_s(buf, _TRUNCATE, ...)`, `strncat_s(..., _TRUNCATE)`) cannot overrun and
is not counted.

The measure is deliberately pessimistic. A float is allowed sixteen characters and an unsigned ten,
so a line that fails here may never have failed in the game; the fix is the same either way - more
room, or _TRUNCATE - and it costs nothing.
"""
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter')
SDK = os.path.join(HERE, os.pardir, 'acExporter', 'Include', 'AuCarExport.h')

SOURCES = ('ExportManager.cpp', 'Kn5Writer.cpp', 'dllmain.cpp')
HEADERS = ('ExportManager.h', 'Kn5Writer.h')

#: the widest each conversion can print, for numbers a car can plausibly produce - and then some
WIDTH = {'d': 11, 'i': 11, 'u': 10, 'x': 8, 'X': 8, 'c': 1, 'f': 16, 'g': 14, 'e': 14, 'p': 18}
LONG = 20

SPEC = re.compile(r'%([-+ #0]*)(\d*)(?:\.(\d+))?(ll|l|z|h|I64)?([diuxXcsSfgeEp%])')
LITERAL = re.compile(r'L?"((?:[^"\\]|\\.)*)"')
RUN = re.compile(r'(?:L?"(?:[^"\\]|\\.)*"\s*)+')


def printed_width(fmt):
    """The most characters a format can produce, and how many %s it holds (their length unknown)."""
    fmt = re.sub(r'\\.', 'x', fmt)
    total, strings, pos = 0, 0, 0
    for s in SPEC.finditer(fmt):
        total += s.start() - pos
        pos = s.end()
        conv, size, precision = s.group(5), s.group(4) or '', s.group(3)
        if conv == '%':
            total += 1
        elif conv in 'sS':
            strings += 1
            total += int(precision) if precision else 0
        else:
            total += max(LONG if size else WIDTH.get(conv, 16), int(s.group(2) or 0))
    return total + len(fmt) - pos, strings


def call_args(src, at):
    """The text between a call's opening parenthesis (at `at`) and its matching close."""
    depth, i, n = 0, at, len(src)
    while i < n:
        ch = src[i]
        if ch == '"':
            i += 1
            while i < n and src[i] != '"':
                i += 2 if src[i] == '\\' else 1
        elif ch == '(':
            depth += 1
        elif ch == ')':
            depth -= 1
            if depth == 0:
                return src[at + 1:i]
        i += 1
    return ''


def top_level_split(args):
    """A call's arguments, split on the commas that are not inside brackets or strings."""
    parts, depth, start, i, n = [], 0, 0, 0, len(args)
    while i < n:
        ch = args[i]
        if ch == '"':
            i += 1
            while i < n and args[i] != '"':
                i += 2 if args[i] == '\\' else 1
        elif ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
        elif ch == ',' and depth == 0:
            parts.append(args[start:i])
            start = i + 1
        i += 1
    parts.append(args[start:])
    return parts


def field_sizes():
    """Sizes of the fixed text fields declared in headers: `char maskSource[16]` and the SDK's
    `TCHAR Label[LABEL_STRING_LENGTH + 1]`."""
    sizes = {}
    texts = [io.open(os.path.join(SRC, h), encoding='utf-8-sig').read() for h in HEADERS]
    if os.path.exists(SDK):
        texts.append(io.open(SDK, encoding='utf-8-sig', errors='replace').read())
    for text in texts:
        consts = {m.group(1): int(m.group(2)) for m in
                  re.finditer(r'const(?:expr)?\s+unsigned\s+int\s+(\w+)\s*=\s*(\d+)\s*;', text)}
        for m in re.finditer(r'\b(?:TCHAR|wchar_t|char)\s+(\w+)\[(\w+)\s*(?:\+\s*(\d+))?\]', text):
            base = int(m.group(2)) if m.group(2).isdigit() else consts.get(m.group(2))
            if base is not None:
                sizes[m.group(1)] = base + int(m.group(3) or 0)
    return sizes


def audit(src, fields):
    """Every overrunnable write in one source: (line, buffer, room, need, what)."""
    decls = [(m.start(), m.group(1), int(m.group(2)))
             for m in re.finditer(r'\b(?:wchar_t|char|TCHAR)\s+(\w+)\[(\d+)\]\s*;', src)]
    found = []

    def room_of(target, at):
        name = re.findall(r'(\w+)\s*$', target.strip())
        if not name:
            return None, None
        name = name[0]
        local = [d for d in decls if d[1] == name and d[0] < at]
        if local:
            return name, local[-1][2]
        return name, fields.get(name)

    for m in re.finditer(r'\b(swprintf_s|sprintf_s|wcscpy_s|strcpy_s|wcscat_s|strcat_s)\s*\(', src):
        args = call_args(src, m.end() - 1)
        parts = top_level_split(args)
        if len(parts) < 2:
            continue
        target, rest = parts[0], ','.join(parts[1:])

        #Three-argument copies carry their own runtime size; nothing to measure here
        if m.group(1) in ('wcscpy_s', 'strcpy_s', 'wcscat_s', 'strcat_s') and len(parts) != 2:
            continue

        name, room = room_of(target, m.start())
        if room is None:
            continue

        line = src.count('\n', 0, m.start()) + 1

        if m.group(1) in ('swprintf_s', 'sprintf_s'):
            run = RUN.match(rest.strip())
            if not run:
                continue
            fmt = ''.join(LITERAL.findall(run.group(0)))
            need, strings = printed_width(fmt)
            found.append((line, name, room, need + 1, strings, fmt[:70]))
        else:
            #A copy: every literal the source can be - both arms of a ternary - must fit
            for run in RUN.finditer(rest):
                text = re.sub(r'\\.', 'x', ''.join(LITERAL.findall(run.group(0))))
                found.append((line, name, room, len(text) + 1, 0, text[:70]))
    return found


def main():
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    fields = field_sizes()

    print('the detector, on the line that crashed')

    crashed = '''
            wchar_t swinging[220];
            swprintf_s(swinging,
                L"  suspension that swings with the wheel: %u corner(s), %u chunk(s), "
                L"turned about each corner's own inboard edge by extension/suspension.lua; "
                L"the shortest arc is %.2f m, and anything reaching across the car - the "
                L"anti-roll bar - stays on the body\\n",
                m_SuspArmCorners, m_SuspArmParts, m_SuspArmReachMin);
    '''
    caught = [f for f in audit(crashed, fields) if f[3] > f[2]]
    check(len(caught) == 1, 'the 2026-09-26 crash is caught (%s)'
          % ('needs %d of %d' % (caught[0][3], caught[0][2]) if caught else 'MISSED'))

    fixed = crashed.replace('swinging[220]', 'swinging[512]').replace(
        'swprintf_s(swinging,', '_snwprintf_s(swinging, _TRUNCATE,')
    check(not audit(fixed, fields), 'and the truncating form is not counted - it cannot overrun')

    copy = 'char tag[8];\nstrcpy_s(tag, flag ? "short" : "far too long");\n'
    check(sum(1 for f in audit(copy, fields) if f[3] > f[2]) == 1,
          'a copy is measured on both arms of a ternary')
    check(fields.get('maskSource') == 16 and fields.get('Label') == 64,
          'header fields are sized from their declarations (maskSource %s, SDK Label %s)'
          % (fields.get('maskSource'), fields.get('Label')))

    print()
    print('every fixed buffer in the exporter')

    total = 0
    for fn in SOURCES:
        src = io.open(os.path.join(SRC, fn), encoding='utf-8-sig').read()
        writes = audit(src, fields)
        total += len(writes)
        over = [w for w in writes if w[3] > w[2]]
        for line, name, room, need, strings, text in over:
            print('     %s:%d  %s[%d] can be asked for %d%s: %s'
                  % (fn, line, name, room, need, ' plus %d %%s' % strings if strings else '', text))
        check(not over, '%s: %d writes, none can overrun' % (fn, len(writes)))

    check(total > 60, 'and the scan is actually finding them (%d in all)' % total)

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
