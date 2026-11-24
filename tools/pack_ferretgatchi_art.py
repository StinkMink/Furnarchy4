#!/usr/bin/env python3
"""Packs Ferretgatchi's SVG art (each holds one embedded PNG) into modules/ferretgatchi/ferretgatchi.fga.
   usage: pack_ferretgatchi_art.py <folder with the .svg files> <out .fga>   (format: see gatchi_pack.hpp)"""
import base64, os, re, secrets, struct, sys
src, out = sys.argv[1], sys.argv[2]
items = []
for f in sorted(os.listdir(src)):
    if not f.lower().endswith('.svg'): continue
    t = open(os.path.join(src, f), encoding='utf8', errors='replace').read()
    m = re.search(r'data:image/png;base64,([A-Za-z0-9+/=\s]+)', t)
    if not m: sys.exit('no embedded PNG in ' + f)
    items.append((f[:-4], base64.b64decode(re.sub(r'\s', '', m.group(1)))))
body = b'FGA1' + struct.pack('<I', len(items))
for n, d in items: nb = n.encode(); body += bytes([len(nb)]) + nb + struct.pack('<I', len(d))
for n, d in items: body += d
M = (1 << 64) - 1
h = 1469598103934665603
for b in body: h = ((h ^ b) * 1099511628211) & M
body += struct.pack('<Q', h)
nonce = secrets.randbits(64); s = (nonce ^ 0x9E3779B97F4A7C15 ^ 0x46474152542D3031) | 1
enc = bytearray()
for b in body:
    s ^= s >> 12; s ^= (s << 25) & M; s ^= s >> 27
    enc.append(b ^ (((s * 0x2545F4914F6CDD1D) & M) >> 56))
open(out, 'wb').write(struct.pack('<Q', nonce) + bytes(enc))
print('wrote', out, len(items), 'pictures', os.path.getsize(out), 'bytes')
