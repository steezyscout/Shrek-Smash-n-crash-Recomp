"""Shrek Smash n' Crash Racing - PC port: makes the port from the player's own disc image (PAL, G4IP52).

  Patch.cmd [<disc image .iso>] [<output folder>]

What it does, all on this PC (nothing of the game is in the patcher):
  1. checks the disc image (game id G4IP52 and the exact game code the port was made for)
  2. copies the game's files out of it into <output>/game (the disc image is not needed afterwards)
  3. recompiles the game code (main.dol) into C with DolRecomp and compiles it with the bundled clang
  4. links it with the port's runtime into <output>/ShrekSnC.exe
  5. builds the port's own menus (Options > Video, Controls) from the game files into <output>/menus
Made by tools/make_patcher.py (build.json holds the compile / link commands and the expected checksums).
"""
import concurrent.futures as cf
import ctypes
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
PATCHER = os.path.dirname(HERE)                       # patcher/
ROOT = os.path.dirname(PATCHER)                       # the folder with Patch.cmd
CFG = json.load(open(os.path.join(PATCHER, 'build.json')))
TC_BIN = os.path.join(PATCHER, 'toolchain', 'bin')


def say(msg=''):
    print(msg, flush=True)


def fail(msg):
    say()
    say('ERROR: ' + msg)
    sys.exit(1)


def sha1_bytes(b):
    return hashlib.sha1(b).hexdigest()


def sha1_file(p):
    h = hashlib.sha1()
    with open(p, 'rb') as f:
        for c in iter(lambda: f.read(1 << 22), b''):
            h.update(c)
    return h.hexdigest()


def ram_gb():
    class M(ctypes.Structure):
        _fields_ = [('len', ctypes.c_ulong), ('load', ctypes.c_ulong), ('total', ctypes.c_ulonglong),
                    ('avail', ctypes.c_ulonglong), ('tp', ctypes.c_ulonglong), ('ap', ctypes.c_ulonglong),
                    ('tv', ctypes.c_ulonglong), ('av', ctypes.c_ulonglong), ('ext', ctypes.c_ulonglong)]
    m = M()
    m.len = ctypes.sizeof(M)
    try:
        ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
        return m.total / 2 ** 30
    except Exception:
        return 8.0


def has_avx2():
    try:                                               # PF_AVX2_INSTRUCTIONS_AVAILABLE = 40 (Windows 10 1809+)
        return bool(ctypes.windll.kernel32.IsProcessorFeaturePresent(40))
    except Exception:
        return True


def ask(prompt):
    try:
        return input(prompt).strip().strip('"').strip()
    except EOFError:
        return ''


def env_tc():
    e = dict(os.environ)
    e['PATH'] = TC_BIN + os.pathsep + e.get('PATH', '')
    return e


