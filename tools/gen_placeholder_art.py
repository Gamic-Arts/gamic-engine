#!/usr/bin/env python3
"""Regenerate placeholder assets (stdlib only, deterministic):
  textures/player.png, orb.png, checker.png, crate.png, glow.png
  textures/walker_sheet.png  (3x4 grid of 16x16 frames: rows = facings, columns = stand/step/step; testbed_pixel)
  models/gem.gltf            (octahedron, embedded buffer; exercises the glTF loader)
  models/plant.gltf          (4-joint skinned stalk with "sway" + "bounce" clips; exercises skinning)
  models/plant_colors.gltf   (the same with COLOR_0 bands; skinned vertex colors and materials)
  models/plant_springs.gltf  (plant_colors with spring joint j2: its tail is j3; testbed_springs)
  models/plant_morph.gltf    (plant_colors with one morph target, "wide"; testbed_morph)
  models/plant_moves.gltf    (a clip library on the plant's rig, joints listed in reverse: "lean"; testbed_clip_library)
  sounds/jump.wav
"""
import base64, math, os, struct, sys, wave, zlib

ROOT = os.path.join(os.environ.get("GAMIC_PROJECT_ROOT") or os.getcwd(), "assets")


def write_png(rel, w, h, pixel):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w):
            raw.extend(pixel(x, y))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    path = os.path.join(ROOT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(png)


def player(x, y):  # 16x16 teal block with a border and two "eyes"
    if x in (0, 15) or y in (0, 15):
        return (20, 60, 70, 255)
    if y in (5, 6) and x in (4, 5, 10, 11):
        return (240, 250, 255, 255)
    return (60, 200, 210, 255)


def orb(x, y):  # 16x16 soft white disc (tinted by sprite color)
    d = math.hypot(x - 7.5, y - 7.5) / 7.5
    a = max(0.0, min(1.0, (1.0 - d) * 4.0))
    v = int(255 * (1.0 - 0.35 * d))
    return (v, v, v, int(a * 255))


def glow(x, y):  # 64x64 soft radial glow for particles/trails (white; tinted by the effect color)
    d = min(1.0, math.hypot(x - 31.5, y - 31.5) / 32.0)
    a = (1.0 - d) ** 2.2 if d < 1.0 else 0.0
    return (255, 255, 255, int(a * 255))


def checker(x, y):  # 32x18: one pixel per world tile of the orbs arena
    s = 42 if (x + y) % 2 else 34
    return (s, s, s + 8, 255)


def crate(x, y):  # 32x32 wooden crate
    border = x < 3 or y < 3 or x > 28 or y > 28
    diag = abs(x - y) < 2 or abs(x - (31 - y)) < 2
    plank = (y // 6) % 2
    if border:
        return (110, 70, 35, 255)
    if diag:
        return (140, 92, 48, 255)
    base = 185 if plank else 172
    return (base, int(base * 0.68), int(base * 0.38), 255)


def walker_sheet(x, y):  # 48x64: row colour = facing (down/left/right/up), a white foot marks the column
    col, row, fx, fy = x // 16, y // 16, x % 16, y % 16
    body = [(230, 80, 70), (80, 190, 90), (70, 130, 230), (230, 200, 60)][row]
    if fx in (0, 15) or fy in (0, 15):
        return (20, 20, 30, 255)
    if fy >= 12 and fx in ((7, 8), (3, 4), (11, 12))[col]:
        return (250, 250, 250, 255)
    return body + (255,)


def write_gem(rel):
    top, bot = (0, 0.7, 0), (0, -0.7, 0)
    ring = [(0.5, 0, 0), (0, 0, -0.5), (-0.5, 0, 0), (0, 0, 0.5)]
    tris = []
    for i in range(4):
        a, b = ring[i], ring[(i + 1) % 4]
        tris.append((top, b, a))
        tris.append((bot, a, b))
    pos, nrm = [], []
    for t in tris:
        u = [t[1][k] - t[0][k] for k in range(3)]
        v = [t[2][k] - t[0][k] for k in range(3)]
        n = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]
        l = math.sqrt(sum(c * c for c in n)) or 1
        n = [c / l for c in n]
        for p in t:
            pos.extend(p)
            nrm.extend(n)
    blob = struct.pack("<%df" % len(pos), *pos) + struct.pack("<%df" % len(nrm), *nrm)
    count = len(pos) // 3
    gltf = {
        "asset": {"version": "2.0", "generator": "tools/gen_placeholder_art.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0, "name": "gem"}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}}]}],
        "buffers": [{"byteLength": len(blob), "uri": "data:application/octet-stream;base64," + base64.b64encode(blob).decode()}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": count * 12},
            {"buffer": 0, "byteOffset": count * 12, "byteLength": count * 12},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": count, "type": "VEC3",
             "min": [-0.5, -0.7, -0.5], "max": [0.5, 0.7, 0.5]},
            {"bufferView": 1, "componentType": 5126, "count": count, "type": "VEC3"},
        ],
    }
    import json
    path = os.path.join(ROOT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump(gltf, f, indent=1)


def SPRING(on):   # spring joints (engine assets/skeleton.h): the top of the stalk lags and droops
    return {"extras": {"gamic_spring": {"stiffness": 1.0, "gravity": 0.2, "drag": 0.4}}} if on else {}


def write_skinned_plant(rel, colors=False, springs=False, morph=False, library=False):
    """colors: COLOR_0 bands up the stalk (red, yellow, green, blue). 4-joint chain (y = 0, 0.5, 1.0, 1.5), 8-sided tapered stalk, clips "sway" (1.6s) and "bounce" (0.8s)."""
    import json
    sides, rings, height = 8, 9, 2.0
    pos, nrm, uv, jnt, wgt, idx, col, wide = [], [], [], [], [], [], [], []
    bands = [(1, .2, .2, 1), (1, .85, .2, 1), (.2, .9, .3, 1), (.25, .45, 1, 1)]
    for r in range(rings):
        y = height * r / (rings - 1)
        w = 0.2 * (1.0 - y / 2.6)
        seg = min(int(y / 0.5), 3)
        frac = min(max(y / 0.5 - seg, 0.0), 1.0) if seg < 3 else 0.0
        for k in range(sides):
            a = 2 * math.pi * k / sides
            nx, nz = math.cos(a), math.sin(a)
            pos += [nx * w, y, nz * w]
            nrm += [nx, 0.0, nz]
            wide += [nx * 0.18, 0.0, nz * 0.18]   # morph target "wide": the stalk swells
            col += bands[min(int(y / height * 4), 3)]
            uv += [k / sides, 1.0 - y / height]
            nxt = min(seg + 1, 3)
            jnt += [seg, nxt, 0, 0]
            wgt += [1.0 - frac, frac if nxt != seg else 0.0, 0.0, 0.0]
            if wgt[-4] + wgt[-3] == 0:
                wgt[-4] = 1.0
    for r in range(rings - 1):
        for k in range(sides):
            a0, a1 = r * sides + k, r * sides + (k + 1) % sides
            b0, b1 = a0 + sides, a1 + sides
            idx += [a0, b0, a1, a1, b0, b1]
    tip = len(pos) // 3
    col += bands[3]
    wide += [0.0, 0.0, 0.0]
    pos += [0.0, height + 0.15, 0.0]; nrm += [0.0, 1.0, 0.0]; uv += [0.5, 0.0]; jnt += [3, 0, 0, 0]; wgt += [1, 0, 0, 0]
    top = (rings - 1) * sides
    for k in range(sides):
        idx += [top + k, tip, top + (k + 1) % sides]

    count = len(pos) // 3
    chunks, views, accessors = [], [], []
    offset = 0
    def add(data, fmt, comp, typ, n, extra=None):
        nonlocal offset
        blob = struct.pack("<%d%s" % (len(data), fmt), *data)
        blob += b"\0" * ((4 - len(blob) % 4) % 4)
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(blob)})
        acc = {"bufferView": len(views) - 1, "componentType": comp, "count": n, "type": typ}
        if extra: acc.update(extra)
        accessors.append(acc)
        chunks.append(blob)
        offset += len(blob)
        return len(accessors) - 1
    xs, ys, zs = pos[0::3], pos[1::3], pos[2::3]
    a_pos = add(pos, "f", 5126, "VEC3", count, {"min": [min(xs), min(ys), min(zs)], "max": [max(xs), max(ys), max(zs)]})
    a_nrm = add(nrm, "f", 5126, "VEC3", count)
    a_uv = add(uv, "f", 5126, "VEC2", count)
    a_jnt = add(jnt, "B", 5121, "VEC4", count)
    a_wgt = add(wgt, "f", 5126, "VEC4", count)
    a_idx = add(idx, "H", 5123, "SCALAR", len(idx))
    a_col = add(col, "f", 5126, "VEC4", count) if colors else None
    wx, wz = wide[0::3], wide[2::3]
    a_wide = add(wide, "f", 5126, "VEC3", count, {"min": [min(wx), 0.0, min(wz)], "max": [max(wx), 0.0, max(wz)]}) if morph else None
    ibm = []
    for j in range(4):
        ibm += [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -0.5 * j, 0, 1]
    a_ibm = add(ibm, "f", 5126, "MAT4", 4)
    a_ibm_rev = add(sum([ibm[i * 16:(i + 1) * 16] for i in (3, 2, 1, 0)], []), "f", 5126, "MAT4", 4) if library else None

    def clip(name, duration, keys, fn):
        times = [duration * i / keys for i in range(keys + 1)]
        a_t = add(times, "f", 5126, "SCALAR", len(times), {"min": [0.0], "max": [duration]})
        channels, samplers = [], []
        for node, path, values in fn(times):
            n = 4 if path == "rotation" else 3
            a_v = add(values, "f", 5126, "VEC4" if n == 4 else "VEC3", len(times))
            samplers.append({"input": a_t, "output": a_v, "interpolation": "LINEAR"})
            channels.append({"sampler": len(samplers) - 1, "target": {"node": node, "path": path}})
        return {"name": name, "channels": channels, "samplers": samplers}

    def sway(times):
        out = []
        for j in (1, 2, 3):
            vals = []
            for t in times:
                ang = math.radians(18) * math.sin(2 * math.pi * t / 1.6 - j * 0.6)
                vals += [0.0, 0.0, math.sin(ang / 2), math.cos(ang / 2)]
            out.append((1 + j, "rotation", vals))
        return out

    def bounce(times):
        vals = []
        for t in times:
            vals += [0.0, 0.25 * abs(math.sin(2 * math.pi * t / 0.8)), 0.0]
        rot = []
        for t in times:
            ang = math.radians(25) * math.sin(2 * math.pi * t / 0.8)
            rot += [math.sin(ang / 2), 0.0, 0.0, math.cos(ang / 2)]
        return [(1, "translation", vals), (3, "rotation", rot)]

    def lean(times):   # the clip library's: the whole stalk leans over and twists (a pose sway/bounce never reach)
        out = []
        for j in (1, 2, 3):
            vals = []
            for t in times:
                ang = math.radians(30) * (0.5 - 0.5 * math.cos(2 * math.pi * t / 1.2))
                vals += [0.0, math.sin(ang / 2) * 0.6, math.sin(ang / 2) * 0.8, math.cos(ang / 2)]
            out.append((1 + j, "rotation", vals))
        return out

    animations = [clip("lean", 1.2, 16, lean)] if library else [clip("sway", 1.6, 16, sway), clip("bounce", 0.8, 16, bounce)]
    blob = b"".join(chunks)
    gltf = {
        "asset": {"version": "2.0", "generator": "tools/gen_placeholder_art.py"},
        "scene": 0,
        "scenes": [{"nodes": [0, 1]}],
        "nodes": [
            {"name": "plant", "mesh": 0, "skin": 0},
            {"name": "root", "translation": [0, 0, 0], "children": [2]},
            {"name": "j1", "translation": [0, 0.5, 0], "children": [3]},
            {"name": "j2", "translation": [0, 0.5, 0], "children": [4], **SPRING(springs)},
            {"name": "j3", "translation": [0, 0.5, 0]},
        ],
        # the library lists its joints in another order: clips must follow joint names, not indices
        "skins": [{"joints": [1, 2, 3, 4], "inverseBindMatrices": a_ibm, "skeleton": 1}] if not library else
                 [{"joints": [4, 3, 2, 1], "inverseBindMatrices": a_ibm_rev, "skeleton": 1}],
        "meshes": [{"name": "plant", "primitives": [{"attributes": {
            "POSITION": a_pos, "NORMAL": a_nrm, "TEXCOORD_0": a_uv, "JOINTS_0": a_jnt, "WEIGHTS_0": a_wgt,
            **({"COLOR_0": a_col} if colors else {})},
            "indices": a_idx, **({"targets": [{"POSITION": a_wide}]} if morph else {})}],
            **({"extras": {"targetNames": ["wide"]}} if morph else {})}],
        "animations": animations,
        "buffers": [{"byteLength": len(blob),
                     "uri": "data:application/octet-stream;base64," + base64.b64encode(blob).decode()}],
        "bufferViews": views,
        "accessors": accessors,
    }
    path = os.path.join(ROOT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump(gltf, f, indent=1)


def write_wav(rel, seconds, sample):
    rate = 22050
    n = int(rate * seconds)
    frames = bytearray()
    for i in range(n):
        t = i / rate
        env = min(1.0, t * 200) * max(0.0, 1.0 - t / seconds) ** 2
        v = max(-1.0, min(1.0, sample(t) * env))
        frames += struct.pack("<h", int(v * 32767 * 0.6))
    path = os.path.join(ROOT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(bytes(frames))


def sweep(f0, f1, dur, square=False):
    def s(t):
        f = f0 + (f1 - f0) * (t / dur)
        ph = 2 * math.pi * (f0 * t + 0.5 * (f1 - f0) * t * t / dur)
        v = math.sin(ph)
        return (1.0 if v > 0 else -1.0) * 0.5 if square else v
    return s


write_png("textures/player.png", 16, 16, player)
write_png("textures/orb.png", 16, 16, orb)
write_png("textures/checker.png", 32, 18, checker)
write_png("textures/crate.png", 32, 32, crate)
write_png("textures/glow.png", 64, 64, glow)
write_png("textures/walker_sheet.png", 48, 64, walker_sheet)
write_gem("models/gem.gltf")
write_skinned_plant("models/plant.gltf")
write_skinned_plant("models/plant_colors.gltf", colors=True)
write_skinned_plant("models/plant_springs.gltf", colors=True, springs=True)
write_skinned_plant("models/plant_morph.gltf", colors=True, morph=True)
write_skinned_plant("models/plant_moves.gltf", library=True)
write_wav("sounds/jump.wav", 0.22, sweep(220, 520, 0.22, square=True))
print("wrote assets under", os.path.normpath(ROOT), file=sys.stderr)
