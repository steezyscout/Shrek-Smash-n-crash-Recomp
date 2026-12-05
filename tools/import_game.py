"""Import the game once from the player's disc image into the port's own folder; afterwards the port (and the mods
folder's pack builder) run from that folder and the disc image is not needed any more. Nothing is modified.

  python tools/import_game.py <disc.iso> [<game folder>]        (default game folder: snc_pc/game)

game/
  sys/boot.bin      disc header (0x440: game id, DOL / FST offsets)
  sys/bi2.bin       0x2000 bytes at 0x440 (what the apploader leaves below the FST)
  sys/fst.bin       the file system table (as on the disc: the game reads it at boot)
  sys/main.dol      the game code (the port's recompiled code needs its data sections at start)
  files/<path>      every file of the disc (Packfile.dat, Movies/*.thp), at the disc offsets the FST gives
  game.txt          'disc <game id> <disc size hex>', 'sys <name> <offset hex> <size hex>' and
                    'file <disc offset hex> <size hex> <sha1> <path>' per file
The port's DVD layer serves a read at a disc offset from the file that holds it (and the system area from sys/).
"""
import hashlib
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SNC = os.path.abspath(os.path.join(HERE, '..'))
sys.path.insert(0, os.path.join(SNC, '..', 'shrek_collision_tools', 'devtools'))
sys.path.insert(0, os.path.join(SNC, 'devtools'))   # (the public source tree keeps them here)
import gcdisc                  # noqa: E402

GAME_ID = 'G4IP52'


def copy_range(src, off, size, dst_path, h=None):
    os.makedirs(os.path.dirname(dst_path), exist_ok=True)
    src.seek(off)
    left = size
    with open(dst_path + '.part', 'wb') as out:
        while left:
            chunk = src.read(min(1 << 22, left))
            if not chunk:
                raise SystemExit('the disc image ends early')
            if h:
                h.update(chunk)
            out.write(chunk)
            left -= len(chunk)
    os.replace(dst_path + '.part', dst_path)


def main(a):
    if not a:
        raise SystemExit(__doc__)
    iso = a[0]
    out = a[1] if len(a) > 1 else os.path.join(SNC, 'game')
    d = gcdisc.Disc(iso)
    if d.gameid != GAME_ID:
        raise SystemExit('Not the PAL disc (%s): %s' % (GAME_ID, d.gameid))
    size = os.path.getsize(iso)
    lines = ['# imported by tools/import_game.py from the player\'s disc image',
             'disc %s %X' % (d.gameid, size),
             'sys boot 0 440', 'sys bi2 440 2000', 'sys fst %X %X' % (d.fst_off, d.fst_size),
             'sys dol %X %X' % (d.dol_off, d.dol_len)]
    sysd = os.path.join(out, 'sys')
    copy_range(d.f, 0, 0x440, os.path.join(sysd, 'boot.bin'))
    copy_range(d.f, 0x440, 0x2000, os.path.join(sysd, 'bi2.bin'))
    copy_range(d.f, d.fst_off, d.fst_size, os.path.join(sysd, 'fst.bin'))
    copy_range(d.f, d.dol_off, d.dol_len, os.path.join(sysd, 'main.dol'))
    total = 0
    for _, path, isdir, off, fsize in d.entries:
        if isdir:
            continue
        h = hashlib.sha1()
        copy_range(d.f, off, fsize, os.path.join(out, 'files', *path.split('/')), h)
        lines.append('file %X %X %s %s' % (off, fsize, h.hexdigest(), path))
        total += fsize
        print('  %-24s %8.1f MB' % (path, fsize / 1e6))
    open(os.path.join(out, 'game.txt'), 'w', newline='\n').write('\n'.join(lines) + '\n')
    print('%s: %d files, %.1f MB (the disc image is not needed by the port any more)' % (
        out, sum(1 for e in d.entries if not e[2]), total / 1e6))


if __name__ == '__main__':
    main(sys.argv[1:])
