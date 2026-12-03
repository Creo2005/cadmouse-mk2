"""Versions and changelog from Conventional Commits (shared by tools/release.py and tools/git_version.py).

Releases are git tags `vX.Y.Z` (older tags `v1.0`, `v1.1` count as `1.0.0`, `1.1.0`). The next version
follows from the commits since the last tag:

    feat!: / BREAKING CHANGE:  -> major   (1.1.0 -> 2.0.0)
    feat:                      -> minor   (1.1.0 -> 1.2.0)
    anything else              -> patch   (1.1.0 -> 1.1.1)

Commit subjects: `<type>[(scope)][!]: <description>`, e.g. `fix: stop the cube view from ...`.
Release commits made by tools/release.py (`chore(release): ...`) are left out of the changelog.
"""

import datetime
import os
import re
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

_SUBJECT = re.compile(r'^(?P<type>[a-zA-Z]+)(?:\((?P<scope>[^)]*)\))?(?P<bang>!)?:\s*(?P<desc>.+)$')
_TAG = re.compile(r'^v(\d+)\.(\d+)(?:\.(\d+))?$')

# changelog sections, in this order; types not listed go to "Other changes"
SECTIONS = [
    ('feat', 'Features'),
    ('fix', 'Bug fixes'),
    ('perf', 'Performance'),
    ('revert', 'Reverts'),
    ('docs', 'Documentation'),
]
OTHER = 'Other changes'


def git(*args, cwd=ROOT):
    return subprocess.check_output(['git', *args], cwd=cwd, stderr=subprocess.DEVNULL, text=True,
                                   encoding='utf-8').strip()


def parse_tag(tag):
    m = _TAG.match(tag)
    return tuple(int(g or 0) for g in m.groups()) if m else None


def fmt(v):
    return 'v%d.%d.%d' % v


def release_tags(cwd=ROOT):
    """Version tags, oldest first: [(tag, (major, minor, patch))]."""
    out = git('tag', '--list', 'v*', cwd=cwd)
    tags = [(t, parse_tag(t)) for t in out.split()]
    return sorted([t for t in tags if t[1]], key=lambda t: t[1])


class Commit:
    def __init__(self, sha, subject, body):
        self.sha, self.subject, self.body = sha, subject, body
        m = _SUBJECT.match(subject)
        self.conventional = bool(m)
        self.type = m.group('type').lower() if m else ''
        self.scope = m.group('scope') if m else None
        self.desc = m.group('desc') if m else subject
        self.breaking = bool(m and m.group('bang')) or bool(
            re.search(r'^BREAKING[ -]CHANGE:', body, re.M))
        self.release = self.type == 'chore' and (self.scope or '') == 'release'


def commits(rev_range, cwd=ROOT):
    """Commits in `rev_range` (e.g. 'v1.0..v1.1' or 'v1.1..HEAD'), newest first."""
    out = subprocess.check_output(['git', 'log', '--no-merges', '--format=%H%x1f%s%x1f%b%x1e', rev_range],
                                  cwd=cwd, text=True, encoding='utf-8')
    result = []
    for rec in out.split('\x1e'):
        rec = rec.strip('\n')
        if not rec:
            continue
        sha, subject, body = (rec.split('\x1f') + ['', ''])[:3]
        result.append(Commit(sha, subject.strip(), body.strip()))
    return result


def bump(version, cs):
    """Next version after `version` for the commits `cs`."""
    major, minor, patch = version
    if any(c.breaking for c in cs):
        return (major + 1, 0, 0)
    if any(c.type == 'feat' for c in cs):
        return (major, minor + 1, 0)
    return (major, minor, patch + 1)


def last_tag(cwd=ROOT):
    """The latest version tag reachable from HEAD, or None."""
    try:
        return git('describe', '--tags', '--abbrev=0', '--match', 'v*', cwd=cwd)
    except subprocess.CalledProcessError:
        return None


def next_version(cwd=ROOT):
    """(next version, commits since the last tag that count, last tag)"""
    tag = last_tag(cwd)
    base = parse_tag(tag) if tag else (0, 0, 0)
    cs = [c for c in commits(tag + '..HEAD' if tag else 'HEAD', cwd) if not c.release]
    return bump(base, cs), cs, tag


