"""Checks GitHub for a newer release and installs it - no Tk in here, the window is in actweaker.py.

How an update goes:

  1. latest_release() asks GitHub's API for the newest published release of the public repo
     and finds its two assets, acExporter-X.Y.Z.zip and acExporter-X.Y.Z.zip.sha256.
  2. download() fetches both into a fresh temporary folder and checks the zip's SHA-256
     against the .sha256 file. A release without the checksum is never installed.
  3. unpack() extracts the zip there, refusing any entry that would land outside that folder,
     and checks the release's shape: install.ps1, plugin/ and acTweaker/ at the top.
  4. launch_installer() starts the release's own install.ps1 in a console window of its own,
     with -WaitPid (this process) and -Relaunch. acTweaker then closes: a running
     acTweaker.exe cannot be overwritten, so the installer waits for it to go, copies
     everything exactly as a manual install does, and starts the new acTweaker.

WHY ONLY THESE URLS. Every download link comes from GitHub's answer, and is used only if it
points into this repository's own release downloads (RELEASE_PREFIX). Anything else - another
repo, another host, plain http - is refused before a byte is fetched.

WHY THE INSTALLER AND NOT A COPY FROM HERE. The plugin DLLs go into Automation and the in-game
apps into Assetto Corsa, which only install.ps1 knows how to find; the same script for a
manual install and an update means one path to keep right, not two.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

import version

REPO = 'djadania/Auto-AC-Exporter'
API_LATEST = 'https://api.github.com/repos/%s/releases/latest' % REPO
RELEASE_PREFIX = 'https://github.com/%s/releases/download/' % REPO
RELEASES_PAGE = 'https://github.com/%s/releases' % REPO

#: What every release zip has at its top level. A zip without them is not one of ours.
REQUIRED = ('install.ps1', 'plugin/', 'acTweaker/')

USER_AGENT = 'acTweaker-updater'
TIMEOUT = 20

#: Release zips are about 40 MB; anything far beyond that is not a release.
MAX_DOWNLOAD = 400 * 1024 * 1024


class UpdateError(Exception):
    """Something the player is told in plain words, in the window."""


def parse_version(text):
    """'v0.2.3' or '0.2.3' -> (0, 2, 3); None for anything that is not three numbers."""
    m = re.match(r'^\s*v?(\d+)\.(\d+)\.(\d+)\s*$', text or '')
    return tuple(int(x) for x in m.groups()) if m else None


def is_newer(remote, local=None):
    r = parse_version(remote)
    l = parse_version(local if local is not None else version.VERSION)
    return bool(r and l and r > l)


def allowed_url(url):
    return isinstance(url, str) and url.startswith(RELEASE_PREFIX) and '..' not in url


def _open(url):
    headers = {'User-Agent': USER_AGENT}
    if url.startswith('https://api.github.com/'):
        headers['Accept'] = 'application/vnd.github+json'
    return urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=TIMEOUT)


class Release(object):
    def __init__(self, version, notes, page, zip_name, zip_url, sha_url, size):
        self.version = version
        self.notes = notes
        self.page = page
        self.zip_name = zip_name
        self.zip_url = zip_url
        self.sha_url = sha_url
        self.size = size

    @property
    def newer(self):
        return is_newer(self.version)


def release_from_json(data):
    """GitHub's release JSON -> Release, or UpdateError saying what is wrong with it."""
    tag = data.get('tag_name', '')
    ver = parse_version(tag)
    if not ver:
        raise UpdateError('The newest release is tagged "%s", which is not a version number.' % tag)
    text = '%d.%d.%d' % ver
    zip_name = 'acExporter-%s.zip' % text

    assets = dict((a.get('name'), a) for a in data.get('assets') or [])
    zip_asset = assets.get(zip_name)
    sha_asset = assets.get(zip_name + '.sha256')
    if not zip_asset:
        raise UpdateError('Release %s has no %s attached.' % (text, zip_name))

    zip_url = zip_asset.get('browser_download_url')
    sha_url = sha_asset.get('browser_download_url') if sha_asset else None
    if not allowed_url(zip_url) or (sha_url and not allowed_url(sha_url)):
        raise UpdateError('Release %s links its download somewhere other than this '
                          'project\'s GitHub releases, so it was not used.' % text)

    page = data.get('html_url') or RELEASES_PAGE
    if not str(page).startswith('https://github.com/%s/' % REPO):
        page = RELEASES_PAGE

    return Release(text, data.get('body') or '', page, zip_name, zip_url, sha_url,
                   int(zip_asset.get('size') or 0))


def latest_release(url=API_LATEST, opener=None):
    try:
        with (opener or _open)(url) as response:
            data = json.loads(response.read().decode('utf-8'))
    except UpdateError:
        raise
    except Exception as e:                                          # noqa: BLE001
        raise UpdateError('Could not reach GitHub to check for updates (%s).' % e)
    if not isinstance(data, dict):
        raise UpdateError('GitHub answered with something that is not a release.')
    return release_from_json(data)


