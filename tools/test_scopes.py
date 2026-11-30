"""Find variables read outside the function that declares them.

    python test_scopes.py

WHY. Lua does not complain about reading an undefined global - it hands back nil - so a name
that belongs to another function's scope fails silently and every lookup through it returns
nil too. That is not a typo class of bug; it reads as working code and produces a plausible
wrong answer.

It cost a round trip: the aspiration block read `engineModel`, a local belonging to a
function four thousand lines earlier, so a supercharged car came back with its charger
unnamed and was called a turbo. The same export had already written the supercharger's own
LAG_UP in engine.ini, from the same data, in a scope where the name did exist.

The scan is deliberately blunt - top-level functions only, and it looks for names declared
local SOMEWHERE ELSE and used HERE without being declared or assigned here. That is exactly
the shape of the bug and keeps the false-positive rate low enough to be worth reading.
"""
import io
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

#: Lua's own, plus what Automation and this file put in the global namespace.
KNOWN = set('''
_G _VERSION assert collectgarbage dofile error getmetatable ipairs load loadfile loadstring
next pairs pcall print rawequal rawget rawlen rawset require select setmetatable tonumber
tostring type unpack xpcall coroutine debug io math os package string table bit jit
CACExporter AutomationExport Data Files GameVersion ExporterVersion
'''.split())

FUNC = re.compile(r'^(?:local\s+)?function\s+([\w.:]+)\s*\(')
LOCAL = re.compile(r'\blocal\s+(?:function\s+)?([\w, ]+?)\s*(?:=|$|\))')
WORD = re.compile(r'\b([A-Za-z_]\w*)\b')
#: a name straight after a dot or colon is a field, not a variable
FIELD = re.compile(r'[.:]\s*[A-Za-z_]\w*')


def blocks(lines):
    """Top-level functions as (name, first line, last line)."""
    out = []
    start = name = None

    for i, line in enumerate(lines):
        found = FUNC.match(line)

        if found and start is None:
            start, name = i, found.group(1)
        elif start is not None and line.strip() == 'end' and not line.startswith(('	', '  ')):
            out.append((name, start, i))
            start = name = None

    return out


#: Comments and strings are not code. This file is heavily commented in prose that uses the
#: same words as its variables - "peak", "rpm", "torque", "width" - so scanning them produced
#: twenty-two confident reports about a function that does nothing of the kind.
#: ONE LEFT-TO-RIGHT PASS. Stripping comments first and strings second corrupts the file:
#: this exporter contains string.format(" -- WARNING: geometry gives %.2f L ...") and the
#: `--` inside that STRING was read as a comment, which ate to end of line, left the opening
#: quote unbalanced, and desynchronised every string after it. Whichever token opens first
#: wins, which is what a lexer does and what two regex passes cannot express.
TOKEN = re.compile(r'''--\[\[|--|"|'|\[\[''')


def code_only(text):
    out = []
    i = 0

    while True:
        found = TOKEN.search(text, i)

        if not found:
            out.append(text[i:])
            break

        out.append(text[i:found.start()])
        kind = found.group(0)
        j = found.end()

        if kind == '--':
            end = text.find('\n', j)
            i = len(text) if end < 0 else end
        elif kind in ('--[[', '[['):
            end = text.find(']]', j)
            i = len(text) if end < 0 else end + 2
        else:
            #: a quoted string, honouring backslash escapes
            while j < len(text):
                if text[j] == '\\':
                    j += 2
                    continue
                if text[j] == kind or text[j] == '\n':
                    j += 1
                    break
                j += 1
            i = j

        out.append(' ')

    return ''.join(out)


def names_in(text):
    return set(WORD.findall(FIELD.sub(' ', code_only(text))))


def declared_in(text):
    out = set()
    for chunk in LOCAL.findall(text):
        for part in chunk.split(','):
            part = part.strip()
            if part:
                out.add(part)
    return out


