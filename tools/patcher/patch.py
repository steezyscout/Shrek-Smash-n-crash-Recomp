"""Shrek Smash n' Crash Racing - PC port: makes the port from the player's own disc image (PAL, G4IP52).

  Patch.cmd [<disc image .iso>] [<output folder>] [--cpu v3|avx]

--cpu (anywhere in the line) makes the game for that kind of processor instead of this PC's: v3 = AVX2 (Intel 2013+ /
AMD 2015+), avx = AVX only (Intel 2011+ / AMD 2011+, slower). Both play online together.

  patch.py --update <game folder>     (run by update.py from an unpacked update) the same without the disc image: the
      game's files, the compiler and Python are in the game folder already. See kit.py for what it keeps there.

What it does, all on this PC (nothing of the game is in the patcher):
  1. checks the disc image (game id G4IP52 and the exact game code the port was made for)
  2. copies the game's files out of it into <output>/game (the disc image is not needed afterwards)
  3. recompiles the game code (main.dol) into C with DolRecomp and compiles it with the bundled clang
  4. links it with the port's runtime into <output>/ShrekSnC.exe
  5. builds the port's own menus (Options > Video, Controls) from the game files into <output>/menus
  6. swaps the new files in; the patcher itself stays in <output>/tools for updates (Update.cmd)
  7. starts the game once without a window: its graphics programs are built then, not at the first start
Compiled chunks are kept in <output>/tools/objcache under a hash of all that goes into them, and used again.
Made by tools/make_patcher.py (build.json holds the compile / link commands and the expected checksums).
"""
import concurrent.futures as cf
import ctypes
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
PATCHER = os.path.dirname(HERE)                       # patcher/
ROOT = os.path.dirname(PATCHER)                       # the folder with Patch.cmd
CFG = json.load(open(os.path.join(PATCHER, 'build.json')))
TC = os.path.join(PATCHER, 'toolchain')                # (an update: the game folder's, set in main)

STUCK = 300                                            # seconds one graphics program may take (prepare_graphics)

import kit   # noqa: E402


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


def cpu_has():
    """(AVX2, AVX) of this PC, as far as Windows says."""
    try:
        k = ctypes.windll.kernel32
        avx2 = bool(k.IsProcessorFeaturePresent(40))   # PF_AVX2_INSTRUCTIONS_AVAILABLE
        avx = avx2 or bool(k.IsProcessorFeaturePresent(39))         # PF_AVX_INSTRUCTIONS_AVAILABLE
    except Exception:
        return True, True
    if not avx:
        # older Windows 10 versions answer 0 for features they do not know. The AVX state bit (bit 2) is there since
        # Windows 7 SP1: set when the processor has AVX and Windows has it switched on. (An AVX2 PC with such a
        # Windows gets the avx level: safe, and --cpu v3 overrides it.)
        try:
            f = k.GetEnabledXStateFeatures
            f.restype, f.argtypes = ctypes.c_ulonglong, []
            avx = bool(f() & 4)
        except Exception:
            pass
    return avx2, avx


def take_cpu(a):
    """Takes --cpu <level> / --cpu=<level> out of the arguments: (the other arguments, the level or None)."""
    rest, cpu, i = [], None, 0
    while i < len(a):
        low = a[i].lower()
        if low == '--cpu' or low.startswith('--cpu='):
            if low == '--cpu':
                i += 1
                cpu = a[i].lower() if i < len(a) else ''
            else:
                cpu = low[6:]
            if cpu not in ('v3', 'avx'):
                fail('--cpu needs v3 (processors with AVX2) or avx (older processors with AVX), not "%s".' % cpu)
        else:
            rest.append(a[i])
        i += 1
    return rest, cpu


