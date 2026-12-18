"""acTweaker - the steps an Automation export cannot do for itself.

The exporter plugin runs inside Automation and only gets what Automation hands it. Some things
it never hands over: engine audio is the first and worst example. Automation does generate real
samples, but they are licensed for use in Automation and BeamNG only, so the car's sound has to
be SYNTHESISED instead - the exporter writes each car out as an engine-sim script, that is run
and recorded, and the samples come back here to be installed. Those steps need to read and write
folders all over the disk, which is why they live out here rather than in the plugin.

Run it with:   python actweaker.py

Jobs live down the left, one panel each, and the car is chosen once at the top for all of them.
It reads as a tab strip would with three jobs and stops reading as one at eight, which is where
this is heading - engine sound is the first, tyre sidewalls, driver posing and dashboards are
meant to follow, and each is its own module rather than a branch in one script.
"""
import io
import json
import os
import shutil
import sys
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

import carlibrary
import enginesim
import enginesound
import evsound
import grippanel
import esrecord
import packagecar
import paths
import propspanel
import theme
import updatespanel
import version

#: WHEN THIS WINDOW LOADED ITS CODE.
#:
#: Python imports a module once, so a window left open goes on running whatever was on disk
#: when it started. Edit the tool while it is open and every job keeps producing the OLD
#: result - correctly, from the code it holds - and the file on disk says something else
#: entirely. That cost three rounds of "the volume is not changing" while the source had
#: already been changed twice: the app had been open since before the first edit.
#:
#: Recorded at import so a job can say so out loud instead of leaving it to be deduced.
#: ONLY FOR MODULES WITH A SOURCE FILE. Packaged as acTweaker.exe the modules live inside the
#: executable, their __file__ names a .py that is not on disk, and getmtime raised before the
#: window ever opened. There is nothing to go stale in a packaged copy anyway.
LOADED = dict((m.__name__, os.path.getmtime(m.__file__))
              for m in (carlibrary, enginesim, enginesound, esrecord, packagecar, paths)
              if getattr(m, '__file__', None) and os.path.isfile(m.__file__))


def changed_since_start():
    """Which modules have been edited on disk since this window imported them."""
    out = []

    for name, when in sorted(LOADED.items()):
        module = sys.modules.get(name)
        path = getattr(module, '__file__', None)

        if not path:
            continue

        try:
            if os.path.getmtime(path) > when + 1:
                out.append(name)
        except OSError:
            continue

    return out

#: The sort orders offered, in the order they appear in the dropdown. Named here rather than
#: taken from the dict, so the list reads the same every time it is built.
ORDERS = ('default', 'recent')

APP = 'acTweaker'
HERE = os.path.dirname(os.path.abspath(__file__))
SETTINGS = os.path.join(HERE, 'settings.json')

#: Where a browse dialog opens first. Found rather than assumed - these were two hardcoded
#: paths from one machine, so on anybody else's the dialog started at the wrong end of the
#: disk. See paths.py.
def car_guesses():
    return paths.assetto_roots()


def load_settings():
    """The saved settings, or {} - but never at the cost of the file itself.

    AN UNREADABLE FILE USED TO BE THROWN AWAY. Any failure came back as {}, a missing file and a
    broken one alike, so a settings.json with one bad character - a hand edit, a sync tool's
    conflict - started the app on defaults, and the first thing it saved wrote over the only copy
    of every path configured in it. One comma would have repaired it.

    Now a file that exists but cannot be read is moved aside to settings.json.broken first, where
    it can be fixed and put back. A missing file is still just a first run."""
    if not os.path.exists(SETTINGS):
        return {}

    try:
        with io.open(SETTINGS, encoding='utf-8') as source:
            data = json.load(source)

        #: Valid JSON that is not an object is no more usable than invalid JSON
        if isinstance(data, dict):
            return data
    except Exception:
        pass

    try:
        os.replace(SETTINGS, SETTINGS + '.broken')
        sys.stderr.write('acTweaker: settings.json could not be read and was kept as '
                         'settings.json.broken; starting from defaults.\n')
    except Exception:
        #: Locked, most likely. Then it was not readable and will not be written over either.
        pass

    return {}


def save_settings(data):
    #: Written beside, then swapped in - a crash mid-write cannot leave a half file that
    #: load_settings reads as empty and the next save writes over the real settings with.
    try:
        temporary = SETTINGS + '.tmp'
        with io.open(temporary, 'w', encoding='utf-8') as out:
            out.write(json.dumps(data, indent=2))
        os.replace(temporary, SETTINGS)
    except Exception:
        pass


def first_existing(candidates):
    #: NOT named `paths` - that is the module imported above, and shadowing it here would
    #: quietly break the next line of code that reaches for paths.something().
    for p in candidates:
        if p and os.path.isdir(p):
            return p
    return os.path.expanduser('~')


