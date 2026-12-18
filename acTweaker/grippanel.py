"""The Tyre grip job: one percentage on the picked car's grip. The rules live in tyregrip.py."""
import os
import tkinter as tk
from tkinter import messagebox, ttk

import theme
import tyregrip

#: What the numbers mean, from cars that ship with AC (measured 2026-12-04, lateral grip at the
#: tyre's reference load). Not targets - just something to hold a figure up against.
REFERENCE = ("For scale, AC's own cars: Kunos' AMG GT3 slicks 1.54-1.58, the MX-5 Cup's slicks "
             "1.46, a typical AC street tyre about 1.26. Automation's figures run lower than AC's "
             "- a GT3 on Automation's hard race tyre exports at about 1.37.")


class GripTab(object):
    def __init__(self, parent, settings, app, title='acTweaker'):
        self.settings = settings
        self.app = app
        self.title = title
        self.car = None
        self.current = None

        frame = ttk.Frame(parent, padding=(16, 12, 16, 14))
        frame.pack(fill='both', expand=True)
        frame.columnconfigure(0, weight=1)

        ttk.Label(frame, wraplength=620, style='Muted.TLabel', justify='left', text=(
            "Turns the picked car's tyre grip up or down, in percent of what Automation gave "
            "it - every compound, braking and cornering alike. The exported figures are kept "
            "in tyres.ini, so 0% always puts them back exactly; re-exporting the car resets it "
            "too.")).grid(row=0, column=0, columnspan=3, sticky='w', pady=(0, 10))

        self.car_label = ttk.Label(frame, text='Pick a car above.', style='Heading.TLabel')
        self.car_label.grid(row=1, column=0, columnspan=3, sticky='w')

        #: the slider and its readout in one row of their own, so the readout sits beside the
        #: slider instead of out at the far edge of the wide table below
        row = ttk.Frame(frame)
        row.grid(row=2, column=0, columnspan=3, sticky='w', pady=(14, 2))
        ttk.Label(row, text='%d%%' % tyregrip.MIN_PERCENT, style='Muted.TLabel').pack(side='left')
        self.var = tk.DoubleVar(value=0.0)
        self.scale = ttk.Scale(row, from_=tyregrip.MIN_PERCENT, to=tyregrip.MAX_PERCENT,
                               variable=self.var, orient='horizontal', length=380,
                               command=self.moved)
        self.scale.pack(side='left', padx=8)
        ttk.Label(row, text='+%d%%' % tyregrip.MAX_PERCENT, style='Muted.TLabel').pack(side='left')
        self.percent = ttk.Label(row, text='+0%', style='Heading.TLabel', width=6)
        self.percent.pack(side='left', padx=(16, 0))

        buttons = ttk.Frame(frame)
        buttons.grid(row=4, column=0, columnspan=3, sticky='w', pady=(14, 6))
        self.apply_button = ttk.Button(buttons, text='Apply', style='Accent.TButton',
                                       command=self.apply)
        self.apply_button.pack(side='left')
        self.reset_button = ttk.Button(buttons, text='Back to exported grip',
                                       command=lambda: self.apply(0))
        self.reset_button.pack(side='left', padx=(8, 0))
        self.status = ttk.Label(buttons, text='', style='Muted.TLabel')
        self.status.pack(side='left', padx=(12, 0))

        self.table = tk.Text(frame, height=9, width=76, wrap='none', relief='flat',
                             padx=10, pady=8, font=('Consolas', 9),
                             background=theme.CONSOLE_BG, foreground=theme.CONSOLE_FG)
        self.table.grid(row=5, column=0, columnspan=3, sticky='nsew')
        self.table.configure(state='disabled')

        ttk.Label(frame, wraplength=620, style='Muted.TLabel', justify='left',
                  text=REFERENCE).grid(row=6, column=0, columnspan=3, sticky='w', pady=(10, 0))

        if settings.get('car'):
            self.set_car(settings.get('car'))
        else:
            self.enable(False)

    # ------------------------------------------------------------------ state

    def enable(self, on):
        state = 'normal' if on else 'disabled'
        self.apply_button.configure(state=state)
        self.reset_button.configure(state=state)
        self.scale.state(['!disabled'] if on else ['disabled'])

    def set_car(self, path):
        self.car = path or None
        self.current = None
        if not self.car:
            self.car_label.configure(text='Pick a car above.')
            self.enable(False)
            self.show_table(None)
            return

        self.car_label.configure(text=os.path.basename(os.path.normpath(self.car)))
        try:
            self.current = tyregrip.read(self.car)
        except tyregrip.GripError as e:
            self.enable(False)
            self.status.configure(text='', foreground=theme.MUTED)
            self.show_table(None, str(e))
            return

        self.enable(True)
        self.var.set(round(self.current['percent']))
        self.moved()
        self.status.configure(text='', foreground=theme.MUTED)

    def picked(self):
        return int(round(self.var.get()))

    def moved(self, _value=None):
        #: whole percent only - the slider snaps, so what it shows is what Apply writes
        p = self.picked()
        if abs(self.var.get() - p) > 1e-9:
            self.var.set(p)
        self.percent.configure(text='%+d%%' % p)
        if self.current:
            self.show_table(p)

    def show_table(self, percent, message=None):
        self.table.configure(state='normal')
        self.table.delete('1.0', 'end')
        if message:
            self.table.insert('end', message + '\n')
        elif self.current and percent is not None:
            factor = 1.0 + percent / 100.0
            self.table.insert('end', '%-9s %-22s %10s %12s\n' % ('', 'compound', 'exported',
                                                                   'with %+d%%' % percent))
            for c in self.current['compounds']:
                grip = c['exported'].get('DY_REF')
                if grip is None:
                    continue
                if c['benchmark']:
                    self.table.insert('end', '%-9s %-22s %10.3f %12s\n'
                                      % (c['section'], c['name'][:22], grip, 'kept'))
                else:
                    self.table.insert('end', '%-9s %-22s %10.3f %12.3f\n'
                                      % (c['section'], c['name'][:22], grip, grip * factor))
            now = self.current['percent']
            if abs(now) > 0.05:
                self.table.insert('end', '\nThe car is at %+.0f%% now.\n' % now)
        self.table.configure(state='disabled')

    # ------------------------------------------------------------------ doing

    def apply(self, percent=None):
        if not self.car:
            return
        p = self.picked() if percent is None else percent
        try:
            tyregrip.apply(self.car, p)
        except (tyregrip.GripError, OSError) as e:
            self.status.configure(text='failed', foreground=theme.BAD)
            messagebox.showerror(self.title, str(e))
            return
        self.set_car(self.car)
        self.status.configure(text='saved: %+d%% - restart the session in AC to feel it' % p,
                              foreground=theme.OK)