def parse_checksum(text, name):
    """The hash from a .sha256 file: '<64 hex>  name', or the hash alone."""
    for line in text.splitlines():
        parts = line.strip().split()
        if not parts:
            continue
        digest = parts[0].lower()
        if not re.match(r'^[0-9a-f]{64}$', digest):
            continue
        if len(parts) == 1 or parts[-1].lstrip('*') == name:
            return digest
    return None


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def _fetch(url, target, progress=None, opener=None, cancelled=None):
    if not allowed_url(url):
        raise UpdateError('Refused to download from %s.' % url)
    with (opener or _open)(url) as response, open(target, 'wb') as out:
        total = int(response.headers.get('Content-Length') or 0) if hasattr(response, 'headers') else 0
        done = 0
        while True:
            if cancelled and cancelled():
                raise UpdateError('Cancelled.')
            block = response.read(1 << 16)
            if not block:
                break
            done += len(block)
            if done > MAX_DOWNLOAD:
                raise UpdateError('The download is far larger than any release - stopped.')
            out.write(block)
            if progress:
                progress(done, total)


def download(release, folder, progress=None, opener=None, cancelled=None):
    """Fetches the zip and its checksum into `folder`; returns the zip's path once it matches."""
    if not release.sha_url:
        raise UpdateError('Release %s has no checksum file (%s.sha256) attached, so it cannot be '
                          'verified. Download it from the releases page instead.'
                          % (release.version, release.zip_name))
    sha_path = os.path.join(folder, release.zip_name + '.sha256')
    zip_path = os.path.join(folder, release.zip_name)
    try:
        _fetch(release.sha_url, sha_path, opener=opener, cancelled=cancelled)
        _fetch(release.zip_url, zip_path, progress, opener=opener, cancelled=cancelled)
    except UpdateError:
        raise
    except Exception as e:                                          # noqa: BLE001
        raise UpdateError('The download failed (%s).' % e)

    with open(sha_path, encoding='utf-8', errors='replace') as f:
        expected = parse_checksum(f.read(), release.zip_name)
    if not expected:
        raise UpdateError('The checksum file of release %s could not be read.' % release.version)
    actual = sha256_of(zip_path)
    if actual != expected:
        raise UpdateError('The download does not match its checksum - it was not installed. '
                          'Try again, or download it from the releases page.')
    return zip_path


def unpack(zip_path, folder):
    """Extracts into folder/release and returns that path, after checking the release's shape."""
    target = os.path.realpath(os.path.join(folder, 'release'))
    os.makedirs(target, exist_ok=True)
    try:
        with zipfile.ZipFile(zip_path) as z:
            names = z.namelist()
            for name in names:
                dest = os.path.realpath(os.path.join(target, name))
                if dest != target and not dest.startswith(target + os.sep):
                    raise UpdateError('The release zip holds a path outside itself (%s) - '
                                      'not installed.' % name)
            for need in REQUIRED:
                if not any(n == need or n.startswith(need) for n in names):
                    raise UpdateError('The release zip has no %s - not installed.' % need)
            z.extractall(target)
    except zipfile.BadZipFile:
        raise UpdateError('The download is not a readable zip.')
    return target


def can_install():
    """Only the packaged acTweaker.exe installs updates; a source checkout is a developer's."""
    return bool(getattr(sys, 'frozen', False)) and os.name == 'nt'


def installer_command(release_dir, pid=None):
    script = os.path.join(release_dir, 'install.ps1')
    return ['powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', script,
            '-WaitPid', str(pid if pid is not None else os.getpid()), '-Relaunch']


def launch_installer(release_dir, popen=None):
    """Starts install.ps1 in a console of its own. The caller then closes acTweaker."""
    command = installer_command(release_dir)
    flags = getattr(subprocess, 'CREATE_NEW_CONSOLE', 0)
    (popen or subprocess.Popen)(command, cwd=release_dir, creationflags=flags, close_fds=True)
    return command


WORKDIR_PREFIX = 'acTweaker-update-'


def new_workdir():
    clean_old()
    return tempfile.mkdtemp(prefix=WORKDIR_PREFIX)


def clean_old(root=None, older_than=6 * 3600):
    """Removes earlier updates' temporary folders. The installer runs from its folder, so the
    update that made it cannot delete it - the next check does, once it is hours old."""
    import time
    root = root or tempfile.gettempdir()
    try:
        names = os.listdir(root)
    except OSError:
        return
    for name in names:
        path = os.path.join(root, name)
        try:
            if (name.startswith(WORKDIR_PREFIX) and os.path.isdir(path)
                    and time.time() - os.path.getmtime(path) > older_than):
                shutil.rmtree(path, ignore_errors=True)
        except OSError:
            pass


def discard(folder):
    shutil.rmtree(folder, ignore_errors=True)
