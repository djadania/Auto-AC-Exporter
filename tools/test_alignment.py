"""The fixture matcher on a raked car: the list arrives tilted against the meshes.

Reported 2026-12-17: none of a car's moving fixtures moved. Its report said 1 of 193 positions
resolved at a vertical datum of -32.9 cm. The car carries 2.1 degrees of rake and its fixture
list came over in the raked frame while the meshes came over level, so a vertical shift alone
could not line the two up. BuildFixtureAlignment now votes over a pitch as well.

This runs the same vote, ported, on a synthetic car built with a known tilt, then checks that the
C++ is still shaped the way the port assumes.

    python tools/test_alignment.py
"""
import io
import math
import os
import random
import re
from collections import Counter

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'acExporter', 'acExporter')
MANAGER = os.path.join(ROOT, 'ExportManager.cpp')

FAILED = []


def check(what, ok, detail=''):
    print('%-4s %s%s' % ('ok' if ok else 'FAIL', what, '' if ok else '   ' + str(detail)))
    if not ok:
        FAILED.append(what)


def vote(lst, mesh):
    """The port: list (x, long, up) against meshes (x, up, long), as BuildFixtureAlignment has it."""
    cands = [(e, m) for e in lst for m in mesh if abs(m[0] - e[0]) < 0.2]
    st = {'most': 0, 'pitch': 0.0, 'along': 0.0, 'lift': 0.0}

    def one(p):
        c, s = math.cos(p), math.sin(p)
        tally = Counter()
        for (x, y, z), (mx, my, mz) in cands:
            key = (math.floor((mz - (y * c - z * s)) * 2 + 0.5), math.floor((my - (y * s + z * c)) * 2 + 0.5))
            tally[key] += 1
            if tally[key] > st['most']:
                st.update(most=tally[key], pitch=p, along=key[0] * 0.5, lift=key[1] * 0.5)

    d = math.pi / 180
    for s in range(49):
        one(((s + 1) // 2) * (1 if s & 1 else -1) * 0.25 * d)
    coarse = st['pitch']
    for s in range(1, 9):
        one(coarse + ((s + 1) // 2) * (1 if s & 1 else -1) * 0.05 * d)
    return st


def matched(lst, mesh, st):
    c, s = math.cos(st['pitch']), math.sin(st['pitch'])
    n = 0
    for x, y, z in lst:
        L = y * c - z * s + st['along']
        V = y * s + z * c + st['lift']
        if any(abs(mx - x) < 1 and abs(mz - L) < 1 and abs(my - V) < 1 for mx, my, mz in mesh):
            n += 1
    return n


def car(pitch_deg, lift, along, seed=7):
    rnd = random.Random(seed)
    lst = []
    for _ in range(120):
        x = rnd.choice([0.0, rnd.uniform(-90, 90)])
        lst.append((round(x, 3), rnd.uniform(-240, 180), rnd.uniform(-15, 120)))
    p = math.radians(pitch_deg)
    c, s = math.cos(p), math.sin(p)
    mesh = [(x, y * s + z * c + lift, y * c - z * s + along) for x, y, z in lst]
    #: a fixture can make no mesh, or two; strays make sure the vote has something to resist
    mesh = mesh[::3] + mesh[1::3] + [(rnd.uniform(-90, 90), rnd.uniform(0, 120), rnd.uniform(-240, 180))
                                     for _ in range(40)]
    return lst, mesh


def main():
    print('a raked car (the reported one carried 2.1 degrees)')
    lst, mesh = car(-2.25, 17.0, 1.3)
    st = vote(lst, mesh)
    check('the tilt is found', abs(math.degrees(st['pitch']) + 2.25) < 0.06, math.degrees(st['pitch']))
    check('and the offsets with it', abs(st['lift'] - 17.0) <= 0.5 and abs(st['along'] - 1.3) <= 0.5, st)
    want = matched(lst, mesh, {'pitch': math.radians(-2.25), 'lift': 17.0, 'along': 1.3})
    check('every fixture that made a mesh is matched', matched(lst, mesh, st) == want, (matched(lst, mesh, st), want))
    check('where a level shift alone matches next to none',
          matched(lst, mesh, {'pitch': 0.0, 'lift': 17.0, 'along': 0.0}) < want // 4)

    print('\na level car')
    lst, mesh = car(0.0, 25.8, 0.0, seed=11)
    st = vote(lst, mesh)
    check('stays level - no tilt is invented', st['pitch'] == 0.0, math.degrees(st['pitch']))
    check('and finds its datum', abs(st['lift'] - 25.8) <= 0.5, st['lift'])

    print('\nthe C++ the port stands for')
    src = io.open(MANAGER, encoding='utf-8-sig').read()
    block = src[src.index('void AuExpManager::BuildFixtureAlignment()'):]
    block = block[:block.index('NOTHING TO MATCH ON')]
    check('votes over a pitch, coarse then fine',
          'for (int s = 0; s <= 48; s++)' in block and 'for (int s = 1; s <= 8; s++)' in block
          and '0.25f * DEGREE' in block and '0.05f * DEGREE' in block)
    check('both passes compare against the transformed list',
          block.count('listL[f]') >= 1 and block.count('listL[fi]') == 1 and block.count('listV[fi]') == 1
          and 'place[ki]->y - lift - list[fi].z' not in block)
    check('the cameras take the tilt too',
          src.count('AlignmentPitchShift(m_DriverCam') == 1 and src.count('AlignmentPitchShift(m_BonnetCam') == 1)
    check('a level car is untouched by it', re.search(r'fabsf\(m_AlignmentPitch\) < 0\.2f', src) is not None)

    print()
    if FAILED:
        print('FAILED %d check(s)' % len(FAILED))
        return 1
    print('all good')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
