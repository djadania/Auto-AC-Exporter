"""The updater, offline: version maths, the URL guard, checksums, unpacking, and the whole
check -> download -> verify -> unpack -> launch flow against a fake release served from memory.

Nothing here touches the network or starts PowerShell.
"""
import hashlib
import io
import json
import os
import shutil
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import updater  # noqa: E402
import version  # noqa: E402

FAILS = []


def check(cond, what):
    print(('ok    ' if cond else 'FAIL  ') + what)
    if not cond:
        FAILS.append(what)


def raises(fn, what):
    try:
        fn()
    except updater.UpdateError as e:
        check(True, '%s  (%s)' % (what, e))
        return
    check(False, what + ' - no UpdateError')


class Response(io.BytesIO):
    def __init__(self, data):
        io.BytesIO.__init__(self, data)
        self.headers = {'Content-Length': str(len(data))}

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()


def make_zip(entries):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w') as z:
        for name, data in entries:
            z.writestr(name, data)
    return buf.getvalue()


GOOD = [('install.ps1', 'param()'), ('plugin/acExporter_x64.dll', 'x'),
        ('acTweaker/acTweaker.exe', 'x'), ('README.md', 'hi')]


def fake_release(ver, zip_bytes, sha_text=None, with_sha=True, url_base=None):
    base = url_base or (updater.RELEASE_PREFIX + 'v%s/' % ver)
    name = 'acExporter-%s.zip' % ver
    assets = [{'name': name, 'browser_download_url': base + name, 'size': len(zip_bytes)}]
    if with_sha:
        assets.append({'name': name + '.sha256', 'browser_download_url': base + name + '.sha256'})
    files = {base + name: zip_bytes,
             base + name + '.sha256': (sha_text if sha_text is not None else
                                       '%s  %s\n' % (hashlib.sha256(zip_bytes).hexdigest(), name)
                                       ).encode('utf-8')}
    api = {'tag_name': 'v' + ver, 'body': 'notes for ' + ver,
           'html_url': 'https://github.com/%s/releases/tag/v%s' % (updater.REPO, ver),
           'assets': assets}
    files[updater.API_LATEST] = json.dumps(api).encode('utf-8')

    def opener(url):
        if url not in files:
            raise IOError('no such url ' + url)
        return Response(files[url])
    return opener


