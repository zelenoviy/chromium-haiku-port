#!/usr/bin/env python3
"""cdp.py PORT TARGET_ID JS : evaluate JS in a DevTools target (stdlib-only websocket client).
TARGET_ID may be a substring of the target URL. Prints the result value."""
import base64, json, os, socket, struct, sys, urllib.request
port, target, js = int(sys.argv[1]), sys.argv[2], sys.argv[3]
if target == 'browser':  # browser-level target: JS is a CDP method name, e.g. Browser.close
    t = json.load(urllib.request.urlopen(f'http://127.0.0.1:{port}/json/version'))
else:
    tl = json.load(urllib.request.urlopen(f'http://127.0.0.1:{port}/json/list'))
    t = next(x for x in tl if x['id'] == target or target in x['url'])
path = t['webSocketDebuggerUrl'].split(f':{port}', 1)[1]
s = socket.create_connection(('127.0.0.1', port)); key = base64.b64encode(os.urandom(16)).decode()
s.send(f'GET {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n'.encode())
buf = b''
while b'\r\n\r\n' not in buf: buf += s.recv(4096)
def send(obj):
    d = json.dumps(obj).encode(); m = os.urandom(4)
    h = b'\x81' + (bytes([0x80 | len(d)]) if len(d) < 126 else b'\xfe' + struct.pack('>H', len(d)) if len(d) < 65536 else b'\xff' + struct.pack('>Q', len(d)))
    s.send(h + m + bytes(b ^ m[i % 4] for i, b in enumerate(d)))
def recvn(n):
    global rest
    while len(rest) < n: rest += s.recv(65536)
    r, rest = rest[:n], rest[n:]; return r
rest = buf.split(b'\r\n\r\n', 1)[1]
def recv():
    h = recvn(2); n = h[1] & 0x7f
    if n == 126: n = struct.unpack('>H', recvn(2))[0]
    elif n == 127: n = struct.unpack('>Q', recvn(8))[0]
    return json.loads(recvn(n))
send({'id': 1, 'method': js, 'params': {}} if target == 'browser' else {'id': 1, 'method': 'Runtime.evaluate', 'params': {'expression': js, 'awaitPromise': True, 'returnByValue': True}})

while True:
    r = recv()
    if r.get('id') == 1:
        print(json.dumps(r.get('result', r).get('result', r), ensure_ascii=False)[:2000]); break
