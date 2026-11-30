"""Finding things on a machine that is not the one this was written on.

Every path in this tool used to be a guess taken from one developer's disk - Assetto Corsa
was looked for in exactly two places, one of them `D:\\SteamLibrary`, and the recording tools
under `Documents/storage-folder/`, a folder name nobody else has. On any other machine the app
finds nothing and cannot say why.

None of that guessing is necessary, because Windows and Steam both answer these questions
directly:

    Steam      HKCU\\Software\\Valve\\Steam\\SteamPath, then steamapps/libraryfolders.vdf,
               which lists EVERY library folder - that is how a game on a second drive is
               found without knowing the drive exists.
    Documents  the Personal shell folder, NOT ~/Documents. OneDrive redirects Documents on
               a great many machines now, and the Automation exporter writes to the real one,
               so assuming the home directory misses the exports entirely.

What cannot be asked for is where somebody unzipped a tool, so those are searched for by the
file that identifies them, across the handful of places people actually unzip things. The
search is deliberately shallow and bounded: this runs at startup, and a tool that hangs while
walking a disk is worse than one that asks.

Anything found here is only a STARTING POINT. Whatever the user sets is stored in settings and
always wins - see enginesim._resolve, which learned the hard way that a configured path must
never quietly fall back to a searched one.
"""
import os
import re

#: Bounded on purpose. Two levels covers `Downloads/esrecorder-0.1.1/` and
#: `Downloads/esrecorder/esrecorder-0.1.1/`, which is what unzipping actually produces.
SEARCH_DEPTH = 2

#: Directories that are never worth descending into, and are large enough to hurt.
SKIP = {'windows', 'program files', 'program files (x86)', '$recycle.bin', 'appdata',
        'node_modules', '.git', 'system volume information', 'programdata'}


def _registry(root, key, value):
    try:
        import winreg
    except ImportError:
        return None

    try:
        with winreg.OpenKey(getattr(winreg, root), key) as handle:
            got, _ = winreg.QueryValueEx(handle, value)
            return got or None
    except OSError:
        return None


def documents():
    """The real Documents folder, which is often not inside the home directory.

    OneDrive moves it, and the Automation exporter writes its cars to wherever it actually
    is - so reading the shell folder is the difference between finding every export and
    finding none of them.
    """
    got = _registry('HKEY_CURRENT_USER',
                    r'Software\Microsoft\Windows\CurrentVersion\Explorer\Shell Folders',
                    'Personal')

    if got and os.path.isdir(got):
        return got

    fallback = os.path.join(os.path.expanduser('~'), 'Documents')
    return fallback if os.path.isdir(fallback) else os.path.expanduser('~')


def steam_libraries():
    """Every Steam library folder on this machine, Steam's own answer rather than a guess."""
    found, seen = [], set()

    steam = _registry('HKEY_CURRENT_USER', r'Software\Valve\Steam', 'SteamPath')

    #: The registry writes it with forward slashes and in lower case.
    candidates = [os.path.normpath(steam)] if steam else []
    candidates += [r'C:\Program Files (x86)\Steam', r'C:\Program Files\Steam']

    for root in candidates:
        if not root or not os.path.isdir(root):
            continue

        if root.lower() not in seen:
            seen.add(root.lower())
            found.append(root)

        vdf = os.path.join(root, 'steamapps', 'libraryfolders.vdf')

        if not os.path.isfile(vdf):
            continue

        try:
            text = open(vdf, encoding='utf-8', errors='replace').read()
        except OSError:
            continue

        #: The file is Valve's own key-value format. Only "path" is needed, and a regex is
        #: honest about that - parsing the whole format to read one key would be pretence.
        for raw in re.findall(r'"path"\s*"([^"]+)"', text):
            library = os.path.normpath(raw.replace('\\\\', '\\'))

            if os.path.isdir(library) and library.lower() not in seen:
                seen.add(library.lower())
                found.append(library)

    return found


def assetto_roots():
    """Every content/cars folder belonging to an Assetto Corsa install."""
    roots = []

    for library in steam_libraries():
        cars = os.path.join(library, 'steamapps', 'common', 'assettocorsa',
                            'content', 'cars')

        if os.path.isdir(cars):
            roots.append(cars)

    return roots


def export_roots():
    """Where the Automation exporter writes cars."""
    found = []

    for base in (documents(), os.path.expanduser('~')):
        path = os.path.join(base, 'Assetto Corsa Export')

        if os.path.isdir(path) and path not in found:
            found.append(path)

    return found


def likely_places():
    """Where people actually unzip a tool."""
    home = os.path.expanduser('~')
    here = os.path.dirname(os.path.abspath(__file__))

    places = [
        os.path.dirname(here),          # beside this app, which is where we tell them to put it
        os.path.dirname(os.path.dirname(here)),
        documents(),
        os.path.join(home, 'Downloads'),
        os.path.join(home, 'Desktop'),
        home,
    ]

    #: Bare drive roots, because plenty of people keep a tools folder at C:\ or D:\
    for letter in 'CDEF':
        places.append('%s:\\' % letter)

    out, seen = [], set()

    for p in places:
        key = os.path.normcase(os.path.abspath(p)) if p else ''

        if key and key not in seen and os.path.isdir(p):
            seen.add(key)
            out.append(p)

    return out


def find_tool(marker, hint=None, extra=()):
    """A folder containing `marker`, looked for where tools usually end up.

    `marker` is the relative path of the file that identifies the tool - ESRecorder.exe, or
    bin/engine-sim-app.exe. Folders whose name contains `hint` are checked first, so the
    common case costs one stat rather than a directory walk.
    """
    def holds(folder):
        try:
            return os.path.isfile(os.path.join(folder, marker))
        except OSError:
            return False

    for candidate in extra:
        if candidate and holds(candidate):
            return candidate

    for base in likely_places():
        if holds(base):
            return base

        try:
            children = os.listdir(base)
        except OSError:
            continue

        #: Named-looking folders first, then everything else, so a hit usually happens
        #: before the general scan starts.
        if hint:
            children.sort(key=lambda n: 0 if hint in n.lower() else 1)

        for depth_one in children:
            if depth_one.lower() in SKIP:
                continue

            path = os.path.join(base, depth_one)

            if not os.path.isdir(path):
                continue

            if holds(path):
                return path

            if SEARCH_DEPTH < 2:
                continue

            try:
                grandchildren = os.listdir(path)
            except OSError:
                continue

            for depth_two in grandchildren:
                if depth_two.lower() in SKIP:
                    continue

                deeper = os.path.join(path, depth_two)

                if os.path.isdir(deeper) and holds(deeper):
                    return deeper

    return None
