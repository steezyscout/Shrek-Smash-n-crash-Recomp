"""Shrek Smash n' Crash Racing - PC port: updates a finished game folder (Update.cmd). No disc image needed.

  Update.cmd                 looks for the newest update on the project's GitHub page and installs it
  Update.cmd <update .zip>   installs a downloaded ShrekSnC_Update.zip (drag it onto Update.cmd)
  Update.cmd --check         only says whether there is an update
  Update.cmd --undo          back to the version before the last update
  Update.cmd --force         installs the update even when this game is as new or newer

It goes online only when it is started, and sends nothing about this PC or the game. The download is checked against
the SHA-256 GitHub lists for it, and every file in it against the list inside. Then the UPDATE'S OWN patch.py does the
work (--update), so it can change how that is done. Settings, saves, mods and the game's files are not touched.
"""
import json
import os
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import kit   # noqa: E402

TOOLS = os.path.dirname(HERE)
OUT = os.path.dirname(TOOLS)                           # the game folder
API = os.environ.get('SNC_UPDATE_API', 'https://api.github.com/repos/steezyscout/Shrek-Smash-n-crash-Recomp/releases?per_page=30')
ASSET = 'ShrekSnC_Update.zip'
PAGE = 'https://github.com/steezyscout/Shrek-Smash-n-crash-Recomp/releases'
AGENT = 'ShrekSnC-Updater'


# the versions before VERSION.txt, by the build in port_id.txt
OLD = {'196b04e86a52248a': '1.5.0', '0a7196d6883f2f1f': '1.5.1', 'ad27a9de4be4b363': '1.5.2'}


class Stop(Exception):
    pass


def say(msg=''):
    print(msg, flush=True)


def get(url, dst):
    """Downloads url to dst: Python, else Windows' own curl (it knows certificates Python may lack)."""
    try:
        r = urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': AGENT}), timeout=30)
        with r, open(dst, 'wb') as f:
            shutil.copyfileobj(r, f, 1 << 18)
        return
    except urllib.error.HTTPError as ex:
        if ex.code in (403, 429):
            raise Stop('GitHub is not answering this PC right now (too many requests). Try again in an hour.')
        raise Stop('The download failed (HTTP %d).' % ex.code)
    except (OSError, ValueError) as ex:
        why = ex
    curl = os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32', 'curl.exe')
    if not os.path.exists(curl) or subprocess.run([curl, '-fsSL', '--max-time', '600', '-A', AGENT, '-o', dst, url]).returncode:
        raise Stop('Cannot reach GitHub (%s).\nCheck the internet connection, or download %s from\n  %s\nand drag it onto Update.cmd.'
                   % (getattr(why, 'reason', why), ASSET, PAGE))


def newest(work):
    """(version, url, sha256) of the newest release that has a game update (some only update the track editor)."""
    p = os.path.join(work, 'releases.json')
    get(API, p)
    rel = kit.load(p)
    if not isinstance(rel, list):
        raise Stop('GitHub sent an answer that cannot be read. Try again later.')
    for r in rel:
        if r.get('draft') or r.get('prerelease'):
            continue
        for a in r.get('assets', []):
            if a.get('name') == ASSET:
                d = a.get('digest') or ''
                return r.get('tag_name', '?'), a['browser_download_url'], d[7:] if d.startswith('sha256:') else None
    return None


def unpack(z, dst):
    """Checks the update zip and unpacks its kit to dst. Returns the manifest."""
    try:
        with zipfile.ZipFile(z) as f:
            man = json.loads(f.read(kit.MANIFEST))
            for name, want in man['files'].items():
                parts = name.split('/')
                if parts[0] not in kit.TOPS or '..' in parts or '' in parts or ':' in name or '\\' in name:
                    raise Stop('This update zip has a wrong file name in it (%s). It is not used.' % name)
                p = os.path.join(dst, *parts)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with f.open(name) as a, open(p, 'wb') as b:
                    shutil.copyfileobj(a, b, 1 << 20)
                if kit.sha256(p) != want:
                    raise Stop('This update zip is damaged (%s). Download it again.' % name)
            if kit.digest(man['files']) != man['id']:
                raise Stop('This update zip is damaged. Download it again.')
            return man
    except (zipfile.BadZipFile, KeyError, ValueError, OSError) as ex:
        raise Stop('This is not a usable update zip (%s).' % ex)


def day(t):
    return time.strftime('%Y-%m-%d', time.localtime(t)) if t else 'unknown'


