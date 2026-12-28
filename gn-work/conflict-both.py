#!/usr/bin/env python3
"""conflict-both.py FILE [N] : resolve conflict hunk N (default: all) in FILE by keeping upstream (HEAD) then ours."""
import sys, re
p = sys.argv[1]; only = int(sys.argv[2]) if len(sys.argv) > 2 else None
s = open(p).read()
rx = re.compile(r'<<<<<<< [^\n]*\n(.*?)(?:\|\|\|\|\|\|\| [^\n]*\n.*?)?=======\n(.*?)>>>>>>> [^\n]*\n', re.S)
k = 0
def f(m):
    global k; k += 1
    return m.group(1) + m.group(2) if only in (None, k) else m.group(0)
s = rx.sub(f, s); open(p, 'w').write(s); print(f"{p}: {k} hunks, resolved {'all' if only is None else only}")