def main():
    # ---- versions
    check(updater.parse_version('v0.2.3') == (0, 2, 3), 'parses v0.2.3')
    check(updater.parse_version('0.10.0') == (0, 10, 0), 'parses 0.10.0')
    check(updater.parse_version('v0.2') is None, 'rejects v0.2')
    check(updater.parse_version('latest') is None, 'rejects a word')
    check(updater.is_newer('v0.2.3', '0.2.2'), '0.2.3 is newer than 0.2.2')
    check(updater.is_newer('v0.10.0', '0.9.9'), '0.10.0 is newer than 0.9.9 (not string order)')
    check(not updater.is_newer('v0.2.2', '0.2.2'), 'the same version is not newer')
    check(not updater.is_newer('v0.2.1', '0.2.2'), 'an older version is not newer')
    check(updater.parse_version(version.VERSION) is not None, 'version.VERSION parses')

    # ---- URL guard
    check(updater.allowed_url(updater.RELEASE_PREFIX + 'v1.0.0/acExporter-1.0.0.zip'), 'own release URL allowed')
    check(not updater.allowed_url('https://github.com/someone/else/releases/download/v1/a.zip'), 'other repo refused')
    check(not updater.allowed_url('http://github.com/%s/releases/download/v1/a.zip' % updater.REPO), 'plain http refused')
    check(not updater.allowed_url(updater.RELEASE_PREFIX + '../../evil/a.zip'), '.. refused')
    check(not updater.allowed_url(None), 'None refused')

    # ---- checksum files
    digest = 'a' * 64
    check(updater.parse_checksum('%s  acExporter-1.0.0.zip\n' % digest, 'acExporter-1.0.0.zip') == digest, 'sha256sum format')
    check(updater.parse_checksum('%s *acExporter-1.0.0.zip' % digest.upper(), 'acExporter-1.0.0.zip') == digest, 'binary-mode marker, upper case')
    check(updater.parse_checksum(digest, 'x.zip') == digest, 'bare hash')
    check(updater.parse_checksum('%s  other.zip' % digest, 'x.zip') is None, 'hash for another file ignored')
    check(updater.parse_checksum('not a hash', 'x.zip') is None, 'garbage gives None')

    work = tempfile.mkdtemp(prefix='test-updater-')
    try:
        newer = '%d.%d.%d' % (updater.parse_version(version.VERSION)[0] + 1, 0, 0)
        good = make_zip(GOOD)

        # ---- the full flow
        opener = fake_release(newer, good)
        release = updater.latest_release(opener=opener)
        check(release.version == newer and release.newer, 'finds the newer release %s' % newer)
        check(release.notes == 'notes for ' + newer, 'release notes carried')
        seen = []
        folder = os.path.join(work, 'flow')
        os.makedirs(folder)
        zip_path = updater.download(release, folder, lambda d, t: seen.append((d, t)), opener=opener)
        check(os.path.isfile(zip_path) and seen and seen[-1][0] == len(good), 'downloads with progress')
        out = updater.unpack(zip_path, folder)
        check(os.path.isfile(os.path.join(out, 'install.ps1')), 'unpacks install.ps1')
        launched = []
        command = updater.launch_installer(out, popen=lambda c, **kw: launched.append((c, kw)))
        check(launched and command[0] == 'powershell.exe' and '-NoPause' not in command
              and '-Relaunch' in command and str(os.getpid()) in command
              and command[command.index('-File') + 1] == os.path.join(out, 'install.ps1'),
              'launches the release\'s own install.ps1 with -WaitPid and -Relaunch')
        check(launched and launched[0][1].get('cwd') == out, 'installer runs in the release folder')

        # ---- the same version is not offered
        same = updater.latest_release(opener=fake_release(version.VERSION, good))
        check(not same.newer, 'the installed version is not offered')

        # ---- refusals
        def fresh(name):
            path = os.path.join(work, name)
            os.makedirs(path)
            return path

        bad_sum = fake_release(newer, good, sha_text='%s  acExporter-%s.zip' % ('0' * 64, newer))
        raises(lambda: updater.download(updater.latest_release(opener=bad_sum), fresh('sum'), opener=bad_sum),
               'a checksum mismatch is refused')
        no_sum = fake_release(newer, good, with_sha=False)
        raises(lambda: updater.download(updater.latest_release(opener=no_sum), fresh('nosum'), opener=no_sum),
               'a release without a checksum is refused')
        elsewhere = fake_release(newer, good, url_base='https://example.com/')
        raises(lambda: updater.latest_release(opener=elsewhere), 'a download outside the repo is refused')
        bad_tag = lambda url: Response(json.dumps({'tag_name': 'nightly', 'assets': []}).encode())
        raises(lambda: updater.latest_release(opener=bad_tag), 'a tag that is not a version is refused')
        offline = lambda url: (_ for _ in ()).throw(IOError('offline'))
        raises(lambda: updater.latest_release(opener=offline), 'no network is an UpdateError, not a crash')

        slip = os.path.join(work, 'slip.zip')
        with open(slip, 'wb') as f:
            f.write(make_zip(GOOD + [('../escaped.txt', 'x')]))
        raises(lambda: updater.unpack(slip, fresh('slip')), 'a zip-slip entry is refused')
        check(not os.path.exists(os.path.join(work, 'escaped.txt')), 'nothing escaped the folder')

        partial = os.path.join(work, 'partial.zip')
        with open(partial, 'wb') as f:
            f.write(make_zip([('README.md', 'x')]))
        raises(lambda: updater.unpack(partial, fresh('partial')), 'a zip that is not a release is refused')

        junk = os.path.join(work, 'junk.zip')
        with open(junk, 'wb') as f:
            f.write(b'not a zip')
        raises(lambda: updater.unpack(junk, fresh('junk')), 'a corrupt zip is refused')

        # ---- old temp folders
        old = os.path.join(work, updater.WORKDIR_PREFIX + 'old')
        young = os.path.join(work, updater.WORKDIR_PREFIX + 'young')
        other = os.path.join(work, 'unrelated')
        for p in (old, young, other):
            os.makedirs(p)
        os.utime(old, (0, 0))
        os.utime(other, (0, 0))
        updater.clean_old(work)
        check(not os.path.exists(old) and os.path.exists(young) and os.path.exists(other),
              'clears only old update folders')

        check(updater.can_install() == bool(getattr(sys, 'frozen', False)),
              'a source checkout does not install updates')
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print()
    print('%d failed' % len(FAILS) if FAILS else 'all passed')
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