def run(cmd, cwd=None, env=None, quiet=True):
    r = subprocess.run(cmd, cwd=cwd, env=env or env_tc(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode:
        out = r.stdout.decode('utf-8', 'replace')
        raise RuntimeError('%s failed (%d):\n%s' % (os.path.basename(cmd[0]), r.returncode, out[-4000:]))
    return r.stdout.decode('utf-8', 'replace')


def subst(args, m):
    out = []
    for a in args:
        for k, v in m.items():
            a = a.replace('{%s}' % k, v)
        out.append(a)
    return out


def main(a):
    say("Shrek Smash n' Crash Racing - PC port patcher")
    say('=' * 47)
    if not has_avx2():
        fail('This PC\'s processor has no AVX2 (needed: Intel 2013+ / AMD 2015+).')
    iso = a[0] if a else ask('Drag your Shrek Smash n\' Crash Racing disc image (PAL .iso) here and press Enter:\n> ')
    if not iso or not os.path.isfile(iso):
        fail('No disc image given (or the file is not there): %s' % iso)
    out = os.path.abspath(a[1] if len(a) > 1 else os.path.join(ROOT, CFG['out_folder']))
    say('Disc image: %s' % iso)
    say('Output:     %s' % out)
    t0 = time.time()

    # 1. the disc
    import gcdisc
    d = gcdisc.Disc(iso)
    if d.gameid != CFG['game_id']:
        fail('This is not the PAL disc of Shrek Smash n\' Crash Racing (game id %s, need %s).' % (d.gameid, CFG['game_id']))
    d.f.seek(d.dol_off)
    dol = d.f.read(d.dol_len)
    if sha1_bytes(dol) != CFG['dol_sha1']:
        fail('The game code on this disc image is not the one the port was made for (main.dol SHA-1 %s).\n'
             'Use an unmodified 1:1 copy of the PAL disc.' % sha1_bytes(dol))
    os.makedirs(out, exist_ok=True)
    work = os.path.join(out, '_build')
    os.makedirs(work, exist_ok=True)

    # 2. the game files
    say()
    say('[1/5] Copying the game files out of the disc image ...')
    if os.path.exists(os.path.join(out, 'game', 'game.txt')) and sha1_file(os.path.join(out, 'game', 'sys', 'main.dol')) == CFG['dol_sha1']:
        say('      already there (delete the game folder to copy them again)')
    else:
        import import_game
        import_game.main([iso, os.path.join(out, 'game')])
    dol_path = os.path.join(out, 'game', 'sys', 'main.dol')

    # 3. recompile
    say()
    say('[2/5] Recompiling the game code (DolRecomp) ...')
    rc = os.path.join(PATCHER, 'recomp')
    stage = os.path.join(work, 'recomp')
    shutil.rmtree(stage, ignore_errors=True)
    e = env_tc()
    e['DOLRECOMP_ENTRIES'] = os.path.join(rc, 'entries.txt')
    e['DOLRECOMP_HOOKS'] = os.path.join(rc, 'hooks.txt')
    e['DOLRECOMP_PATCHES'] = os.path.join(rc, 'patches.txt')
    if os.path.exists(os.path.join(rc, 'functions.txt')):       # one C function per guest function
        e['DOLRECOMP_FUNCTIONS'] = os.path.join(rc, 'functions.txt')
        e['DOLRECOMP_DISPATCH_LOOKUP'] = 'indexed'
    run([os.path.join(rc, 'dolrecomp.exe'), '-j%d' % (os.cpu_count() or 4), '--cpu', 'gekko', '--gamecube',
         dol_path, stage], env=e)
    gen = os.path.join(stage, 'generated')
    for f, want in CFG['generated_sha1'].items():
        if sha1_file(os.path.join(gen, f)) != want:
            fail('The recompiled code differs from the port\'s (%s): the patcher is damaged or incomplete.' % f)
    chunks = sorted(f for f in os.listdir(os.path.join(gen, 'chunks')) if f.endswith('.c'))
    if len(chunks) != CFG['chunks']:
        fail('Expected %d code chunks, got %d.' % (CFG['chunks'], len(chunks)))

    # 4. compile + link
    jobs = max(1, min(os.cpu_count() or 4, int(ram_gb() / 1.5)))
    say()
    say('[3/5] Compiling %d chunks of game code with %d jobs (the longest step: several minutes) ...' % (len(chunks), jobs))
    objd = os.path.join(work, 'obj')
    os.makedirs(objd, exist_ok=True)
    inc = os.path.join(PATCHER, 'include')
    m = {'GEN': gen, 'INC_RT': os.path.join(inc, 'runtime'), 'INC_DR': os.path.join(inc, 'dolrecomp'),
         'PROFILE': os.path.join(PATCHER, 'lib', 'snc.profdata'), 'TC': os.path.join(PATCHER, 'toolchain')}
    done, t1 = [0], time.time()

    def compile_one(c):
        base = c[:-2]
        args = CFG['chunk_cmd'] + (CFG['nojoin_flags'] if base in CFG['nojoin'] else [])
        args = subst(args, dict(m, SRC=os.path.join(gen, 'chunks', c), OBJ=os.path.join(objd, base + '.o')))
        args[0] = os.path.join(TC_BIN, args[0])
        run(args)
        done[0] += 1
        if done[0] % 10 == 0 or done[0] == len(chunks):
            say('      %3d / %d  (%.0f s)' % (done[0], len(chunks), time.time() - t1))
    with cf.ThreadPoolExecutor(jobs) as ex:
        for f in [ex.submit(compile_one, c) for c in chunks]:
            f.result()
    say()
    say('[4/5] Linking ShrekSnC.exe ...')
    lib = os.path.join(PATCHER, 'lib')
    objs = [os.path.join(objd, c[:-2] + '.o') for c in chunks]
    rsp = os.path.join(work, 'link.rsp')
    with open(rsp, 'w') as f:
        for o in [os.path.join(lib, 'obj', x) for x in CFG['runtime_objs']] + objs:
            f.write('"%s"\n' % o.replace('\\', '/'))
    args = subst(CFG['link_cmd'], dict(m, LIB=lib, OUT=os.path.join(out, CFG['exe']), RSP='@' + rsp))
    args[0] = os.path.join(TC_BIN, args[0])
    run(args, cwd=work)
    for f in CFG['files']:                             # SDL3.dll, sys/dsp_coef.bin, Play.cmd, README ...
        dst = os.path.join(out, f)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(os.path.join(PATCHER, 'files', f), dst)

    # 5. the port's menus
    say()
    say('[5/5] Building the port\'s menus ...')
    import packbuild
    packbuild.main(['--game', os.path.join(out, 'game'), '--out', os.path.join(out, 'menus')] +
                   ([] if CFG.get('online') else ['--no-online']))       # online patcher: Multiplayer > Host / Join
    # drop-in packs (tracks from the level editor, characters): the game builds its overlay itself at start
    # (port/runtime/mods.c, level editor plan W-1) with this patcher's Python (with PIL) and scripts
    tools = os.path.join(out, 'tools')
    for sub in ('python', 'scripts'):
        dst = os.path.join(tools, sub)
        if os.path.exists(dst):
            shutil.rmtree(dst)
        shutil.copytree(os.path.join(PATCHER, sub), dst, ignore=shutil.ignore_patterns('__pycache__', 'patch.py'))
    os.makedirs(os.path.join(out, 'mods'), exist_ok=True)

    shutil.rmtree(work, ignore_errors=True)            # (the recompiled C and objects: not needed any more)
    say()
    say('Done in %.0f minutes. Start the game with Play.cmd in:\n  %s' % ((time.time() - t0) / 60, out))
    say('The disc image is not needed any more.')


if __name__ == '__main__':
    try:
        main(sys.argv[1:])
    except SystemExit:
        raise
    except Exception as ex:
        fail(str(ex))
