"""Run everything acTweaker can check about itself, in one command.

    python run_tests.py

Three kinds of check, in increasing contact with the real machine:

  1. carlibrary   - against a synthetic folder tree, so it says the same thing anywhere,
                    then one pass over the real Assetto Corsa install if there is one.
  2. enginesound  - builds a fake car and a fake BeamNG export, installs twice, and proves
                    nothing doubled and nothing of the exporter's was destroyed.
  3. the window   - builds the real widgets against the real car library and throws them
                    away. Catches the errors that only appear when Tk lays something out,
                    which neither of the other two would ever see.

The flames editor is not tested here any more: it moved into Assetto Corsa as a CSP Lua app,
where nothing can be exercised without the game running. What is still checked is the file
format it reads and writes.

Nothing here touches an installed car, or ESRecorder and engine-sim. That is worth stating
carefully, because it was briefly untrue: the staging tests build synthetic tool folders, and
while a configured-but-invalid path still fell back to searching the usual places, those fake
folders failed validation and the search found the REAL ESRecorder - so the suite staged a
test engine into it and repointed its main.mr. Fixed in enginesim._resolve, and the suite now
checks for that fallback rather than merely avoiding it.
"""
import io
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

SUITES = [
    ('path discovery', 'test_paths.py'),
    ('carlibrary', 'test_carlibrary.py'),
    ('flames file format', 'test_flames.py'),
    ('engine sound', 'test_enginesound.py'),
    ('electric motor sound', 'test_evsound.py'),
    ('engine-sim staging', 'test_enginesim.py'),
    ('headless recorder', 'test_esrecord.py'),
    ('packaging', 'test_packagecar.py'),
    ('settings survive a bad file', 'test_settings.py'),
    ('prop markers', 'test_propmarkers.py'),
    ('updater', 'test_updater.py'),
    ('tyre grip adjustment', 'test_gripadjust.py'),
]


def run_suite(label, script):
    print('=' * 68)
    print('%s  (%s)' % (label, script))
    print('=' * 68)
    #: our own buffered output would otherwise land after the child's
    sys.stdout.flush()

    done = subprocess.run([sys.executable, os.path.join(HERE, script)],
                          cwd=HERE)
    print()
    return done.returncode == 0