def check_order(lines, funcs):
    """File-level helpers must be DECLARED before anything calls them.

    A different fault to the one above and it slips through it: `local function ToeOut` is a
    perfectly good file-level local, so nothing is read out of another function's scope - but
    a call SITTING ABOVE the declaration sees the name as an unassigned global, which is nil.
    Lua then fails on the call rather than the lookup, at export time, on one setting.

    That is exactly what happened: a toe converter was added next to related code a thousand
    lines below the two places that call it, and the scope check above passed it happily.
    """
    declared = {}

    for i, line in enumerate(lines):
        found = re.match(r'local\s+function\s+(\w+)\s*\(', line)

        if found and found.group(1) not in declared:
            declared[found.group(1)] = i

    bad = 0

    for name, at in sorted(declared.items(), key=lambda kv: kv[1]):
        for i, line in enumerate(lines[:at]):
            if line.lstrip().startswith('--'):
                continue

            #: a call, not the declaration and not a mention in a string
            if re.search(r'(?<![\w.:])%s\s*\(' % re.escape(name), code_only(line)):
                print('FAIL  %s:%d  %s() is called here but not declared until line %d'
                      % (os.path.basename(LUA), i + 1, name, at + 1))
                bad += 1
                break

    return bad


def main():
    lines = io.open(LUA, encoding='utf-8').read().splitlines()
    funcs = blocks(lines)

    if not funcs:
        print('FAIL: no functions parsed - the scan is broken, not the file')
        return 1

    bodies = {}
    for name, a, b in funcs:
        bodies[(name, a)] = '\n'.join(lines[a:b + 1])

    #: every name declared local anywhere, and where
    owner = {}
    for key, text in bodies.items():
        for declared in declared_in(code_only(text)):
            owner.setdefault(declared, []).append(key[0])

    #: names assigned at the top level are effectively globals of this file
    top = set()
    inside = 0
    for line in lines:
        if FUNC.match(line):
            inside += 1
        elif line.strip() == 'end' and not line.startswith(('	', '  ')) and inside:
            inside -= 1
        elif not inside:
            found = re.match(r'\s*(?:local\s+)?([A-Za-z_]\w*)\s*=', line)
            if found:
                top.add(found.group(1))

    bad = 0

    for (name, start), text in sorted(bodies.items(), key=lambda kv: kv[0][1]):
        text = code_only(text)
        here = declared_in(text)

        #: SPLIT THE LISTS. These were captured whole - "_, holder" as one name - so every
        #: loop variable after the first, and every parameter after the first, looked
        #: undeclared. That was all nine of the remaining reports.
        def each(pattern):
            out = set()
            for chunk in re.findall(pattern, text):
                for part in chunk.split(','):
                    part = part.strip()
                    if part:
                        out.add(part)
            return out

        #: parameters of EVERY function in the body, not just the outer one - nested
        #: `local function DumpValue(path, value, depth)` declares three names too
        here |= each(r'function\s*[\w.:]*\s*\(([^)]*)\)')
        here |= each(r'\bfor\s+([\w, ]+?)\s*(?:=|\bin\b)')

        #: keys in a table constructor are fields, not variables: `{ width = frontWidth }`
        #: says nothing about a variable called width
        here |= each(r'[{,]\s*([A-Za-z_]\w*)\s*=[^=]')

        for used in sorted(names_in(text)):
            if used in here or used in KNOWN or used in top:
                continue
            if used not in owner:
                continue
            elsewhere = [o for o in owner[used] if o != name]
            if not elsewhere:
                continue

            line_no = start + 1
            for offset, line in enumerate(text.splitlines()):
                if re.search(r'\b%s\b' % re.escape(used), FIELD.sub(' ', line)):
                    line_no = start + offset + 1
                    break

            print('FAIL  %s:%d  %s() reads %r, which is a local of %s()'
                  % (os.path.basename(LUA), line_no, name, used, elsewhere[0]))
            bad += 1

    bad += check_order(lines, funcs)

    print('\n%d top-level functions scanned' % len(funcs))
    print('%s' % ('FAILED' if bad else
                  'no variable is read outside the scope that owns it, or before it exists'))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