class CarPicker(object):
    """The car every tab works on, chosen once instead of per tab.

    Every job here edits files inside a car folder, so the choice belongs to the window
    rather than to a tab. Jobs subscribe with on_change and get told when it moves.

    It also has to REFUSE work, which is the part worth building carefully. A car whose
    data folder sits next to a data.acd looks perfectly editable and is not - AC reads the
    packed file and ignores every edit, silently. 42 of the 862 cars in the test install
    are like that, so a tool that let a job "succeed" on one would be lying regularly.
    """

    def __init__(self, parent, settings):
        self.settings = settings
        self.cars = []
        self.selected = None
        self.listeners = []

        frame = ttk.Frame(parent, padding=(16, 14, 16, 10))
        frame.pack(fill='both', expand=False)
        frame.columnconfigure(0, weight=1)

        #: WHERE IT IS LOOKING, next to what it found. This lived only in the paths dialog,
        #: which is the wrong place twice over: nobody looks for it there, and what it set was
        #: an EXTRA root rather than the one to use - so a folder chosen deliberately was
        #: added to the Steam ones instead of replacing them, and the list barely changed.
        where = ttk.Frame(frame)
        where.grid(row=0, column=0, columnspan=2, sticky='ew', pady=(0, 8))
        where.columnconfigure(1, weight=1)

        ttk.Label(where, text='Folder', style='Heading.TLabel').grid(
            row=0, column=0, sticky='w', padx=(0, 10))

        self.folder = tk.StringVar()
        box = ttk.Entry(where, textvariable=self.folder)
        box.grid(row=0, column=1, sticky='ew')
        box.bind('<Return>', lambda e: self.use_folder(self.folder.get()))

        ttk.Button(where, text='Browse...', command=self.browse).grid(
            row=0, column=2, padx=(6, 0))
        ttk.Button(where, text='All installs', command=lambda: self.use_folder('')).grid(
            row=0, column=3, padx=(6, 0))

        top = ttk.Frame(frame)
        top.grid(row=1, column=0, sticky='ew')
        top.columnconfigure(1, weight=1)

        ttk.Label(top, text='Car', style='Heading.TLabel').grid(
            row=0, column=0, sticky='w', padx=(0, 10))

        self.query = tk.StringVar()
        self.query.trace_add('write', lambda *a: self.refill())
        entry = ttk.Entry(top, textvariable=self.query)
        entry.grid(row=0, column=1, sticky='ew')

        #: WHICH CAR AM I WORKING ON versus WHICH ONE DID I JUST EXPORT. The default puts
        #: ours first and then sorts by name, which is right for choosing and useless for
        #: finding the one written a minute ago - it lands wherever the alphabet puts it.
        self.order = tk.StringVar()
        labels = [carlibrary.SORTS[k][0] for k in ORDERS]
        chooser = ttk.Combobox(top, textvariable=self.order, values=labels,
                               state='readonly', width=16)
        chooser.grid(row=0, column=2, padx=(6, 0))
        chooser.bind('<<ComboboxSelected>>', self.reorder)

        ttk.Button(top, text='Rescan', command=self.rescan).grid(
            row=0, column=3, padx=(6, 0))

        self.tree = ttk.Treeview(frame, columns=('state',), height=7,
                                 selectmode='browse')
        self.tree.heading('#0', text='Name')
        self.tree.heading('state', text='Status')
        self.tree.column('#0', width=380, stretch=True)
        self.tree.column('state', width=260, stretch=False)
        self.tree.grid(row=2, column=0, sticky='ew', pady=(6, 4))

        bar = ttk.Scrollbar(frame, command=self.tree.yview)
        bar.grid(row=2, column=1, sticky='ns', pady=(6, 4))
        self.tree.configure(yscrollcommand=bar.set)

        #: ours are the point of the tool, so they are marked as well as sorted first
        self.tree.tag_configure('automation', foreground=theme.ACCENT)
        self.tree.tag_configure('unusable', foreground=theme.FAINT)

        self.tree.bind('<<TreeviewSelect>>', self.chose)

        self.summary = ttk.Label(frame, text='', style='Muted.TLabel')
        self.summary.grid(row=3, column=0, columnspan=2, sticky='w', pady=(4, 0))

        self.rescan()

    def on_change(self, callback):
        self.listeners.append(callback)
        if self.selected:
            callback(self.selected)

    def browse(self):
        start = self.folder.get() or first_existing(car_guesses())
        picked = filedialog.askdirectory(
            title='Which folder are the cars in?',
            initialdir=start if os.path.isdir(start) else os.path.expanduser('~'))

        if picked:
            self.use_folder(picked)

    def use_folder(self, value):
        """Look somewhere else. An empty value means every install that can be found.

        The folder is CHECKED before it is kept, because the alternative is a list that
        silently empties and gives no reason. A folder one step off - a single car, or
        `content` - is corrected rather than refused; anything with no cars under it is
        still allowed, but only after saying so, since a folder may be about to be filled.
        """
        value = (value or '').strip().strip('"')

        if not value:
            self.settings.pop('cars_root', None)
            save_settings(self.settings)
            self.rescan()
            return

        value = os.path.normpath(value)

        if not os.path.isdir(value):
            messagebox.showerror(APP, 'There is no folder there.\n\n%s' % value)
            self.folder.set(self.settings.get('cars_root') or '')
            return

        resolved = carlibrary.resolve_root(value)
        found = carlibrary.cars_in(resolved)

        if not found and not messagebox.askyesno(
                APP, 'No cars in that folder. Use it anyway?\n\n%s' % resolved):
            self.folder.set(self.settings.get('cars_root') or '')
            return

        if resolved != value:
            messagebox.showinfo(
                APP, 'The cars are in the folder above the one you picked, so that is the '
                     'one being used.\n\n%s' % resolved)

        self.settings['cars_root'] = resolved
        save_settings(self.settings)
        self.rescan()

    def rescan(self):
        #: A CHOSEN FOLDER REPLACES the discovered ones. It used to be inserted in front of
        #: them, which meant choosing a folder could only ever ADD cars - there was no way to
        #: look at one folder on its own, and picking one appeared to do nothing at all.
        chosen = self.settings.get('cars_root')
        roots = [chosen] if chosen else list(carlibrary.DEFAULT_ROOTS)

        self.folder.set(chosen or '')
        self.cars = carlibrary.discover(roots)

        summary = carlibrary.summarise(self.cars)

        if chosen:
            summary = summary or 'Nothing in that folder.'
        else:
            summary = ((summary + ' - from every install found')
                       if summary else 'No Assetto Corsa install found.')

        self.summary.configure(text=summary)
        self.refill()

    def reorder(self, _event=None):
        """Remember the chosen order and redraw. The scan is not repeated - the same cars
        are simply listed differently."""
        for key in ORDERS:
            if carlibrary.SORTS[key][0] == self.order.get():
                self.settings['sort'] = key
                save_settings(self.settings)
                break

        self.refill()

    def refill(self):
        wanted = self.settings.get('car')
        self.tree.delete(*self.tree.get_children())

        order = self.settings.get('sort', carlibrary.DEFAULT_SORT)
        self.order.set(carlibrary.SORTS.get(
            order, carlibrary.SORTS[carlibrary.DEFAULT_SORT])[0])

        for car in carlibrary.in_order(
                carlibrary.search(self.cars, self.query.get()), order):
            tags = []
            if car.from_automation:
                tags.append('automation')
            if not car.editable:
                tags.append('unusable')

            self.tree.insert('', 'end', iid=car.path, text=car.name,
                             values=(carlibrary.STATE_TEXT[car.state],), tags=tags)

        #: keep last session's car selected if it is still on screen
        if wanted and self.tree.exists(wanted):
            self.tree.selection_set(wanted)
            self.tree.see(wanted)

    def chose(self, _event=None):
        picked = (self.tree.selection() or [None])[0]
        self.selected = next((c for c in self.cars if c.path == picked), None)

        if self.selected:
            self.settings['car'] = self.selected.path
            for callback in self.listeners:
                callback(self.selected)


