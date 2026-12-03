"""Versions, changelog and releases from Conventional Commits (logic in tools/versioning.py).

    python tools/release.py next              next version + the commits since the last tag
    python tools/release.py changelog         rewrite CHANGELOG.md (new commits under "Unreleased")
    python tools/release.py notes v1.2.0      release notes of a tag (used by the GitHub release job)
    python tools/release.py release [--push]  CHANGELOG.md for the next version, commit
                                              "chore(release): vX.Y.Z", annotated tag; --push sends
                                              both to origin, CI then builds and publishes the release
"""

import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import versioning as vs  # noqa: E402

CHANGELOG = os.path.join(vs.ROOT, 'CHANGELOG.md')


def write_changelog(text):
    with open(CHANGELOG, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def cmd_next():
    nxt, cs, tag = vs.next_version()
    print(vs.fmt(nxt))
    print('since %s: %d commit(s)' % (tag or 'the start', len(cs)), file=sys.stderr)
    for c in cs:
        mark = '!' if c.breaking else (' ' if c.conventional else '?')
        print('  %s %s %s' % (mark, c.sha[:7], c.subject), file=sys.stderr)


def cmd_release(push):
    if vs.git('status', '--porcelain'):
        sys.exit('uncommitted changes: commit or stash them first')
    branch = vs.git('rev-parse', '--abbrev-ref', 'HEAD')
    if branch != 'main':
        sys.exit('releases are made from main (now on %s)' % branch)
    nxt, cs, _tag = vs.next_version()
    if not cs:
        sys.exit('nothing to release: no commits since the last tag')
    bad = [c.subject for c in cs if not c.conventional]
    if bad:
        print('warning: not Conventional Commits (listed under "%s"):' % vs.OTHER, file=sys.stderr)
        for s in bad:
            print('  ' + s, file=sys.stderr)
    version = vs.fmt(nxt)
    write_changelog(vs.changelog(new_version=version))
    subprocess.check_call(['git', 'add', 'CHANGELOG.md'], cwd=vs.ROOT)
    subprocess.check_call(['git', 'commit', '-q', '-m', 'chore(release): ' + version], cwd=vs.ROOT)
    subprocess.check_call(['git', 'tag', '-a', version, '-m', 'Release ' + version], cwd=vs.ROOT)
    print('tagged ' + version)
    if push:
        subprocess.check_call(['git', 'push', 'origin', 'main', version], cwd=vs.ROOT)
    else:
        print('push with: git push origin main %s' % version)


def main(argv):
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__)
        return
    cmd = argv[0]
    if cmd == 'next':
        cmd_next()
    elif cmd == 'changelog':
        write_changelog(vs.changelog())
        print('CHANGELOG.md written')
    elif cmd == 'notes' and len(argv) == 2:
        sys.stdout.write(vs.notes(argv[1]))
    elif cmd == 'release':
        cmd_release('--push' in argv[1:])
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main(sys.argv[1:])
