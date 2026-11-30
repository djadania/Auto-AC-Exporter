"""Give a borrowed sound bank its own GUIDs, so it can sit beside the car it came from.

    python rebankguids.py <car folder in content/cars> [--donor ks_lamborghini_countach]

THE BUG THIS FIXES. The exporter builds a car's sound by copying a bank out of the machine's
own Assetto Corsa and renaming the file - the Da Kar carries the Lamborghini Countach's. That
works because a bank carries no car name anywhere: the GUID map beside it is what ties an
event name to a GUID inside the bank, so renaming the file and rewriting the map is enough.

What it does NOT change is the GUIDs themselves. The copy declares the Countach's own event
GUIDs, so the copy and the original are two banks claiming the same identifiers. Load both in
one session - our car and the car it borrowed from - and FMOD is asked to resolve an event
that two loaded banks both answer to.

Nobody has hit it, because nobody happens to bring a Countach to the same race. It is still
wrong, and it is cheap to fix.

HOW. The GUIDs are stored in the bank as plain 16-byte Windows-layout values, every occurrence
inside the first 19 KB of metadata - the 36 MB of audio behind it contains none. So each one is
replaced with a freshly generated GUID, in place, same length, and the car's GUIDs.txt is
written to match. Nothing about the file's structure moves.

WHAT IS NOT TOUCHED, and this matters: `bank:/common`, every `bus:/` and every `vca:/`. Those
are the game's shared mixer, which the bank routes through - giving them new GUIDs would
detach the car from the mixer entirely.
"""
import argparse
import io
import os
import shutil
import sys
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'acTweaker'))

import paths                                                       # noqa: E402


def ac_root():
    for cars in paths.assetto_roots():
        return os.path.dirname(os.path.dirname(cars))

    raise SystemExit('No Assetto Corsa install found.')


def read_map(path):
    out = {}

    for line in io.open(path, encoding='utf-8', errors='replace'):
        line = line.strip()

        if ' ' in line:
            guid, name = line.split(' ', 1)
            out[name] = guid

    return out


def guess_donor(car_sfx, global_map):
    """Which car this bank actually came from, read off the car's own GUID map.

    More reliable than remembering: the map beside the bank still carries the donor's GUIDs,
    and the global map says whose they are.
    """
    local = read_map(os.path.join(car_sfx, 'GUIDs.txt'))
    wanted = set(g for n, g in local.items() if n.startswith('event:/cars/'))
    votes = {}

    for name, guid in global_map.items():
        if guid in wanted and name.startswith('event:/cars/'):
            donor = name.split('/')[2]
            votes[donor] = votes.get(donor, 0) + 1

    if not votes:
        return None

    return max(votes, key=votes.get)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('car')
    ap.add_argument('--donor', default=None)
    ap.add_argument('--dry-run', action='store_true')
    args = ap.parse_args()

    car = os.path.abspath(args.car)
    name = os.path.basename(car)
    sfx = os.path.join(car, 'sfx')
    bank_path = os.path.join(sfx, name + '.bank')

    if not os.path.isfile(bank_path):
        raise SystemExit('No %s.bank in %s' % (name, sfx))

    root = ac_root()
    global_map = read_map(os.path.join(root, 'content', 'sfx', 'GUIDs.txt'))
    donor = args.donor or guess_donor(sfx, global_map)

    if not donor:
        raise SystemExit('Cannot tell which car this bank came from - name it with --donor.')

    print('car:   %s' % name)
    print('donor: %s' % donor)

    #: Everything the global map says belongs to the donor. bank:/ and event:/cars/ only -
    #: the shared mixer keeps the GUIDs the game knows it by.
    mine = {}

    for path, guid in global_map.items():
        if path == 'bank:/' + donor or path.startswith('event:/cars/' + donor + '/'):
            mine[path] = guid

    if not mine:
        raise SystemExit('The global map has no entries for %s' % donor)

    data = io.open(bank_path, 'rb').read()
    swap = {}
    hits = 0

    for path, guid in sorted(mine.items()):
        old = uuid.UUID(guid).bytes_le
        count = data.count(old)

        if count:
            swap[guid] = uuid.uuid4()
            hits += count

    print('%d of %d donor GUIDs found inside the bank, %d occurrences'
          % (len(swap), len(mine), hits))

    if not swap:
        raise SystemExit('None of the donor GUIDs are in this bank - nothing to do.')

    patched = data

    for guid, fresh in swap.items():
        patched = patched.replace(uuid.UUID(guid).bytes_le, fresh.bytes_le)

    assert len(patched) == len(data), 'the patch changed the file length'

    #: The new map: our names, our GUIDs, and the game's shared entries untouched.
    lines = []

    for path, guid in sorted(global_map.items()):
        if path == 'bank:/common' or path.startswith(('bus:/', 'vca:/')):
            lines.append('%s %s' % (guid, path))

    bank_guid = swap.get(mine.get('bank:/' + donor))

    if bank_guid:
        lines.append('{%s} bank:/%s' % (bank_guid, name))
        lines.append('{%s} bank:/%s' % (bank_guid, name.lower()))

    events = 0

    for path, guid in sorted(mine.items()):
        if path.startswith('event:/cars/') and guid in swap:
            lines.append('{%s} event:/cars/%s/%s'
                         % (swap[guid], name, path.rsplit('/', 1)[1]))
            events += 1

    if args.dry_run:
        print('(dry run) would write %d GUID lines, %d of them events' % (len(lines), events))
        return 0

    backup = bank_path + '.donor'

    if not os.path.isfile(backup):
        shutil.copyfile(bank_path, backup)
        print('kept the original as %s' % os.path.basename(backup))

    io.open(bank_path, 'wb').write(patched)
    io.open(os.path.join(sfx, 'GUIDs.txt'), 'w', encoding='utf-8',
            newline='\n').write('\n'.join(lines) + '\n')

    print('patched %d bytes, wrote %d GUID lines (%d events)'
          % (hits * 16, len(lines), events))
    print('this bank no longer shares any GUID with %s' % donor)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
