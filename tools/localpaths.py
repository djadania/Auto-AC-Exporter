"""Where this machine keeps things, for the developer tools - found rather than typed in.

The tools used to carry the development machine's own paths, user name and all, and several
pointed at a Documents folder OneDrive had long since moved - so they read nothing. The export
folder is found the way acTweaker finds it (the real Documents shell folder, OneDrive or not).
The engine tool folders are development installs, not anything a player has, so they stay
relative to the home folder where they were unpacked.
"""
import os
import sys

_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(_ROOT, 'acTweaker'))

import paths  # noqa: E402

_found = paths.export_roots()

#: Where the Automation exporter writes cars.
EXPORTS = _found[0] if _found else os.path.join(paths.documents(), 'Assetto Corsa Export')

#: Where the full ESRecorder and engine-sim builds were unpacked for development.
STORAGE = os.path.join(os.path.expanduser('~'), 'Documents', 'storage-folder')
ESRECORDER = os.path.join(STORAGE, 'esrecorder-0.1.1')
ENGINE_SIM = os.path.join(STORAGE, 'time-attack-sheet', 'engine-sim-build_0_1_11a')
