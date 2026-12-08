"""Level entity files (.ent, text): parse into entity blocks, edit fields, write back unchanged.

Layout: sections `PLACEMENTS { ... }` and `CONNECTIONS { ... }`. A placement is
    \tEntityClass |_ENTITIES|Name
    \t{
    \t\ttype m_field = value          (one per line; Transform { 4 rows } blocks for placed entities)
    \t}
Connections wire outputs of one entity to inputs of another (triggers, counters, cameras). Every block keeps its
exact text, so an unedited file writes back byte for byte (`python devtools/entfile.py check`).
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

HEAD = re.compile(r'^\t(\w+) \|_ENTITIES\|(\S+)\s*$')


class Ent:
    def __init__(self, text):
        self.parts = []          # ('raw', text) or ('ent', cls, name, block text incl. header and closing brace)
        lines = text.splitlines(keepends=True)
        i, raw = 0, []
        while i < len(lines):
            m = HEAD.match(lines[i].rstrip('\r\n'))
            if m and i + 1 < len(lines) and lines[i + 1].strip() == '{':
                depth, j = 0, i + 1
                while j < len(lines):
                    s = lines[j].strip()
                    depth += s.count('{') - s.count('}')
                    if depth == 0:
                        break
                    j += 1
                if raw:
                    self.parts.append(('raw', ''.join(raw)))
                    raw = []
                self.parts.append(('ent', m.group(1), m.group(2), ''.join(lines[i:j + 1])))
                i = j + 1
            else:
                raw.append(lines[i])
                i += 1
        if raw:
            self.parts.append(('raw', ''.join(raw)))

    def text(self):
        return ''.join(p[1] if p[0] == 'raw' else p[3] for p in self.parts)

    def entities(self, cls=None):
        return [(p[1], p[2], p[3]) for p in self.parts if p[0] == 'ent' and (cls is None or p[1] == cls)]

    def field(self, name, field):
        for p in self.parts:
            if p[0] == 'ent' and p[2] == name:
                m = re.search(r'^\t\t\S+ %s = (.*?)\s*$' % re.escape(field), p[3], re.M)
                return m.group(1) if m else None


def main(a):
    import pak
    from collections import Counter
    pk = pak.Pak(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'G4IP52_mod', 'files', 'Packfile.dat'))
    if a[0] == 'check':
        per = {}
        for p in sorted(f for f in pk.files if f.endswith('.ent') and '/levels/r' in f):
            t = pk.get(p).decode('latin1')
            e = Ent(t)
            per[p] = Counter(c for c, n, b in e.entities())
            print('%-55s entities %4d roundtrip %s' % (p, len(e.entities()), e.text() == t))
        allc = Counter()
        for c in per.values():
            allc.update(set(c))
        print('\nentity classes: number of race tracks that have them (of %d)' % len(per))
        for c, n in allc.most_common():
            print('  %3d  %s' % (n, c))


if __name__ == '__main__':
    main(sys.argv[1:])
