"""The Prop markers job: describe a moving part in its own terms, get the `~prop:` marker for it.

All the rules live in propmarkers.py and are tested there; this is only the window.
"""
import math
import tkinter as tk
from tkinter import ttk

import propmarkers as pm
import theme


AXIS_COLOURS = {'red': '#e06a6a', 'green': '#6cc27c', 'blue': '#6aa6e6'}


class PropPreview(object):
    """An animated drawing of what one marker makes its part do.

    Driven only by the MARKER - through pm.seen_angle - never by the fields that built it, so a
    marker read out of a car's description previews exactly as the exporters will move it. Seen
    along the marker's gizmo arrow, from the side the "arrow points toward me" box says.

    Small on purpose: it sits beside the fields in a window whose minimum width leaves under
    200 pixels there.
    """

    SIZE = 176
    FRAME_MS = 33

    def __init__(self, parent):
        self.canvas = tk.Canvas(parent, width=self.SIZE, height=self.SIZE + 22,
                                background=theme.PANEL, highlightthickness=0)
        self.marker = None
        self.unit = None
        self.toward = False
        self.phase = 0.0
        self.canvas.after(self.FRAME_MS, self.tick)

    def show(self, marker, unit=None, toward=False):
        self.marker, self.unit, self.toward = marker, unit, toward

    def tick(self):
        try:
            if self.canvas.winfo_viewable():
                self.phase += self.FRAME_MS / 1000.0
                self.draw()
            self.canvas.after(self.FRAME_MS, self.tick)
        except tk.TclError:
            pass  # the window has gone

    # ------------------------------------------------------------------ drawing

    def draw(self):
        c = self.canvas
        c.delete('all')
        marker = self.marker
        mid = self.SIZE / 2.0

        if marker is None or not any(abs(v) > 1e-9 for v in marker.rot):
            c.create_text(mid, mid, text='no marker to preview', fill=theme.FAINT,
                          font=theme.FONT_SMALL)
            return

        preset = pm.preset_for(marker.function)
        kind = preset['kind'] if preset else 'gauge'
        axis = pm.motion_axis(marker)

        #: Which view this is, in the arrow's own colour: a cross is an arrow going away from
        #: you, a dot one coming at you - the usual drawing convention for an axis end-on.
        colour = AXIS_COLOURS[axis[0]]
        c.create_oval(6, 6, 18, 18, outline=colour, width=2)
        if self.toward:
            c.create_oval(10, 10, 14, 14, fill=colour, outline=colour)
        else:
            c.create_line(9, 9, 15, 15, fill=colour, width=2)
            c.create_line(15, 9, 9, 15, fill=colour, width=2)
        c.create_text(24, 12, anchor='w', fill=colour, font=theme.FONT_SMALL,
                      text='%s arrow %s' % (axis[1], 'toward you' if self.toward else 'away'))

        #: One slow sweep there and back, eased at the ends so the turn-around reads as a stop.
        wave = 0.5 - 0.5 * math.cos(self.phase * math.pi / 2.0)

        readout = getattr(self, 'draw_' + kind)(marker, preset, wave, mid, mid + 10)

        c.create_text(mid, self.SIZE + 10, text=readout, fill=theme.TEXT, font=theme.FONT_BOLD)

    def seen(self, value):
        return pm.seen_angle(self.marker, value, self.toward)

    def px(self, n):
        """A length drawn for a 240 pixel preview, at this one's size."""
        return n * self.SIZE / 240.0

    @staticmethod
    def point(cx, cy, radius, clockwise_from_top):
        a = math.radians(clockwise_from_top)
        return cx + radius * math.sin(a), cy - radius * math.cos(a)

    def draw_gauge(self, marker, preset, wave, cx, cy):
        c = self.canvas
        low, high = marker.low, marker.high
        span = self.seen(high) - self.seen(low)

        #: THE DIAL IS CENTRED ON THE TOP, which is a drawing choice: where the first mark really
        #: sits is wherever the needle was modelled at rest. Only the direction and the angle are
        #: the marker's.
        rest = -span / 2.0
        radius = self.px(96)

        units = pm.UNITS[preset['units']] if preset else [('', lambda v: v)]
        chosen = [u for u in units if u[0] == self.unit] or units[:1]
        back = pm._inverse(chosen[0][1])

        ticks = 10
        for i in range(ticks + 1):
            value = low + (high - low) * i / float(ticks)
            at = rest + self.seen(value) - self.seen(low)
            major = i % 5 == 0
            x0, y0 = self.point(cx, cy, radius - self.px(16 if major else 9), at)
            x1, y1 = self.point(cx, cy, radius, at)
            c.create_line(x0, y0, x1, y1, fill=theme.TEXT if major else theme.MUTED,
                          width=2 if major else 1)
            if major:
                tx, ty = self.point(cx, cy, radius - self.px(36), at)
                c.create_text(tx, ty, text=pm.number(round(back(value), 1)), fill=theme.MUTED,
                              font=theme.FONT_SMALL)

        value = low + (high - low) * wave
        at = rest + self.seen(value) - self.seen(low)
        nx, ny = self.point(cx, cy, radius - self.px(6), at)
        c.create_line(cx, cy, nx, ny, fill=theme.ACCENT, width=3, capstyle='round')
        c.create_oval(cx - 5, cy - 5, cx + 5, cy + 5, fill=theme.TEXT, outline='')

        return '%s %s' % (pm.number(round(back(value), 1)), chosen[0][0])

    def draw_steering(self, marker, preset, wave, cx, cy):
        c = self.canvas
        lock = marker.high
        #: Full lock left to full lock right and back. Right is a NEGATIVE steering value.
        value = lock * (1.0 - 2.0 * wave)
        at = self.seen(value)
        radius = self.px(90)

        c.create_oval(cx - radius, cy - radius, cx + radius, cy + radius, outline=theme.TEXT,
                      width=7)
        for spoke in (90, 180, 270):
            x, y = self.point(cx, cy, radius - 3, at + spoke)
            c.create_line(cx, cy, x, y, fill=theme.MUTED, width=5)
        hub = self.px(20)
        c.create_oval(cx - hub, cy - hub, cx + hub, cy + hub, fill=theme.RAISED,
                      outline=theme.MUTED)

        #: The top-centre stripe, so turns past 360 still read.
        x0, y0 = self.point(cx, cy, radius - 4, at)
        x1, y1 = self.point(cx, cy, radius + 4, at)
        c.create_line(x0, y0, x1, y1, fill=theme.ACCENT, width=8)

        if abs(value) < 0.5:
            return 'straight ahead'
        return 'steering %.0f° %s' % (abs(value), 'right' if value < 0 else 'left')

    def draw_spin(self, marker, preset, wave, cx, cy):
        c = self.canvas
        #: The value keeps rising, as an engine's rotation angle does.
        at = self.seen(self.phase * 180.0)
        radius = self.px(84)

        c.create_oval(cx - radius, cy - radius, cx + radius, cy + radius, outline=theme.MUTED,
                      width=2)
        for blade in range(5):
            x, y = self.point(cx, cy, radius - 5, at + blade * 72)
            c.create_line(cx, cy, x, y, fill=theme.ACCENT if blade == 0 else theme.TEXT,
                          width=5 if blade == 0 else 3)
        c.create_oval(cx - 7, cy - 7, cx + 7, cy + 7, fill=theme.RAISED, outline=theme.MUTED)

        return 'turns %s' % ('clockwise' if self.seen(1.0) - self.seen(0.0) > 0
                             else 'counter-clockwise')

    def draw_wing(self, marker, preset, wave, cx, cy):
        c = self.canvas
        at = self.seen(wave)
        half = self.px(80)

        #: The wing's chord, pivoting at its middle, from flat at rest.
        c.create_line(cx - half, cy, cx + half, cy, fill=theme.FAINT, dash=(4, 4))
        x0, y0 = self.point(cx, cy, half, at - 90)
        x1, y1 = self.point(cx, cy, half, at + 90)
        c.create_line(x0, y0, x1, y1, fill=theme.TEXT, width=7, capstyle='round')
        c.create_oval(cx - 4, cy - 4, cx + 4, cy + 4, fill=theme.ACCENT, outline='')

        return 'wing %.0f%%, %.0f°' % (wave * 100, abs(at))

    def draw_pbrake(self, marker, preset, wave, cx, cy):
        """A door, drawn from its hinge: shut at rest, open at a pulled lever."""
        c = self.canvas
        at = self.seen(wave)
        leaf = self.px(110)

        #: THE HINGE IS THE PIVOT, not the middle - which is the whole difference
        #: between this and the wing above, and the thing worth seeing before export.
        c.create_line(cx, cy, cx + leaf, cy, fill=theme.FAINT, dash=(4, 4))
        x1, y1 = self.point(cx, cy, leaf, at)
        c.create_line(cx, cy, x1, y1, fill=theme.TEXT, width=7, capstyle='round')
        c.create_oval(cx - 5, cy - 5, cx + 5, cy + 5, fill=theme.ACCENT, outline='')

        return 'brake %.0f%%, %.0f° open' % (wave * 100, abs(at))


