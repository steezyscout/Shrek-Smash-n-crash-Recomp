"""The small update zip players' Update.cmd installs, from a finished patcher folder.

  python tools/make_update.py <patcher folder> <ShrekSnC_Update.zip>

make_release_zips.py calls it for a release (on the release's own copy of the patcher, so both hold the same files).
It holds the patcher without Python and the compiler ("the kit", tools/patcher/kit.py) and update.json: the kit's id,
when it was made, the id of the compiler + Python it needs, and the SHA-256 of every file.
"""
import json
import os
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, 'patcher'))
import kit   # noqa: E402


def make(folder, dst):
    P = os.path.join(folder, 'patcher')
    cfg = json.load(open(os.path.join(P, 'build.json')))
    base = kit.base_id(P)
    if base != cfg['base']:
        raise SystemExit('%s: python or toolchain changed since make_patcher.py made it' % P)
    h = kit.kit_hashes(P)
    man = {'id': kit.digest(h), 'made': cfg['made'], 'base': base, 'files': h, 'version': cfg.get('version')}
    if os.path.exists(dst):
        os.remove(dst)
    with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.writestr('Version %s.txt' % man['version'],      # (the zip's name never changes: seen when it is opened)
                   "Shrek Smash n' Crash Racing - PC port: update to version %s\r\nDrag this zip onto Update.cmd in the "
                   "game folder.\r\n" % man['version'])
        z.writestr(kit.MANIFEST, json.dumps(man, indent=1))
        for f in sorted(h):
            z.write(os.path.join(P, f), f)
    return man


if __name__ == '__main__':
    m = make(sys.argv[1], sys.argv[2])
    print('%s: %.1f MB, id %s, base %s, %d files' % (sys.argv[2], os.path.getsize(sys.argv[2]) / 1e6, m['id'], m['base'], len(m['files'])))
