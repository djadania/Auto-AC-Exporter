"""One palette and one set of ttk styles, in the spirit of Content Manager.

Content Manager is where these cars end up, so a tool that sits beside it should not look
like a different decade. That means a dark ground, flat surfaces, one accent colour used
sparingly, and space rather than lines to separate things.

Kept in its own module for a duller reason than looks: the tool is meant to grow a job at a
time, and the moment a second panel hardcodes its own grey the two drift apart. Every colour
below has a name, and panels ask for the name.

ttk's default themes on Windows ('vista', 'winnative') ignore most colour options - they draw
from the OS. 'clam' is the one stock theme that honours them, so everything here is built on
top of it. If it is missing, apply() leaves the interface alone rather than half-painting it.
"""
import tkinter as tk
from tkinter import ttk

#: The window itself, darkest at the edges and lifting towards the content
GROUND = '#1b1b1c'
SIDEBAR = '#161617'
PANEL = '#242426'
RAISED = '#2c2c2f'
LINE = '#343437'

TEXT = '#e4e4e6'
MUTED = '#8b8b90'
FAINT = '#5f5f65'

#: CM's blue. Used for the selected job, the focused field and nothing else, so that seeing
#: it always means the same thing.
ACCENT = '#4a9edd'
ACCENT_DIM = '#2f6d99'

OK = '#67c07a'
WARN = '#d8a14a'
BAD = '#dd5c5c'

#: The log pane, which is a tk.Text rather than a ttk widget and so is coloured directly
CONSOLE_BG = '#111113'
CONSOLE_FG = '#cfcfd4'

FONT = ('Segoe UI', 9)
FONT_BOLD = ('Segoe UI', 9, 'bold')
FONT_TITLE = ('Segoe UI', 14)
FONT_SMALL = ('Segoe UI', 8)


def apply(root):
    """Paint the window. Safe to call more than once, and safe to fail."""
    style = ttk.Style(root)

    try:
        style.theme_use('clam')
    except tk.TclError:
        return style

    root.configure(background=GROUND)

    style.configure('.', background=GROUND, foreground=TEXT, font=FONT,
                    borderwidth=0, focuscolor=GROUND)

    style.configure('TFrame', background=GROUND)
    style.configure('Sidebar.TFrame', background=SIDEBAR)
    style.configure('Panel.TFrame', background=PANEL)

    style.configure('TLabel', background=GROUND, foreground=TEXT)
    style.configure('Panel.TLabel', background=PANEL, foreground=TEXT)
    style.configure('Muted.TLabel', background=GROUND, foreground=MUTED)
    style.configure('PanelMuted.TLabel', background=PANEL, foreground=MUTED)
    style.configure('Title.TLabel', background=SIDEBAR, foreground=TEXT, font=FONT_TITLE)
    style.configure('Heading.TLabel', background=GROUND, foreground=TEXT, font=FONT_BOLD)

    #: Job navigation. Two styles rather than one restyled widget, so switching is a single
    #: configure() and cannot leave two items looking selected at once.
    style.configure('Nav.TLabel', background=SIDEBAR, foreground=MUTED,
                    padding=(16, 9), font=FONT)
    style.configure('NavOn.TLabel', background=PANEL, foreground=TEXT,
                    padding=(16, 9), font=FONT_BOLD)

    style.configure('TButton', background=RAISED, foreground=TEXT,
                    padding=(14, 7), relief='flat')
    style.map('TButton',
              background=[('pressed', ACCENT_DIM), ('active', '#37373b'),
                          ('disabled', PANEL)],
              foreground=[('disabled', FAINT)])

    style.configure('Accent.TButton', background=ACCENT_DIM, foreground=TEXT)
    style.map('Accent.TButton',
              background=[('pressed', ACCENT_DIM), ('active', ACCENT),
                          ('disabled', PANEL)],
              foreground=[('disabled', FAINT)])

    style.configure('TEntry', fieldbackground=RAISED, background=RAISED,
                    foreground=TEXT, insertcolor=TEXT, padding=6,
                    bordercolor=LINE, lightcolor=LINE, darkcolor=LINE)
    style.map('TEntry',
              bordercolor=[('focus', ACCENT)],
              lightcolor=[('focus', ACCENT)],
              darkcolor=[('focus', ACCENT)])

    #: DROPDOWNS NEED THEIR OWN STYLE, AND THEIR OWN STATE MAP.
    #:
    #: Unstyled, a read-only combobox took clam's light field while inheriting the light TEXT
    #: colour from '.', so every dropdown in the prop marker panel read white on white. clam
    #: maps 'readonly' to its own field colour, which is why configure() alone is not enough -
    #: the map has to override that state explicitly, and 'focus' with it.
    style.configure('TCombobox', fieldbackground=RAISED, background=RAISED,
                    foreground=TEXT, selectbackground=RAISED, selectforeground=TEXT,
                    arrowcolor=MUTED, padding=5, bordercolor=LINE, lightcolor=LINE,
                    darkcolor=LINE)
    style.map('TCombobox',
              fieldbackground=[('readonly', RAISED), ('disabled', PANEL)],
              background=[('readonly', RAISED), ('active', '#37373b'), ('disabled', PANEL)],
              foreground=[('readonly', TEXT), ('disabled', FAINT)],
              selectbackground=[('readonly', RAISED), ('focus', RAISED)],
              selectforeground=[('readonly', TEXT), ('focus', TEXT)],
              bordercolor=[('focus', ACCENT)])

    #: The list that drops down is a plain Tk Listbox in its own toplevel, which no ttk style
    #: reaches - only the option database does, and only for widgets created after this.
    root.option_add('*TCombobox*Listbox.background', RAISED)
    root.option_add('*TCombobox*Listbox.foreground', TEXT)
    root.option_add('*TCombobox*Listbox.selectBackground', ACCENT_DIM)
    root.option_add('*TCombobox*Listbox.selectForeground', TEXT)
    root.option_add('*TCombobox*Listbox.font', FONT)

    #: Sliders: clam draws the trough and the handle light grey, which glares on this ground.
    style.configure('Horizontal.TScale', background=ACCENT_DIM, troughcolor=RAISED,
                    bordercolor=LINE, lightcolor=ACCENT_DIM, darkcolor=ACCENT_DIM)
    style.map('Horizontal.TScale', background=[('active', ACCENT), ('disabled', RAISED)])

    #: Radio buttons draw their indicator light by default; the text already follows '.'.
    style.configure('TRadiobutton', background=GROUND, foreground=TEXT,
                    indicatorbackground=RAISED, indicatorforeground=ACCENT)

    style.configure('Treeview', background=PANEL, fieldbackground=PANEL,
                    foreground=TEXT, borderwidth=0, rowheight=23)
    style.map('Treeview',
              background=[('selected', ACCENT_DIM)],
              foreground=[('selected', TEXT)])
    style.configure('Treeview.Heading', background=GROUND, foreground=MUTED,
                    relief='flat', padding=(8, 6), font=FONT_SMALL)
    style.map('Treeview.Heading', background=[('active', RAISED)])

    style.configure('Vertical.TScrollbar', background=RAISED, troughcolor=GROUND,
                    bordercolor=GROUND, arrowcolor=MUTED, relief='flat')
    style.map('Vertical.TScrollbar', background=[('active', '#3a3a3e')])

    style.configure('TSeparator', background=LINE)

    return style
