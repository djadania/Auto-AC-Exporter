"""Make the next commit of the PUBLIC repository from this private one.

    python tools/make_public_commit.py          build it on the local `public` branch
    git push <public remote> public:main        then publish it (done by hand, deliberately)

The public repository does not share this one's history. Its first commit is this repository's
tree at the 0.2.0 release, and each later release is ONE more commit on top of the last, made
here from `main` - so the private history (old author addresses, machine paths in old tools,
commits rewritten before it was ever public) never reaches it, and the public history is simply
one commit per release.

Built straight from HEAD's committed tree through a private index: the working tree, the real
index and `main` are never touched. Left out:

    ExporterSDK-main/, csvExporter-master/   Camshaft's README and example plugin, kept here for
                                             reference only. The example has no licence file of
                                             its own, so it is not ours to republish; nothing
                                             builds from either.

The commit message is "acExporter <version>", the version being Version.h's (set_version.py),
unless -m gives one - for a commit between releases, such as a README change:

    python tools/make_public_commit.py -m "README for players"

TAGS NEVER MOVE. The version's tag `v<version>` is made only if it does not exist yet: once a
release is published its tag names the code in its zip, and a commit between releases must not
drag it along. Bump the version (set_version.py) for the next release and it gets a new tag.
"""
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import set_version  # noqa: E402

ROOT = set_version.ROOT
BRANCH = 'public'
LEFT_OUT = ('ExporterSDK-main', 'csvExporter-master')
TRAILER = 'Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>'


def git(*args, env=None):
    return subprocess.run(('git',) + args, cwd=ROOT, check=True, capture_output=True,
                          text=True, env=env).stdout.strip()


def main():
    version = set_version.current()
    custom = None
    if len(sys.argv) == 3 and sys.argv[1] == '-m':
        custom = sys.argv[2]
    elif len(sys.argv) != 1:
        sys.exit('usage: make_public_commit.py [-m "message"]')

    if git('status', '--porcelain', '--untracked-files=no'):
        print('NOTE: there are uncommitted changes - they are NOT included; this builds from HEAD.')

    fd, index = tempfile.mkstemp(prefix='public-index-')
    os.close(fd)
    os.remove(index)
    env = dict(os.environ, GIT_INDEX_FILE=index)

    try:
        git('read-tree', 'HEAD', env=env)
        for path in LEFT_OUT:
            git('rm', '-r', '--cached', '--quiet', '--ignore-unmatch', path, env=env)
        tree = git('write-tree', env=env)
    finally:
        if os.path.exists(index):
            os.remove(index)

    try:
        parent = git('rev-parse', '--verify', '--quiet', 'refs/heads/' + BRANCH)
    except subprocess.CalledProcessError:
        parent = ''

    if parent and git('rev-parse', parent + '^{tree}') == tree:
        sys.exit('`%s` already holds exactly this tree - nothing to commit.' % BRANCH)

    message = '%s\n\n%s\n' % (custom or 'acExporter ' + version, TRAILER)
    args = ['commit-tree', tree, '-m', message]
    if parent:
        args[2:2] = ['-p', parent]
    commit = git(*args)

    git('update-ref', 'refs/heads/' + BRANCH, commit, parent or '0' * 40)
    tag = 'v' + version
    try:
        git('rev-parse', '--verify', '--quiet', 'refs/tags/' + tag)
        tagged = False
    except subprocess.CalledProcessError:
        git('tag', tag, commit)
        tagged = True

    files = git('ls-tree', '-r', '--name-only', tree).splitlines()
    print('%s "%s" on `%s`%s: %d files, %s'
          % (commit[:7], message.splitlines()[0], BRANCH,
             (' (after %s)' % parent[:7]) if parent else ' (first commit, no history)',
             len(files), ('tagged ' + tag) if tagged else (tag + ' already exists - left where it is')))
    print('Publish with:  git push <public remote> %s:main%s' % (BRANCH, (' ' + tag) if tagged else ''))


if __name__ == '__main__':
    main()
