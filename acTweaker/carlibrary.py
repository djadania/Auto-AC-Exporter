"""Find the cars installed in Assetto Corsa and say which of them can actually be edited.

Every job in this tool edits files inside a car folder, so every job needs the same three
answers first: where are the cars, can this one be written to, and did we make it. Kept out
of the GUI so it can be tested without opening a window.

THE ONE THING THAT IS NOT OBVIOUS: a car can have an unpacked `data/` folder AND a packed
`data.acd` beside it, and AC reads the `.acd`. Edits to the folder then do nothing at all,
silently - which cost a day during the exporter's development before it was understood. 42
of the 862 cars in the test install are in that state, so it is common rather than exotic
and the tool has to say so out loud rather than let a job appear to succeed.
"""
import io
import os
import re

import paths

#: Tried in order. The first that exists wins, and the rest are still scanned if present,
#: because a second Steam library is normal rather than unusual.
#: ASKED FOR, NOT GUESSED. This was two hardcoded paths, one of them a particular developer's
#: second drive - so an Assetto Corsa installed anywhere else was invisible, on every machine
#: but one. Steam already knows every library folder it has, and paths.py reads that list.
#:
#: Still a list-alike rather than a function because callers iterate it and pass it around;
#: what changed is that it answers from the machine instead of from a literal.
class _Roots(object):

    def __iter__(self):
        return iter(paths.assetto_roots())

    def __len__(self):
        return len(paths.assetto_roots())

    def __getitem__(self, i):
        return paths.assetto_roots()[i]

    def __repr__(self):
        return repr(paths.assetto_roots())


DEFAULT_ROOTS = _Roots()

#: What our own exporter leaves behind. All three are present on every car it has written,
#: but any one is enough - a user may well delete the reports and keep the car.
AUTOMATION_MARKERS = (
    ('geometry_report.txt', None),
    ('automation_api_dump.txt', None),
    (os.path.join('data', 'car.ini'), 'Automation Assetto Corsa exporter'),
)

EDITABLE = 'editable'
SHADOWED = 'shadowed'
PACKED = 'packed'
EMPTY = 'empty'

STATE_TEXT = {
    EDITABLE: 'editable',
    SHADOWED: 'data.acd shadows data/ - AC ignores edits',
    PACKED: 'packed - unpack data.acd to edit',
    EMPTY: 'no data at all',
}


class Car(object):
    """One installed car, and what can be done to it."""

    def __init__(self, path):
        self.path = path
        self.folder = os.path.basename(path)
        self.name = read_display_name(path) or self.folder
        self.state = read_state(path)
        self.from_automation = bool(automation_markers(path))
        self._modified = None

    @property
    def editable(self):
        return self.state == EDITABLE

    @property
    def modified(self):
        """When this car was last touched, for sorting the newest to the top.

        NOT THE FOLDER'S DATE ALONE. Windows only stamps a directory when an entry is added,
        removed or renamed - rewriting a file in place leaves it untouched - so a re-exported
        car kept the date of its first export. The exporter stamps its own folders now, but
        a car installed by hand, or written to by acTweaker, need not have been.

        So the folder is taken together with the few subfolders that actually get written:
        the exporter fills data and ui, and acTweaker adds files under extension. Four stats
        per car rather than walking every file - a full walk of 892 cars is far too slow to
        do on every rescan, and these four answer the same question.

        Computed on demand, because only one of the sort orders needs it.
        """
        if self._modified is None:
            newest = 0.0

            for sub in ('', 'data', 'ui', 'extension'):
                path = os.path.join(self.path, sub) if sub else self.path

                try:
                    newest = max(newest, os.path.getmtime(path))
                except OSError:
                    continue

            self._modified = newest

        return self._modified

    def __repr__(self):
        return '<Car %s %s%s>' % (self.folder, self.state,
                                  ' automation' if self.from_automation else '')


def read_state(path):
    has_folder = os.path.isdir(os.path.join(path, 'data'))
    has_packed = os.path.isfile(os.path.join(path, 'data.acd'))

    if has_folder and has_packed:
        return SHADOWED
    if has_folder:
        return EDITABLE
    if has_packed:
        return PACKED
    return EMPTY


def automation_markers(path):
    """Which of our exporter's fingerprints this car carries."""
    found = []
    for relative, needle in AUTOMATION_MARKERS:
        full = os.path.join(path, relative)
        if not os.path.isfile(full):
            continue
        if needle is None:
            found.append(relative)
            continue
        try:
            head = io.open(full, encoding='utf-8', errors='ignore').read(400)
        except Exception:
            continue
        if needle in head:
            found.append(relative)
    return found


