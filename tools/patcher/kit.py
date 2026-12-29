"""Shared by the patcher (patch.py), the updater (update.py) and tools/make_update.py.

A finished game folder keeps the patcher in its tools folder (tools/scripts, lib, recomp, include, files, licenses,
build.json, plus python and toolchain) and the compiled game code (tools/objcache), so an update needs no disc image
and compiles only the game code that changed. "The kit" is everything except python and toolchain (the base): an
update zip holds one kit. New files are made ready first and then swapped in by renaming; what they replace goes to
tools/previous (Update.cmd --undo).
"""
import hashlib
import json
import os
import shutil
import time

TOPS = ('scripts', 'lib', 'recomp', 'include', 'files', 'licenses', 'build.json')   # the kit
MANIFEST = 'update.json'                                                            # in an update zip


def sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for c in iter(lambda: f.read(1 << 22), b''):
            h.update(c)
    return h.hexdigest()


def tree(root, tops):
    """The files under root/<tops>, as sorted relative paths with /."""
    out = []
    for t in tops:
        p = os.path.join(root, t)
        if os.path.isfile(p):
            out.append(t)
        for r, ds, fs in os.walk(p):
            ds[:] = [d for d in ds if d != '__pycache__']
            out += [os.path.relpath(os.path.join(r, f), root).replace('\\', '/') for f in fs]
    return sorted(out)


def digest(hashes):
    return hashlib.sha256(''.join('%s %s\n' % (k, hashes[k]) for k in sorted(hashes)).encode()).hexdigest()[:16]


def kit_hashes(root):
    return {f: sha256(os.path.join(root, f)) for f in tree(root, TOPS)}


def base_id(root):
    """The id of the compiler and Python: an update can only be used on top of the same ones."""
    return digest({f: sha256(os.path.join(root, f)) for f in tree(root, ('python', 'toolchain'))})


def load(p, default=None):
    try:
        with open(p, encoding='utf-8') as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def save(p, d):
    with open(p + '.tmp', 'w', encoding='utf-8') as f:
        json.dump(d, f, indent=1)
    os.replace(p + '.tmp', p)


def move(a, b):
    """Rename, with a few tries (virus scanners hold new files for a moment)."""
    os.makedirs(os.path.dirname(b), exist_ok=True)
    for i in range(20):
        try:
            return os.rename(a, b)
        except PermissionError:
            if i == 19:
                raise
            time.sleep(0.25)


def remove(p):
    if os.path.isdir(p):
        shutil.rmtree(p, ignore_errors=True)
    elif os.path.exists(p):
        os.remove(p)


def in_use(exe):
    """True when the game is running (Windows then refuses to open its .exe for writing)."""
    if not os.path.exists(exe):
        return False
    try:
        open(exe, 'r+b').close()
        return False
    except PermissionError:
        return True


def _back(out, prev, rels):
    """Puts back what a swap moved to prev; what the swap brought is dropped into prev/dropped (also files the version
    before did not have: swap.json's list 'added')."""
    added = (load(os.path.join(prev, 'swap.json')) or {}).get('added', [])
    for rel in reversed(rels):
        old, dst = os.path.join(prev, 'old', rel), os.path.join(out, rel)
        if rel in added and os.path.exists(dst):
            move(dst, os.path.join(prev, 'dropped', rel))
        if os.path.exists(old):
            if os.path.exists(dst):
                move(dst, os.path.join(prev, 'dropped', rel))
            move(old, dst)


def recover(out, prev):
    """A swap that was cut off (power loss): everything back to the old version."""
    j = load(os.path.join(prev, 'swap.json'))
    if j and not j.get('done'):
        _back(out, prev, j['files'])
        remove(prev)
        return True
    return False


def swap(out, new, rels, prev):
    """Moves new/<rel> to out/<rel> for every rel; the old ones go to prev. All or nothing."""
    for rel in rels:
        if not os.path.exists(os.path.join(new, rel)):
            raise RuntimeError('%s was not made' % rel)
    remove(prev)
    if os.path.exists(prev):
        raise RuntimeError('cannot remove %s' % prev)
    os.makedirs(prev)
    added = [rel for rel in rels if not os.path.exists(os.path.join(out, rel))]
    save(os.path.join(prev, 'swap.json'), {'files': rels, 'added': added, 'done': False})
    n = 0
    try:
        for rel in rels:
            n += 1
            dst = os.path.join(out, rel)
            if os.path.exists(dst):
                move(dst, os.path.join(prev, 'old', rel))
            move(os.path.join(new, rel), dst)
    except Exception:
        _back(out, prev, rels[:n])
        remove(prev)
        raise
    save(os.path.join(prev, 'swap.json'), {'files': rels, 'added': added, 'done': True})


def undo(out, prev):
    """The version before the last update again."""
    j = load(os.path.join(prev, 'swap.json'))
    if not j or not j.get('done') or not os.path.isdir(os.path.join(prev, 'old')):
        return False
    save(os.path.join(prev, 'swap.json'), dict(j, done=False))    # (cut off now: recover() finishes it)
    _back(out, prev, j['files'])
    remove(prev)
    return True