class PathsDialog(object):
    """Every path the app uses, shown together and all of them editable.

    Discovery gets these right on most machines, but it can only ever be a guess about
    intent: two Assetto Corsa installs, an old copy of ESRecorder still on disk, a second
    library on a drive that happens to be listed first. The earlier version of this only
    prompted for paths it had FAILED to find, which meant a wrong-but-present path was the
    one case with no way to fix it - the worst of the three.

    An empty box means "work it out for me", so a path can be handed back to discovery as
    easily as it can be pinned.
    """

    def __init__(self, parent, settings, on_save):
        self.settings = settings
        self.on_save = on_save
        self.rows = {}

        self.top = tk.Toplevel(parent)
        self.top.title('%s - paths' % APP)
        self.top.transient(parent)
        self.top.resizable(True, False)

        frame = ttk.Frame(self.top, padding=(16, 14, 16, 12))
        frame.pack(fill='both', expand=True)
        frame.columnconfigure(1, weight=1)

        ttk.Label(frame, wraplength=620, style='Muted.TLabel', text=(
            'Leave a box empty to have it found automatically. A path you type or browse to '
            'is used as given - it is never quietly swapped for another copy found '
            'elsewhere.')).grid(row=0, column=0, columnspan=3, sticky='w', pady=(0, 10))

        report = enginesim.tools_report(settings.get('library'), settings.get('recorder'),
                                        settings.get('sim'), settings.get('exports'),
                                        settings.get('cars_root'))
        keys = {'Engine recorder': 'library', 'ESRecorder app': 'recorder',
                'engine-sim': 'sim', 'Automation exports': 'exports',
                'Assetto Corsa cars': 'cars_root'}

        for i, (name, found, hint) in enumerate(report):
            key = keys[name]
            row = i * 2 + 1

            label = ttk.Label(frame, text=name)
            label.grid(row=row, column=0, sticky='w', padx=(0, 10), pady=(4, 0))

            var = tk.StringVar(value=settings.get(key) or '')
            entry = ttk.Entry(frame, textvariable=var, width=58)
            entry.grid(row=row, column=1, sticky='ew', pady=(4, 0))

            ttk.Button(frame, text='Browse...',
                       command=lambda v=var, n=name: self.browse(v, n)).grid(
                           row=row, column=2, padx=(6, 0), pady=(4, 0))

            #: What is actually in use right now, which is not the same as what is typed -
            #: an empty box still resolves to something, and the user needs to see what.
            state = ('using %s' % found) if found else ('NOT FOUND. %s' % hint)
            note = ttk.Label(frame, text=state, style='Muted.TLabel', wraplength=560,
                             justify='left')
            note.grid(row=row + 1, column=1, columnspan=2, sticky='w')

            if not found:
                note.configure(foreground=theme.BAD)

            self.rows[name] = (key, var)

        buttons = ttk.Frame(frame)
        buttons.grid(row=len(report) * 2 + 1, column=0, columnspan=3, sticky='e',
                     pady=(14, 0))

        ttk.Button(buttons, text='Find again', command=self.detect).pack(side='left')
        ttk.Button(buttons, text='Cancel', command=self.top.destroy).pack(
            side='left', padx=(8, 0))
        ttk.Button(buttons, text='Save', command=self.save,
                   style='Accent.TButton').pack(side='left', padx=(8, 0))

        self.top.grab_set()

    def browse(self, var, name):
        start = var.get()
        picked = filedialog.askdirectory(
            title='Where is %s?' % name,
            initialdir=start if os.path.isdir(start) else first_existing(car_guesses()))

        if picked:
            var.set(os.path.normpath(picked))

    def detect(self):
        """Empty every box and look again, for someone who has just installed something."""
        for key, var in self.rows.values():
            var.set('')

        enginesim.rescan()
        messagebox.showinfo(APP, 'Cleared. Press Save to use whatever is found.')

    def save(self):
        checks = {'Engine recorder': enginesim.is_library,
                  'ESRecorder app': enginesim.is_recorder, 'engine-sim': enginesim.is_sim,
                  'Automation exports': os.path.isdir,
                  'Assetto Corsa cars': enginesim.is_cars_root}

        for name, (key, var) in self.rows.items():
            value = var.get().strip().strip('"')

            #: CHECKED BEFORE IT IS SAVED. A wrong path is now honoured rather than searched
            #: past, so saving one unchecked would break the app until someone noticed.
            if value and not checks[name](os.path.normpath(value)):
                messagebox.showerror(
                    APP, 'That folder is not %s - it does not contain what it should.\n\n%s'
                    % (name, os.path.normpath(value)))
                return

            if value:
                self.settings[key] = os.path.normpath(value)
            else:
                self.settings.pop(key, None)

        enginesim.rescan()
        save_settings(self.settings)
        self.top.destroy()
        self.on_save()