def old_version(port_id):
    try:
        return OLD.get(open(port_id).readline().split()[-1])
    except (OSError, IndexError):
        return None


def yours(inst):
    """The version of this game folder, as text."""
    v = (inst.get('version') or '').lstrip('v')
    if not v:
        v = old_version(os.path.join(OUT, 'port_id.txt'))
    return '%s (made on %s)' % (v, day(inst.get('made'))) if v else 'made on %s' % day(inst.get('made'))


def main(a):
    opts = [x for x in a if x.startswith('--')]
    zips = [x for x in a if not x.startswith('--')]
    for o in opts:
        if o not in ('--check', '--undo', '--force'):
            raise Stop('Unknown option %s' % o)
    say("Shrek Smash n' Crash Racing - PC port updater")
    say('=' * 45)
    prev = os.path.join(TOOLS, 'previous')
    exe = os.path.join(OUT, 'ShrekSnC.exe')
    if kit.in_use(exe):
        raise Stop('The game is running. Close it and start Update.cmd again.')
    if kit.recover(OUT, prev):
        say('The last update was cut off: the version before it is back.')
    inst = kit.load(os.path.join(TOOLS, 'installed.json'))
    if not inst:
        raise Stop('This game folder has no update information. Make it once more with the newest patcher:\n  %s' % PAGE)
    if '--undo' in opts:
        if not kit.undo(OUT, prev):
            raise Stop('There is no earlier version to go back to.')
        inst = kit.load(os.path.join(TOOLS, 'installed.json'), {})
        say('Done: back to version %s.' % yours(inst))
        return
    say('Your version: %s' % yours(inst))
    work = os.path.join(OUT, '_update')
    kit.remove(work)
    os.makedirs(work)
    try:
        version = None
        if zips:
            z = os.path.abspath(zips[0])
            if not os.path.isfile(z):
                raise Stop('File not found: %s' % z)
        else:
            say('Looking for an update on GitHub ...')
            n = newest(work)
            if not n:
                say('There is no update.')
                return
            version, url, sha = n
            if sha and sha == inst.get('zip_sha256') and '--force' not in opts:
                say('You have the newest version (%s).' % version)
                return
            z = os.path.join(work, ASSET)
            say('Downloading version %s ...' % version)
            get(url, z)
            if sha and kit.sha256(z) != sha:
                raise Stop('The download is damaged. Start Update.cmd again.')
        new = os.path.join(work, 'kit')
        man = unpack(z, new)
        zsha = kit.sha256(z)
        version = man.get('version') or version or old_version(os.path.join(new, 'files', 'port_id.txt'))
        if version:
            say('This update:  %s (made on %s)' % (version, day(man['made'])))
        if man['id'] == inst.get('id') and '--force' not in opts:
            kit.save(os.path.join(TOOLS, 'installed.json'), dict(inst, version=version or inst.get('version'), zip_sha256=zsha))
            say('You have this version already (%s).' % (version or 'made on %s' % day(man['made'])))
            return
        if man['made'] < inst.get('made', 0) and '--force' not in opts:
            say('Your game is newer than %s (made on %s). Nothing to do.' % (version or 'this update', day(man['made'])))
            return
        if man['base'] != inst.get('base'):
            raise Stop('This update also needs a newer compiler, so it cannot be installed this way.\nMake the game once more '
                       'with the newest patcher (into this same folder: settings, saves and mods stay):\n  %s' % PAGE)
        if '--check' in opts:
            say('There is an update: %s, made on %s. Start Update.cmd to install it.' % (version or 'this zip', day(man['made'])))
            return
        if shutil.disk_usage(OUT).free < 1 << 30:
            raise Stop('Not enough free disk space: an update needs about 1 GB while it works.')
        kit.save(os.path.join(work, 'info.json'), {'version': version, 'zip_sha256': zsha})
        r = subprocess.run([sys.executable, os.path.join(new, 'scripts', 'patch.py'), '--update', OUT], cwd=OUT)
        if r.returncode:
            raise Stop('The update did not work. Your game is unchanged and still plays.')
    finally:
        kit.remove(work)


if __name__ == '__main__':
    try:
        main(sys.argv[1:])
    except Stop as ex:
        say()
        say('ERROR: %s' % ex)
        sys.exit(1)
    except KeyboardInterrupt:
        sys.exit(1)
    except Exception as ex:
        say()
        say('ERROR: %s: %s' % (type(ex).__name__, ex))
        sys.exit(1)