def read_display_name(path):
    """The car's own name from ui_car.json.

    Parsed by hand rather than with a JSON reader because AC ships RAW NEWLINES inside
    JSON strings in these files and a strict parser rejects them outright - the exporter
    hit the same thing reading torque curves.
    """
    ui = os.path.join(path, 'ui', 'ui_car.json')
    if not os.path.isfile(ui):
        return None
    try:
        text = io.open(ui, encoding='utf-8', errors='ignore').read(4000)
    except Exception:
        return None
    found = re.search(r'"name"\s*:\s*"([^"\n]*)"', text)
    return found.group(1).strip() if found else None


def discover(roots=None):
    """Every car under every root that exists, as Car objects."""
    cars = []
    seen = set()

    for root in (roots or DEFAULT_ROOTS):
        if not root or not os.path.isdir(root):
            continue
        for folder in os.listdir(root):
            path = os.path.join(root, folder)
            key = folder.lower()
            if key in seen or not os.path.isdir(path):
                continue
            seen.add(key)
            cars.append(Car(path))

    return sorted(cars, key=sort_key)


def looks_like_car(path):
    """Whether this folder IS a car, rather than a folder OF cars.

    Worth asking because the two are one click apart in a file dialog, and picking the car
    instead of the folder above it produces an empty list and no explanation.
    """
    if not os.path.isdir(path):
        return False

    if read_state(path) != EMPTY:
        return True

    try:
        return any(f.lower().endswith('.kn5') for f in os.listdir(path))
    except OSError:
        return False


def cars_in(root):
    """How many of this folder's children look like cars. Zero means it is the wrong folder."""
    if not root or not os.path.isdir(root):
        return 0

    try:
        entries = os.listdir(root)
    except OSError:
        return 0

    return sum(1 for f in entries if looks_like_car(os.path.join(root, f)))


def resolve_root(path):
    """The folder of cars the user meant, which is not always the one they picked.

    Assetto Corsa buries its cars four levels down, so the dialog is opened deep and it is
    easy to come back with a single car - or with `content`, one level short. Both are
    recoverable without asking: a car's parent is the cars folder, and `content/cars` is
    where cars live under `content`. Anything else is returned untouched and left for the
    caller to complain about.
    """
    if not path or not os.path.isdir(path):
        return path

    path = os.path.normpath(path)

    if cars_in(path):
        return path

    #: they picked one car
    if looks_like_car(path):
        parent = os.path.dirname(path)
        if cars_in(parent):
            return parent

    #: or stopped one short of it
    for tail in (('cars',), ('content', 'cars')):
        deeper = os.path.join(path, *tail)
        if cars_in(deeper):
            return deeper

    return path


def sort_key(car):
    """Ours first, then editable ones, then by name.

    The user asked for Automation cars to come first, and the reason holds beyond
    preference: they are the ones this tool exists to finish.
    """
    return (0 if car.from_automation else 1,
            0 if car.editable else 1,
            car.name.lower(), car.folder.lower())


#: The orders the picker offers, and what each is FOR.
#:
#: The default answers "which car do I work on", so ours come first - they are what this tool
#: exists to finish. Recent answers "which one did I just export", which the default buries
#: because it sorts by name.
SORTS = {
    'default': ('Automation first', sort_key),
    'recent': ('Most recent', lambda car: -car.modified),
}

DEFAULT_SORT = 'default'


def in_order(cars, order=DEFAULT_SORT):
    return sorted(cars, key=SORTS.get(order, SORTS[DEFAULT_SORT])[1])


def search(cars, query):
    """Filter on the display name and the folder, both case-insensitively.

    Every word has to appear somewhere, so "kar gto" finds a Da Kar GTO without the user
    having to remember which order the words are in or what the folder is called.
    """
    words = [w for w in (query or '').lower().split() if w]
    if not words:
        return list(cars)

    hits = []
    for car in cars:
        haystack = (car.name + ' ' + car.folder).lower()
        if all(word in haystack for word in words):
            hits.append(car)
    return hits


def summarise(cars):
    """One line for the window, so the state of the library is visible without counting."""
    total = len(cars)
    ours = sum(1 for c in cars if c.from_automation)
    editable = sum(1 for c in cars if c.editable)
    shadowed = sum(1 for c in cars if c.state == SHADOWED)

    text = '%d cars, %d editable, %d from Automation' % (total, editable, ours)
    if shadowed:
        text += ' - %d have a data.acd shadowing their data folder' % shadowed
    return text
