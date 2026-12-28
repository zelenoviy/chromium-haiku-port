#!/usr/bin/env python3
"""conflict-ours-edit.py FILE OLD NEW [N] : resolve conflict hunk N (default 1) in FILE as the upstream (HEAD) side
with OLD replaced by NEW (Python escapes allowed, e.g. \\n). For re-applying a one-line change of ours to moved code."""
import sys, re
p, old, new = sys.argv[1], sys.argv[2].encode().decode('unicode_escape'), sys.argv[3].encode().decode('unicode_escape')
n = int(sys.argv[4]) if len(sys.argv) > 4 else 1
s = open(p).read()
rx = re.compile(r'<<<<<<< [^\n]*\n(.*?)(?:\|\|\|\|\|\|\| [^\n]*\n.*?)?=======\n(.*?)>>>>>>> [^\n]*\n', re.S)
k = 0
def f(m):
    global k; k += 1
    if k != n: return m.group(0)
    h = m.group(1); assert old in h, f"OLD not in hunk {n}"; return h.replace(old, new, 1)
s = rx.sub(f, s); open(p, 'w').write(s); print(f"{p}: hunk {n} of {k} resolved")