def pick_level(cpu):
    """The CPU level to build: the one asked for, else the best one this PC runs."""
    avx2, avx = cpu_has()
    have = CFG['levels']
    if cpu:
        if cpu not in have:
            fail('This patcher has no files for --cpu %s.' % cpu)
        say('Processor:  making the %s version, as asked (--cpu %s)' % ({'v3': 'AVX2', 'avx': 'AVX'}[cpu], cpu))
        if not (avx2 if cpu == 'v3' else avx):
            say('WARNING: this PC\'s processor does not seem to have %s, so the game will probably not start on THIS PC.\n'
                '         It is for a PC that has it.' % {'v3': 'AVX2', 'avx': 'AVX'}[cpu])
        level = cpu
    elif avx2:
        level = 'v3'
        say('Processor:  has AVX2 (making the normal version)')
    elif avx and 'avx' in have:
        level = 'avx'
        say('Processor:  has AVX, no AVX2 found')
    elif avx:
        fail('This PC\'s processor has no AVX2 (this patcher needs it: Intel 2013+ / AMD 2015+).')
    else:
        fail('This PC\'s processor has no AVX. The game needs it: Intel from 2011, AMD FX, other AMD from 2013 (some Pentium and\n'
             'Celeron models have none, also newer ones). Windows must support it too: Windows 10 or 11, up to date.')
    if level == 'avx':
        say('            This version is made for older processors and may run slower.')
    return level


def ask(prompt):
    try:
        return input(prompt).strip().strip('"').strip()
    except EOFError:
        return ''


def env_tc():
    e = dict(os.environ)
    e['PATH'] = os.path.join(TC, 'bin') + os.pathsep + e.get('PATH', '')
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


def link_tree(src, dst):
    """Copies a folder; on the same drive as hard links (no time, no extra space while the patcher is kept)."""
    for r, _, fs in os.walk(src):
        d = os.path.join(dst, os.path.relpath(r, src))
        os.makedirs(d, exist_ok=True)
        for f in fs:
            try:
                os.link(os.path.join(r, f), os.path.join(d, f))
            except OSError:
                shutil.copyfile(os.path.join(r, f), os.path.join(d, f))


def prepare_graphics(out):
    """The finished game started once without a window: its graphics programs are built, and the graphics driver keeps
    them. Nothing depends on it - where it does not work, the game builds them at its first start (with a bar)."""
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith('SNC_')}
    env.update(SNC_BUILDONLY='1', SNC_KEEP_STDERR='1')
    ctypes.windll.kernel32.SetErrorMode(0x8003)        # (no Windows error window from the game: nobody may be there)
    at = {'moved': time.time(), 'text': ''}

    def read(f):
        for raw in f:
            m = re.match(rb'graphics: step (\d+) of (\d+)', raw)
            if m:
                at.update(moved=time.time(), text='%3d / %d' % (int(m.group(1)), int(m.group(2))))
    try:
        p = subprocess.Popen([os.path.join(out, CFG['exe']), 'game/sys/main.dol', 'boot'], cwd=out, env=env,
                             stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                             creationflags=subprocess.CREATE_NO_WINDOW)
        th = threading.Thread(target=read, args=(p.stderr,), daemon=True)
        th.start()
        shown, last = '', 0
        while p.poll() is None and time.time() - at['moved'] < STUCK:
            time.sleep(0.1)                            # (one program can take long on an old PC, but not forever)
            if at['text'] != shown and time.time() - last > 2:
                shown, last = at['text'], time.time()
                say('      ' + shown)
        if p.poll() is None:
            p.kill()                                   # (not waited for: a stuck driver may hold it)
        else:
            th.join(2)
            if at['text'] != shown:
                say('      ' + at['text'])
        ok = p.poll() == 0
    except OSError:
        ok = False
    if not ok:
        say('      Not possible right now: the game does it at its first start.')
    return ok


