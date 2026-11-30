#!/usr/bin/env python3
"""Asset pipeline (stdlib only): validate assets and maintain assets/manifest.json.

  tools/asset_pipeline.py check      validate everything; exit 1 on errors (warnings don't fail)
  tools/asset_pipeline.py manifest   (re)write assets/manifest.json
  tools/asset_pipeline.py verify     check + fail if manifest.json is stale   (ctest: assets.pipeline)
  tools/asset_pipeline.py build      regenerate placeholder art, then manifest + check

Checks:
  PNG    signature, IHDR, 8-bit RGB/RGBA/gray/palette, <= 4096 px per side
  glTF   JSON, buffers decodable, every accessor fits its bufferView, skins <= 64 joints,
         animation channels target existing nodes, primitive attributes present
  WAV    RIFF/WAVE PCM 16-bit, 1-2 channels, duration > 0
  Material  materials/*.json: known keys, blend/cull values, shader exists and defines the entry
            points the engine calls (mesh: vs_main + fs_main; post: fn post)
  WGSL   shaders/*.wgsl: listed with the functions they define
  Font   TTF/OTF signature
  JSON   scenes/prefabs/scenarios/config parse; every referenced asset path exists
  Orphans: assets not referenced by any JSON, UI document, WGSL #include or game source in games/
           or src/ (warning); fonts/ counts as used when the project has RmlUi documents

The manifest lists every asset with type, size, sha1 and metadata (texture size, mesh vertex/
triangle counts, joints, animation clips + durations, sound duration) so agents can discover
what exists without opening binaries.
"""
import base64
import hashlib
import json
import os
import re
import struct
import sys
import wave

# Project root (holds assets/ and games/): $GAMIC_PROJECT_ROOT or the current directory.
ROOT = os.path.abspath(os.environ.get("GAMIC_PROJECT_ROOT") or os.getcwd())
TOOLS = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(ROOT, "assets")
MANIFEST = os.path.join(ASSETS, "manifest.json")
ASSET_EXT = {".png": "texture", ".gltf": "mesh", ".glb": "mesh", ".wav": "sound", ".wgsl": "shader", ".ttf": "font",
             ".otf": "font", ".rml": "ui", ".rcss": "ui-style"}
MATERIAL_KEYS = {"shader", "post", "blend", "cull", "depth_test", "depth_write"}
COMPONENT_SIZE = {5120: 1, 5121: 1, 5122: 2, 5123: 2, 5125: 4, 5126: 4}
TYPE_COUNT = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT2": 4, "MAT3": 9, "MAT4": 16}


class Report:
    def __init__(self):
        self.errors, self.warnings = [], []

    def err(self, path, msg):
        self.errors.append(f"{path}: {msg}")

    def warn(self, path, msg):
        self.warnings.append(f"{path}: {msg}")


def rel(p):
    return os.path.relpath(p, ASSETS).replace(os.sep, "/")


def walk(exts=None):
    for d, _, files in os.walk(ASSETS):
        for f in sorted(files):
            if exts is None or os.path.splitext(f)[1].lower() in exts:
                yield os.path.join(d, f)


