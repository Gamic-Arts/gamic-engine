#!/usr/bin/env python3
"""Packs a game's assets for the web in several Emscripten data packages, each under a size limit (hosts such as
Cloudflare Workers cap a file at 25 MiB). Writes <out>/assets_N.data plus one assets.packs.js loader that the web
shell includes before the game; the files land under /assets as with --preload-file.
    web_pack.py <emscripten dir> <asset dir> <out dir> [limit MiB = 20]"""
import os, subprocess, sys

emcc_dir, assets, out = sys.argv[1], sys.argv[2], sys.argv[3]
limit = int(float(sys.argv[4] if len(sys.argv) > 4 else 20) * 1024 * 1024)
files = []
for root, _, names in os.walk(assets):
    for n in sorted(names):
        p = os.path.join(root, n)
        files.append((os.path.relpath(p, assets), os.path.getsize(p)))
files.sort()
big = [f'{rel} ({sz / 1048576:.1f} MiB)' for rel, sz in files if sz > limit]
if big: sys.exit('web_pack: these assets are bigger than one package may be (%.0f MiB); split them: %s' % (limit / 1048576, ', '.join(big)))
packs, cur, size = [], [], 0
for rel, sz in files:
    if cur and size + sz > limit: packs.append(cur); cur, size = [], 0
    cur.append(rel); size += sz
if cur: packs.append(cur)
js = []
for i, group in enumerate(packs):
    data, loader = os.path.join(out, f'assets_{i}.data'), os.path.join(out, f'assets_{i}.js')
    args = [sys.executable, os.path.join(emcc_dir, 'tools', 'file_packager.py'), data, '--js-output=' + loader, '--no-node']
    for rel in group: args += ['--preload', os.path.join(assets, rel) + '@/assets/' + rel.replace(os.sep, '/')]
    r = subprocess.run(args, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    for line in r.stderr.splitlines():   # the FORCE_FILESYSTEM reminder is handled by Gamic.cmake
        if 'FORCE_FILESYSTEM' not in line: print(line, file=sys.stderr)
    if r.returncode: sys.exit(f'web_pack: file_packager failed on package {i}')
    js.append(open(loader).read()); os.remove(loader)
open(os.path.join(out, 'assets.packs.js'), 'w').write('\n'.join(js))
print(f'{len(files)} assets in {len(packs)} packages: ' + ', '.join(f'assets_{i}.data {os.path.getsize(os.path.join(out, f"assets_{i}.data")) / 1048576:.1f} MiB' for i in range(len(packs))))
