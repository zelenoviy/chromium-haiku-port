#!/usr/bin/env python3
"""add-haiku.py FILE:LINE [FILE:LINE ...]

Append Haiku to the platform condition that starts at LINE.
C/C++: a '#if'/'#elif' line (with '\\' continuations) gets '|| BUILDFLAG(IS_HAIKU)'.
GN: an 'if (...) {' or '} else if (...) {' line gets '|| is_haiku'.
Idempotent: skips conditions that already mention Haiku. Fails if LINE is not a condition.
"""
import re, sys

def wrap_pp(head, terms, indent='    '):
    # head: '#if' or '#elif'; terms: list of 'BUILDFLAG(X)' joined by ||
    out, cur = [], head + ' ' + terms[0]
    for t in terms[1:]:
        cand = cur + ' || ' + t
        if len(cand) <= 78:
            cur = cand
        else:
            out.append(cur + ' || \\')
            cur = indent + t
    out.append(cur)
    return out

def do(path, line):
    lines = open(path).read().split('\n')
    i = line - 1
    s = lines[i]
    if path.endswith(('.gn', '.gni')):
        m = re.match(r'^(\s*(?:\} else )?if \()(.*)(\) \{\s*)$', s)
        if not m: sys.exit(f'{path}:{line}: not a GN if: {s!r}')
        if 'is_haiku' in m.group(2): return 'skip'
        new = m.group(1) + m.group(2) + ' || is_haiku' + m.group(3)
        if len(new) > 80: sys.exit(f'{path}:{line}: too long, edit by hand')
        lines[i] = new
    else:
        j = i
        while lines[j].rstrip().endswith('\\'): j += 1
        block = ' '.join(l.rstrip().rstrip('\\').strip() for l in lines[i:j+1])
        m = re.match(r'^(#if|#elif)\s+(.*)$', block)
        if not m: sys.exit(f'{path}:{line}: not #if/#elif: {s!r}')
        if 'IS_HAIKU' in m.group(2): return 'skip'
        expr = m.group(2).strip()
        terms = [t.strip() for t in expr.split('||')]
        if any('&&' in t or '!' in t or '(' in t.replace('BUILDFLAG(', '').replace('defined(', '') for t in terms):
            sys.exit(f'{path}:{line}: complex expression, edit by hand: {expr}')
        lines[i:j+1] = wrap_pp(m.group(1), terms + ['BUILDFLAG(IS_HAIKU)'])
    open(path, 'w').write('\n'.join(lines))
    return 'ok'

for a in sys.argv[1:]:
    p, l = a.rsplit(':', 1)
    print(do(p, int(l)), a)