def repo_url(cwd=ROOT):
    try:
        url = git('remote', 'get-url', 'origin', cwd=cwd)
    except subprocess.CalledProcessError:
        return None
    url = re.sub(r'^git@github\.com:', 'https://github.com/', url)
    return re.sub(r'\.git$', '', url)


def section_md(title, date, cs, url):
    """One changelog section (## title - date) for the commits `cs`."""
    lines = ['## %s - %s' % (title, date), '']
    cs = [c for c in cs if not c.release]
    if not cs:
        return '\n'.join(lines + ['No changes.', ''])

    def entry(c, show_type=False):
        link = ' ([%s](%s/commit/%s))' % (c.sha[:7], url, c.sha) if url else ' (%s)' % c.sha[:7]
        label = (c.type + ('(%s)' % c.scope if c.scope else '')) if show_type and c.conventional else c.scope
        scope = '**%s:** ' % label if label else ''
        out = ['- %s%s%s' % (scope, c.desc, link)]
        # bullet points from the commit body become sub-items
        for line in c.body.splitlines():
            if line.startswith('- '):
                out.append('  ' + line)
            elif line.startswith('  ') and len(out) > 1:
                out[-1] += ' ' + line.strip()  # wrapped bullet
        return out

    breaking = [c for c in cs if c.breaking]
    if breaking:
        lines += ['### Breaking changes', '']
        for c in breaking:
            lines += entry(c)
        lines.append('')
    known = {t for t, _ in SECTIONS}
    groups = [(title, [c for c in cs if c.type == t]) for t, title in SECTIONS]
    groups.append((OTHER, [c for c in cs if c.type not in known]))
    for name, items in groups:
        if not items:
            continue
        lines += ['### ' + name, '']
        for c in items:
            lines += entry(c, show_type=name == OTHER)
        lines.append('')
    return '\n'.join(lines)


def tag_date(tag, cwd=ROOT):
    return git('log', '-1', '--format=%cs', tag, cwd=cwd)


def changelog(new_version=None, cwd=ROOT):
    """Whole CHANGELOG.md. new_version: the commits after the last tag are listed under this version
    (dated today) instead of "Unreleased"."""
    url = repo_url(cwd)
    tags = release_tags(cwd)
    parts = ['# Changelog', '',
             'All notable changes, generated from the [Conventional Commits](https://www.conventionalcommits.org/)',
             'messages by `python tools/release.py changelog`. Versions follow [Semantic Versioning](https://semver.org/):',
             '`feat` = minor, `fix` and the rest = patch, `!` / `BREAKING CHANGE` = major.', '']
    head = tags[-1][0] if tags else None
    pending = [c for c in commits(head + '..HEAD' if head else 'HEAD', cwd) if not c.release]
    if pending:
        title = new_version or 'Unreleased'
        parts.append(section_md(title, datetime.date.today().isoformat(), pending, url))
    for i in range(len(tags) - 1, -1, -1):
        tag = tags[i][0]
        rng = (tags[i - 1][0] + '..' + tag) if i > 0 else tag
        parts.append(section_md(tag, tag_date(tag, cwd), commits(rng, cwd), url))
    return '\n'.join(parts).rstrip() + '\n'


def notes(tag, cwd=ROOT):
    """Release notes of one tag (its changelog section without the heading)."""
    tags = [t for t, _ in release_tags(cwd)]
    i = tags.index(tag)
    rng = (tags[i - 1] + '..' + tag) if i > 0 else tag
    text = section_md(tag, tag_date(tag, cwd), commits(rng, cwd), repo_url(cwd))
    return text.split('\n', 2)[2] if text.count('\n') >= 2 else text


def firmware_version(cwd=ROOT):
    """Version string of the build: 'v1.2.0' on a release tag, else the next version with '-dev.N'
    (N commits since the last tag), '*' with uncommitted edits. None without git / tags."""
    try:
        desc = git('describe', '--tags', '--match', 'v*', '--dirty=*', '--long', cwd=cwd)
    except (subprocess.CalledProcessError, FileNotFoundError):
        return None
    dirty = desc.endswith('*')
    tag, ahead, _sha = desc.rstrip('*').rsplit('-', 2)
    if ahead == '0':
        version = tag
    else:
        nxt, _cs, _tag = next_version(cwd)
        version = '%s-dev.%s' % (fmt(nxt), ahead)
    return version + ('*' if dirty else '')
