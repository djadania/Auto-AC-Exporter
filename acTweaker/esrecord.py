"""Record an engine without opening ESRecorder, by calling the library it is built on.

WHY THIS EXISTS. Getting sound onto a car needed a person: launch ESRecorder, wait for it to
compile, press record, wait, come back. That is the only step in the whole pipeline that a
button cannot do, and it is also where the mistakes happened - recording against a stale copy
because the recorder compiles at startup, or recording the wrong engine because main.mr still
imported the last one.

It turns out none of that is necessary. ESRecorder is a WPF shell over `es/esrecord-lib.dll`,
a small native library with a ten-function C API, and `ESRecord_Record` is SYNCHRONOUS - the
threads in the app are for recording several samples at once, not because the call is async.
So the whole recorder is:

    ESRecord_Initialise(0)
    ESRecord_Compile(0, main.mr)
    ESRecord_Record(0, config)   once per rpm and throttle

which is a loop, and a loop belongs in the tool rather than in a person.

WHAT IS BORROWED AND WHAT IS NOT. The library is DDev247's, MIT licensed, and is called here
exactly as its own front end calls it - the struct layouts and defaults below were read from
ESRecord.cs and MainWindow.xaml in that project rather than guessed. Nothing is copied into
this file; it is an interface description, the same way a header would be.

CWD MATTERS. The library resolves its script library and its output paths relative to the
process working directory, which is why ESRecorder must be started from its own folder. This
module sets it for the duration of a session and puts it back, so a GUI thread calling in does
not leave the whole application somewhere else.
"""
import ctypes
import os
import re
import shutil
import tempfile

#: Read off ESRecorder's own interface, not invented here. A C# `bool` in a marshalled struct
#: is a 4-byte Win32 BOOL, and it lands at the same offsets a 1-byte C++ `bool` would once the
#: compiler pads to align the int after it - so this layout is right either way.
class SampleConfig(ctypes.Structure):
    _fields_ = [
        ('overrideRevlimit', ctypes.c_int32),
        ('prerunCount', ctypes.c_int32),
        ('rpm', ctypes.c_int32),
        ('throttle', ctypes.c_int32),
        ('frequency', ctypes.c_int32),
        ('length', ctypes.c_int32),
        ('output', ctypes.c_char * 256),
    ]


class SampleResult(ctypes.Structure):
    _fields_ = [
        ('success', ctypes.c_int32),
        ('power', ctypes.c_float),
        ('torque', ctypes.c_float),
        ('ratio', ctypes.c_float),
        ('millis', ctypes.c_int64),
    ]


#: ESRecorder's own defaults, from MainWindow.xaml. FREQUENCY IS THE SIMULATION RATE in Hz,
#: not an audio sample rate - it is the same number as `simulation_frequency` in the generated
#: engine.mr, and lowering it makes the physics coarser rather than the file smaller.
#: TWO SECONDS, NOT ESRecorder'S DEFAULT OF FIVE. Every sample ships inside the car, and five
#: seconds made a set 16.5 MB against 6.2 MB for the two-second recordings that were already
#: judged to sound right. The installer trims each sample to a whole number of engine cycles
#: and loops it, so length past that buys nothing: two seconds is sixteen cycles even at 500
#: rpm, and far more higher up.
DEFAULT_LENGTH = 2
DEFAULT_FREQUENCY = 10000
DEFAULT_PRERUN = 100

#: The output path is a fixed 256-byte field in the struct, so a path longer than this cannot
#: be passed at all - worth saying plainly rather than letting it truncate into a file written
#: somewhere unintended.
MAX_OUTPUT = 255


def native_path(path):
    """`path` as the bytes the library opens it by, or None when it cannot be passed at all.

    THE SYSTEM CODE PAGE, NOT UTF-8. The library opens its output with Windows' narrow file
    API, which reads the bytes in the ANSI code page. Sent as UTF-8, any accented letter
    turned into two wrong characters and every sample failed - a car folder named
    "... Française ..." gave "The library refused to record 800 rpm at 0% throttle" for all
    forty (GitHub issue #1, 2026-12-02). 'mbcs' is strict here: a letter the code page has no
    exact match for raises instead of being swapped for a look-alike that names another file.
    """
    try:
        encoded = path.encode('mbcs')
    except LookupError:                     # not Windows: no code page to speak of
        encoded = path.encode('utf-8')
    except UnicodeEncodeError:
        return None

    return encoded if len(encoded) <= MAX_OUTPUT else None

