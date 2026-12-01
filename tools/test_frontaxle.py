"""AC has no front solid axle: a [FRONT] TYPE=AXLE stops the car loading.

    python tools/test_frontaxle.py

A player's truck (solid axle front and rear) failed to start on 2026-12-01 with
"Cannot create suspension type: AXLE for wheel:0". AC's AXLE type is rear-only. The exporter must
write the front as DWB whatever Automation calls it, and keep AXLE (with its [AXLE] links) at the
rear. Read from the script's source, since running the whole export needs Automation.
"""
import os
import re
import sys

LUA = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                   'acExporter', 'acExporter', 'Resources', 'acExporter.lua')


def main():
    src = open(LUA, encoding='utf-8').read()
    fails = []

    m = re.search(r'local frontSuspType = SuspensionType\(frontSuspName\)(.*?)\n\tlocal TrimInfo', src, re.S)
    if not m:
        fails.append('frontSuspType assignment not found')
    else:
        body = m.group(1)
        if not re.search(r'if frontSuspType == "AXLE" then\s*frontSuspType = "DWB"', body):
            fails.append('a solid FRONT axle is not turned into DWB before it is used')

    first_use = src.find('frontSuspType', src.find('local frontSuspType = SuspensionType'))
    guard = src.find('frontSuspType = "DWB"')
    later = [i.start() for i in re.finditer(r'frontSuspType', src) if i.start() > guard]
    if guard < 0 or not later:
        fails.append('no use of frontSuspType after the guard')

    if 'if rearSuspType == "AXLE" then' not in src:
        fails.append('the rear no longer writes its AXLE links')

    for f in fails:
        print('FAIL ' + f)
    print('test_frontaxle: %s' % ('FAILED' if fails else 'OK'))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