class PathRow(object):
    """A label, an entry and a Browse button, which is most of this interface."""

    def __init__(self, parent, row, label, hint, pick_dir, initial):
        ttk.Label(parent, text=label).grid(row=row, column=0, sticky='w', pady=(8, 0))

        self.var = tk.StringVar(value=initial or '')
        self.pick_dir = pick_dir

        entry = ttk.Entry(parent, textvariable=self.var, width=64)
        entry.grid(row=row + 1, column=0, sticky='ew', padx=(0, 6))

        ttk.Button(parent, text='Browse...', command=self.browse).grid(row=row + 1, column=1)

        ttk.Label(parent, text=hint, style='Muted.TLabel').grid(
            row=row + 2, column=0, columnspan=2, sticky='w', pady=(2, 0))

    def browse(self):
        start = self.var.get() or ''
        start = start if os.path.isdir(start) else (os.path.dirname(start) or None)

        if self.pick_dir:
            picked = filedialog.askdirectory(initialdir=start or first_existing(car_guesses()))
        else:
            picked = filedialog.askopenfilename(
                initialdir=start or os.path.expanduser('~'),
                filetypes=[('Zipped samples', '*.zip'), ('All files', '*.*')])

        if picked:
            self.var.set(os.path.normpath(picked))

    def set(self, value):
        self.var.set(os.path.normpath(value) if value else '')

    def get(self):
        return self.var.get().strip().strip('"')