def main(a):
    global TC
    update = a[:1] == ['--update']
    if update:
        out = os.path.abspath(a[1])
        inst = kit.load(os.path.join(out, 'tools', 'installed.json'), {})
        info = kit.load(os.path.join(ROOT, 'info.json'), {})           # (update.py: the version's name, the zip's hash)
        TC = os.path.join(out, 'tools', 'toolchain')
        level = inst.get('level', 'v3')                               # (the kind made first, also one asked for with --cpu)
        if level not in CFG['levels']:
            fail('This update has no files for this kind of processor (%s).' % level)
        base = inst.get('base')
        iso = None
    else:
        head = "Shrek Smash n' Crash Racing - PC port patcher, version %s" % CFG.get('version', '?')
        say(head)
        say('=' * len(head))
        a, cpu = take_cpu(a)
        level = pick_level(cpu)
        iso = a[0] if a else ask('Drag your Shrek Smash n\' Crash Racing disc image (PAL .iso) here and press Enter:\n> ')
        if not iso or not os.path.isfile(iso):
            fail('No disc image given (or the file is not there): %s' % iso)
        out = os.path.abspath(a[1] if len(a) > 1 else os.path.join(ROOT, CFG['out_folder']))
        info = {}
        base = CFG.get('base') or kit.base_id(PATCHER)
        say('Disc image: %s' % iso)
        say('Output:     %s' % out)
    lv = CFG['levels'][level]                          # its compile command, runtime objects and libdr_cpu.a
    tools, prev = os.path.join(out, 'tools'), os.path.join(out, 'tools', 'previous')
    if kit.in_use(os.path.join(out, CFG['exe'])):
        fail('The game in %s is running. Close it and try again.' % out)
    t0 = time.time()

    if not update:                                     # 1. the disc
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
    kit.recover(out, prev)
    work = os.path.join(out, '_build')
    shutil.rmtree(work, ignore_errors=True)            # (left by a run that stopped)
    os.makedirs(work, exist_ok=True)
    new = os.path.join(work, 'new')                    # what goes into the game folder at the end

    # 2. the game files
    dol_path = os.path.join(out, 'game', 'sys', 'main.dol')
    have = os.path.exists(os.path.join(out, 'game', 'game.txt')) and os.path.exists(dol_path) and sha1_file(dol_path) == CFG['dol_sha1']
    say()
    if update:
        say('[1/6] Checking the game files ...')
        if not have:
            fail('The game files in %s are missing or changed. Make the game again with the full patcher.' % os.path.join(out, 'game'))
    else:
        say('[1/6] Copying the game files out of the disc image ...')
        if have:
            say('      already there (delete the game folder to copy them again)')
        else:
            import import_game
            import_game.main([iso, os.path.join(out, 'game')])

    # 3. recompile
    say()
    say('[2/6] Recompiling the game code (DolRecomp) ...')
    rc = os.path.join(PATCHER, 'recomp')
    stage = os.path.join(work, 'recomp')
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
    inc = os.path.join(PATCHER, 'include')
    m = {'GEN': gen, 'INC_RT': os.path.join(inc, 'runtime'), 'INC_DR': os.path.join(inc, 'dolrecomp'),
         'PROFILE': os.path.join(PATCHER, 'lib', 'snc.profdata'), 'TC': TC}
    cache = os.path.join(tools, 'objcache')
    os.makedirs(cache, exist_ok=True)
    # what every chunk depends on besides its own C: the headers, the profile and the compiler
    common = kit.digest(dict({'inc/' + f: kit.sha256(os.path.join(inc, f)) for f in kit.tree(inc, os.listdir(inc))},
                             generated=sha1_file(os.path.join(gen, 'generated.h')), base=str(base),
                             profile=kit.sha256(m['PROFILE']) if os.path.exists(m['PROFILE']) else ''))

    def chunk_args(c):
        return lv['chunk_cmd'] + (CFG['nojoin_flags'] if c[:-2] in CFG['nojoin'] else [])

    def cached(c):
        key = kit.digest({'common': common, 'args': json.dumps(chunk_args(c)), 'c': kit.sha256(os.path.join(gen, 'chunks', c))})
        return os.path.join(cache, '%s.%s.o' % (c[:-2], key))
    obj = {c: cached(c) for c in chunks}
    todo = [c for c in chunks if not os.path.exists(obj[c])]
    jobs = max(1, min(os.cpu_count() or 4, int(ram_gb() / 1.5)))
    say()
    if not todo:
        say('[3/6] Compiling: nothing changed in the game code')
    elif len(todo) < len(chunks):
        say('[3/6] Compiling the %d of %d chunks of game code that changed, with %d jobs ...' % (len(todo), len(chunks), jobs))
    else:
        say('[3/6] Compiling %d chunks of game code with %d jobs (the longest step: several minutes) ...' % (len(chunks), jobs))
    done, t1 = [0], time.time()

    def compile_one(c):
        args = subst(chunk_args(c), dict(m, SRC=os.path.join(gen, 'chunks', c), OBJ=obj[c] + '.tmp'))
        args[0] = os.path.join(TC, 'bin', args[0])
        run(args)
        os.replace(obj[c] + '.tmp', obj[c])            # (only whole objects get the real name)
        done[0] += 1
        if done[0] % 10 == 0 or done[0] == len(todo):
            say('      %3d / %d  (%.0f s)' % (done[0], len(todo), time.time() - t1))
    with cf.ThreadPoolExecutor(jobs) as ex:
        for f in [ex.submit(compile_one, c) for c in todo]:
            f.result()
    say()
    say('[4/6] Linking ShrekSnC.exe ...')
    os.makedirs(new)
    lib, cpulib = os.path.join(PATCHER, 'lib'), os.path.join(PATCHER, *lv['lib'].split('/'))
    rsp = os.path.join(work, 'link.rsp')
    with open(rsp, 'w', encoding='utf-8') as f:
        for o in [os.path.join(cpulib, 'obj', x) for x in lv['runtime_objs']] + [obj[c] for c in chunks]:
            f.write('"%s"\n' % o.replace('\\', '/'))
    args = subst(CFG['link_cmd'], dict(m, LIB=lib, CPULIB=cpulib, OUT=os.path.join(new, CFG['exe']), RSP='@' + rsp))
    args[0] = os.path.join(TC, 'bin', args[0])
    run(args, cwd=work)
    for f in CFG['files']:                             # SDL3.dll, sys/dsp_coef.bin, Play.cmd, README ...
        dst = os.path.join(new, f)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(os.path.join(PATCHER, 'files', f), dst)

    # 5. the port's menus
    say()
    say('[5/6] Building the port\'s menus ...')
    import packbuild
    packbuild.main(['--game', os.path.join(out, 'game'), '--out', os.path.join(new, 'menus')] +
                   ([] if CFG.get('online') else ['--no-online']))       # online patcher: Multiplayer > Host / Join

    # 6. the patcher itself: python + scripts also build the overlay of drop-in packs (tracks from the level editor,
    # characters) at the game's start (port/runtime/mods.c, level editor plan W-1), the rest is for updates
    parts = [t for t in kit.TOPS if os.path.exists(os.path.join(PATCHER, t))]
    for t in parts:
        s, d = os.path.join(PATCHER, t), os.path.join(new, 'tools', t)
        os.makedirs(os.path.dirname(d), exist_ok=True)
        if os.path.isdir(s):
            shutil.copytree(s, d, ignore=shutil.ignore_patterns('__pycache__'))
        else:
            shutil.copyfile(s, d)
    if not update:
        link_tree(os.path.join(PATCHER, 'python'), os.path.join(new, 'tools', 'python'))
        link_tree(TC, os.path.join(new, 'tools', 'toolchain'))
        parts += ['python', 'toolchain']
    if CFG.get('version'):                             # (also for an update zip given by hand)
        info['version'] = CFG['version']
    kit.save(os.path.join(new, 'tools', 'installed.json'),
             dict({'id': kit.digest(kit.kit_hashes(PATCHER)), 'made': CFG.get('made', 0), 'base': base, 'level': level}, **info))
    os.makedirs(os.path.join(out, 'mods'), exist_ok=True)
    kit.swap(out, new, [CFG['exe'], 'menus'] + CFG['files'] + ['tools/' + t for t in parts + ['installed.json']], prev)
    if not update:                                     # (undo is for updates: a full patch keeps no old compiler)
        kit.remove(prev)
    keep = {os.path.basename(p) for p in obj.values()}
    for f in os.listdir(cache):                        # objects of earlier versions
        if f not in keep:
            kit.remove(os.path.join(cache, f))
    shutil.rmtree(work, ignore_errors=True)            # (the recompiled C: not needed any more)
    say()
    say('[6/6] Preparing the graphics (seconds, on an older PC some minutes) ...')
    prepare_graphics(out)
    t = time.time() - t0
    say()
    say('Done in %s.%s' % ('%.0f seconds' % t if t < 100 else '%.0f minutes' % (t / 60),
                           ' The game is now version %s: start it with Play.cmd.' % CFG.get('version', '?') if update else ' Start the game with Play.cmd in:\n  %s' % out))
    if not update:
        say('The disc image is not needed any more. For newer versions, start Update.cmd in that folder.')


if __name__ == '__main__':
    try:
        main(sys.argv[1:])
    except SystemExit:
        raise
    except Exception as ex:
        fail(str(ex))
