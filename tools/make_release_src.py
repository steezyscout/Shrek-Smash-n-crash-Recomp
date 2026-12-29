"""Copy the PUBLIC source tree of the PC port into a staging folder (the GitHub repository), from an allowlist.

  python tools/make_release_src.py [out dir]        (default E:/snc_release/repo)
  python tools/make_release_src.py --check [dir]    only run the checks on a folder (also on unzipped release zips)

Only files named below are copied; anything else stays out (ISOs, the imported game, generated C / chunks, builds,
savestates, memory cards, logs, test folders, the editor - it ships in a later release -, RE notes, and private
content). The hand-written repository files (README, LICENSE, notices, the GitHub
Pages site in docs/) live in snc_pc/release/repo and are copied over the top.

Checks (any hit fails the run; a list is written to <out>/../release_check.txt):
  - file names / types that must never ship (game data, builds, saves, private content)
  - personal paths and names (the project's own top folder, the Windows user name, e-mail addresses)
  - decompiler fingerprints (the automatic names Ghidra / IDA / m2c give functions, data, types and variables)
  - files byte-identical to a file of the imported game (snc_pc/game, orig, sys) - by SHA-1 and size
The .git folder of an existing staging repository is kept, so the user's own history survives a re-export.
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SNC = os.path.abspath(os.path.join(HERE, '..'))
ROOT = os.path.abspath(os.path.join(SNC, '..'))                       # the project folder (EU ISO)
DEV = os.path.join(ROOT, 'shrek_collision_tools', 'devtools')

# the scripts the track editor runs (tools/make_editor_zip.py ships the same ones)
EDITOR_TOOLS = ('modelimport', 'trackbuild', 'trackpopulate', 'colfile', 'piecekit', 'piecesets', 'scenegroups',
                'trackroads', 'trackshape', 'tracksign', 'pitshape')
EDITOR_DEVTOOLS = ('armaim', 'entfile', 'mongomesh', 'pathfile', 'testtrack', 'trackbake', 'trackdeco', 'trackworld',
                   'wcol')

# (source, destination in the repository); a folder is copied whole (minus EXCLUDE)
FILES = [
    ('snc_pc/port/CMakeLists.txt', 'port/CMakeLists.txt'),
    ('snc_pc/port/runtime', 'port/runtime'),
    # the recompiler's inputs: address lists and the patch list (no game bytes beyond single checked words)
    ('snc_pc/trial/dolrecomp_entries.txt', 'trial/dolrecomp_entries.txt'),
    ('snc_pc/trial/dolrecomp_functions.txt', 'trial/dolrecomp_functions.txt'),
    ('snc_pc/trial/dolrecomp_hooks_player.txt', 'trial/dolrecomp_hooks_player.txt'),
    ('snc_pc/trial/dolrecomp_patches.txt', 'trial/dolrecomp_patches.txt'),
    ('snc_pc/trial/pgo_player.sh', 'trial/pgo_player.sh'),
    ('snc_pc/trial/build_online.sh', 'trial/build_online.sh'),
    ('snc_pc/trial/build_online_avx.sh', 'trial/build_online_avx.sh'),
    # build + patcher tools
    ('snc_pc/tools/regen.sh', 'tools/regen.sh'),
    ('snc_pc/tools/sync_changed.py', 'tools/sync_changed.py'),
    ('snc_pc/tools/registry_patches.py', 'tools/registry_patches.py'),
    ('snc_pc/tools/proglist.py', 'tools/proglist.py'),
    ('snc_pc/tools/make_patcher.py', 'tools/make_patcher.py'),
    ('snc_pc/tools/make_release_src.py', 'tools/make_release_src.py'),
    ('snc_pc/tools/make_update.py', 'tools/make_update.py'),
    ('snc_pc/tools/make_release_zips.py', 'tools/make_release_zips.py'),
    ('snc_pc/tools/make_editor_zip.py', 'tools/make_editor_zip.py'),
    ('snc_pc/tools/patcher', 'tools/patcher'),
    ('snc_pc/tools/import_game.py', 'tools/import_game.py'),
    ('snc_pc/tools/packbuild.py', 'tools/packbuild.py'),
    ('snc_pc/tools/portui.py', 'tools/portui.py'),
    ('snc_pc/tools/class_fields.py', 'tools/class_fields.py'),
    ('snc_pc/tools/uiart.py', 'tools/uiart.py'),
    ('snc_pc/tools/usavoices.py', 'tools/usavoices.py'),
    ('snc_pc/tools/musicfix.py', 'tools/musicfix.py'),
    ('snc_pc/tools/hudicons.py', 'tools/hudicons.py'),
    # the track editor (work in progress, 2026-12-06): the program and the scripts it runs
    ('snc_pc/editor/CMakeLists.txt', 'editor/CMakeLists.txt'),
    ('snc_pc/editor/README.md', 'editor/README.md'),
    ('snc_pc/editor/src', 'editor/src'),
    ('snc_pc/editor/download', 'editor/download'),
    ('snc_pc/editor/tools/assetcache.py', 'editor/tools/assetcache.py'),
    ('snc_pc/tools/themes.json', 'tools/themes.json'),
] + [('snc_pc/tools/%s.py' % m, 'tools/%s.py' % m) for m in EDITOR_TOOLS] + [
    ('snc_pc/toolchain/env.sh', 'toolchain/env.sh'),
    ('snc_pc/sys/dsp_coef.bin', 'sys/dsp_coef.bin'),                     # Dolphin's free replacement (GPL-2+)
    # third-party sources (licences inside)
    ('snc_pc/thirdparty/imgui', 'thirdparty/imgui'),
] + [('shrek_collision_tools/devtools/%s.py' % m, 'devtools/%s.py' % m) for m in (
    'gcdisc', 'pak', 'contentpack', 'installer', 'modpatch', 'rwtex', 'diskmemo', 'giantgingy_assets', 'trackmenu', 'mongoicon',
    'mongoskin', 'trm2gltf', 'trmclips', 'rwgeom') + EDITOR_DEVTOOLS]                     # the pack builder (the patcher ships them)

DOLRECOMP = 'snc_pc/thirdparty/DolRecomp'                               # git checkout: tracked files + our changes
REPO_FILES = 'snc_pc/release/repo'                                      # hand-written repository files

EXCLUDE_NAME = re.compile(r'''(?ix)
    (^|/)(__pycache__|\.git|build[^/]*|out|test[^/]*_out[^/]*)/          # caches, builds (folders only)
  | \.(bak[^/]*|orig|rej|pyc|pyo|log|tmp|obj|o|a|exe|dll|lib|pdb|map|profraw|profdata)$
  | \.bak_[^/]*$
''')
NEVER = re.compile(r'''(?ix)
    content_private | (^|/)(main\.dol|packfile[^/]*|generated\.[ch]|opening\.bnr|apploader\.img|bi2\.bin|boot\.bin)$
  | (^|/)chunk_\d+_text | \.(iso|gcm|gcz|rvz|wbfs|ciso|dol|rel|snm|trm|wcol|col|tex|thp|raw|gci|sav|s\d\d|dtm|farc|blend)$
  | ^\.?/?(states|savestates|texdump|modeldump|analysis|psp_re|orig|game|mods|trial/net/maps)(/|$) | (^|/)memcard[^/]*$
''')
_TOP = os.path.splitdrive(ROOT)[1].replace(os.sep, '/').strip('/').split('/')[0]    # the project's top folder name
PERSONAL = [re.compile(p, re.I) for p in (
    re.escape(_TOP).replace(re.escape(' '), '[ _]'),
    r'\b' + re.escape(os.environ.get('USERNAME', '') or '-no user-') + r'\b',
    r'[\w.+-]+@(gmail|googlemail|hotmail|outlook|live|yahoo|icloud|proton(mail)?)\.(com|me)')]
# (the names are built from pieces so this file does not match itself)
DECOMP = re.compile(r'\b(' + '|'.join(x + '_8[0-9a-fA-F]{7}' for x in ('FUN', 'DAT', 'LAB', 'PTR')) + '|' +
                    'undefined' + r'[1248]\b|[iupb]' + r'Var\d+\b|in_r' + r'\d+\b|' + 'extra' + 'out_|unaff' +
                    r'_r\d+|__this' + 'call|sub' + r'_8[0-9A-F]{7}\b|M2C' + '_(ERROR|FIELD)|saved' + r'_reg_r\d+)')
THIRD_PARTY = ('patcher/python/', 'patcher/toolchain/', 'thirdparty/',     # not our text: names / paths only
               'python/')                                               # (the editor download's Python)
TEXT_EXT = ('.c', '.h', '.cpp', '.hpp', '.py', '.sh', '.txt', '.md', '.cmd', '.bat', '.json', '.cmake', '.toml',
            '.yml', '.yaml', '.html', '.css', '.js', '.ini', '.cfg', '.diff', '.patch', '')


# Private rules (words that must never ship, and the cuts that take the dev build's private test tools out of the
# public copy) live in snc_pc/release/private_rules.py, which is never exported. Without it: no words, no cuts.
try:
    sys.path.insert(0, os.path.join(SNC, 'release'))
    from private_rules import PRIVATE_WORDS, DROP, CUTS, REWORD     # noqa: E402
except ImportError:
    PRIVATE_WORDS, DROP, CUTS, REWORD = [], set(), {}, []
PRIVATE = re.compile('|'.join(re.escape(w) for w in PRIVATE_WORDS), re.I) if PRIVATE_WORDS else None


def ppblock(lines, sig):
    """Remove the dev-only branch of the '#if(n)def SNC_TOOL_DLL' block that contains sig: an '#ifndef' block goes
    whole; of '#ifdef SNC_TOOL_DLL A #else B #endif' only A stays."""
    for i, l in enumerate(lines):
        if not re.match(r'\s*#if(n?)def SNC_TOOL_DLL\b', l):
            continue
        depth, j, els = 0, i, None
        while True:
            s = lines[j].strip()
            if s.startswith('#if'):
                depth += 1
            elif s.startswith('#endif'):
                depth -= 1
                if depth == 0:
                    break
            elif s.startswith('#else') and depth == 1:
                els = j
            j += 1
        if not any(sig in x for x in lines[i:j + 1]):
            continue
        if l.strip().startswith('#ifndef'):
            if els is not None:
                raise SystemExit('cut %r: #ifndef with #else' % sig)
            return lines[:i] + lines[j + 1:]
        if els is None:
            raise SystemExit('cut %r: #ifdef SNC_TOOL_DLL without #else' % sig)
        return lines[:i] + lines[i + 1:els] + lines[j + 1:]
    raise SystemExit('cut %r: no SNC_TOOL_DLL block has it' % sig)


def apply_cuts(out, log):
    for rel in DROP:
        os.remove(os.path.join(out, rel))
        log.append('cut: %s left out' % rel)
    for rel, cuts in CUTS.items():
        p = os.path.join(out, rel)
        t = open(p, encoding='utf-8', newline='').read()
        nl = '\r\n' if '\r\n' in t else '\n'
        for c in cuts:
            if c[0] == 'text':
                if t.count(c[1]) != 1:
                    raise SystemExit('cut %s: %r found %d times' % (rel, c[1], t.count(c[1])))
                t = t.replace(c[1], c[2])
            elif c[0] == 'ppblock':
                t = nl.join(ppblock(t.split(nl), c[1]))
            else:
                L = t.split(nl)
                a = [i for i, l in enumerate(L) if re.search(c[1], l)]
                if len(a) != 1:
                    raise SystemExit('cut %s: start %r found %d times' % (rel, c[1], len(a)))
                b = next((i for i in range(a[0], len(L)) if re.search(c[2], L[i])), None)
                if b is None:
                    raise SystemExit('cut %s: end %r not found' % (rel, c[2]))
                t = nl.join(L[:a[0]] + L[b + 1:])
            log.append('cut: %s %s %r' % (rel, c[0], c[1]))
        open(p, 'w', encoding='utf-8', newline='').write(t)
    n = 0
    for top in ('port', 'tools', 'devtools', 'editor'):                 # comment rewording (our own files only)
        for root, _, fs in os.walk(os.path.join(out, top)):
            for f in fs:
                if not f.endswith(('.c', '.h', '.cpp', '.py', '.txt', '.sh')):
                    continue
                p = os.path.join(root, f)
                t = open(p, encoding='utf-8', newline='').read()
                t2 = t
                for a, b in REWORD:
                    t2 = t2.replace(a, b)
                if t2 != t:
                    open(p, 'w', encoding='utf-8', newline='').write(t2)
                    n += 1
    if REWORD:
        log.append('reworded comments in %d files' % n)


def rel_ok(rel):
    return not EXCLUDE_NAME.search(rel) and not NEVER.search(rel)


def copy(src, dst, out, log):
    s = os.path.join(ROOT, src)
    if os.path.isdir(s):
        for root, dirs, files in os.walk(s):
            dirs[:] = [d for d in dirs if rel_ok(d + '/')]
            for f in files:
                p = os.path.join(root, f)
                r = os.path.relpath(p, s).replace('\\', '/')
                if rel_ok(dst + '/' + r):
                    put(p, os.path.join(out, dst, r), log)
                else:
                    log.append('left out: %s/%s' % (src, r))
    elif os.path.isfile(s):
        put(s, os.path.join(out, dst), log)
    else:
        raise SystemExit('missing: %s' % src)


def put(s, d, log):
    os.makedirs(os.path.dirname(d), exist_ok=True)
    shutil.copy2(s, d)


def dolrecomp(out, log):
    """DolRecomp (GPL-3, github.com/ExpansionPak/DolRecomp): the tracked files as we build them (with our changes),
    its tomlc17 submodule, and our changes as one diff against the upstream commit."""
    src = os.path.join(ROOT, DOLRECOMP)
    files = subprocess.run(['git', '-C', src, 'ls-files'], capture_output=True, text=True, check=True).stdout.split('\n')
    n = 0
    for f in filter(None, files):
        if f == '.gitmodules':                                # (tomlc17 is copied as plain files below)
            continue
        p = os.path.join(src, f)
        if os.path.isfile(p):
            put(p, os.path.join(out, 'thirdparty', 'DolRecomp', f), log)
            n += 1
    for root, dirs, fs in os.walk(os.path.join(src, 'extern', 'tomlc17')):
        dirs[:] = [d for d in dirs if d != '.git']
        for f in fs:
            if f == '.git':                                   # (the submodule's pointer to the parent's .git)
                continue
            p = os.path.join(root, f)
            put(p, os.path.join(out, 'thirdparty', 'DolRecomp', os.path.relpath(p, src)), log)
            n += 1
    head = subprocess.run(['git', '-C', src, 'rev-parse', 'HEAD'], capture_output=True, text=True, check=True).stdout.strip()
    diff = subprocess.run(['git', '-C', src, 'diff', 'HEAD'], capture_output=True, text=True, check=True,
                          encoding='utf-8').stdout
    with open(os.path.join(out, 'thirdparty', 'DolRecomp', 'SNC_CHANGES.diff'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('# Changes made for the Shrek SnC PC port to DolRecomp (GPL-3), against upstream commit %s\n'
                '# (https://github.com/ExpansionPak/DolRecomp). The files in this folder already include them.\n' % head)
        f.write(diff)
    log.append('DolRecomp: %d files, upstream %s, changes %d lines' % (n, head[:7], diff.count('\n')))


def game_hashes():
    """SHA-1 by size of every file of the imported game, to find byte-identical copies."""
    want = {}
    for d in ('snc_pc/game', 'snc_pc/orig', 'snc_pc/sys'):
        for root, _, fs in os.walk(os.path.join(ROOT, d)):
            for f in fs:
                p = os.path.join(root, f)
                if f == 'dsp_coef.bin':
                    continue                                  # Dolphin's free replacement, not the game's
                want.setdefault(os.path.getsize(p), []).append(p)
    return want


def sha1(p):
    h = hashlib.sha1()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def check(out):
    hits = []
    sizes = game_hashes()
    cache = {}
    n = 0
    private_text = []
    for root, dirs, fs in os.walk(out):
        dirs[:] = [d for d in dirs if d != '.git']
        for f in fs:
            p = os.path.join(root, f)
            rel = os.path.relpath(p, out).replace('\\', '/')
            n += 1
            if NEVER.search(rel) and not rel.endswith(('.dll', '.exe', '.a', '.obj')) or PRIVATE and PRIVATE.search(rel):
                hits.append('NAME     %s' % rel)
            size = os.path.getsize(p)
            if size in sizes and size > 64:
                h = sha1(p)
                for g in sizes[size]:
                    if g not in cache:
                        cache[g] = sha1(g)
                    if cache[g] == h:
                        hits.append('GAMEFILE %s == %s' % (rel, os.path.relpath(g, ROOT)))
            ext = os.path.splitext(f)[1].lower()
            if ext in TEXT_EXT and size < 50 << 20:
                try:
                    t = open(p, encoding='utf-8', errors='replace').read()
                except OSError:
                    continue
                third = rel.startswith(THIRD_PARTY)          # (their authors' public e-mails, keywords)
                for rx in (PERSONAL[:2] if third else PERSONAL):
                    for m in rx.finditer(t):
                        line = t.count('\n', 0, m.start()) + 1
                        hits.append('PERSONAL %s:%d %r' % (rel, line, m.group(0)))
                for m in (() if third else DECOMP.finditer(t)):
                    line = t.count('\n', 0, m.start()) + 1
                    hits.append('DECOMP   %s:%d %r' % (rel, line, m.group(0)))
                k = len(PRIVATE.findall(t)) if PRIVATE and not third else 0   # (third-party: chance hits in base64 data)
                if k:
                    private_text.append('%s (%d)' % (rel, k))
    return n, hits, private_text


def main(argv):
    if argv and argv[0] == '--check':
        out = os.path.abspath(argv[1] if len(argv) > 1 else 'E:/snc_release/repo')
        n, hits, private = check(out)
        report(out, n, hits, private, [])
        return 1 if hits else 0
    out = os.path.abspath(argv[0] if argv else 'E:/snc_release/repo')
    if os.path.splitdrive(out)[0].upper() == os.path.splitdrive(ROOT)[0].upper() and out.startswith(ROOT):
        raise SystemExit('stage outside the project folder')
    if os.path.isdir(out):                                    # keep .git (the user's history)
        for e in os.listdir(out):
            if e != '.git':
                p = os.path.join(out, e)
                shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
    os.makedirs(out, exist_ok=True)
    log = []
    for s, d in FILES:
        copy(s, d, out, log)
    apply_cuts(out, log)
    dolrecomp(out, log)
    copy(REPO_FILES, '.', out, log)
    n, hits, private = check(out)
    report(out, n, hits, private, log)
    return 1 if hits else 0


def report(out, n, hits, private, log):
    path = os.path.join(os.path.dirname(out), 'release_check_%s.txt' % os.path.basename(out))
    with open(path, 'w', encoding='utf-8') as f:
        f.write('%s: %d files, %d problems\n\n' % (out, n, len(hits)))
        f.write('\n'.join(hits) + '\n\n-- text that mentions a private word (no private files) --\n' + '\n'.join(private) +
                '\n\n-- copy log --\n' + '\n'.join(log) + '\n')
    print('%s: %d files, %d problems, %d files mention a private word in text (%s)' % (out, n, len(hits), len(private), path))
    for h in hits[:40]:
        print('  ' + h)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