#: How many simulation instances the library supports at once, from ESRecorder's own
#: INSTANCE_COUNT. Asking for more than this is not slower, it is wrong.
MAX_INSTANCES = 8

STATES = ('Idle', 'Compiling', 'Preparing', 'Warmup', 'Recording')


class RecordError(Exception):
    """Something the user can act on, phrased for the status line."""


def sweep_points(redline, count=20, throttles=(0, 100)):
    """The rpm and throttle grid to record, for an engine that revs to `redline`.

    GEOMETRICALLY SPACED, because the installer crossfades between neighbouring samples by
    PITCHING one to the other's rpm, and the audible cost of that is the RATIO between them.
    Twenty linear steps from idle to redline are far apart at the bottom, where the ratio is
    worst, and needlessly close at the top.

    Twenty points because that is what the installer keeps - recording the set it wants means
    its thinning pass has nothing to throw away, rather than recording 143 and discarding 123
    as the GUI's default sweep did.
    """
    redline = float(redline)

    if redline < 1000:
        raise RecordError('The engine reports a %.0f rpm redline, which cannot be right - '
                          'the generated engine.mr is wrong.' % redline)

    #: Low enough to cover idle and trailing throttle, high enough that the simulation is
    #: still running properly rather than stalling.
    low = max(400.0, redline * 0.12)
    step = (redline / low) ** (1.0 / (count - 1))

    rpms, seen = [], set()

    for i in range(count):
        rpm = int(round(low * (step ** i) / 10.0)) * 10

        if rpm not in seen:
            seen.add(rpm)
            rpms.append(rpm)

    return [(rpm, throttle) for rpm in rpms for throttle in throttles]


