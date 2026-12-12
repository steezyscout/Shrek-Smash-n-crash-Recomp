"""Make the ISO patcher - a folder players run on their own disc image; it recompiles and compiles the game code on
their PC, so NOTHING of the game is in it.

  python tools/make_patcher.py [out dir]      (default: D:/.../EU ISO/snc_patcher/ShrekSnC_Patcher)
                      THE game build (1.1.0, user 2026-12-08: "I think we should combine the online and offline
                      build"): the player build with the online lobby (build_online: -DSNC_PLAYER=ON -DSNC_ONLINE=ON,
                      the same generated code and profile as build_player; bash trial/build_online.sh). Main menu >
                      Multiplayer > Local is the game's own split screen, Host / Join play online. Every PC compiles
                      its own program, so the lobby compares port_id.txt (written here: the id of this patcher's
                      build) instead of the .exe. The game folder gets mods/ for tracks and characters.
  python tools/make_patcher.py --offline [out dir]   (development only, not released) the old offline player build
                      (build_player, default .../ShrekSnC_Offline_Patcher) and the SnC tool as a drop-in mod:
                      <out>/../SnC_Tool/snc_tool/ (snc_tool.dll, README, licence) for the game folder's mods/.
  (--online is still accepted: it is the default now.)

Needs, from snc_pc:
  build_player        the player build (cmake -DSNC_PLAYER=ON, PGO 'use' with trial/snc_player.profdata:
                      bash trial/pgo_player.sh) - its runtime objects, libdr_cpu.a, SDL3
  trial/dolrecomp_player/generated   what the patcher must reproduce on the player's PC (checksums)
  trial/dolrecomp_hooks_player.txt   the hook list: the same as the dev build's (the SnC tool's hooks call the
                      drop-in tool when it is in mods/; without it they return at once)
  thirdparty/python_embed_dl/python-3.10.11-embed-amd64.zip   (python.org, MD5 f1c0538b060e03cbb697ab3581cb73bc)
Checks the folder holds no game data: no main.dol, no generated C, no game files, no Packfile pieces.
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
SNC = os.path.abspath(os.path.join(HERE, '..'))
DEV = os.path.abspath(os.path.join(SNC, 'devtools'))     # (the public source tree keeps them here)
if not os.path.isdir(DEV):
    DEV = os.path.abspath(os.path.join(SNC, '..', 'shrek_collision_tools', 'devtools'))
TC = os.path.join(SNC, 'toolchain', 'llvm-mingw')
ONLINE = '--offline' not in sys.argv[1:]
ARGS = [a for a in sys.argv[1:] if a not in ('--online', '--offline')]
BUILD = os.path.join(SNC, 'build_online' if ONLINE else 'build_player')
GEN = os.path.join(SNC, 'trial', 'dolrecomp_player', 'generated')
PROFILE = os.path.join(SNC, 'trial', 'snc_player.profdata')
PY_ZIP = os.path.join(SNC, 'thirdparty', 'python_embed_dl', 'python-3.10.11-embed-amd64.zip')
PY_MD5 = 'f1c0538b060e03cbb697ab3581cb73bc'
OUT = os.path.abspath(ARGS[0] if ARGS else os.path.join(SNC, '..', 'snc_patcher',
                                                         'ShrekSnC_Patcher' if ONLINE else 'ShrekSnC_Offline_Patcher'))
EXE = 'ShrekSnC.exe'

NOJOIN = ['chunk_0007_text1_8001B4C0', 'chunk_0013_text1_800334C0', 'chunk_0014_text1_800374C0', 'chunk_0086_text1_801574C0',
          'chunk_0101_text1_801934C0', 'chunk_0102_text1_801974C0', 'chunk_0103_text1_8019B4C0', 'chunk_0105_text1_801A34C0',
          'chunk_0106_text1_801A74C0', 'chunk_0107_text1_801AB4C0', 'chunk_0108_text1_801AF4C0', 'chunk_0114_text1_801C74C0',
          'chunk_0117_text1_801D34C0', 'chunk_0119_text1_801DB4C0', 'chunk_0137_text1_802234C0']   # (port/CMakeLists.txt)
PGO_FLAGS = ['-fprofile-instr-use={PROFILE}', '-Wno-profile-instr-unprofiled', '-Wno-profile-instr-out-of-date',
             '-Wno-backend-plugin']
CHUNK_FLAGS = ['-DDOLRECOMP_CHUNK_CC=', '-DDOLRECOMP_CPU_HEADER="snc_cpu.h"', '-DDOLRECOMP_C_MAX_CALL_DEPTH=1024',
               '-DDOLRECOMP_C_STACK_FLOOR', '-I{GEN}', '-I{INC_RT}', '-I{INC_DR}', '-O3', '-DNDEBUG', '-std=gnu11',
               '-march=x86-64-v3', '-ffp-contract=off', '-DSNC_FASTFLOAT', '-O2', '-gline-tables-only', '-w', '-fno-strict-aliasing', '-mfma']
LIBS = ['-lwinmm', '-lpsapi', '-lgdi32', '-lws2_32', '-lcabinet', '-limm32', '-lopengl32', '{LIB}/libdr_cpu.a',
        '-lkernel32', '-luser32', '-lgdi32', '-lwinspool', '-lshell32', '-lole32', '-loleaut32', '-luuid', '-lcomdlg32',
        '-ladvapi32']
SCRIPTS = [(os.path.join(HERE, 'patcher', 'patch.py'), 'patch.py'), (os.path.join(HERE, 'import_game.py'), 'import_game.py'),
           (os.path.join(HERE, 'packbuild.py'), 'packbuild.py'), (os.path.join(HERE, 'portui.py'), 'portui.py'),
           (os.path.join(HERE, 'class_fields.py'), 'class_fields.py'), (os.path.join(HERE, 'uiart.py'), 'uiart.py'),
           (os.path.join(HERE, 'usavoices.py'), 'usavoices.py')] + \
          [(os.path.join(DEV, m + '.py'), m + '.py') for m in ('gcdisc', 'pak', 'contentpack', 'installer', 'modpatch', 'rwtex', 'diskmemo')] + \
          [(os.path.join(HERE, 'hudicons.py'), 'hudicons.py')] + \
          [(os.path.join(DEV, m + '.py'), m + '.py') for m in ('giantgingy_assets', 'trackmenu', 'mongoicon', 'mongoskin', 'trm2gltf',
                                                               'trmclips', 'rwgeom')]   # drop-in track / character packs (level editor W-1;
                                                                                        # rwgeom: the trm_add recipe)
# PIL (Pillow, HPND licence) from this PC's Python 3.10 - the same version as the embeddable one: track packs' menu
# pictures. Copied, not downloaded.
PIL_DIR = os.path.join(os.path.dirname(os.__file__), 'site-packages', 'PIL')
PIL_LICENSE = os.path.join(os.path.dirname(os.__file__), 'site-packages', 'pillow-11.0.0.dist-info', 'LICENSE')


def sha1(p):
    return hashlib.sha1(open(p, 'rb').read()).hexdigest()


def cp(src, dst, crlf=False):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if crlf:
        t = open(src, encoding='utf-8').read().replace('\r\n', '\n').replace('\n', '\r\n')
        open(dst, 'w', encoding='utf-8', newline='').write(t)
    else:
        shutil.copy2(src, dst)


def cptree(src, dst, skip=lambda rel: False):
    for root, _, files in os.walk(src):
        for f in files:
            s = os.path.join(root, f)
            rel = os.path.relpath(s, src).replace('\\', '/')
            if not skip(rel):
                cp(s, os.path.join(dst, rel))


def ninja_cmds():
    env = dict(os.environ)
    env['PATH'] = os.pathsep.join([os.path.join(TC, 'bin'), os.path.join(SNC, 'toolchain', 'cmake', 'bin'), env['PATH']])
    ninja = shutil.which('ninja', path=env['PATH'])
    return subprocess.run([ninja, '-C', BUILD, '-t', 'commands', 'snc_harness'], env=env, capture_output=True,
                          text=True, check=True).stdout.splitlines()


def main():
    cache = open(os.path.join(BUILD, 'CMakeCache.txt')).read()
    if 'SNC_PLAYER:BOOL=ON' not in cache:
        raise SystemExit('%s is not configured with -DSNC_PLAYER=ON' % BUILD)
    if ONLINE != ('SNC_ONLINE:BOOL=ON' in cache):
        raise SystemExit('%s: SNC_ONLINE must be %s' % (BUILD, 'ON' if ONLINE else 'OFF'))
    pgo = re.search(r'SNC_PGO:STRING=use', cache) is not None
    if not pgo:
        print('WARNING: build_player has no PGO profile (bash trial/pgo_player.sh)')
    cmds = ninja_cmds()
    chunk_line = next(l for l in cmds if 'chunk_0000_text0_80003100.c' in l)
    for f in CHUNK_FLAGS + (PGO_FLAGS[1:] if pgo else []):
        if '{' in f:
            continue
        want = f.replace('"', '\\"') if 'snc_cpu' in f else f
        if want not in chunk_line and f not in chunk_line:
            raise SystemExit('chunk flag %s not in the build\'s command: update make_patcher.py\n%s' % (f, chunk_line))
    if pgo and '-fprofile-instr-use=' not in chunk_line:
        raise SystemExit('PGO flag missing from the chunk command')
    link_line = cmds[-1]
    objs = re.findall(r'(CMakeFiles/snc_harness\.dir/[^ ]+\.obj)', link_line)
    for l in LIBS[:7] + ['libdr_cpu.a', 'libSDL3.dll.a', '--stack,268435456']:
        if l.replace('{LIB}/', '') not in link_line:
            raise SystemExit('link item %s not in the build\'s link command: update make_patcher.py' % l)
    if os.path.exists(OUT):
        shutil.rmtree(OUT)
    P = os.path.join(OUT, 'patcher')
    print('making %s' % OUT)

    # python (embeddable) + scripts
    if hashlib.md5(open(PY_ZIP, 'rb').read()).hexdigest() != PY_MD5:
        raise SystemExit('python zip MD5 mismatch')
    zipfile.ZipFile(PY_ZIP).extractall(os.path.join(P, 'python'))
    if sys.version_info[:2] != (3, 10) or not os.path.isdir(PIL_DIR):
        raise SystemExit('PIL for Python 3.10 not found at %s (run make_patcher.py with the Python 3.10 that has Pillow)' % PIL_DIR)
    shutil.copytree(PIL_DIR, os.path.join(P, 'python', 'PIL'), ignore=shutil.ignore_patterns('__pycache__'))
    for s, d in SCRIPTS:
        cp(s, os.path.join(P, 'scripts', d))

    # recompile settings + DolRecomp
    rc = os.path.join(P, 'recomp')
    cp(os.path.join(SNC, 'thirdparty', 'DolRecomp', 'build', 'dolrecomp.exe'), os.path.join(rc, 'dolrecomp.exe'))
    cp(os.path.join(SNC, 'trial', 'dolrecomp_entries.txt'), os.path.join(rc, 'entries.txt'))
    cp(os.path.join(SNC, 'trial', 'dolrecomp_hooks_player.txt'), os.path.join(rc, 'hooks.txt'))
    cp(os.path.join(SNC, 'trial', 'dolrecomp_patches.txt'), os.path.join(rc, 'patches.txt'))
    cp(os.path.join(SNC, 'trial', 'dolrecomp_functions.txt'), os.path.join(rc, 'functions.txt'))

    # headers the chunks include (clang -M on one chunk): the port's runtime and DolRecomp's
    inc_rt, inc_dr = os.path.join(SNC, 'port', 'runtime'), os.path.join(SNC, 'thirdparty', 'DolRecomp', 'src')
    dep = subprocess.run([os.path.join(TC, 'bin', 'clang.exe'), '-M'] +
                         [f.replace('{GEN}', GEN).replace('{INC_RT}', inc_rt).replace('{INC_DR}', inc_dr) for f in CHUNK_FLAGS] +
                         [os.path.join(GEN, 'chunks', 'chunk_0000_text0_80003100.c')], capture_output=True, text=True, check=True).stdout
    heads = [h.replace('\\ ', ' ') for h in re.findall(r'((?:[A-Za-z]:)?(?:[^ \\\n]|\\ |\\(?!\n))+\.h)', dep)]
    n_h = 0
    for h in heads:
        hn = os.path.normcase(os.path.abspath(h))
        for root, sub in ((inc_rt, 'runtime'), (inc_dr, 'dolrecomp')):
            r = os.path.normcase(os.path.abspath(root))
            if hn.startswith(r + os.sep):
                cp(h, os.path.join(P, 'include', sub, os.path.relpath(hn, r)))
                n_h += 1
    print('  %d headers' % n_h)

    # runtime objects (prebuilt, PGO) + libs + profile
    lib = os.path.join(P, 'lib')
    names = []
    for o in objs:
        n = os.path.basename(o)
        if n in names:
            raise SystemExit('two runtime objects named %s' % n)
        names.append(n)
        cp(os.path.join(BUILD, o), os.path.join(lib, 'obj', n))
    cp(os.path.join(BUILD, 'libdr_cpu.a'), os.path.join(lib, 'libdr_cpu.a'))
    sdl = os.path.join(SNC, 'toolchain', 'SDL3-3.4.20', 'x86_64-w64-mingw32')
    cp(os.path.join(sdl, 'lib', 'libSDL3.dll.a'), os.path.join(lib, 'libSDL3.dll.a'))
    if pgo:
        cp(PROFILE, os.path.join(lib, 'snc.profdata'))

    # files for the game folder
    fl = os.path.join(P, 'files')
    cp(os.path.join(sdl, 'bin', 'SDL3.dll'), os.path.join(fl, 'SDL3.dll'))
    cp(os.path.join(SNC, 'sys', 'dsp_coef.bin'), os.path.join(fl, 'sys', 'dsp_coef.bin'))
    cp(os.path.join(HERE, 'patcher', 'Play.cmd'), os.path.join(fl, 'Play.cmd'), crlf=True)
    readme = os.path.join(HERE, 'patcher', 'README.txt')
    cp(readme, os.path.join(fl, 'README.txt'), crlf=True)
    cp(os.path.join(HERE, 'patcher', 'mods_README.txt'), os.path.join(fl, 'mods', 'README.txt'), crlf=True)   # (tracks)

    # the toolchain (x86-64 only)
    t = os.path.join(P, 'toolchain')
    for f in ('clang.exe', 'clang-23.exe', 'clang-target-wrapper.exe', 'ld.lld.exe', 'lld.exe', 'x86_64-w64-windows-gnu.cfg',
              'x86_64-pc-windows-gnu.cfg', 'mingw32-common.cfg', 'libLLVM-23.dll', 'libclang-cpp.dll', 'libc++.dll',
              'libunwind.dll', 'libwinpthread-1.dll'):
        if os.path.exists(os.path.join(TC, 'bin', f)):
            cp(os.path.join(TC, 'bin', f), os.path.join(t, 'bin', f))
    cptree(os.path.join(TC, 'include'), os.path.join(t, 'include'),
           skip=lambda r: r.startswith(('c++/', 'ddk/')) or r.endswith('.idl'))
    ver = os.listdir(os.path.join(TC, 'lib', 'clang'))[0]
    cptree(os.path.join(TC, 'lib', 'clang', ver, 'include'), os.path.join(t, 'lib', 'clang', ver, 'include'))
    cp(os.path.join(TC, 'lib', 'clang', ver, 'lib', 'windows', 'libclang_rt.builtins-x86_64.a'),
       os.path.join(t, 'lib', 'clang', ver, 'lib', 'windows', 'libclang_rt.builtins-x86_64.a'))
    cptree(os.path.join(TC, 'x86_64-w64-mingw32', 'lib'), os.path.join(t, 'x86_64-w64-mingw32', 'lib'))

    # licences
    L = os.path.join(P, 'licenses')
    cp(os.path.join(TC, 'LICENSE.TXT'), os.path.join(L, 'llvm-mingw.txt'))
    cp(os.path.join(SNC, 'thirdparty', 'DolRecomp', 'LICENSE'), os.path.join(L, 'DolRecomp-GPL-3.txt'))
    for f in os.listdir(os.path.join(sdl, 'share', 'licenses', 'SDL3')) if os.path.isdir(os.path.join(sdl, 'share', 'licenses', 'SDL3')) else []:
        cp(os.path.join(sdl, 'share', 'licenses', 'SDL3', f), os.path.join(L, 'SDL3-' + f))
    cp(os.path.join(P, 'python', 'LICENSE.txt'), os.path.join(L, 'Python.txt')) if os.path.exists(os.path.join(P, 'python', 'LICENSE.txt')) else None
    cp(PIL_LICENSE, os.path.join(L, 'Pillow.txt'))
    cp(PIL_LICENSE, os.path.join(P, 'python', 'PIL', 'LICENSE.txt'))     # (the copy the game folder gets with tools/python)
    with open(os.path.join(L, 'mingw-w64.txt'), 'w', newline='\r\n') as f:   # (the llvm-mingw kit has no copy of its own)
        f.write('patcher/toolchain/include and patcher/toolchain/x86_64-w64-mingw32/lib: the MinGW-w64 headers and runtime\n'
                'libraries (https://www.mingw-w64.org/, part of LLVM-MinGW by Martin Storsjo). The headers and the runtime are\n'
                'under the Zope Public License 2.1, in the public domain or under other permissive licences, as stated in the\n'
                'files themselves and in COPYING.MinGW-w64-runtime.txt of the mingw-w64 sources:\n'
                'https://github.com/mingw-w64/mingw-w64/tree/master/COPYING.MinGW-w64-runtime\n')
    with open(os.path.join(L, 'dsp_coef.txt'), 'w', newline='\r\n') as f:
        f.write('sys/dsp_coef.bin: the free replacement DSP coefficient table of the Dolphin emulator (Sys/GC/dsp_coef.bin), GPL-2.0-or-later.\n')

    # build.json: commands and checksums for patch.py
    import json
    chunks = sorted(f for f in os.listdir(os.path.join(GEN, 'chunks')) if f.endswith('.c'))
    cfg = {
        'game_id': 'G4IP52', 'dol_sha1': sha1(os.path.join(SNC, 'orig', 'main.dol')),
        'generated_sha1': {'generated.h': sha1(os.path.join(GEN, 'generated.h'))},
        'chunks': len(chunks), 'nojoin': NOJOIN, 'nojoin_flags': ['-mllvm', '-join-liveintervals=false'],
        'chunk_cmd': ['clang.exe'] + CHUNK_FLAGS + (PGO_FLAGS if pgo else []) + ['-c', '{SRC}', '-o', '{OBJ}'],
        'link_cmd': ['clang.exe', '-O3', '-DNDEBUG', '-static-libgcc', '-static-libstdc++', '-Wl,--stack,268435456',
                     '{RSP}', '-o', '{OUT}', '{LIB}/libSDL3.dll.a'] + LIBS,
        'runtime_objs': names, 'exe': EXE, 'out_folder': 'Shrek SnC PC',
        'files': ['SDL3.dll', 'sys/dsp_coef.bin', 'Play.cmd', 'README.txt', 'mods/README.txt'] + (['port_id.txt'] if ONLINE else []),
        'online': ONLINE,
    }
    if ONLINE:                                        # the build's id for the lobby: everything that makes the program
        h = hashlib.sha1(json.dumps(cfg, sort_keys=True).encode())
        for n in names:
            h.update(open(os.path.join(lib, 'obj', n), 'rb').read())
        for f in ('libdr_cpu.a', 'libSDL3.dll.a', 'snc.profdata'):
            if os.path.exists(os.path.join(lib, f)):
                h.update(open(os.path.join(lib, f), 'rb').read())
        for f in ('dolrecomp.exe', 'entries.txt', 'hooks.txt', 'patches.txt', 'functions.txt'):
            h.update(open(os.path.join(rc, f), 'rb').read())
        with open(os.path.join(fl, 'port_id.txt'), 'w', newline='\r\n') as f:
            f.write('Shrek SnC PC port, build %s\n(the online lobby compares this: every player needs the same '
                    'patcher)\n' % h.hexdigest()[:16])
    json.dump(cfg, open(os.path.join(P, 'build.json'), 'w'), indent=1)
    with open(os.path.join(OUT, 'Patch.cmd'), 'w', newline='\r\n') as f:
        f.write('@echo off\nrem Makes the PC port from your own disc image: drag the .iso onto this file (see README.txt).\n'
                'cd /d "%~dp0"\n"patcher\\python\\python.exe" "patcher\\scripts\\patch.py" %*\npause\n')
    cp(readme, os.path.join(OUT, 'README.txt'), crlf=True)

    # no game data in it
    bad = []
    for root, _, files in os.walk(OUT):
        for f in files:
            p = os.path.join(root, f)
            if f.lower() in ('main.dol', 'packfile.dat', 'generated.c', 'generated.h') or re.match(r'chunk_\d+_text', f) \
                    or f.lower().endswith(('.thp', '.iso', '.gcm', '.snm')):
                bad.append(p)
    if bad:
        raise SystemExit('game data in the patcher: %s' % bad[:5])
    size = sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(OUT) for f in fs)
    print('%s: %.0f MB, %d runtime objects, PGO %s' % (OUT, size / 1e6, len(names), 'yes' if pgo else 'no'))
    if not ONLINE:
        make_tool()


def make_tool():
    """The SnC tool as a drop-in mod: <patcher's folder>/../SnC_Tool/snc_tool/ (put into the game's mods/)."""
    dll = os.path.join(BUILD, 'snc_tool.dll')
    if not os.path.exists(dll) or os.path.getmtime(dll) < os.path.getmtime(os.path.join(BUILD, 'snc_harness.exe')) - 3600:
        raise SystemExit('%s missing or old: cmake --build build_player' % dll)
    out = os.path.join(os.path.dirname(OUT), 'SnC_Tool')
    if os.path.exists(out):
        shutil.rmtree(out)
    t = os.path.join(out, 'snc_tool')
    cp(dll, os.path.join(t, 'snc_tool.dll'))
    cp(os.path.join(HERE, 'patcher', 'tool_README.txt'), os.path.join(t, 'README.txt'), crlf=True)
    cp(os.path.join(SNC, 'thirdparty', 'imgui', 'LICENSE.txt'), os.path.join(t, 'licenses', 'imgui.txt'))
    print('%s: the SnC tool (%.1f MB)' % (out, os.path.getsize(dll) / 1e6))


if __name__ == '__main__':
    main()
