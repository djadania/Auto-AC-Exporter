"""Repair car folders whose "Date modified" is older than what is inside them.

    python fixfolderdates.py <folder> [more folders ...]      show what is wrong
    python fixfolderdates.py <folder> --apply                 fix it

WHY THEY GO WRONG. Windows stamps a directory's modified time when an entry is ADDED,
REMOVED OR RENAMED inside it - not when a file's contents are rewritten. The exporter
overwrites the same files in place on every re-export and creates nothing new, so a car
folder kept the date of its FIRST export forever. Sorting by "Date modified" in Explorer then
buries the car you exported a minute ago, which is exactly when you want to find it.

The exporter now stamps the folder itself at the end of every export, so this is only for
cars exported before that. Each folder is set to the newest file anywhere inside it, which is
the date it should have had all along - not to now, which would lose the real ordering and
make every car look equally recent.

Created time is left alone. When a car was FIRST exported is worth keeping and is the one
date here that cannot be recovered.
"""
import argparse
import os
import sys
import time


def newest_inside(folder):
    """The most recent modified time of anything under this folder."""
    newest = 0.0

    for path, _, names in os.walk(folder):
        for name in names:
            try:
                newest = max(newest, os.path.getmtime(os.path.join(path, name)))
            except OSError:
                continue

    return newest


def stale_folders(root):
    """Every immediate subfolder whose date is behind its contents, worst first."""
    out = []

    for name in sorted(os.listdir(root)):
        folder = os.path.join(root, name)

        if not os.path.isdir(folder):
            continue

        newest = newest_inside(folder)

        if newest <= 0:
            continue

        try:
            stamped = os.path.getmtime(folder)
        except OSError:
            continue

        #: A minute of slack. Writing a folder's worth of files takes a moment, so a small
        #: gap is normal rather than the fault being looked for.
        if newest - stamped > 60:
            out.append((newest - stamped, folder, stamped, newest))

    return sorted(out, reverse=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('roots', nargs='+', help='folders holding exported cars')
    ap.add_argument('--apply', action='store_true',
                    help='actually set the dates; without it, only report')
    args = ap.parse_args()

    total = 0

    for root in args.roots:
        if not os.path.isdir(root):
            print('not a folder: %s' % root)
            continue

        stale = stale_folders(root)
        print('\n%s' % root)

        if not stale:
            print('  every folder already matches its contents')
            continue

        for behind, folder, stamped, newest in stale:
            print('  %-44s %s -> %s  (%s behind)'
                  % (os.path.basename(folder)[:43],
                     time.strftime('%Y-%m-%d %H:%M', time.localtime(stamped)),
                     time.strftime('%Y-%m-%d %H:%M', time.localtime(newest)),
                     '%.0f days' % (behind / 86400.0) if behind > 86400
                     else '%.0f min' % (behind / 60.0)))

            if args.apply:
                try:
                    os.utime(folder, (newest, newest))
                except OSError as bad:
                    print('    could not set it: %s' % bad)
                    continue

            total += 1

    if not args.apply and total:
        print('\n%d folders would be corrected. Re-run with --apply to do it.' % total)
    elif total:
        print('\n%d folders corrected.' % total)

    return 0


if __name__ == '__main__':
    raise SystemExit(main())