class Recorder(object):
    """One loaded engine, ready to be recorded at whatever points are asked for.

    Used as a context manager, because it changes the process working directory and must put
    it back even if a recording raises.
    """

    def __init__(self, recorder_root, instance=0):
        self.root = os.path.abspath(recorder_root)
        self.instance = instance
        self.lib = None
        self._previous_cwd = None

        dll = os.path.join(self.root, 'es', 'esrecord-lib.dll')

        if not os.path.isfile(dll):
            raise RecordError('No es/esrecord-lib.dll in %s, so there is nothing to record '
                              'with. Point acTweaker at ESRecorder.' % self.root)

        self.dll_path = dll

    def __enter__(self):
        self._previous_cwd = os.getcwd()
        os.chdir(self.root)

        try:
            #: Its dependencies sit beside it, and Python 3.8+ no longer searches the process
            #: PATH for them - so the folder has to be offered explicitly.
            if hasattr(os, 'add_dll_directory'):
                self._dll_dir = os.add_dll_directory(os.path.dirname(self.dll_path))

            self.lib = ctypes.CDLL(self.dll_path)
        except OSError as e:
            os.chdir(self._previous_cwd)
            #: TWO CAUSES, and the message names both because the second is the likely one
            #: on a machine that has never built anything. The library imports MSVCP140 and
            #: VCRUNTIME140 - nothing else outside Windows itself - so a missing Visual C++
            #: runtime is the whole of what is wrong, and it is a small free download.
            raise RecordError('Could not load esrecord-lib.dll (%s).\n\nEither this Python '
                              'is 32-bit and the library is 64-bit, or the Microsoft Visual '
                              'C++ Redistributable (x64) is not installed - the library '
                              'needs it and nothing else.' % e)

        lib = self.lib
        lib.ESRecord_Initialise.argtypes = [ctypes.c_int32]
        lib.ESRecord_Initialise.restype = ctypes.c_bool
        lib.ESRecord_Compile.argtypes = [ctypes.c_int32, ctypes.c_char_p]
        lib.ESRecord_Compile.restype = ctypes.c_bool
        lib.ESRecord_Record.argtypes = [ctypes.c_int32, SampleConfig]
        lib.ESRecord_Record.restype = SampleResult
        lib.ESRecord_GetVersion.argtypes = []
        lib.ESRecord_GetVersion.restype = ctypes.c_int32
        lib.ESRecord_Engine_GetName.argtypes = [ctypes.c_int32]
        lib.ESRecord_Engine_GetName.restype = ctypes.c_char_p
        lib.ESRecord_Engine_GetRedline.argtypes = [ctypes.c_int32]
        lib.ESRecord_Engine_GetRedline.restype = ctypes.c_float
        lib.ESRecord_Engine_GetDisplacement.argtypes = [ctypes.c_int32]
        lib.ESRecord_Engine_GetDisplacement.restype = ctypes.c_float
        lib.ESRecord_GetState.argtypes = [ctypes.c_int32, ctypes.POINTER(ctypes.c_int32)]
        lib.ESRecord_GetState.restype = ctypes.c_int32
        return self

    def __exit__(self, *exc):
        #: The handle is deliberately not freed. The library holds a compiled engine and
        #: global simulation state, and unloading and reloading it inside one process has not
        #: been shown to be safe - leaving it mapped costs half a megabyte and nothing else.
        if getattr(self, '_dll_dir', None) is not None:
            self._dll_dir.close()
            self._dll_dir = None

        if self._previous_cwd:
            os.chdir(self._previous_cwd)
            self._previous_cwd = None

        return False

    def version(self):
        return self.lib.ESRecord_GetVersion()

    def load(self, main_mr=None, log=print):
        """Compile an engine and return what the library says it is.

        The returned name is the one ESRecorder would use for the folder, so it stays
        interchangeable with a recording made through the GUI.
        """
        script = main_mr or os.path.join('es', 'assets', 'main.mr')

        if not os.path.isfile(script):
            raise RecordError('No %s to compile. Stage a car first.' % script)

        self.lib.ESRecord_Initialise(self.instance)

        if not self.lib.ESRecord_Compile(self.instance, native_path(script) or script.encode('utf-8')):
            raise RecordError('engine-sim could not compile %s. The generated engine.mr has '
                              'an error in it - es/error_log0.log says what.' % script)

        raw = self.lib.ESRecord_Engine_GetName(self.instance)
        name = raw.decode('utf-8', 'replace') if raw else ''

        info = {
            'name': name,
            'redline': self.lib.ESRecord_Engine_GetRedline(self.instance),
            'displacement': self.lib.ESRecord_Engine_GetDisplacement(self.instance),
        }
        log('loaded "%s", %.2f L, %.0f rpm redline'
            % (info['name'], info['displacement'], info['redline']))
        return info

    def record(self, output, rpm, throttle, length=DEFAULT_LENGTH,
               frequency=DEFAULT_FREQUENCY, prerun=DEFAULT_PRERUN,
               override_revlimit=True):
        """One sample, written to `output`. Blocks until it is on disk."""
        target = os.path.abspath(output)
        folder = os.path.dirname(target)

        #: exist_ok BECAUSE THIS RUNS ON SEVERAL THREADS. Testing then creating is a race:
        #: two workers both saw the folder missing, both created it, and the loser raised.
        os.makedirs(folder, exist_ok=True)

        #: A path the library cannot open - a letter outside the system code page, or longer
        #: than its 256-byte field - is recorded in a temporary folder and moved into place.
        native = native_path(target)
        written, scratch = target, None

        if native is None:
            scratch = tempfile.mkdtemp(prefix='esrecord-')
            written = os.path.join(scratch, 'sample.wav')
            native = native_path(written)

            if native is None:
                shutil.rmtree(scratch, ignore_errors=True)
                raise RecordError('The recording library cannot open a file in %s, nor in the '
                                  'temporary folder %s - it only understands paths in the '
                                  'Windows code page, up to %d bytes.'
                                  % (folder, tempfile.gettempdir(), MAX_OUTPUT))

        try:
            config = SampleConfig(
                overrideRevlimit=1 if override_revlimit else 0,
                prerunCount=prerun, rpm=int(rpm), throttle=int(throttle),
                frequency=frequency, length=length, output=native)

            result = self.lib.ESRecord_Record(self.instance, config)

            if not result.success or not os.path.isfile(written):
                raise RecordError('The library refused to record %d rpm at %d%% throttle.'
                                  % (rpm, throttle))

            if scratch:
                try:
                    shutil.move(written, target)
                except OSError as e:
                    raise RecordError('Recorded %d rpm at %d%% throttle, but could not put it '
                                      'at %s: %s' % (rpm, throttle, target, e))
        finally:
            if scratch:
                shutil.rmtree(scratch, ignore_errors=True)

        return {'path': target, 'rpm': rpm, 'throttle': throttle,
                'power': result.power, 'torque': result.torque,
                'ratio': result.ratio, 'millis': result.millis}

    def check_runs(self, redline, log=print):
        """Refuse to record an engine that is not running. Returns what it measured.

        WHY THIS IS NOT OPTIONAL. A generated engine can compile, load, report the right
        displacement and redline, record forty samples and install onto a car - and never
        have fired once. It is being motored by the starter, and what comes out is the noise
        of a dead engine turning over, which is plausible enough to drive around with and
        not notice.

        That has now happened twice. The first was a V8 whose shared crankpins were generated
        as eight separate ones; the second a boxer four that reached a car and was driven
        before anything measured it. Both were invisible everywhere except the torque.

        Two points, a second each, so it costs about three seconds against the fifty a full
        set takes. Cheap enough that there is no reason to skip it.
        """
        scratch = tempfile.mkdtemp(prefix='esrecord-check-')
        points = [int(redline * 0.35), int(redline * 0.60)]
        got = []

        try:
            for rpm in points:
                one = self.record(os.path.join(scratch, 'check_%d.wav' % rpm), rpm, 100,
                                  length=1)
                got.append((rpm, one['torque'], one['power']))
        finally:
            shutil.rmtree(scratch, ignore_errors=True)

        best = max(t for _, t, _ in got)
        summary = ', '.join('%d rpm %.0f Nm' % (r, t) for r, t, _ in got)

        if best <= 0:
            raise RecordError(
                'This engine does not run - it makes no torque at full throttle (%s), so it '
                'is being turned over rather than firing. Recording it would put the sound '
                'of a dead engine on the car. The generated engine.mr is wrong; nothing '
                'about the recorder or the car will fix it.' % summary)

        if best < 20:
            log('WARNING: only %.0f Nm at full throttle - it fires, but barely' % best)
        else:
            log('runs: %s' % summary)

        return got

    def record_set(self, points, out_dir, name, workers=4, length=DEFAULT_LENGTH,
                   frequency=DEFAULT_FREQUENCY, prerun=DEFAULT_PRERUN, log=print):
        """Record every (rpm, throttle) point, several at a time.

        Named the way ESRecorder names them, so a set made here and a set made through the
        GUI are interchangeable and the installer cannot tell them apart.

        WORKERS ARE SIMULATION INSTANCES, not just threads. Each one holds its own compiled
        copy of the engine and must be initialised and compiled separately; the library
        supports eight. ctypes drops the GIL for the duration of a call, so these genuinely
        run at once - measured at two samples in the wall-clock time of one.
        """
        import threading

        workers = max(1, min(int(workers), MAX_INSTANCES))
        script = os.path.join('es', 'assets', 'main.mr')

        for i in range(workers):
            self.lib.ESRecord_Initialise(i)

            if not self.lib.ESRecord_Compile(i, native_path(script) or script.encode('utf-8')):
                raise RecordError('Could not prepare simulation instance %d.' % i)

        queue = list(points)
        done, failed = [], []
        lock = threading.Lock()

        def worker(instance):
            while True:
                with lock:
                    if not queue:
                        return
                    rpm, throttle = queue.pop(0)

                #: The engine name is Automation's, and may hold characters Windows refuses
                target = os.path.join(out_dir, '%s_%d_%d.wav'
                                      % (re.sub(r'[\\/:*?"<>|]+', '_', name), rpm, throttle))
                one = Recorder.__new__(Recorder)
                one.lib, one.instance, one.root = self.lib, instance, self.root

                #: EVERY exception, not just ours. A worker that dies on something
                #: unexpected simply stops taking work, and the set then comes back short
                #: while reporting success - which is how a race here first showed up, as
                #: eleven samples out of twelve and no error at all.
                try:
                    got = one.record(target, rpm, throttle, length=length,
                                     frequency=frequency, prerun=prerun)
                except Exception as e:                            # noqa: BLE001
                    with lock:
                        failed.append((rpm, throttle, '%s: %s' % (type(e).__name__, e)))
                    continue

                with lock:
                    done.append(got)
                    log('  %d rpm %3d%%  %6.1f Nm  %5.1f hp   (%d of %d)'
                        % (rpm, throttle, got['torque'], got['power'],
                           len(done), len(points)))

        threads = [threading.Thread(target=worker, args=(i,)) for i in range(workers)]

        for t in threads:
            t.start()

        for t in threads:
            t.join()

        if failed:
            raise RecordError('%d of %d samples failed, the first at %d rpm: %s'
                              % (len(failed), len(points), failed[0][0], failed[0][2]))

        #: A BACKSTOP, not a duplicate of the check above. The failure list only knows about
        #: errors a worker lived long enough to record; counting what actually came back
        #: catches a set that came up short for any reason at all.
        if len(done) != len(points):
            raise RecordError('Only %d of %d samples were recorded, and nothing reported an '
                              'error - so a worker died without saying so.'
                              % (len(done), len(points)))

        done.sort(key=lambda d: (d['rpm'], d['throttle']))
        return done
