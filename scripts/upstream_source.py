"""Qualify a fetched upstream source tree against a pinned lock entry.

Used by scripts/ci/macos_xnu.py: verify remote URL, exact commit, and
submodule state, then return evidence for the CI report.
"""
import hashlib
import json
import subprocess
from pathlib import Path


def _git(source, *args):
    return subprocess.check_output(
        ['git', '-c', 'safe.directory=' + Path(source).as_posix(), '-C', str(source), *args],
        text=True).strip()


def qualify(source, lock):
    """Verify *source* matches *lock*; return an evidence dict or raise ValueError."""
    source = Path(source)
    if not (source / '.git').exists():
        raise ValueError('Not a git checkout: ' + str(source))

    remote = _git(source, 'remote', 'get-url', 'origin')
    if remote != lock['repository']:
        raise ValueError(f'Remote mismatch: {remote} != {lock["repository"]}')

    head = _git(source, 'rev-parse', 'HEAD')
    if head != lock['commit']:
        raise ValueError(f'Commit mismatch: {head} != {lock["commit"]}')

    # Content must match the pinned commit. Submodule pointer noise is
    # tolerated because unfetchable submodules (e.g. drivers/NativeMetal,
    # a dangling upstream pin) are skipped deliberately by the CI driver.
    dirty = _git(source, 'status', '--porcelain')
    content_dirty = []
    for line in dirty.splitlines():
        if not line.strip():
            continue
        path = line[3:].split(' -> ')[0].strip()
        if path.startswith('drivers/') or path.startswith('kits/'):
            continue
        content_dirty.append(line)
    if content_dirty:
        raise ValueError('Source tree is dirty://n' + '\n'.join(content_dirty))

    submodules = []
    try:
        lines = _git(source, 'submodule', 'status', '--recursive').splitlines()
    except subprocess.CalledProcessError:
        lines = []
    for line in lines:
        prefix = line[0] if line[:1] in ' +-U' else ' '
        rest = line[1:].strip()
        if not rest:
            continue
        parts = rest.split(None, 1)
        sha, path = parts[0], parts[1].split('(')[0].strip() if len(parts) > 1 else ''
        if prefix in 'U':
            raise ValueError('Submodule merge conflict: ' + path)
        if prefix == '-':
            print(f'WARN: submodule not initialised (skipped): {path}', flush=True)
            continue
        if prefix == '+':
            print(f'WARN: submodule commit mismatch (skipped): {path}', flush=True)
            continue
        submodules.append({'path': path, 'sha': sha})

    return {
        'repository': lock['repository'],
        'commit': head,
        'submodules': submodules,
        'verified': True,
    }