class EngineSoundTab(object):

    def __init__(self, parent, settings, app):
        self.settings = settings
        self.app = app

        #: Set by main() once the picker exists. The car list is built from one of the paths
        #: this panel can change, so saving a new one has to rebuild it - without this the
        #: list would keep showing cars from the install the user just moved away from.
        self.picker = None

        frame = ttk.Frame(parent, padding=(16, 12, 16, 14))
        frame.pack(fill='both', expand=True)
        frame.columnconfigure(0, weight=1)

        ttk.Label(frame, wraplength=620, style='Muted.TLabel', text=(
            "The car's engine is synthesised rather than sampled. Make engine sound does "
            "the whole job for the car picked above - it needs no window open and takes "
            "about a minute. The other two buttons are the manual route, for auditioning in "
            "engine-sim first or recording an unusual set of points by hand.")).grid(
                row=0, column=0, columnspan=2, sticky='w', pady=(0, 4))

        #: TOOL STATE, UP FRONT. Without this the first sign that ESRecorder is not installed
        #: was an error on pressing Prepare, which reads as the app being broken rather than
        #: as something missing that the user can go and fetch.
        self.tools = ttk.Label(frame, wraplength=560, style='Muted.TLabel', justify='left')
        self.tools.grid(row=9, column=0, sticky='w', pady=(8, 0))

        ttk.Button(frame, text='Paths...', command=self.locate).grid(
            row=9, column=1, sticky='e', pady=(8, 0))

        self.car = PathRow(frame, 1, 'Assetto Corsa car folder',
                           'Set by the picker above; browse only to override it.',
                           True, settings.get('car'))

        self.src = PathRow(frame, 4, 'Recording folder',
                           'Filled in for you by Make engine sound; browse only to override it.',
                           True, settings.get('source'))

        row = ttk.Frame(frame)
        row.grid(row=7, column=0, sticky='w', pady=(14, 6))

        #: THE WHOLE JOB, in one press. The recording engine is a library, so nothing here
        #: needs a window open or a person watching it - see esrecord.py.
        self.make = ttk.Button(row, text='Make engine sound', command=self.make_sound,
                               style='Accent.TButton')
        self.make.pack(side='left')

        #: Kept for the manual route: auditioning in engine-sim before committing, or
        #: recording an unusual set of points by hand in ESRecorder.
        self.prepare = ttk.Button(row, text='Open recorder', command=self.stage)
        self.prepare.pack(side='left', padx=(8, 0))

        self.button = ttk.Button(row, text='Install recording', command=self.run)
        self.button.pack(side='left', padx=(8, 0))

        self.status = ttk.Label(frame, text='', style='Muted.TLabel')
        self.status.grid(row=7, column=1, sticky='e', pady=(14, 6))

        self.log = tk.Text(frame, height=15, width=76, wrap='word', relief='flat',
                           padx=10, pady=8, font=('Consolas', 9),
                           background=theme.CONSOLE_BG, foreground=theme.CONSOLE_FG,
                           insertbackground=theme.CONSOLE_FG)
        self.log.grid(row=8, column=0, columnspan=2, sticky='nsew')
        frame.rowconfigure(8, weight=1)

        bar = ttk.Scrollbar(frame, command=self.log.yview)
        bar.grid(row=8, column=2, sticky='ns')
        self.log.configure(yscrollcommand=bar.set)

        self.refresh_tools()

    def refresh_tools(self):
        """Say which tools were found, and where - not merely whether."""
        rows = enginesim.tools_report(self.settings.get('library'),
                                      self.settings.get('recorder'),
                                      self.settings.get('sim'),
                                      self.settings.get('exports'),
                                      self.settings.get('cars_root'))
        lines, missing = [], False

        for name, path, hint in rows:
            if path:
                lines.append('%s: %s' % (name, path))
            else:
                missing = True
                lines.append('%s: NOT FOUND. %s' % (name, hint))

        self.tools.configure(text='\n'.join(lines),
                             foreground=theme.BAD if missing else None)
        return rows

    def locate(self):
        """Open the paths dialog. Every path, editable, not just the missing ones."""
        PathsDialog(self.app, self.settings, self.after_paths_changed)

    def after_paths_changed(self):
        rows = self.refresh_tools()

        if enginesim.missing_required(rows):
            self.status.configure(text='tools missing', foreground=theme.BAD)
        else:
            self.status.configure(text='paths saved', foreground=theme.OK)

        #: The car list is built from one of these paths, so it has to be rebuilt too.
        if self.picker is not None:
            self.picker.rescan()

    def write(self, line):
        #: Called from the worker thread, so it only queues - Tk is not thread safe
        self.app.after(0, self._write, line)

    def _write(self, line):
        self.log.insert('end', line + '\n')
        self.log.see('end')

    def make_sound(self):
        """Stage, record and install, without anything being opened or watched."""
        car = self.car.get()

        if not car:
            messagebox.showinfo(APP, 'Pick a car first.')
            return

        #: AN ELECTRIC CAR NEEDS NONE OF THE ENGINE TOOLS. Its sound is synthesised outright,
        #: so demanding a simulator and a recorder before it can start would block the one kind
        #: of car that cannot use either.
        missing = [] if evsound.is_electric(car) else \
            enginesim.missing_required(self.refresh_tools())

        if missing:
            self.status.configure(text='tools missing', foreground=theme.BAD)
            messagebox.showinfo(APP, '%s is not set up yet.\n\n%s\n\n'
                                     'Use "Paths..." once it is installed.'
                                % (missing[0][0], missing[0][2]))
            return

        self.settings['car'] = car
        save_settings(self.settings)

        self.log.delete('1.0', 'end')
        self._busy(True)
        self.status.configure(text='working...', foreground=theme.ACCENT)

        threading.Thread(target=self._make_work, args=(car,), daemon=True).start()

    def _make_work(self, car):
        try:
            #: SAY SO IF THE TOOL HAS MOVED UNDER US. Python holds the code it imported at
            #: startup, so a window left open goes on producing the old result from the old
            #: code while the file on disk says otherwise - and the job looks like it simply
            #: had no effect. Cheap to check, and it is the first thing worth ruling out.
            stale = changed_since_start()

            if stale:
                self.write('NOTE: %s changed on disk since this window opened, so this job '
                           'is running the OLD version. Close and reopen acTweaker to pick '
                           'the change up.' % ', '.join(s + '.py' for s in stale))

            #: THE ELECTRIC PATH RUNS NOTHING AND RECORDS NOTHING.
            #:
            #: engine-sim simulates COMBUSTION - cylinders, bore, stroke, exhaust - and there is
            #: no arrangement of those that makes the noise of a motor, so staging this car and
            #: recording fifty seconds of it would produce an engine for a car that has none.
            #: The sound is arithmetic instead; see evsound.
            #:
            #: It hands the same shape to the same installer, so everything past this point -
            #: blending, volume, the ext_config block - is shared with the recorded route.
            if evsound.is_electric(car):
                limiter = enginesound.read_limiter(car) or 12000.0
                out = enginesim.recordings_dir(
                    'electric-' + os.path.basename(os.path.normpath(car)))

                self.write('electric car: synthesising a motor rather than recording an engine')
                self.write('motor ceiling %.0f rpm, from the car own LIMITER' % limiter)

                if os.path.isdir(out):
                    for stale in os.listdir(out):
                        if stale.lower().endswith('.wav'):
                            os.remove(os.path.join(out, stale))

                #: An electric car has no idle; AC only holds the motor at MINIMUM so it
                #: cannot stall it. The sound has to be silent at exactly that speed.
                evsound.write_set(out, int(limiter), log=self.write,
                                  idle=evsound.read_idle(car))

                self.write('')
                self.src.set(out)
                self.settings['source'] = out
                save_settings(self.settings)

                #: electric=True also silences the donor bank's GEAR sounds. Every other
                #: transient from that bank is deliberately left alone, because a clunk from
                #: the wrong car beats silence - but a two-speed electric drive really is
                #: silent, and a manual gearbox's clack gives away what the car used to be.
                done = enginesound.install(car, out, self.write, electric=True,
                                          export_root=self.settings.get('exports'))
                self.app.after(0, self._finish, done, None)
                return

            root = enginesim.find_library(self.settings.get('library'))
            name = enginesim.stage(car, library=self.settings.get('library'),
                                   recorder=self.settings.get('recorder'),
                                   sim=self.settings.get('sim'),
                                   export_root=self.settings.get('exports'),
                                   log=self.write)

            out = enginesim.recordings_dir(name, car)

            #: EMPTIED FIRST. The installer reads every wav in this folder, so a previous
            #: recording at different rpm points would be mixed into this one - the same
            #: accumulation that once left 110 samples where 40 were expected, except here it
            #: happens before anything can notice.
            if os.path.isdir(out):
                for stale in os.listdir(out):
                    if stale.lower().endswith('.wav'):
                        os.remove(os.path.join(out, stale))

            with esrecord.Recorder(root) as rec:
                info = rec.load(log=self.write)

                #: BEFORE the fifty seconds of recording, not after. An engine that never
                #: fires still records perfectly well and still installs, and the result is
                #: the sound of a dead engine on a car nobody realises is wrong.
                rec.check_runs(info['redline'], log=self.write)

                points = esrecord.sweep_points(info['redline'])
                self.write('recording %d samples, %d rpm points from %d to %d...'
                           % (len(points), len(points) // 2, points[0][0], points[-1][0]))
                rec.record_set(points, out, info['name'], log=self.write)

            self.write('')
            self.src.set(out)
            self.settings['source'] = out
            save_settings(self.settings)

            done = enginesound.install(car, out, self.write,
                                       export_root=self.settings.get('exports'))
            self.app.after(0, self._finish, done, None)
        except (enginesim.SimError, esrecord.RecordError, enginesound.SoundError) as e:
            self.app.after(0, self._finish, None, str(e))
        except Exception as e:                                    # noqa: BLE001
            self.app.after(0, self._finish, None, '%s: %s' % (type(e).__name__, e))

    def _busy(self, working):
        state = 'disabled' if working else 'normal'
        for b in (self.make, self.prepare, self.button):
            b.configure(state=state)

    def stage(self):
        """Put the car's engine in front of ESRecorder and open it."""
        car = self.car.get()

        if not car:
            messagebox.showinfo(APP, 'Pick a car first.')
            return

        self.log.delete('1.0', 'end')
        self.status.configure(text='preparing...', foreground=theme.ACCENT)

        missing = enginesim.missing_required(self.refresh_tools())

        if missing:
            self.status.configure(text='tools missing', foreground=theme.BAD)
            messagebox.showinfo(APP, '%s is not set up yet.\n\n%s\n\n'
                                     'Use "Paths..." once it is installed.'
                                % (missing[0][0], missing[0][2]))
            return

        try:
            name = enginesim.stage(car, library=self.settings.get('library'),
                                   recorder=self.settings.get('recorder'),
                                   sim=self.settings.get('sim'),
                                   export_root=self.settings.get('exports'),
                                   log=self.write)
            enginesim.launch_recorder(self.settings.get('recorder'), log=self.write)
        except enginesim.SimError as e:
            self.status.configure(text='failed', foreground=theme.BAD)
            self._write('')
            self._write('FAILED: ' + str(e))
            messagebox.showerror(APP, str(e))
            return

        #: Filled in now so Install needs no thought, even though the folder does not exist
        #: until the recording finishes.
        found = enginesim.recording_for(name, self.settings.get('recorder'), car)
        self.src.set(found or os.path.join('engines', name))

        self.status.configure(text='record it, then press Install', foreground=theme.ACCENT)
        self._write('')
        self._write('Now record the sweep in ESRecorder, then press Install recording.')

    def run(self):
        car, src = self.car.get(), self.src.get()

        #: Recover the folder from the car if no recording was made this session. The box is
        #: emptied whenever the picked car changes (see main), so this finds THIS car's
        #: recording rather than installing the one left over from the car picked before.
        if car and not (src and os.path.isdir(src)):
            if evsound.is_electric(car):
                found = enginesim.recordings_dir(
                    'electric-' + os.path.basename(os.path.normpath(car)))
                found = found if os.path.isdir(found) else None
            else:
                try:
                    _, name = enginesim.engine_script(car, self.settings.get('exports'))
                    found = enginesim.recording_for(name, self.settings.get('recorder'), car)
                except enginesim.SimError:
                    found = None

            if found:
                src = found
                self.src.set(found)

        if not car or not src or not os.path.isdir(src):
            messagebox.showinfo(APP, 'No recording for this car yet. Press Make engine sound, '
                                     'or record it with Open recorder first.')
            return

        self.settings['car'] = car
        self.settings['source'] = src
        save_settings(self.settings)

        self.log.delete('1.0', 'end')
        self._busy(True)
        self.status.configure(text='working...', foreground=theme.ACCENT)

        #: Off the UI thread: converting sixty-odd files takes a few seconds and a frozen
        #: window looks like a crash
        threading.Thread(target=self._work, args=(car, src), daemon=True).start()

    def _work(self, car, src):
        try:
            #: electric=True for an electric car here too, or reinstalling one this way
            #: brought the donor bank's gear clunks back
            done = enginesound.install(car, src, self.write,
                                       electric=evsound.is_electric(car),
                                       export_root=self.settings.get('exports'))
            self.app.after(0, self._finish, done, None)
        except enginesound.SoundError as e:
            self.app.after(0, self._finish, None, str(e))
        except Exception as e:                                    # noqa: BLE001
            self.app.after(0, self._finish, None, '%s: %s' % (type(e).__name__, e))

    def _finish(self, done, error):
        self._busy(False)

        if error:
            self.status.configure(text='failed', foreground=theme.BAD)
            self._write('')
            self._write('FAILED: ' + error)
            messagebox.showerror(APP, error)
        else:
            self.status.configure(text='done', foreground=theme.OK)
            self._write('')
            self._write(done)


class PackageTab(object):
    """Wrap the finished car into one file somebody else can install.

    The car in content/cars is the working copy; this is the same folder as an archive whose
    top level is the car, which is what Content Manager expects when a zip is dropped on it.
    Deliberately a separate job from the sound: packaging is what you do when you are done,
    and it should be possible to package a car that never had generated sound at all.
    """

    def __init__(self, parent, settings, app):
        self.settings = settings
        self.app = app

        frame = ttk.Frame(parent, padding=(16, 12, 16, 14))
        frame.pack(fill='both', expand=True)
        frame.columnconfigure(0, weight=1)

        ttk.Label(frame, wraplength=620, style='Muted.TLabel', text=(
            "Writes <car>.zip, ready to drop on Content Manager. The archive gets a README "
            "saying what it needs, and the car is checked first - a car whose script block "
            "went missing is silent for everyone who installs it and looks perfectly fine "
            "on disk.")).grid(row=0, column=0, columnspan=2, sticky='w', pady=(0, 4))

        self.car = PathRow(frame, 1, 'Assetto Corsa car folder',
                           'Set by the picker above; browse only to override it.',
                           True, settings.get('car'))

        self.out = PathRow(frame, 4, 'Where to write the zip',
                           'Defaults to beside the car folder.',
                           True, settings.get('package_out'))

        self.button = ttk.Button(frame, text='Package car', command=self.run,
                                 style='Accent.TButton')
        self.button.grid(row=7, column=0, sticky='w', pady=(14, 6))

        self.status = ttk.Label(frame, text='', style='Muted.TLabel')
        self.status.grid(row=7, column=1, sticky='e', pady=(14, 6))

        self.log = tk.Text(frame, height=13, width=76, wrap='word', relief='flat',
                           padx=10, pady=8, font=('Consolas', 9),
                           background=theme.CONSOLE_BG, foreground=theme.CONSOLE_FG,
                           insertbackground=theme.CONSOLE_FG)
        self.log.grid(row=8, column=0, columnspan=2, sticky='nsew')
        frame.rowconfigure(8, weight=1)

        bar = ttk.Scrollbar(frame, command=self.log.yview)
        bar.grid(row=8, column=2, sticky='ns')
        self.log.configure(yscrollcommand=bar.set)

    def write(self, line):
        self.app.after(0, self._write, line)

    def _write(self, line):
        self.log.insert('end', line + '\n')
        self.log.see('end')

    def run(self):
        car = self.car.get()

        if not car:
            messagebox.showinfo(APP, 'Pick a car first.')
            return

        self.settings['car'] = car
        self.settings['package_out'] = self.out.get()
        save_settings(self.settings)

        self.log.delete('1.0', 'end')
        self.button.configure(state='disabled')
        self.status.configure(text='packing...', foreground=theme.ACCENT)

        #: A hundred megabytes of car takes a few seconds, and a frozen window reads as a
        #: crash.
        threading.Thread(target=self._work, args=(car, self.out.get() or None),
                         daemon=True).start()

    def _work(self, car, out_dir):
        try:
            made = packagecar.package(car, out_dir, self.write)
            self.app.after(0, self._finish, made, None)
        except packagecar.PackageError as e:
            self.app.after(0, self._finish, None, str(e))
        except Exception as e:                                    # noqa: BLE001
            self.app.after(0, self._finish, None, '%s: %s' % (type(e).__name__, e))

    def _finish(self, made, error):
        self.button.configure(state='normal')

        if error:
            self.status.configure(text='failed', foreground=theme.BAD)
            self._write('')
            self._write('FAILED: ' + error)
            messagebox.showerror(APP, error)
        else:
            self.status.configure(text='done', foreground=theme.OK)
            self._write('')
            self._write(made)


class Sidebar(object):
    """The job list down the left, and the panel each one shows.

    A tab strip was fine for one job and would not have been for eight. Panels are all built
    at start-up and hidden, rather than built on first use: they are cheap, and a job that
    only fails when its tab is first opened is a job whose failure nobody sees coming.
    """

    def __init__(self, root):
        self.items = {}
        self.panels = {}
        self.current = None

        self.bar = ttk.Frame(root, style='Sidebar.TFrame', width=186)
        self.bar.pack(side='left', fill='y')
        self.bar.pack_propagate(False)

        ttk.Label(self.bar, text=APP, style='Title.TLabel').pack(
            anchor='w', padx=16, pady=(18, 2))
        ttk.Label(self.bar, text='for Assetto Corsa', style='Nav.TLabel').pack(
            anchor='w', pady=(0, 14))

        self.body = ttk.Frame(root)
        self.body.pack(side='left', fill='both', expand=True)

    def add(self, name, build):
        """build(parent) returns whatever the job wants to keep, or None."""
        label = ttk.Label(self.bar, text=name, style='Nav.TLabel', cursor='hand2')
        label.pack(fill='x')
        label.bind('<Button-1>', lambda _e, n=name: self.show(n))

        panel = ttk.Frame(self.body)
        kept = build(panel)

        self.items[name] = label
        self.panels[name] = panel

        if self.current is None:
            self.show(name)
        return kept

    def show(self, name):
        if name == self.current:
            return
        if self.current is not None:
            self.items[self.current].configure(style='Nav.TLabel')
            self.panels[self.current].pack_forget()

        self.current = name
        self.items[name].configure(style='NavOn.TLabel')
        self.panels[name].pack(fill='both', expand=True)


def placeholder(note):
    """A job that is named but not written yet, said plainly rather than left blank."""
    def build(parent):
        ttk.Label(parent, text='Not built yet', style='Heading.TLabel').pack(
            anchor='w', padx=16, pady=(18, 4))
        ttk.Label(parent, text=note, style='Muted.TLabel', wraplength=560,
                  justify='left').pack(anchor='w', padx=16)
    return build


def main():
    settings = load_settings()

    root = tk.Tk()
    root.title('%s %s' % (APP, version.VERSION))
    root.minsize(940, 760)

    theme.apply(root)

    side = Sidebar(root)

    picker = CarPicker(side.body, settings)
    ttk.Separator(side.body, orient='horizontal').pack(fill='x', padx=16)

    tab = side.add('Engine sound', lambda p: EngineSoundTab(p, settings, root))
    pack = side.add('Package car', lambda p: PackageTab(p, settings, root))

    #: Automation's grip figures run lower than AC's own cars' (measured 2026-12-04); the export
    #: keeps Automation's number and this turns it up or down per car without a re-export.
    grip = side.add('Tyre grip', lambda p: grippanel.GripTab(p, settings, root, title=APP))

    #: the picker drives the tab's own path box rather than replacing it, so a car that
    #: lives somewhere the scan does not reach can still be typed in by hand
    def car_picked(car):
        #: A NEW CAR EMPTIES THE RECORDING BOX. It used to keep the previous car's folder, and
        #: Install recording then put that car's engine into this one.
        if tab.car.var.get() != car.path:
            tab.src.set('')
        tab.car.var.set(car.path)

    picker.on_change(car_picked)
    picker.on_change(lambda car: pack.car.var.set(car.path))
    picker.on_change(lambda car: grip.set_car(car.path))
    tab.picker = picker

    #: RETIRED 2026-09-01. Flames moved into AC itself as a CSP Lua app - the source is
    #: in acApps/acTweakerFlames, installed to AC's apps/lua/. Anything positional is better
    #: being drawn properly, and carmodel.py went with it: it existed only to approximate a
    #: car AC renders correctly for free.
    side.add('Flames', placeholder(
        "Moved into Assetto Corsa. Load the car in a Practice session and enable the "
        "acTweaker Flames app from the right-hand sidebar - it draws each flame on the real "
        "car, where you can see it against the actual exhaust. Positional jobs belong in "
        "the game; this window keeps the ones that do not, like engine sound."))

    side.add('Tyre sidewalls', placeholder(
        "Automation gives the tyre a flat tint and one 512x256 normal map covering both "
        "sidewalls and the tread, so the lettering exists only as relief - about 60x12 "
        "texels of it - and there is no white anywhere. Crisp painted lettering is new "
        "artwork rather than a transport bug, which is why it belongs here."))

    #: RETIRED 2026-09-16, the same reasoning as Flames above. Seating a driver is judged by
    #: eye against a cockpit, so it belongs where the cockpit is already being drawn - see
    #: acApps/acTweakerDriver. It also previews live, which nothing outside the game can.
    side.add('Driver pose', placeholder(
        "Moved into Assetto Corsa. Load the car in a Practice session and enable the "
        "acTweaker Driver app from the right-hand sidebar - it draws the driver's skeleton "
        "on the real car and moves him as you drag, so you can see him against the actual "
        "seat and wheel. It edits driver_base_pos.knh and keeps the original as a .bak. "
        "Positional jobs belong in the game; this window keeps the ones that do not, like "
        "engine sound."))

    #: WHAT 'DASHBOARDS' WAS HOLDING A PLACE FOR. The needles, the steering wheel, the spinners
    #: and the active wing all come from `~prop:` markers in the car's description, and writing
    #: those by hand - or with a BeamNG tool that asks for a fixture's local axes - was the part
    #: that made them tedious. This builds them from what the part looks like.
    side.add('Prop markers', lambda p: propspanel.PropMarkersTab(p, settings, root,
                                                                 save=save_settings))

    #: A newer release lights up the Updates entry; the start-up check also asks, once per
    #: version, whether to go and look - "not now" is remembered so it does not nag.
    def update_found(release, quiet):
        side.items['Updates'].configure(text='Updates  (%s is out)' % release.version)
        if not quiet or settings.get('update_dismissed') == release.version:
            return
        if messagebox.askyesno(APP, 'Version %s of the exporter and acTweaker is out (you have '
                                    '%s).\n\nOpen the Updates page?'
                                    % (release.version, version.VERSION)):
            side.show('Updates')
        else:
            settings['update_dismissed'] = release.version
            save_settings(settings)

    updates = side.add('Updates', lambda p: updatespanel.UpdatesTab(
        p, settings, root, save=save_settings, on_found=update_found))
    updatespanel.start_up_check(updates, settings)

    root.mainloop()


def selftest(report, engine_mr=None):
    """`acTweaker.exe --selftest <report> [engine.mr]` - the packaged build checking itself.

    A windowed exe has no console, so this writes its answers to `report` and exits. It exists
    for tools/build_actweaker.py and make_release.py: the riskiest thing about the packaged
    copy is ctypes finding the bundled recorder and its script tree from inside it, which no
    test of the .py sources can show. Given an engine.mr it stages and compiles it too, in a
    folder of its own, and puts main.mr back exactly as it was.
    """
    #: Absolute before anything else: the Recorder changes the working directory.
    report = os.path.abspath(report)
    engine_mr = os.path.abspath(engine_mr) if engine_mr else None
    lines = ['acTweaker %s' % version.VERSION, 'frozen %s' % bool(getattr(sys, 'frozen', False)),
             'here %s' % HERE]
    ok = True

    try:
        root = enginesim.find_library(None)
        lines.append('library %s' % root)

        with esrecord.Recorder(root) as rec:
            lines.append('recorder version %s' % rec.version())

            if engine_mr:
                assets = os.path.join(root, 'es', 'assets')
                main_mr = os.path.join(assets, 'main.mr')
                before = open(main_mr, 'rb').read()
                folder = os.path.join(assets, 'engines', '_selftest')
                os.makedirs(folder, exist_ok=True)
                shutil.copyfile(engine_mr, os.path.join(folder, 'engine.mr'))

                try:
                    with open(main_mr, 'w', encoding='utf-8', newline='') as f:
                        f.write('import "engine_sim.mr"\nimport "engines/_selftest/engine.mr"\n\nmain()\n')
                    info = rec.load(log=lambda *a: None)
                    lines.append('compiled %s, redline %.0f' % (info['name'], info['redline']))
                finally:
                    with open(main_mr, 'wb') as f:
                        f.write(before)
                    shutil.rmtree(folder, ignore_errors=True)
    except Exception as e:                                          # noqa: BLE001
        ok = False
        lines.append('FAILED %s: %s' % (type(e).__name__, e))

    #: The updater needs HTTPS inside the packaged build: ssl and its certificates, which
    #: PyInstaller bundles only if something pulls them in. Checked without the network.
    try:
        import ssl
        import updater
        context = ssl.create_default_context()
        lines.append('updater ready, %s, %d CA certificates'
                     % (ssl.OPENSSL_VERSION, len(context.get_ca_certs())))
        if not updater.can_install() and getattr(sys, 'frozen', False):
            raise RuntimeError('the packaged build says it cannot install updates')
    except Exception as e:                                          # noqa: BLE001
        ok = False
        lines.append('FAILED updater %s: %s' % (type(e).__name__, e))

    lines.append('OK' if ok else 'NOT OK')

    with open(report, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')

    return 0 if ok else 1


if __name__ == '__main__':
    if len(sys.argv) >= 3 and sys.argv[1] == '--selftest':
        sys.exit(selftest(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None))
    main()
