"""What engine-sim's own multi-bank engines actually declare, structurally.

    python vgeometry.py

Deriving V-engine geometry from first principles has now failed twice, both times producing
an engine that would not run. The relationship between a rod journal's angle, the bank angle
and the ignition timing did not reproduce when worked out from the GM LS, so this stops
guessing and reads the stock engines instead - they are known to run, and there are six of
them across V6, V8, V10, V12 and boxer four.

What matters, and what the failed attempts got wrong:

  - a vee has cylinders/banks JOURNALS, not one per cylinder. Two rods share each crankpin.
  - the firing order is carried by the IGNITION WIRING, not by the journal angles.
  - the cam lobes must agree with whatever the crank and wiring do between them.

So all of it is extracted together: which journal each cylinder sits on, which bank, which
wire, when that wire fires, and where the cam lobes are. A template can then be lifted whole
rather than reasoned about.
"""
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import localpaths  # noqa: E402

ENGINES = os.path.join(localpaths.ENGINE_SIM, 'assets', 'engines')


def strip_comments(text):
    return '\n'.join(line.split('//')[0] for line in text.splitlines())


def parse(path):
    src = strip_comments(open(path, encoding='utf-8', errors='ignore').read())

    out = {
        'journals': re.findall(r'rod_journal\s+(\w+)\s*\(\s*angle:\s*([-\w\s./*]+?)\s*\)', src),
        'banks': re.findall(r'cylinder_bank\s+(\w+)\s*\(\s*\w+\s*,\s*angle:\s*([^)]+?)\s*\)', src),
        'cylinders': [],
        'wiring': re.findall(r'connect_wire\(\s*wires\.(\w+)\s*,\s*([^)]+?)\)', src),
        'lobes': re.findall(r'add_lobe\(([^)]+)\)', src),
    }

    #: BALANCED SCANNING, not a regex. An add_cylinder body contains nested calls -
    #: piston(piston_params, blowby: k_28inH2O(0.1)) - so a lazy match to the first closing
    #: bracket stops inside them and silently drops cylinders. The first version of this
    #: reported a boxer FOUR as having three, which is exactly the sort of quiet wrongness
    #: that has already cost two recording sessions.
    bank = None
    i = 0

    while i < len(src):
        #: a bank identifier alone on a line begins the chain of cylinders attached to it
        m = re.compile(r'^[ 	]*(b\d+)[ 	]*$', re.M).match(src, i)

        if m:
            bank = m.group(1)
            i = m.end()
            continue

        if src.startswith('.add_cylinder(', i):
            depth, j = 0, i + len('.add_cylinder(') - 1

            while j < len(src):
                if src[j] == '(':
                    depth += 1
                elif src[j] == ')':
                    depth -= 1
                    if depth == 0:
                        break
                j += 1

            body = src[i + len('.add_cylinder('):j]
            out['cylinders'].append({
                'bank': bank,
                'journal': (re.search(r'rod_journal:\s*(\w+)', body) or [None, '?'])[1],
                'wire': (re.search(r'ignition_wire:\s*wires\.(\w+)', body) or [None, '?'])[1],
                'exhaust': (re.search(r'exhaust_system:\s*(\w+)', body) or [None, '?'])[1],
            })
            i = j + 1
            continue

        i += 1

    return out


def show(name, g):
    ncyl = len(g['cylinders'])
    print('=' * 78)
    print('%s   %d cylinders, %d banks, %d journals'
          % (name, ncyl, len(g['banks']), len(g['journals'])))

    print('  banks     ' + '   '.join('%s @ %s' % (n, a.strip()) for n, a in g['banks']))
    print('  journals  ' + '   '.join('%s @ %s' % (n, a.strip()) for n, a in g['journals']))

    if g['cylinders']:
        print('  cylinder -> bank / journal / wire / exhaust')
        for i, c in enumerate(g['cylinders'], 1):
            print('     %2d      %-4s %-5s %-7s %s'
                  % (i, c['bank'], c['journal'], c['wire'], c['exhaust']))

    if g['wiring']:
        print('  ignition, in firing order')
        for w, when in g['wiring']:
            print('     %-7s at %s' % (w, when.strip()))

    if g['lobes']:
        half = len(g['lobes']) // 2
        print('  cam lobes  exhaust: %s' % ' '.join(x.strip()[:26] for x in g['lobes'][:half]))
        print('             intake:  %s' % ' '.join(x.strip()[:26] for x in g['lobes'][half:]))


def main():
    want = sys.argv[1] if len(sys.argv) > 1 else ''
    found = 0

    for root, _, files in os.walk(ENGINES):
        for f in sorted(files):
            if not f.endswith('.mr'):
                continue
            if want and want.lower() not in f.lower():
                continue

            path = os.path.join(root, f)
            g = parse(path)

            #: only the multi-bank ones, plus anything explicitly asked for
            if not want and len(g['banks']) < 2:
                continue

            show(os.path.relpath(path, ENGINES).replace('\\', '/'), g)
            found += 1

    if not found:
        print('nothing matched %r' % want)


if __name__ == '__main__':
    main()