def run_window():
    """Build the interface and tear it down without showing it."""
    print('=' * 68)
    print('the window  (built and discarded, never shown)')
    print('=' * 68)

    try:
        import tkinter as tk
    except Exception as problem:
        print('  skipped - no tkinter on this Python (%s)' % problem)
        print()
        return True

    try:
        import actweaker
        import carlibrary
        import tempfile
        import theme

        #: THE TESTS MUST NOT WRITE THE USER'S SETTINGS. Sorting the picker and saving the Paths
        #: dialog both save settings, and they used to save the test's empty ones over the real
        #: settings.json - every test run forgot the user's car, cars folder and tool paths.
        real_settings = actweaker.SETTINGS
        real_bytes = io.open(real_settings, 'rb').read() if os.path.exists(real_settings) else None
        actweaker.SETTINGS = os.path.join(tempfile.mkdtemp(), 'settings.json')

        root = tk.Tk()
        root.withdraw()
        try:
            #: the whole window, not just the picker - the sidebar builds every job panel
            #: at start-up, so this is also the only check that they all construct
            style = theme.apply(root)
            print('  theme: %s' % (style.theme_use() if style else 'not applied'))

            side = actweaker.Sidebar(root)
            picker = actweaker.CarPicker(side.body, {})
            tab = side.add('Engine sound', lambda p: actweaker.EngineSoundTab(p, {}, root))
            side.add('Package car', lambda p: actweaker.PackageTab(p, {}, root))
            side.add('Flames', actweaker.placeholder('x'))
            side.add('Driver pose', actweaker.placeholder('y'))

            #: THE PROP MARKER PANEL, driven rather than merely built: every preset is loaded and
            #: must produce a marker once a fixture number is typed, because a preset whose
            #: fields do not line up with its kind shows an empty box and nothing else.
            import propspanel
            prop_settings, saves = {}, []
            props = side.add('Prop markers', lambda p: propspanel.PropMarkersTab(
                p, prop_settings, root, save=lambda s: saves.append(dict(s))))
            root.update()

            props.fixture.set('60')
            for preset in propspanel.pm.PRESETS:
                props.preset.set(preset['label'])
                props.load_preset()
                root.update()
                if not props.result.get().startswith('~prop:60,' + preset['function'] + ','):
                    print('  FAIL: prop marker preset %r built %r'
                          % (preset['label'], props.result.get()))
                    return False
                #: the preview has to be able to draw every kind of part, both views
                for toward in (False, True):
                    props.toward.set(toward)
                    root.update()
                    props.preview.draw()
                    if not props.preview.canvas.find_all():
                        print('  FAIL: the preview drew nothing for %r' % preset['label'])
                        return False
                props.add()

            if len(props.markers) != len(propspanel.pm.PRESETS):
                print('  FAIL: the marker list holds %d, expected %d'
                      % (len(props.markers), len(propspanel.pm.PRESETS)))
                return False

            #: ONE MARKER, AND A PICK OF SEVERAL, off the list - not the whole of it, which was the
            #: only thing that could be copied before. Checked on the clipboard itself.
            root.clipboard_clear()
            root.clipboard_append('untouched')
            props.tree.selection_set(())
            root.update()
            props.copy_selected()
            if root.clipboard_get() != 'untouched':
                print('  FAIL: Copy selected with nothing picked changed the clipboard')
                return False

            props.tree.selection_set(('2',))
            root.update()
            props.copy_selected()
            if root.clipboard_get() != props.markers[2].text():
                print('  FAIL: Copy selected gave %r, expected just %r'
                      % (root.clipboard_get(), props.markers[2].text()))
                return False

            props.tree.selection_set(('4', '1'))
            root.update()
            props.copy_selected()
            wanted = props.markers[1].text() + ' ' + props.markers[4].text()
            if root.clipboard_get() != wanted:
                print('  FAIL: Copy selected of two gave %r, expected %r'
                      % (root.clipboard_get(), wanted))
                return False
            props.tree.selection_set(())

            #: THE LIST IS KEPT: every marker, saved as its own text, and a fresh panel on the
            #: same settings - which is acTweaker reopened - comes back with the same list.
            if not saves or saves[-1].get('prop_markers') != [m.text() for m in props.markers]:
                print('  FAIL: the marker list was not saved (%r)'
                      % (saves[-1] if saves else None))
                return False
            if props.tree.item('0', 'values')[1] != props.markers[0].text():
                print('  FAIL: the list does not show the marker itself')
                return False

            reopened = propspanel.PropMarkersTab(tk.Frame(root), dict(saves[-1]), root)
            if reopened.markers != props.markers or len(reopened.tree.get_children()) != len(
                    props.markers):
                print('  FAIL: a reopened panel restored %d of %d markers'
                      % (len(reopened.markers), len(props.markers)))
                return False

            #: removing and clearing are saved too, or a cleared list comes back next time
            props.tree.selection_set(('0',))
            props.remove()
            if len(saves[-1].get('prop_markers', [])) != len(props.markers):
                print('  FAIL: removing a marker was not saved')
                return False
            props.clear()
            if 'prop_markers' in saves[-1]:
                print('  FAIL: clearing the list was not saved')
                return False

            #: an empty fixture number must disable adding rather than add a broken marker
            props.fixture.set('')
            root.update()
            if props.result.get() or str(props.add_button.cget('state')) != 'disabled':
                print('  FAIL: a marker was offered with no fixture number')
                return False

            print('  prop markers: all %d presets build, list and refusal behave'
                  % len(propspanel.pm.PRESETS))

            print('  sidebar: %d jobs, showing %r' % (len(side.panels), side.current))

            if 'Package car' not in side.panels:
                print('  FAIL: the packaging job did not build')
                return False

            #: switching must move the highlight AND the panel, both ways
            side.show('Driver pose')
            root.update()
            if side.current != 'Driver pose':
                print('  FAIL: clicking a job did not switch to it')
                return False
            if side.items['Engine sound'].cget('style') != 'Nav.TLabel':
                print('  FAIL: the previous job is still highlighted')
                return False
            if side.panels['Engine sound'].winfo_ismapped():
                print('  FAIL: the previous panel is still on screen')
                return False
            side.show('Engine sound')
            root.update()
            print('  switching jobs moves both the highlight and the panel')

            picker.on_change(lambda car: tab.car.var.set(car.path))
            tab.picker = picker
            root.update()

            #: THE PATHS DIALOG, built and thrown away. It is the only window here that is
            #: not on screen at start-up, so nothing else would ever lay it out - and a
            #: dialog that raises when opened is invisible until someone needs it most,
            #: which is when a path is wrong and they are already stuck.
            saved = []
            dialog = actweaker.PathsDialog(root, {}, lambda: saved.append(True))
            root.update()

            if len(dialog.rows) != 5:
                print('  FAIL: paths dialog showed %d rows, expected 5' % len(dialog.rows))
                return False

            #: A WRONG PATH MUST BE REFUSED, not saved. Since discovery no longer searches
            #: past a configured path, saving an unchecked one would leave the app pointing
            #: at nothing with no hint as to why.
            complaints = []
            real_error = actweaker.messagebox.showerror
            actweaker.messagebox.showerror = lambda *a, **k: complaints.append(a)

            try:
                _, var = dialog.rows['Engine recorder']
                var.set(os.path.join(HERE, 'definitely-not-esrecorder'))
                dialog.top.grab_release()
                dialog.save()

                if not complaints:
                    print('  FAIL: the dialog saved a folder that is not ESRecorder')
                    return False

                if 'library' in dialog.settings:
                    print('  FAIL: a refused path was written to settings anyway')
                    return False

                #: and an empty box hands the path back to discovery
                var.set('')
                dialog.save()

                if 'library' in dialog.settings:
                    print('  FAIL: clearing a box did not return it to auto-detect')
                    return False
            finally:
                actweaker.messagebox.showerror = real_error

            print('  paths dialog: 5 rows, refuses a wrong folder, clearing means auto')

            if dialog.top.winfo_exists():
                dialog.top.destroy()
            root.update()

            listed = len(picker.tree.get_children())
            print('  car picker built, %d cars listed' % listed)
            print('  %s' % (picker.summary.cget('text') or '(no library found)'))

            if picker.cars:
                first = picker.cars[0]
                print('  sorts first: %s  [%s]' % (
                    first.name[:44], carlibrary.STATE_TEXT[first.state]))

                #: the ordering the whole picker exists for
                ours = [c for c in picker.cars if c.from_automation]
                if ours and picker.cars[:len(ours)] != ours:
                    print('  FAIL: Automation cars are not all at the top')
                    return False

                #: MOST RECENT MUST ACTUALLY REORDER. A dropdown wired to nothing would
                #: pass every other check here - the cars are all still listed, in the same
                #: order, and nothing raises.
                picker.order.set(carlibrary.SORTS['recent'][0])
                picker.reorder()
                root.update()

                shown = list(picker.tree.get_children())
                by_path = dict((c.path, c) for c in picker.cars)
                times = [by_path[p].modified for p in shown if p in by_path]

                if len(times) < 2:
                    print('  (too few cars to check the recent sort)')
                elif times != sorted(times, reverse=True):
                    print('  FAIL: "most recent" did not put the newest first')
                    return False
                else:
                    newest = by_path[shown[0]]
                    print('  most recent sorts newest first: %s' % newest.name[:44])

                if picker.settings.get('sort') != 'recent':
                    print('  FAIL: the chosen order was not remembered')
                    return False

                #: and back, so the default is not left broken by the switch
                picker.order.set(carlibrary.SORTS['default'][0])
                picker.reorder()
                root.update()

                if picker.settings.get('sort') != 'default':
                    print('  FAIL: switching back did not take')
                    return False

                print('  order is remembered, and switches both ways')

                picker.query.set('zzzzz-no-such-car')
                root.update()
                if picker.tree.get_children():
                    print('  FAIL: a search matching nothing still listed cars')
                    return False
                print('  search filters, and empties cleanly')

            now = io.open(real_settings, 'rb').read() if os.path.exists(real_settings) else None
            if now != real_bytes:
                print('  FAIL: the window test changed the real settings.json')
                return False
            print('  the real settings.json was left untouched')
        finally:
            actweaker.SETTINGS = real_settings
            root.destroy()
    except Exception as problem:
        print('  FAIL: %s: %s' % (type(problem).__name__, problem))
        print()
        return False

    print()
    return True


def main():
    os.chdir(HERE)
    results = []

    for label, script in SUITES:
        results.append((label, run_suite(label, script)))

    results.append(('the window', run_window()))

    print('=' * 68)
    for label, ok in results:
        print('  %-14s %s' % (label, 'ok' if ok else 'FAILED'))
    print('=' * 68)

    bad = [label for label, ok in results if not ok]
    if bad:
        print('\n%d of %d failed: %s' % (len(bad), len(results), ', '.join(bad)))
        return 1

    print('\neverything passed. Start the tool with:  python actweaker.py')
    return 0


if __name__ == '__main__':
    sys.exit(main())
