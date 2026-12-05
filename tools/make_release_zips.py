"""Zip the patchers for a GitHub release and check every zip.

  python tools/make_release_zips.py [out dir]        (default E:/snc_release/downloads)

Makes <out>/ShrekSnC_Patcher.zip and ShrekSnC_Online_Patcher.zip from EU ISO/snc_patcher (the names stay the same
in every release, so the project page's ".../releases/latest/download/<name>.zip" links keep working), then unpacks
each into <out>/_check/<name> and runs the source tree's checks on it (make_release_src.check: no private content, no game
files byte for byte, no personal paths or decompiler names in text) plus a byte search of EVERY file, binaries
included, for the project's top folder name and the Windows user name. The unpacked copies are deleted afterwards.
The SnC tool is not released (user 2026-12-06), so SnC_Tool is not zipped.
"""
import hashlib
import os
import re
import shutil
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_release_src as R   # noqa: E402

PATCHERS = os.path.join(R.ROOT, 'snc_patcher')
NAMES = ('ShrekSnC_Patcher', 'ShrekSnC_Online_Patcher')


def zip_dir(src, dst):
    if os.path.exists(dst):
        os.remove(dst)
    with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for root, _, fs in os.walk(src):
            for f in sorted(fs):
                p = os.path.join(root, f)
                z.write(p, os.path.join(os.path.basename(src), os.path.relpath(p, src)))


def byte_scan(folder):
    words = [R._TOP.encode(), R._TOP.replace(' ', '_').encode()]
    user = os.environ.get('USERNAME', '')
    if user:
        words.append(user.encode())
    hits = []
    for root, _, fs in os.walk(folder):
        for f in fs:
            p = os.path.join(root, f)
            data = open(p, 'rb').read()
            low = data.lower()
            for w in words:
                if re.search(rb'(?<![A-Za-z])' + re.escape(w.lower()) + rb'(?![A-Za-z])', low):
                    hits.append('BYTES    %s contains %r' % (os.path.relpath(p, folder), w.decode()))
    return hits


def main(argv):
    out = os.path.abspath(argv[0] if argv else 'E:/snc_release/downloads')
    os.makedirs(out, exist_ok=True)
    bad = 0
    lines = []
    for n in NAMES:
        src = os.path.join(PATCHERS, n)
        z = os.path.join(out, n + '.zip')
        zip_dir(src, z)
        chk = os.path.join(out, '_check', n)
        shutil.rmtree(chk, ignore_errors=True)
        zipfile.ZipFile(z).extractall(os.path.dirname(chk))
        files, hits, private = R.check(chk)
        hits += byte_scan(chk)
        sha = hashlib.sha256(open(z, 'rb').read()).hexdigest()
        lines.append('%s.zip  %.1f MB  sha256 %s  files %d  problems %d  text with a private word: %s' % (
            n, os.path.getsize(z) / 1e6, sha, files, len(hits), ', '.join(private) or 'none'))
        lines += ['  ' + h for h in hits]
        bad += len(hits)
    shutil.rmtree(os.path.join(out, '_check'), ignore_errors=True)
    rep = os.path.join(out, 'release_zips_check.txt')
    open(rep, 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
