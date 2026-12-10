"""Results kept on disk between runs of a tool (2026-12-09, the level editor's Test: "speed up the testing and loading
the custom track from editor"): memo(tag, parts, make) gives make()'s bytes, read back from DIR when the same tag and
parts (bytes, or anything with a repr) were seen before. DIR None (the default): nothing is kept, make() runs each
time - a tool turns it on (packbuild: <out>/memo). At most MAX_FILES files; the ones unused longest go first."""
import hashlib
import os

DIR = None
MAX_FILES = 96


def memo(tag, parts, make):
    if not DIR:
        return bytes(make())
    h = hashlib.sha1(tag.encode())
    for p in parts:
        h.update(p if isinstance(p, (bytes, bytearray, memoryview)) else repr(p).encode())
        h.update(b'|')
    path = os.path.join(DIR, h.hexdigest()[:28] + '.bin')
    try:
        with open(path, 'rb') as f:
            d = f.read()
        os.utime(path)                                   # (used now: kept longest)
        return d
    except OSError:
        pass
    d = bytes(make())
    try:
        os.makedirs(DIR, exist_ok=True)
        tmp = path + '.tmp%d' % os.getpid()
        with open(tmp, 'wb') as f:
            f.write(d)
        os.replace(tmp, path)
        names = [n for n in os.listdir(DIR) if n.endswith('.bin')]
        if len(names) > MAX_FILES:
            names.sort(key=lambda n: os.path.getmtime(os.path.join(DIR, n)))
            for n in names[:len(names) - MAX_FILES]:
                os.remove(os.path.join(DIR, n))
    except OSError:
        pass
    return d
