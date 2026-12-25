"""Make the track editor's download (work in progress) and check it.

  python tools/make_editor_zip.py [public copy] [out dir]     (defaults E:/snc_release/repo, E:/snc_release/downloads)

1. Builds snc_editor.exe from the PUBLIC source copy (tools/make_release_src.py's output: what ships is what the
   repository holds) in <out>/../editor_build, with -DSNC_EDITOR_DEV_SRC= (no folder of the build PC inside the
   program) and SDL3 copied beside the build (the toolchain's own path stays out too). The compiler is this PC's
   toolchain/ (llvm-mingw, CMake); no console window opens.
2. Lays out <out>/ShrekSnC_Track_Editor.zip (the name stays the same in every release, so the project page's
   ".../releases/latest/download/ShrekSnC_Track_Editor.zip" link keeps working):
     ShrekSnC_Track_Editor/  snc_editor.exe  SDL3.dll  README.txt  licenses/
        python/   the patcher's embedded Python 3.10 + Pillow (the editor runs its scripts with it)
        scripts/  editor/tools, tools, devtools: the scripts the editor runs, taken from the public copy
   No game files: "Get game assets" reads the player's own patched game folder.
3. Checks the zip like the patcher zips (make_release_zips: no private content, no game files byte for byte, no
   personal paths in text, a byte search of every file for the project's top folder name and the user name) and
   that every script the editor starts imports with the bundled Python.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_release_src as R    # noqa: E402
import make_release_zips as Z   # noqa: E402

NAME = 'ShrekSnC_Track_Editor'
SNC = R.SNC
TC = os.path.join(SNC, 'toolchain')
PATCHER = os.path.join(R.ROOT, 'snc_patcher', 'ShrekSnC_Patcher', 'patcher')
LICENSES = ('Python.txt', 'Pillow.txt', 'SDL3-LICENSE.txt', 'llvm-mingw.txt', 'mingw-w64.txt')
PACKBUILD = ('packbuild', 'class_fields', 'hudicons', 'portui', 'uiart', 'usavoices', 'musicfix')   # (trackbuild loads packbuild by file)
NOWIN = 0x08000000                         # CREATE_NO_WINDOW


def run(args, env, log):
    args = [shutil.which(args[0], path=env['PATH']) or args[0]] + args[1:]   # (Windows looks a program up in our
    with open(log, 'a', encoding='utf-8') as f:                               # PATH, not the child's)
        f.write('> %s\n' % ' '.join(args))
        f.flush()
        r = subprocess.run(args, env=env, stdout=f, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                           creationflags=NOWIN)
    if r.returncode:
        raise SystemExit('failed (%d): %s - see %s' % (r.returncode, ' '.join(args), log))


def build(repo, work):
    sdl = os.path.join(work, 'sdl3')
    if not os.path.isdir(sdl):
        shutil.copytree(os.path.join(TC, 'SDL3-3.4.20', 'x86_64-w64-mingw32'), sdl)
    b = os.path.join(work, 'build')
    shutil.rmtree(b, ignore_errors=True)
    env = dict(os.environ)
    env['PATH'] = os.pathsep.join([os.path.join(TC, 'llvm-mingw', 'bin'), os.path.join(TC, 'cmake', 'bin'),
                                   os.path.dirname(shutil.which('ninja') or '')] + [env.get('PATH', '')])
    env['CC'], env['CXX'] = 'clang', 'clang++'
    log = os.path.join(work, 'build_log.txt')
    open(log, 'w').close()
    run(['cmake', '-S', os.path.join(repo, 'editor'), '-B', b, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
         '-DSNC_EDITOR_DEV_SRC=', '-DSNC_SDL3_DIR=' + sdl.replace('\\', '/')], env, log)
    run(['cmake', '--build', b], env, log)
    return b


def stage(repo, b, st):
    shutil.rmtree(st, ignore_errors=True)
    os.makedirs(os.path.join(st, 'licenses'))
    for f in ('snc_editor.exe', 'SDL3.dll'):
        shutil.copy2(os.path.join(b, f), os.path.join(st, f))
    shutil.copy2(os.path.join(repo, 'editor', 'download', 'README.txt'), os.path.join(st, 'README.txt'))
    shutil.copy2(os.path.join(repo, 'LICENSE'), os.path.join(st, 'licenses', 'LICENSE.txt'))
    shutil.copy2(os.path.join(repo, 'thirdparty', 'imgui', 'LICENSE.txt'), os.path.join(st, 'licenses', 'Dear-ImGui.txt'))
    for f in LICENSES:
        shutil.copy2(os.path.join(PATCHER, 'licenses', f), os.path.join(st, 'licenses', f))
    shutil.copytree(os.path.join(PATCHER, 'python'), os.path.join(st, 'python'),
                    ignore=shutil.ignore_patterns('__pycache__'))
    sc = os.path.join(st, 'scripts')
    os.makedirs(os.path.join(sc, 'editor', 'tools'))
    shutil.copy2(os.path.join(repo, 'editor', 'tools', 'assetcache.py'), os.path.join(sc, 'editor', 'tools'))
    os.makedirs(os.path.join(sc, 'tools'))
    for m in R.EDITOR_TOOLS + PACKBUILD:
        shutil.copy2(os.path.join(repo, 'tools', m + '.py'), os.path.join(sc, 'tools'))
    shutil.copy2(os.path.join(repo, 'tools', 'themes.json'), os.path.join(sc, 'tools'))
    shutil.copytree(os.path.join(repo, 'devtools'), os.path.join(sc, 'devtools'),
                    ignore=shutil.ignore_patterns('__pycache__'))


def import_check(st):
    """Every script the editor starts, imported with the bundled Python (-I, as the editor runs it): a missing
    module shows here, not on a player's PC."""
    py = os.path.join(st, 'python', 'python.exe')
    code = ('import importlib.util, sys\n'
            'for p in sys.argv[1:]:\n'
            '    sys.path.insert(0, __import__("os").path.dirname(p))\n'
            '    s = importlib.util.spec_from_file_location("m_" + str(abs(hash(p))), p)\n'
            '    m = importlib.util.module_from_spec(s); s.loader.exec_module(m)\n'
            'import trackbuild, trackroads, trackworld, trackdeco, trackbake, piecekit, piecesets, modelimport, tracksign\n'
            'import trackshape, colfile, wcol, testtrack, scenegroups, contentpack, trmclips, trm2gltf, rwtex\n'
            'import packbuild, class_fields, hudicons, portui, uiart, usavoices, musicfix, trackpopulate, assetcache\n'
            'print("imports ok")\n')
    scripts = [os.path.join(st, 'scripts', 'editor', 'tools', 'assetcache.py')] + [
        os.path.join(st, 'scripts', 'tools', m + '.py') for m in ('trackbuild', 'trackpopulate', 'modelimport')]
    r = subprocess.run([py, '-I', '-c', code] + scripts, capture_output=True, text=True, creationflags=NOWIN,
                       cwd=st, stdin=subprocess.DEVNULL)
    shutil.rmtree(os.path.join(st, 'scripts', '__pycache__'), ignore_errors=True)
    for root, dirs, _ in os.walk(os.path.join(st, 'scripts')):
        for d in dirs:
            if d == '__pycache__':
                shutil.rmtree(os.path.join(root, d), ignore_errors=True)
    if r.returncode or 'imports ok' not in r.stdout:
        return ['IMPORT   ' + (r.stderr.strip().splitlines() or ['(no output)'])[-1]]
    return []


