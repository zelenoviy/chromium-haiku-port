#!/usr/bin/env python3
"""ed.py FILE : read OLD and NEW from stdin separated by a line '=====' ; replace exactly-once (idempotent)."""
import sys
p=sys.argv[1]; data=sys.stdin.read()
old,new=data.split('\n=====\n',1)
s=open(p).read()
if new in s and old not in s: print('already', p); sys.exit(0)
n=s.count(old)
if n!=1: print('ANCHOR %d times in %s'%(n,p)); sys.exit(1)
open(p,'w').write(s.replace(old,new)); print('edited', p)
