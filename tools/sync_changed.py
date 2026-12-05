"""Make directory DST equal to SRC, rewriting only files whose bytes differ (unchanged files keep their time stamp,
so the build does not recompile them). Prints how many files changed.

  python tools/sync_changed.py <src dir> <dst dir>
"""
import filecmp
import os
import shutil
import sys


def main(src, dst):
    changed, same, removed = [], 0, 0
    for root, _, files in os.walk(src):
        rel = os.path.relpath(root, src)
        droot = os.path.join(dst, rel) if rel != '.' else dst
        os.makedirs(droot, exist_ok=True)
        for f in files:
            s, d = os.path.join(root, f), os.path.join(droot, f)
            if os.path.exists(d) and filecmp.cmp(s, d, shallow=False):
                same += 1
                continue
            shutil.copyfile(s, d)
            changed.append(os.path.relpath(d, dst))
    for root, _, files in os.walk(dst):
        rel = os.path.relpath(root, dst)
        sroot = os.path.join(src, rel) if rel != '.' else src
        for f in files:
            if not os.path.exists(os.path.join(sroot, f)):
                os.remove(os.path.join(root, f))
                removed += 1
    print('regen: %d files changed, %d unchanged, %d removed%s' % (
        len(changed), same, removed, (': ' + ', '.join(changed[:8]) + (' ...' if len(changed) > 8 else '')) if changed else ''))


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
