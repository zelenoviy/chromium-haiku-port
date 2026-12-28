#!/usr/bin/env python3
"""probe-errors.py LOG : one line per FAILED step: output path + first error line."""
import re,sys
cur=None; out=[]
for line in open(sys.argv[1],errors='replace'):
    line=line.rstrip('\n').replace('\r','')
    if line.startswith('FAILED: '):
        if cur: out.append(cur)
        cur=[line[8:].split()[-1] if line[8:].split() else line, '']
    elif cur is not None and not cur[1] and (' error: ' in line or 'error:' in line[:40] or 'ERROR' in line[:10] or 'Traceback' in line or 'undefined symbol' in line):
        cur[1]=line.strip()[:300]
if cur: out.append(cur)
for o,e in out: print(o,'|',e)
