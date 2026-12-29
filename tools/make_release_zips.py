"""Zip the patchers for a GitHub release and check every zip.

  python tools/make_release_zips.py [out dir]        (default E:/snc_release/downloads)

Makes <out>/ShrekSnC_Patcher.zip from EU ISO/snc_patcher and, from the same files, <out>/ShrekSnC_Update.zip (what
players' Update.cmd downloads: tools/make_update.py; the release must have it under exactly this name) (the names stay the same
in every release, so the project page's ".../releases/latest/download/<name>.zip" links keep working), then unpacks
each into <out>/_check/<name> and runs the source tree's checks on it (make_release_src.check: no private content, no game
files byte for byte, no personal paths or decompiler names in text) plus a byte search of EVERY file, binaries
included, for the project's top folder name and the Windows user name. The unpacked copies are deleted afterwards.
The SnC tool is not released (user 2026-12-06), so SnC_Tool is not zipped.
"""
import hashlib
import json
import os
import re
import shutil
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_release_src as R   # noqa: E402
import make_update   # noqa: E402

PATCHERS = os.path.join(R.ROOT, 'snc_patcher')
NAMES = ('ShrekSnC_Patcher',)   # (1.1.0: one game build, online included; the old Online zip is gone)


def zip_dir(src, dst, top=None):
    """top: the folder's name in the zip (with the version: the zip's own name never changes)."""
    top = top or os.path.basename(src)
    if os.path.exists(dst):
        os.remove(dst)
    with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for root, _, fs in os.walk(src):
            for f in sorted(fs):
                p = os.path.join(root, f)
                z.write(p, os.path.join(top, os.path.relpath(p, src)))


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
        stage = os.path.join(out, '_stage', n)              # a copy: the comment rewording of the public source
        shutil.rmtree(stage, ignore_errors=True)            # (private_rules REWORD) on our own scripts and headers
        shutil.copytree(os.path.join(PATCHERS, n), stage)
        k = 0
        for root, _, fs in os.walk(os.path.join(stage, 'patcher')):
            rel = os.path.relpath(root, stage).replace(os.sep, '/')
            if rel.startswith(('patcher/python', 'patcher/toolchain')):
                continue
            for f in fs:
                if f.endswith(('.py', '.h', '.txt')) and R.REWORD:
                    p = os.path.join(root, f)
                    s = open(p, encoding='utf-8', newline='').read()
                    s2 = s
                    for a, b in R.REWORD:
                        s2 = s2.replace(a, b)
                    if s2 != s:
                        open(p, 'w', encoding='utf-8', newline='').write(s2)
                        k += 1
        z = os.path.join(out, n + '.zip')
        ver = json.load(open(os.path.join(stage, 'patcher', 'build.json')))['version']
        top = '%s_%s' % (n, ver)
        zip_dir(stage, z, top)
        up = os.path.join(out, 'ShrekSnC_Update.zip')
        man = make_update.make(stage, up)
        chk = os.path.join(out, '_check', top)
        shutil.rmtree(chk, ignore_errors=True)
        zipfile.ZipFile(z).extractall(os.path.dirname(chk))
        same = make_update.kit.kit_hashes(os.path.join(chk, 'patcher')) == man['files']   # (the zip's own files, checked below)
        files, hits, private = R.check(chk)
        hits += byte_scan(chk)
        sha = hashlib.sha256(open(z, 'rb').read()).hexdigest()
        lines.append('VERSION %s' % ver)
        lines.append('%s.zip  %.1f MB  sha256 %s  files %d  problems %d  text with a private word: %s' % (
            n, os.path.getsize(z) / 1e6, sha, files, len(hits), ', '.join(private) or 'none'))
        lines += ['  ' + h for h in hits]
        lines.append('ShrekSnC_Update.zip  %.1f MB  sha256 %s  id %s  needs compiler %s  same files as the patcher: %s' % (
            os.path.getsize(up) / 1e6, make_update.kit.sha256(up), man['id'], man['base'], 'yes' if same else 'NO'))
        bad += len(hits) + (not same)
    shutil.rmtree(os.path.join(out, '_check'), ignore_errors=True)
    shutil.rmtree(os.path.join(out, '_stage'), ignore_errors=True)
    for f in os.listdir(out):                         # which version the folder holds, seen without opening anything
        if re.match(r'Version .*\.txt$', f):
            os.remove(os.path.join(out, f))
    open(os.path.join(out, 'Version %s.txt' % ver), 'w').write('The zips in this folder are version %s.\n' % ver)
    rep = os.path.join(out, 'release_zips_check.txt')
    open(rep, 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
