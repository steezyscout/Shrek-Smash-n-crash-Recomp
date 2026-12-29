#!/usr/bin/env python3
"""The list of graphics programs built at the game's start (port/runtime/gfx_proglist.h, gfx_gl.c gfx_prebuild).

  python tools/proglist.py <record.txt | folder> ...     merges recordings (SNC_PROGLIST=<file>, one per run) with the
                                                         list there is and writes it again (nothing is ever dropped;
                                                         --fresh: only the recordings)

A recording has "P <hash> <words>" for each program made and "G <hash> <words>" for each vertex case it was linked with.
The words are the console's drawing settings a program depends on (gfx_gl.c prog_key), the hash is of its text.
Record again when gfx_gl.c's gen_fragment or prog_key changes, and with SNC_PREBUILD=0 (else the start-up build itself
is recorded)."""
import os
import re
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(HERE, 'port', 'runtime', 'gfx_proglist.h')


def main(a):
    fresh = '--fresh' in a
    files = []
    for p in a:
        if p.startswith('--'):
            continue
        files += [os.path.join(p, f) for f in sorted(os.listdir(p)) if f.endswith('.txt')] if os.path.isdir(p) else [p]
    rows, uses, cases = {}, {}, {}                        # words -> its vertex cases (tuples); -> recordings with it; (row, case) -> the same
    if os.path.exists(OUT) and not fresh:
        w = [int(x, 16) for x in re.findall(r'0x([0-9A-F]+)', open(OUT).read().split('= {', 1)[1])]
        i = 0
        while i < len(w):
            n, c = w[i] & 0xFFFF, w[i] >> 16
            k = tuple(w[i + 1:i + 1 + n])
            i += 1 + n
            rows[k] = set()
            for _ in range(c):
                rows[k].add(tuple(w[i + 1:i + 1 + w[i]]))
                i += 1 + w[i]
    old = {k: set(v) for k, v in rows.items()}
    for f in files:
        by = {}
        for line in open(f):
            w = line.split()
            if w and w[0] == 'P':
                k = by[w[1]] = tuple(int(x, 16) for x in w[2:])
                rows.setdefault(k, set())
                uses[k] = uses.get(k, 0) + 1
            elif w and w[0] == 'G' and w[1] in by and len(w) > 2:       # (without words: a native model's general program)
                k, v = by[w[1]], tuple(int(x, 16) for x in w[2:])
                rows[k].add(v)
                cases[k, v] = cases.get((k, v), 0) + 1
    order = sorted(rows, key=lambda k: (not rows[k], -uses.get(k, 0), k))          # the most used first
    hexs = lambda t: ', '.join('0x%X' % w for w in t)
    with open(OUT, 'w', newline='\n') as o:
        o.write('/* Made by tools/proglist.py: the drawing settings of every graphics program the game was seen to use (menus, all\n'
                '   tracks and arenas, split screen); gfx_gl.c gfx_prebuild builds them at the start. A row: its number of words |\n'
                '   its number of vertex cases << 16, the words of prog_key; per case its number of words and those of vs_key. 0 ends the list. */\n'
                'static const u32 PROGLIST[] = {\n')
        for k in order:
            o.write('    0x%X, %s,\n' % (len(k) | len(rows[k]) << 16, hexs(k)))
            for v in sorted(rows[k], key=lambda v: (-cases.get((k, v), 0), v)):
                o.write('        0x%X, %s,\n' % (len(v), hexs(v)))
        o.write('    0\n};\n')
    print('%d recordings: %d programs, %d vertex cases, %d together (%d + %d new)' % (
        len(files), len(rows), len({v for r in rows.values() for v in r}), sum(map(len, rows.values())), len(set(rows) - set(old)), sum(len(rows[k] - old.get(k, set())) for k in rows)))


main(sys.argv[1:])