def main(argv):
    repo = os.path.abspath(argv[0] if argv else 'E:/snc_release/repo')
    out = os.path.abspath(argv[1] if len(argv) > 1 else 'E:/snc_release/downloads')
    work = os.path.join(os.path.dirname(out), 'editor_build')
    os.makedirs(work, exist_ok=True)
    os.makedirs(out, exist_ok=True)
    b = build(repo, work)
    st = os.path.join(out, '_stage', NAME)
    stage(repo, b, st)
    hits = import_check(st)
    z = os.path.join(out, NAME + '.zip')
    Z.zip_dir(st, z)
    chk = os.path.join(out, '_check', NAME)
    shutil.rmtree(chk, ignore_errors=True)
    zipfile.ZipFile(z).extractall(os.path.dirname(chk))
    files, h2, private = R.check(chk)
    hits += h2 + Z.byte_scan(chk)
    sha = hashlib.sha256(open(z, 'rb').read()).hexdigest()
    lines = ['%s.zip  %.1f MB  sha256 %s  files %d  problems %d  text with a private word: %s' % (
        NAME, os.path.getsize(z) / 1e6, sha, files, len(hits), ', '.join(private) or 'none')] + ['  ' + h for h in hits]
    shutil.rmtree(os.path.join(out, '_check'), ignore_errors=True)
    shutil.rmtree(os.path.join(out, '_stage'), ignore_errors=True)
    open(os.path.join(out, 'editor_zip_check.txt'), 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    return 1 if hits else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