class PropMarkersTab(object):

    #: The settings key the list is kept under: the markers' own text, one string each.
    SAVED = 'prop_markers'

    def __init__(self, parent, settings, app, save=None):
        self.app = app
        self.markers = []
        self.settings = settings
        self.save = save

        frame = ttk.Frame(parent, padding=(16, 12, 16, 14))
        frame.pack(fill='both', expand=True)
        frame.columnconfigure(1, weight=1)
        frame.columnconfigure(3, weight=1)

        ttk.Label(frame, wraplength=640, style='Muted.TLabel', text=(
            "Builds the ~prop: markers that go in a car's description in Automation. Pick the "
            "gizmo arrow the part turns about in Automation's fixture editor, which way and how "
            "far it turns and what its scale reads, then paste the result into the description. "
            "The same marker works for the Assetto Corsa and the BeamNG exporter.")).grid(
            row=0, column=0, columnspan=5, sticky='w', pady=(0, 10))

        #: ---- the part
        self.preset = tk.StringVar(value=pm.PRESETS[0]['label'])
        self.fixture = tk.StringVar(value='')
        self.axis = tk.StringVar(value='green')
        self.toward = tk.BooleanVar(value=False)
        self.clockwise = tk.BooleanVar(value=True)
        self.sweep = tk.StringVar()
        self.start = tk.StringVar()
        self.end = tk.StringVar()
        self.unit = tk.StringVar()

        #: THE FIELDS AND THE PREVIEW SHARE A ROW OF THEIR OWN, so the preview's column does not
        #: take width from the marker, the list and everything else below that spans the window.
        fields = ttk.Frame(frame)
        fields.grid(row=1, column=0, columnspan=5, sticky='ew')
        fields.columnconfigure(4, weight=1)

        self.preview = PropPreview(fields)
        self.preview.canvas.grid(row=1, column=5, rowspan=5, sticky='ne', padx=(12, 0))
        self.previewing_list = False

        ttk.Label(fields, text='Part').grid(row=1, column=0, sticky='w', padx=(0, 8), pady=3)
        self.preset_box = ttk.Combobox(fields, textvariable=self.preset, state='readonly',
                                       values=[p['label'] for p in pm.PRESETS], width=30)
        self.preset_box.grid(row=1, column=1, sticky='w', pady=3)

        ttk.Label(fields, text='Fixture number').grid(row=1, column=2, sticky='e',
                                                     padx=(16, 8), pady=3)
        ttk.Entry(fields, textvariable=self.fixture, width=8).grid(row=1, column=3, sticky='w',
                                                                  pady=3)


        #: THE AXIS BY GIZMO COLOUR, as Automation's fixture editor draws it and as AutoBeam asks
        #: for it - the labels carry the arrow's own colour so the match is at a glance.
        style = ttk.Style(fields)
        for key, colour in (('red', '#e06a6a'), ('green', '#6cc27c'), ('blue', '#6aa6e6')):
            style.configure('%s.TRadiobutton' % key.title(), background=theme.GROUND,
                            foreground=colour, indicatorbackground=theme.RAISED,
                            indicatorforeground=theme.ACCENT)

        ttk.Label(fields, text='Rotation axis').grid(row=2, column=0, sticky='w', padx=(0, 8),
                                                    pady=3)
        axes = ttk.Frame(fields)
        axes.grid(row=2, column=1, columnspan=4, sticky='w', pady=3)
        for key, label, _index, _flip in pm.AXES:
            ttk.Radiobutton(axes, text=label, variable=self.axis, value=key,
                            style='%s.TRadiobutton' % key.title()).pack(side='left',
                                                                        padx=(0, 12))

        ttk.Label(fields, text='Direction').grid(row=3, column=0, sticky='w', padx=(0, 8), pady=3)
        turns = ttk.Frame(fields)
        turns.grid(row=3, column=1, columnspan=4, sticky='w', pady=3)
        ttk.Radiobutton(turns, text='Clockwise', variable=self.clockwise,
                        value=True).pack(side='left')
        ttk.Radiobutton(turns, text='Counter-clockwise', variable=self.clockwise,
                        value=False).pack(side='left', padx=(10, 0))
        ttk.Checkbutton(turns, text='Arrow points toward me',
                        variable=self.toward).pack(side='left', padx=(16, 0))

        self.sweep_label = ttk.Label(fields)
        self.sweep_label.grid(row=4, column=0, sticky='w', padx=(0, 8), pady=3)
        self.sweep_entry = ttk.Entry(fields, textvariable=self.sweep, width=10)
        self.sweep_entry.grid(row=4, column=1, sticky='w', pady=3)

        self.scale_row = ttk.Frame(fields)
        self.scale_row.grid(row=5, column=0, columnspan=5, sticky='w', pady=3)
        ttk.Label(self.scale_row, text='Scale reads from').pack(side='left', padx=(0, 8))
        self.start_entry = ttk.Entry(self.scale_row, textvariable=self.start, width=10)
        self.start_entry.pack(side='left')
        ttk.Label(self.scale_row, text='to').pack(side='left', padx=8)
        self.end_entry = ttk.Entry(self.scale_row, textvariable=self.end, width=10)
        self.end_entry.pack(side='left')
        self.unit_box = ttk.Combobox(self.scale_row, textvariable=self.unit, state='readonly',
                                     width=18)
        self.unit_box.pack(side='left', padx=(8, 0))

        #: ---- the result
        ttk.Label(frame, text='Marker', style='Heading.TLabel').grid(
            row=6, column=0, sticky='w', pady=(14, 4))
        self.result = tk.StringVar()
        out = ttk.Entry(frame, textvariable=self.result, state='readonly',
                        font=('Consolas', 10))
        out.grid(row=7, column=0, columnspan=4, sticky='ew')

        buttons = ttk.Frame(frame)
        buttons.grid(row=7, column=4, sticky='e', padx=(8, 0))
        ttk.Button(buttons, text='Copy', command=self.copy_one).pack(side='left')
        self.add_button = ttk.Button(buttons, text='Add to list', style='Accent.TButton',
                                     command=self.add)
        self.add_button.pack(side='left', padx=(6, 0))

        self.status = ttk.Label(frame, text='', style='Muted.TLabel')
        self.status.grid(row=8, column=0, columnspan=5, sticky='w', pady=(4, 0))

        #: ---- the car's list
        ttk.Label(frame, text='This car', style='Heading.TLabel').grid(
            row=9, column=0, sticky='w', pady=(14, 4))

        #: THE MARKER ITSELF IS SHOWN, not only what it does: the description is a reading of
        #: the marker, and the marker is what goes in the car.
        self.tree = ttk.Treeview(frame, columns=('what', 'marker'), show='headings', height=8,
                                 selectmode='extended')
        self.tree.heading('what', text='What each marker does')
        self.tree.heading('marker', text='Marker')
        self.tree.column('what', anchor='w', stretch=True, width=380)
        self.tree.column('marker', anchor='w', stretch=True, width=300)
        self.tree.grid(row=10, column=0, columnspan=4, sticky='nsew')
        frame.rowconfigure(10, weight=1)

        bar = ttk.Scrollbar(frame, command=self.tree.yview)
        bar.grid(row=10, column=4, sticky='nsw')
        self.tree.configure(yscrollcommand=bar.set)
        self.tree.bind('<<TreeviewSelect>>', lambda _e: self.preview_selected())
        self.tree.bind('<Control-c>', lambda _e: self.copy_selected())

        listing = ttk.Frame(frame)
        listing.grid(row=11, column=0, columnspan=5, sticky='w', pady=(6, 0))
        ttk.Button(listing, text='Copy all', style='Accent.TButton',
                   command=self.copy_all).pack(side='left')
        #: ONE MARKER AT A TIME, TOO. Only the whole list could be copied, so a single marker -
        #: one gauge read out of a car's description to be fixed, say - could not be got back out
        #: on its own. The "Copy" button up by the Marker box copies what the fields are building,
        #: not anything in this list. Several can be picked with Ctrl or Shift, as for Remove.
        ttk.Button(listing, text='Copy selected', command=self.copy_selected).pack(side='left',
                                                                                  padx=(6, 0))
        ttk.Button(listing, text='Remove selected', command=self.remove).pack(side='left',
                                                                             padx=(6, 0))
        ttk.Button(listing, text='Clear', command=self.clear).pack(side='left', padx=(6, 0))

        #: ---- reading an existing description
        ttk.Label(frame, text='Read a description', style='Heading.TLabel').grid(
            row=12, column=0, sticky='w', pady=(14, 4))
        self.paste = tk.Text(frame, height=3, wrap='word', relief='flat', padx=8, pady=6,
                             font=('Consolas', 9), background=theme.CONSOLE_BG,
                             foreground=theme.CONSOLE_FG, insertbackground=theme.CONSOLE_FG)
        self.paste.grid(row=13, column=0, columnspan=4, sticky='ew')
        ttk.Button(frame, text='Read markers', command=self.read).grid(
            row=13, column=4, sticky='ne', padx=(8, 0))

        #: ---- wiring
        self.preset_box.bind('<<ComboboxSelected>>', lambda _e: self.load_preset())
        for var in (self.fixture, self.axis, self.toward, self.clockwise, self.sweep, self.start,
                    self.end, self.unit):
            var.trace_add('write', lambda *_a: self.update())

        self.current = None
        self.load_preset()
        self.restore()

    # ------------------------------------------------------------------ building

    def selected_preset(self):
        for preset in pm.PRESETS:
            if preset['label'] == self.preset.get():
                return preset
        return pm.PRESETS[0]

    def load_preset(self):
        """Put a part's own sensible values in, and show only the fields it uses."""
        preset = self.selected_preset()
        self.current = None

        self.axis.set(preset['axis'])
        self.toward.set(False)
        self.clockwise.set(True)
        self.sweep.set(pm.number(preset['sweep']))
        self.start.set(pm.number(preset['start']))
        self.end.set(pm.number(preset['end']))

        units = [u[0] for u in pm.UNITS[preset['units']]]
        self.unit_box.configure(values=units)
        self.unit.set(units[0])

        kind = preset['kind']

        self.sweep_label.configure(text={
            'gauge': 'Sweep, first to last mark (degrees)',
            'steering': 'Lock, centre to full (degrees)',
            'wing': 'Wing travel (degrees)',
            'pbrake': 'How far it swings when the brake is pulled (degrees)',
            'spin': 'Sweep (degrees)',
        }[kind])

        self.sweep_entry.configure(state='disabled' if kind == 'spin' else 'normal')

        if kind == 'gauge':
            self.scale_row.grid()
        else:
            self.scale_row.grid_remove()

        self.current = preset
        self.update()

    def build(self):
        """The marker for what is on screen, or raise MarkerError saying what is missing."""
        preset = self.current or self.selected_preset()

        if not self.fixture.get().strip():
            raise pm.MarkerError("type the fixture's number from Automation's Fixtures panel")

        def as_float(var, what):
            try:
                return float(var.get().strip())
            except ValueError:
                raise pm.MarkerError('%s has to be a number' % what)

        kind = preset['kind']
        sweep = None if kind == 'spin' else as_float(self.sweep, 'the sweep')
        start = end = None

        if kind == 'gauge':
            start = as_float(self.start, 'the first mark')
            end = as_float(self.end, 'the last mark')

        return pm.build(preset['key'], self.fixture.get().strip(), sweep=sweep,
                        clockwise=bool(self.clockwise.get()), axis=self.axis.get(),
                        start=start, end=end, unit=self.unit.get() or None,
                        toward=bool(self.toward.get()))

    def update(self):
        if self.current is None:
            return

        try:
            marker = self.build()
        except pm.MarkerError as problem:
            self.result.set('')
            if not self.previewing_list:
                self.preview.show(None)
            self.status.configure(text=str(problem), foreground=theme.WARN)
            self.add_button.configure(state='disabled')
            return

        self.result.set(marker.text())
        self.previewing_list = False
        self.preview.show(marker, unit=self.unit.get() or None, toward=bool(self.toward.get()))
        #: In the unit on screen: stating a scale typed in F back in C read like a mistake.
        self.status.configure(text=pm.describe(marker, unit=self.unit.get() or None),
                              foreground=theme.MUTED)
        self.add_button.configure(state='normal')

    # ------------------------------------------------------------------ the list

    def refresh(self):
        self.tree.delete(*self.tree.get_children())
        for i, marker in enumerate(self.markers):
            self.tree.insert('', 'end', iid=str(i), values=(pm.describe(marker), marker.text()))
        self.remember()

    def remember(self):
        """KEEP THE LIST. It lived only in the window, so closing acTweaker lost every marker
        built. Saved as the markers' own text - the same thing that goes in the description -
        so it reads back through the same parser as a pasted description does. Every change to
        the list comes through refresh, so this is called on each one."""
        texts = [m.text() for m in self.markers]

        if texts:
            self.settings[self.SAVED] = texts
        elif self.SAVED in self.settings:
            del self.settings[self.SAVED]
        else:
            return

        if self.save is not None:
            self.save(self.settings)

    def restore(self):
        saved = self.settings.get(self.SAVED)

        if not isinstance(saved, list):
            return

        self.markers = pm.parse(' '.join(t for t in saved if isinstance(t, str)))
        self.tree.delete(*self.tree.get_children())
        for i, marker in enumerate(self.markers):
            self.tree.insert('', 'end', iid=str(i), values=(pm.describe(marker), marker.text()))

    def preview_selected(self):
        """Preview a marker picked in the list - one read out of a car's description included."""
        chosen = self.tree.selection()
        if not chosen:
            return
        marker = self.markers[int(chosen[0])]
        self.previewing_list = True
        self.preview.show(marker, toward=bool(self.toward.get()))
        self.status.configure(text='previewing: ' + pm.describe(marker), foreground=theme.MUTED)

    def add(self):
        try:
            marker = self.build()
        except pm.MarkerError:
            return

        #: One marker per fixture and function: adding the same part again replaces it, which
        #: is what fixing a wrong sweep should do rather than leaving both in the description.
        self.markers = [m for m in self.markers
                        if not (m.fixture == marker.fixture and m.function == marker.function)]
        self.markers.append(marker)
        self.refresh()

    def remove(self):
        drop = set(int(i) for i in self.tree.selection())
        self.markers = [m for i, m in enumerate(self.markers) if i not in drop]
        self.refresh()

    def clear(self):
        self.markers = []
        self.refresh()

    def read(self):
        found = pm.parse(self.paste.get('1.0', 'end'))

        if not found:
            self.status.configure(text='no complete ~prop: markers in that text',
                                  foreground=theme.WARN)
            return

        for marker in found:
            self.markers = [m for m in self.markers
                            if not (m.fixture == marker.fixture
                                    and m.function == marker.function)]
            self.markers.append(marker)

        self.refresh()
        self.status.configure(text='read %d marker(s)' % len(found), foreground=theme.OK)

    # ------------------------------------------------------------------ clipboard

    def _clip(self, text, note):
        self.app.clipboard_clear()
        self.app.clipboard_append(text)
        self.status.configure(text=note, foreground=theme.OK)

    def copy_one(self):
        if self.result.get():
            self._clip(self.result.get(), 'marker copied')

    def copy_selected(self):
        """The markers picked in the list, in list order, space-separated like Copy all."""
        chosen = sorted(int(i) for i in self.tree.selection())

        if not chosen:
            self.status.configure(text='pick one or more markers in the list first',
                                  foreground=theme.WARN)
            return

        picked = [self.markers[i] for i in chosen]
        self._clip(' '.join(m.text() for m in picked),
                   '%d marker%s copied' % (len(picked), '' if len(picked) == 1 else 's'))

    def copy_all(self):
        if self.markers:
            #: Space-separated: Automation's description box is one line of text, and both
            #: exporters find markers by their ~ delimiters, not by line.
            self._clip(' '.join(m.text() for m in self.markers),
                       '%d marker(s) copied - paste them into the car\'s description'
                       % len(self.markers))
