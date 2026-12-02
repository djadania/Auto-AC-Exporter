"""The Updates job: see whether a newer release is out, read what changed, and install it.

All the network and file work is in updater.py and tested there; this is only the window.
Network calls run on a worker thread and hand their results back through a queue the Tk loop
polls, since Tk must only be touched from the thread that made it.
"""
import queue
import threading
import tkinter as tk
import webbrowser
from tkinter import messagebox, ttk

import theme
import updater
import version

APP = 'acTweaker'
POLL_MS = 100


class UpdatesTab(object):
    def __init__(self, parent, settings, root, save, on_found=None):
        self.settings = settings
        self.root = root
        self.save = save
        self.on_found = on_found
        self.release = None
        self.busy = False
        self.quiet = False
        self.results = queue.Queue()

        ttk.Label(parent, text='Updates', style='Heading.TLabel').pack(
            anchor='w', padx=16, pady=(18, 4))
        ttk.Label(parent, text='This is version %s of the exporter and acTweaker. Updating '
                               'installs the new release exactly as Install.bat does - the '
                               'plugin into Automation, the in-game apps into Assetto Corsa '
                               'and this tool - then restarts acTweaker. Your settings and '
                               'exported cars are kept.' % version.VERSION,
                  style='Muted.TLabel', wraplength=640, justify='left').pack(anchor='w', padx=16)

        row = ttk.Frame(parent)
        row.pack(anchor='w', padx=16, pady=(14, 4), fill='x')
        self.check_button = ttk.Button(row, text='Check now', command=self.check)
        self.check_button.pack(side='left')
        self.update_button = ttk.Button(row, text='Update', style='Accent.TButton',
                                        command=self.install, state='disabled')
        self.update_button.pack(side='left', padx=(8, 0))
        ttk.Button(row, text='Releases page', command=self.open_page).pack(side='left', padx=(8, 0))

        self.auto = tk.BooleanVar(value=bool(settings.get('check_updates', True)))
        ttk.Checkbutton(parent, text='Check for updates when acTweaker starts',
                        variable=self.auto, command=self.auto_changed).pack(
            anchor='w', padx=16, pady=(6, 0))

        self.status = ttk.Label(parent, text='Not checked yet.', style='Muted.TLabel',
                                wraplength=640, justify='left')
        self.status.pack(anchor='w', padx=16, pady=(12, 6))

        ttk.Label(parent, text='What is new', style='Heading.TLabel').pack(
            anchor='w', padx=16, pady=(8, 4))
        frame = ttk.Frame(parent)
        frame.pack(fill='both', expand=True, padx=16, pady=(0, 16))
        self.notes = tk.Text(frame, height=16, wrap='word', relief='flat', padx=8, pady=6,
                             background=theme.CONSOLE_BG, foreground=theme.CONSOLE_FG,
                             insertbackground=theme.CONSOLE_FG, font=theme.FONT)
        bar = ttk.Scrollbar(frame, orient='vertical', command=self.notes.yview)
        self.notes.configure(yscrollcommand=bar.set, state='disabled')
        bar.pack(side='right', fill='y')
        self.notes.pack(side='left', fill='both', expand=True)

        self.root.after(POLL_MS, self.poll)

    # ------------------------------------------------------------------ settings

    def auto_changed(self):
        self.settings['check_updates'] = bool(self.auto.get())
        self.save(self.settings)

    def open_page(self):
        page = self.release.page if self.release else updater.RELEASES_PAGE
        webbrowser.open(page)

    # ------------------------------------------------------------------ worker plumbing

    def _run(self, kind, work):
        def body():
            try:
                self.results.put((kind, work(), None))
            except updater.UpdateError as e:
                self.results.put((kind, None, str(e)))
            except Exception as e:                                  # noqa: BLE001
                self.results.put((kind, None, '%s: %s' % (type(e).__name__, e)))
        threading.Thread(target=body, daemon=True).start()

    def poll(self):
        try:
            while True:
                kind, value, error = self.results.get_nowait()
                getattr(self, 'done_' + kind)(value, error)
        except queue.Empty:
            pass
        try:
            self.root.after(POLL_MS, self.poll)
        except tk.TclError:
            pass  # the window has gone

    def _say(self, text, colour=None):
        self.status.configure(text=text, foreground=colour or theme.MUTED)

    def _set_busy(self, busy):
        self.busy = busy
        self.check_button.configure(state='disabled' if busy else 'normal')
        ready = (not busy and self.release is not None and self.release.newer
                 and updater.can_install())
        self.update_button.configure(state='normal' if ready else 'disabled')

    # ------------------------------------------------------------------ checking

    def check(self, quiet=False):
        """quiet: the start-up check, which says nothing unless there is something to say."""
        if self.busy:
            return
        self.quiet = quiet
        self._set_busy(True)
        if not quiet:
            self._say('Checking GitHub...')
        self._run('check', updater.latest_release)

    def done_check(self, release, error):
        self._set_busy(False)
        if error:
            self._say(error, None if self.quiet else theme.BAD)
            return
        self.release = release
        self._show_notes(release.notes)

        if not release.newer:
            self._say('Up to date - %s is the newest release.' % version.VERSION, theme.OK)
        elif updater.can_install():
            self._say('Version %s is out (you have %s). Press Update to install it. Close '
                      'Automation\'s export menu first; the game itself can stay open.'
                      % (release.version, version.VERSION), theme.WARN)
        else:
            self._say('Version %s is out (you have %s). This copy of acTweaker runs from its '
                      'sources, so it does not update itself - get the release from the '
                      'releases page.' % (release.version, version.VERSION), theme.WARN)
        self._set_busy(False)

        if release.newer and self.on_found:
            self.on_found(release, self.quiet)

    def _show_notes(self, text):
        self.notes.configure(state='normal')
        self.notes.delete('1.0', 'end')
        self.notes.insert('1.0', text.strip() or '(no release notes)')
        self.notes.configure(state='disabled')

    # ------------------------------------------------------------------ installing

    def install(self):
        release = self.release
        if self.busy or not release or not release.newer or not updater.can_install():
            return
        if not messagebox.askyesno(
                APP, 'Install version %s now?\n\nacTweaker closes, the installer opens in a '
                     'window of its own, and acTweaker starts again when it is done.\n\n'
                     'Close Automation\'s export menu first. Afterwards, re-export your cars '
                     'to get the fixes in them.' % release.version):
            return
        self._set_busy(True)
        self.update_button.configure(state='disabled')
        self._say('Downloading %s...' % release.zip_name)

        def progress(done, total):
            self.results.put(('progress', (done, total or release.size), None))

        def work():
            folder = updater.new_workdir()
            try:
                zip_path = updater.download(release, folder, progress)
                return updater.unpack(zip_path, folder)
            except Exception:
                updater.discard(folder)
                raise
        self._run('download', work)

    def done_progress(self, value, _error):
        done, total = value
        if total:
            self._say('Downloading... %.1f of %.1f MB' % (done / 1e6, total / 1e6))
        else:
            self._say('Downloading... %.1f MB' % (done / 1e6))

    def done_download(self, release_dir, error):
        if error:
            self._set_busy(False)
            self._say(error, theme.BAD)
            messagebox.showerror(APP, error)
            return
        self._say('Verified. Starting the installer...', theme.OK)
        try:
            updater.launch_installer(release_dir)
        except Exception as e:                                      # noqa: BLE001
            self._set_busy(False)
            message = 'The installer could not be started (%s). The release is unpacked in %s - ' \
                      'run Install.bat there.' % (e, release_dir)
            self._say(message, theme.BAD)
            messagebox.showerror(APP, message)
            return
        self.root.after(300, self.root.destroy)


def start_up_check(tab, settings, delay_ms=1500):
    """The automatic check, a moment after the window opens so it never slows the start."""
    if settings.get('check_updates', True):
        tab.root.after(delay_ms, lambda: tab.check(quiet=True))