# ---- per-type inspection ---------------------------------------------------------------------
def inspect_png(path, rep):
    with open(path, "rb") as f:
        head = f.read(33)
    if head[:8] != b"\x89PNG\r\n\x1a\n" or head[12:16] != b"IHDR":
        rep.err(rel(path), "not a PNG (bad signature/IHDR)")
        return {}
    w, h, depth, ctype = struct.unpack(">IIBB", head[16:26])
    if depth != 8 or ctype not in (0, 2, 3, 4, 6):
        rep.err(rel(path), f"unsupported PNG format (bit depth {depth}, color type {ctype}); use 8-bit RGBA")
    if w > 4096 or h > 4096:
        rep.err(rel(path), f"{w}x{h} exceeds 4096 px")
    if w & (w - 1) or h & (h - 1):
        rep.warn(rel(path), f"{w}x{h} is not power-of-two (fine for UI/sprites; no mipmaps)")
    return {"width": w, "height": h, "channels": {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(ctype, 0)}


def load_gltf_buffers(path, doc, rep):
    out = []
    for i, b in enumerate(doc.get("buffers", [])):
        uri = b.get("uri", "")
        try:
            if uri.startswith("data:"):
                out.append(base64.b64decode(uri.split(",", 1)[1]))
            else:
                with open(os.path.join(os.path.dirname(path), uri), "rb") as f:
                    out.append(f.read())
        except Exception as e:
            rep.err(rel(path), f"buffer {i} unreadable: {e}")
            out.append(b"")
        if len(out[-1]) < b.get("byteLength", 0):
            rep.err(rel(path), f"buffer {i} shorter than byteLength")
    return out


def inspect_gltf(path, rep):
    try:
        with open(path) as f:
            doc = json.load(f)
    except Exception as e:
        rep.err(rel(path), f"invalid glTF JSON: {e}")
        return {}
    buffers = load_gltf_buffers(path, doc, rep)
    views, accessors = doc.get("bufferViews", []), doc.get("accessors", [])
    for i, a in enumerate(accessors):
        v = views[a["bufferView"]] if a.get("bufferView", -1) < len(views) else None
        if v is None:
            rep.err(rel(path), f"accessor {i} references missing bufferView")
            continue
        need = a.get("byteOffset", 0) + a["count"] * COMPONENT_SIZE[a["componentType"]] * TYPE_COUNT[a["type"]]
        if need > v["byteLength"]:
            rep.err(rel(path), f"accessor {i} needs {need} bytes but bufferView has {v['byteLength']}")
        if v.get("buffer", 0) < len(buffers) and v.get("byteOffset", 0) + v["byteLength"] > len(buffers[v.get("buffer", 0)]):
            rep.err(rel(path), f"bufferView {a['bufferView']} exceeds its buffer")
    verts = tris = 0
    for m in doc.get("meshes", []):
        for p in m.get("primitives", []):
            attrs = p.get("attributes", {})
            if "POSITION" not in attrs:
                rep.err(rel(path), f"mesh '{m.get('name', '?')}' primitive has no POSITION")
                continue
            verts += accessors[attrs["POSITION"]]["count"]
            n = accessors[p["indices"]]["count"] if "indices" in p else accessors[attrs["POSITION"]]["count"]
            tris += n // 3
            if "NORMAL" not in attrs:
                rep.warn(rel(path), "no NORMAL attribute (engine computes flat normals)")
    joints = 0
    for s in doc.get("skins", []):
        joints = max(joints, len(s["joints"]))
        if len(s["joints"]) > 64:
            rep.err(rel(path), f"skin has {len(s['joints'])} joints (engine max 64)")
    clips = {}
    nodes = len(doc.get("nodes", []))
    for i, a in enumerate(doc.get("animations", [])):
        name = a.get("name", f"clip{i}")
        dur = 0.0
        for c in a.get("channels", []):
            if c["target"].get("node", -1) >= nodes:
                rep.err(rel(path), f"animation '{name}' targets missing node")
            inp = accessors[a["samplers"][c["sampler"]]["input"]]
            dur = max(dur, (inp.get("max") or [0])[0])
        clips[name] = round(dur, 4)
    meta = {"vertices": verts, "triangles": tris}
    if joints:
        meta["joints"] = joints
    if clips:
        meta["clips"] = clips
    return meta


def inspect_wav(path, rep):
    try:
        with wave.open(path, "rb") as w:
            ch, width, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
    except Exception as e:
        rep.err(rel(path), f"not a readable PCM WAV: {e}")
        return {}
    if width != 2 or ch not in (1, 2):
        rep.warn(rel(path), f"{width * 8}-bit, {ch} channels (prefer 16-bit mono/stereo)")
    if n == 0:
        rep.err(rel(path), "empty sound")
    return {"channels": ch, "rate": rate, "seconds": round(n / rate, 3) if rate else 0}


def inspect_wgsl(path, rep):
    with open(path) as f:
        src = f.read()
    fns = sorted(set(re.findall(r"\bfn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(", src)))
    return {"lines": src.count("\n") + 1, "functions": fns}


def inspect_font(path, rep):
    """Signature + family/style names (UI documents use the family name in font-family)."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] not in (b"\x00\x01\x00\x00", b"OTTO", b"true"):
        rep.err(rel(path), "not a TrueType/OpenType font (convert WOFF with tools/woff_to_ttf.py)")
        return {}
    num = struct.unpack(">H", data[4:6])[0]
    names = {}
    for i in range(num):
        tag, _, off, _ = struct.unpack(">4sIII", data[12 + i * 16: 28 + i * 16])
        if tag != b"name":
            continue
        _, count, strings = struct.unpack(">HHH", data[off: off + 6])
        for k in range(count):
            plat, enc, lang, nid, length, soff = struct.unpack(">HHHHHH", data[off + 6 + k * 12: off + 18 + k * 12])
            raw = data[off + strings + soff: off + strings + soff + length]
            if nid in (1, 2, 16) and nid not in names:
                names[nid] = raw.decode("utf-16-be" if plat in (0, 3) else "latin-1", "replace")
    # UI documents use one family per typeface: the typographic family (name 16) or the family
    # without weight words, plus the OS/2 weight (same rule as the engine).
    family = names.get(16) or names.get(1, "?")
    for w in (" ExtraLight", " UltraLight", " SemiBold", " DemiBold", " ExtraBold", " UltraBold", " Thin", " Light",
              " Regular", " Medium", " Bold", " Black", " Heavy"):
        if family.endswith(w) and len(family) > len(w):
            family = family[: -len(w)]
    weight = 400
    for i in range(num):
        tag, _, off, _ = struct.unpack(">4sIII", data[12 + i * 16: 28 + i * 16])
        if tag == b"OS/2":
            weight = struct.unpack(">H", data[off + 4: off + 6])[0]
    return {"family": family, "weight": weight, "style": names.get(2, "?")}


def inspect_material(path, rep):
    try:
        with open(path) as f:
            doc = json.load(f)
    except Exception:
        return {}  # reported by collect_references
    if not isinstance(doc, dict):
        rep.err(rel(path), "material must be a JSON object")
        return {}
    for k in doc:
        if k not in MATERIAL_KEYS:
            rep.err(rel(path), f"unknown key \"{k}\" (valid: {', '.join(sorted(MATERIAL_KEYS))})")
    if doc.get("blend", "opaque") not in ("opaque", "alpha", "additive"):
        rep.err(rel(path), f"blend \"{doc.get('blend')}\" must be opaque|alpha|additive")
    if doc.get("cull", "none") not in ("none", "back", "front"):
        rep.err(rel(path), f"cull \"{doc.get('cull')}\" must be none|back|front")
    shader = doc.get("shader")
    if not shader:
        rep.err(rel(path), "missing \"shader\" (a .wgsl path under assets/)")
        return {}
    full = os.path.join(ASSETS, shader)
    if not os.path.exists(full):
        return {"shader": shader}  # missing reference is reported by run_checks
    fns = inspect_wgsl(full, rep)["functions"]
    needed = ["post"] if doc.get("post") else ["vs_main", "fs_main"]
    for fn in needed:
        if fn not in fns:
            rep.err(rel(path), f"{shader} must define fn {fn}(...) for a {'post' if doc.get('post') else 'mesh'} material")
    return {"shader": shader, "post": bool(doc.get("post")), "blend": doc.get("blend", "opaque")}


# ---- references ------------------------------------------------------------------------------
REF_RE = re.compile(r'"((?:textures|models|sounds|scenes|prefabs|materials|shaders|fonts|ui)/[^"]+)"')
RML_REF_RE = re.compile(r'(?<![-\w])(?:href|src)="([^"]+)"|\b(?:image|url)\(\s*"?([^\s")]+)')  # not data-attr-src (a binding)
WGSL_INCLUDE_RE = re.compile(r'^\s*#include\s+"([^"]+)"', re.M)
SPRITESHEET_RE = re.compile(r'@spritesheet\s+[\w-]+\s*\{([^}]*)\}', re.S)  # RCSS sprite sheets: name: x y w h;
SPRITE_NAME_RE = re.compile(r'^\s*([\w-]+)\s*:', re.M)


def collect_references(rep):
    refs = set()
    for path in walk({".json"}):
        if path == MANIFEST:
            continue
        try:
            with open(path) as f:
                json.load(f)
        except Exception as e:
            rep.err(rel(path), f"invalid JSON: {e}")
            continue
        with open(path) as f:
            for m in REF_RE.finditer(f.read()):
                refs.add((m.group(1), rel(path)))
    # UI documents reference stylesheets/images relative to themselves (href/src, RCSS image()/url()); image(name)
    # can also name a cell of an @spritesheet (defined in any document or stylesheet), which is no file.
    sprites = set()
    for path in walk({".rml", ".rcss"}):
        with open(path) as f:
            for block in SPRITESHEET_RE.finditer(f.read()):
                sprites |= {n for n in SPRITE_NAME_RE.findall(block.group(1)) if n not in ("src", "resolution")}
    for path in walk({".rml", ".rcss"}):
        with open(path) as f:
            for m in RML_REF_RE.finditer(f.read()):
                ref = m.group(1) or m.group(2)
                if m.group(2) and ref in sprites:
                    continue
                if "'" in ref:  # inside a data binding ('image(' + name + ')'): built at run time, no file
                    continue
                target = os.path.normpath(os.path.join(os.path.dirname(rel(path)), ref)).replace(os.sep, "/")
                refs.add((target, rel(path)))
    # The UI loads every font under fonts/ (families are named in RCSS, not by path).
    if any(True for _ in walk({".rml"})):
        for path in walk({".ttf", ".otf"}):
            if rel(path).startswith("fonts/"):
                refs.add((rel(path), "ui (fonts/ is loaded for RmlUi documents)"))
    # Game shaders #include files relative to themselves; names that aren't there are the engine's
    # own (common.wgsl, ...), which the engine resolves and reports.
    for path in walk({".wgsl"}):
        with open(path) as f:
            for m in WGSL_INCLUDE_RE.finditer(f.read()):
                target = os.path.normpath(os.path.join(os.path.dirname(rel(path)), m.group(1))).replace(os.sep, "/")
                if os.path.exists(os.path.join(ASSETS, target)):
                    refs.add((target, rel(path)))
    # Game sources: games/ (engine repo samples) and src/ (a game repo).
    for d, _, files in (w for top in ("games", "src") for w in os.walk(os.path.join(ROOT, top))):
        for f in files:
            if f.endswith((".cpp", ".h")):
                with open(os.path.join(d, f)) as fh:
                    for m in REF_RE.finditer(fh.read()):
                        if "%" in m.group(1):  # a printf template ("textures/vfx/%s.png"), not one asset
                            continue
                        refs.add((m.group(1), os.path.relpath(os.path.join(d, f), ROOT)))
    return refs


def build_manifest(rep):
    entries = {}
    inspectors = {"png": inspect_png, "gltf": inspect_gltf, "wav": inspect_wav, "wgsl": inspect_wgsl, "ttf": inspect_font,
                  "otf": inspect_font}
    for path in walk(set(ASSET_EXT) | {".json"}):
        ext = os.path.splitext(path)[1].lower()
        if ext == ".json":
            if not rel(path).startswith("materials/"):
                continue
            kind, meta = "material", inspect_material(path, rep)
        else:
            kind = ASSET_EXT[ext]
            meta = inspectors[ext[1:]](path, rep) if ext[1:] in inspectors else {}
        with open(path, "rb") as f:
            data = f.read()
        entries[rel(path)] = {"type": kind, "bytes": len(data), "sha1": hashlib.sha1(data).hexdigest(), **meta}
    return {"generated_by": "tools/asset_pipeline.py", "assets": entries}


def run_checks():
    rep = Report()
    manifest = build_manifest(rep)
    refs = collect_references(rep)
    referenced = set()
    for target, src in sorted(refs):
        referenced.add(target)
        if not os.path.exists(os.path.join(ASSETS, target)):
            rep.err(src, f"references missing asset \"{target}\"")
    for path in manifest["assets"]:
        if path not in referenced:
            rep.warn(path, "not referenced by any scene/prefab/scenario/game source (orphan?)")
    return rep, manifest


def write_manifest(manifest):
    with open(MANIFEST, "w") as f:
        json.dump(manifest, f, indent=2, sort_keys=True)
        f.write("\n")


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "check"
    if cmd == "build":
        import subprocess
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "gen_placeholder_art.py") if os.path.exists(os.path.join(ROOT, "tools", "gen_placeholder_art.py")) else os.path.join(TOOLS, "gen_placeholder_art.py")], check=True)
    rep, manifest = run_checks()
    stale = False
    if cmd in ("manifest", "build"):
        write_manifest(manifest)
        print(f"wrote {rel(MANIFEST)} ({len(manifest['assets'])} assets)")
    elif cmd == "verify":
        try:
            with open(MANIFEST) as f:
                stale = json.load(f) != json.loads(json.dumps(manifest))
        except FileNotFoundError:
            stale = True
        if stale:
            rep.err("manifest.json", "stale or missing; run tools/asset_pipeline.py manifest")
    elif cmd != "check":
        sys.exit(__doc__)
    for w in rep.warnings:
        print("warning:", w)
    for e in rep.errors:
        print("error:", e)
    summary = {"assets": len(manifest["assets"]), "errors": len(rep.errors), "warnings": len(rep.warnings),
               "result": "fail" if rep.errors else "pass"}
    print(json.dumps(summary))
    sys.exit(1 if rep.errors else 0)


if __name__ == "__main__":
    main()
