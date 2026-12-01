#!/usr/bin/env python3
"""ShaderFx HD texture pack helper.

Workflow
  1. In the game's ShaderFx menu turn on "Dump game textures" (or texture_dump=1 in
     Download/ShaderFx/config.txt), restart the game and play through the areas you care about.
  2. python shaderfx_textures.py pull      copies textures/dump/*.ktx from the device
  3. python shaderfx_textures.py export    decodes them to upright PNGs in work/png
  4. Upscale/edit the PNGs you want into work/hd (same file names), e.g.
       python shaderfx_textures.py upscale --esrgan C:/path/realesrgan-ncnn-vulkan.exe
     or edit them by hand. Any size works; keep the aspect ratio.
  5. python shaderfx_textures.py compress  turns work/hd/*.png into BC7 .ktx files in work/hd_bc7
                                           (a quarter of the GPU memory, mipmaps made on the PC)
     python shaderfx_textures.py push      copies them (or the PNGs) to textures/replace on the device
  6. Restart the game.

Needs: Pillow, and texture2ddecoder for compressed textures (ASTC/ETC/DXT):
  python -m pip install --user pillow texture2ddecoder
"""

import argparse
import os
import struct
import subprocess
import sys
from pathlib import Path

DEVICE_DIR = "/sdcard/Download/ShaderFx/textures"
DEFAULT_ADB = r"C:\Program Files\BlueStacks_nxt\HD-Adb.exe"
DEFAULT_SERIAL = "127.0.0.1:5575"  # BlueStacks App Player 2 (BlackBox FX); 5555 is the AH box

KTX_ID = bytes([0xAB, 0x4B, 0x54, 0x58, 0x20, 0x31, 0x31, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A])

ASTC_BLOCKS = [(4, 4), (5, 4), (5, 5), (6, 5), (6, 6), (8, 5), (8, 6), (8, 8),
               (10, 5), (10, 6), (10, 8), (10, 10), (12, 10), (12, 12)]

GL_UNSIGNED_BYTE = 0x1401
GL_UNSIGNED_SHORT_4_4_4_4 = 0x8033
GL_UNSIGNED_SHORT_5_5_5_1 = 0x8034
GL_UNSIGNED_SHORT_5_6_5 = 0x8363
GL_ALPHA, GL_RGB, GL_RGBA, GL_LUMINANCE, GL_LUMINANCE_ALPHA = 0x1906, 0x1907, 0x1908, 0x1909, 0x190A
GL_RED, GL_RG = 0x1903, 0x8227


def die(msg):
    print(msg, file=sys.stderr)
    sys.exit(1)


def need_pil():
    try:
        from PIL import Image  # noqa: F401
        return Image
    except ImportError:
        die("Pillow is missing: python -m pip install --user pillow")


def adb(args, a):
    cmd = [a.adb, "-s", a.serial] + args
    return subprocess.run(cmd, check=False)


# ------------------------------------------------------------------------------------------
# KTX decoding

def read_ktx(path):
    data = path.read_bytes()
    if data[:12] != KTX_ID:
        raise ValueError("not a KTX 1.1 file")
    (endian, gl_type, type_size, gl_format, internal, base, w, h, depth, arrays, faces, levels,
     kv) = struct.unpack_from("<13I", data, 12)
    if endian != 0x04030201:
        raise ValueError("big-endian KTX not supported")
    off = 64 + kv
    (size,) = struct.unpack_from("<I", data, off)
    return gl_type, gl_format, internal, w, h, data[off + 4: off + 4 + size]


def decode_compressed(internal, w, h, payload):
    try:
        import texture2ddecoder as t2d
    except ImportError:
        die("texture2ddecoder is missing (needed for compressed textures):\n"
            "  python -m pip install --user texture2ddecoder")
    if 0x93B0 <= internal <= 0x93BD or 0x93D0 <= internal <= 0x93DD:
        bw, bh = ASTC_BLOCKS[(internal - 0x93B0) if internal <= 0x93BD else (internal - 0x93D0)]
        return t2d.decode_astc(payload, w, h, bw, bh)
    # Looked up by name so a decoder missing from the installed version only affects its format.
    table = {
        0x8D64: "decode_etc1",
        0x9274: "decode_etc2", 0x9275: "decode_etc2",
        0x9276: "decode_etc2a1", 0x9277: "decode_etc2a1",
        0x9278: "decode_etc2a8", 0x9279: "decode_etc2a8",
        0x9270: "decode_eacr", 0x9271: "decode_eacr_signed",
        0x9272: "decode_eacrg", 0x9273: "decode_eacrg_signed",
        0x83F0: "decode_bc1", 0x83F1: "decode_bc1",
        0x83F2: "decode_bc2", 0x83F3: "decode_bc3",
    }
    if internal in table:
        fn = getattr(t2d, table[internal], None)
        if fn is None:
            raise ValueError(f"this texture2ddecoder has no {table[internal]} (format 0x{internal:04x})")
        return fn(payload, w, h)
    if 0x8C00 <= internal <= 0x8C03:
        return t2d.decode_pvrtc(payload, w, h, 1 if internal in (0x8C01, 0x8C03) else 0)
    raise ValueError(f"unsupported compressed format 0x{internal:04x}")


def decode_uncompressed(Image, gl_type, gl_format, w, h, payload):
    def rows(bpp):
        stride = (w * bpp + 3) // 4 * 4
        return b"".join(payload[y * stride: y * stride + w * bpp] for y in range(h))

    if gl_type == GL_UNSIGNED_BYTE:
        modes = {GL_RGBA: ("RGBA", 4), GL_RGB: ("RGB", 3), GL_LUMINANCE: ("L", 1),
                 GL_ALPHA: ("L", 1), GL_RED: ("L", 1), GL_LUMINANCE_ALPHA: ("LA", 2)}
        if gl_format in modes:
            mode, bpp = modes[gl_format]
            return Image.frombytes(mode, (w, h), rows(bpp)).convert("RGBA")
        if gl_format == GL_RG:
            raw = rows(2)
            rgb = bytearray()
            for i in range(0, len(raw), 2):
                rgb += bytes((raw[i], raw[i + 1], 0))
            return Image.frombytes("RGB", (w, h), bytes(rgb)).convert("RGBA")
    if gl_type in (GL_UNSIGNED_SHORT_5_6_5, GL_UNSIGNED_SHORT_4_4_4_4, GL_UNSIGNED_SHORT_5_5_5_1):
        raw = rows(2)
        out = bytearray(w * h * 4)
        for i in range(w * h):
            (v,) = struct.unpack_from("<H", raw, i * 2)
            if gl_type == GL_UNSIGNED_SHORT_5_6_5:
                r, g, b, al = (v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31, 255
            elif gl_type == GL_UNSIGNED_SHORT_4_4_4_4:
                r, g, b, al = (v >> 12) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17
            else:
                r, g, b, al = (v >> 11) * 255 // 31, ((v >> 6) & 31) * 255 // 31, ((v >> 1) & 31) * 255 // 31, (v & 1) * 255
            out[i * 4: i * 4 + 4] = bytes((r, g, b, al))
        return Image.frombytes("RGBA", (w, h), bytes(out))
    raise ValueError(f"unsupported format 0x{gl_format:04x}/0x{gl_type:04x}")


def ktx_to_image(Image, path):
    gl_type, gl_format, internal, w, h, payload = read_ktx(path)
    if gl_format == 0:
        bgra = decode_compressed(internal, w, h, payload)
        img = Image.frombytes("RGBA", (w, h), bgra, "raw", "BGRA")
    else:
        img = decode_uncompressed(Image, gl_type, gl_format, w, h, payload)
    # GL rows start at the bottom; flip so the PNG is upright (the device flips back on load).
    return img.transpose(Image.FLIP_TOP_BOTTOM)


# ------------------------------------------------------------------------------------------
# Extraction straight from the game's Unity files (needs UnityPy)

M64 = (1 << 64) - 1


def fx_hash(data, w, h):
    """Python port of hashBytes() in TextureReplace.cpp (must match it exactly)."""
    k1, k2 = 0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F
    n = len(data)
    seed = ((w << 32) ^ h) & M64
    hh = (seed ^ (n * k1)) & M64
    full = n - n % 8
    words = struct.unpack_from(f"<{full // 8}Q", data, 0) if full else ()
    for word in words:
        word = (word * k2) & M64
        word = ((word << 31) | (word >> 33)) & M64
        hh ^= (word * k1) & M64
        hh = ((((hh << 27) | (hh >> 37)) & M64) * k1 + 0x52DCE729) & M64
    for b in data[full:]:
        hh ^= (b * k1) & M64
        hh = ((((hh << 11) | (hh >> 53)) & M64) * k2) & M64
    hh ^= hh >> 33
    hh = (hh * k2) & M64
    hh ^= hh >> 29
    hh = (hh * k1) & M64
    hh ^= hh >> 32
    return hh


# Unity TextureFormat -> (GL internal format, bytes per 4x4 block)
UNITY_COMPRESSED = {
    34: (0x9274, 8),    # ETC_RGB4 (ETC1 is valid ETC2; Unity uploads it as GL ETC2 RGB8)
    45: (0x9274, 8),    # ETC2_RGB
    46: (0x9276, 8),    # ETC2_RGBA1
    47: (0x9278, 16),   # ETC2_RGBA8
}
UNITY_CRUNCHED = {64: 34, 65: 47}
# Uncompressed Unity formats -> (GL format, GL type, bytes per pixel); keys use the u<format>-<type> form
UNITY_PLAIN = {4: (0x1908, 0x1401, 4), 3: (0x1907, 0x1401, 3), 1: (0x1903, 0x1401, 1)}  # ETC_RGB4Crunched -> ETC_RGB4, ETC2_RGBA8Crunched -> ETC2_RGBA8


def level0_key(fmt, w, h, data):
    if fmt in UNITY_PLAIN:
        glf, glt, bpp = UNITY_PLAIN[fmt]
        raw = bytes(data[:w * h * bpp])
        if len(raw) < w * h * bpp:
            return None, None
        return f"{fx_hash(raw, w, h):016x}_{w}x{h}_u{glf:04x}-{glt:04x}", (0, glf, glt, raw)
    gl, block = UNITY_COMPRESSED[fmt]
    size = ((w + 3) // 4) * ((h + 3) // 4) * block
    raw = bytes(data[:size])
    if len(raw) < size:
        return None, None
    return f"{fx_hash(raw, w, h):016x}_{w}x{h}_c{gl:04x}", (gl, 0, 0, raw)


def cmd_extract(a):
    try:
        import UnityPy
    except ImportError:
        die("UnityPy is missing: python -m pip install --user UnityPy")
    import zipfile
    t2d = None
    Image = need_pil()
    out = Path(a.work) / "dump_files"
    out.mkdir(parents=True, exist_ok=True)
    known = {p.stem for p in (Path(a.work) / "dump").glob("*.ktx")}
    stats = {"textures": 0, "written": 0, "matched_dump": 0, "unsupported": 0, "dupes": 0}
    formats = {}
    seen = set()
    files_dir = Path(a.work) / "gf"
    for apk in a.apk:
        z = zipfile.ZipFile(apk)
        names = [n for n in z.namelist() if n.startswith("assets/") and not n.endswith((".dll", ".json", ".dat"))]
        print(f"{Path(apk).name}: {len(names)} asset files")
        for n in names:
            rel = Path(n)
            if len(rel.name) > 80:  # Windows path limit; long names are self-contained bundles
                import hashlib
                rel = rel.with_name(rel.name[:40] + "_" + hashlib.md5(rel.name.encode()).hexdigest()[:12] + rel.suffix)
            target = files_dir / rel
            if not target.exists():
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(z.read(n))
    paths = sorted(p for p in files_dir.rglob("*") if p.is_file() and p.suffix.lower() != ".ress")
    print(f"loading {len(paths)} files ...")
    for path_in in paths:
        if True:
            try:
                env = UnityPy.load(str(path_in))
            except Exception:
                continue
            for obj in env.objects:
                if obj.type.name != "Texture2D":
                    continue
                try:
                    tex = obj.read()
                    fmt = int(tex.m_TextureFormat)
                    w, h = tex.m_Width, tex.m_Height
                    data = tex.image_data
                    sd = getattr(tex, "m_StreamData", None)
                    if (not data) and sd is not None and sd.path and sd.size:
                        # Streamed texture: pixels live in a .resS file (inside the bundle).
                        from UnityPy.helpers.ResourceReader import get_resource_data
                        data = get_resource_data(sd.path, obj.assets_file, sd.offset, sd.size)
                except Exception:
                    stats["unsupported"] += 1
                    continue
                stats["textures"] += 1
                formats[fmt] = formats.get(fmt, 0) + 1
                if fmt in UNITY_CRUNCHED:
                    if t2d is None:
                        import texture2ddecoder as t2d
                    try:
                        data = t2d.unpack_unity_crunch(bytes(data))
                    except Exception:
                        stats["unsupported"] += 1
                        continue
                    fmt = UNITY_CRUNCHED[fmt]
                if (fmt not in UNITY_COMPRESSED and fmt not in UNITY_PLAIN) or not data:
                    stats["unsupported"] += 1
                    continue
                key, info = level0_key(fmt, w, h, data)
                if key is None:
                    stats["unsupported"] += 1
                    continue
                gl, glf, glt, raw = info
                if key in seen:
                    stats["dupes"] += 1
                    continue
                seen.add(key)
                if key in known:
                    stats["matched_dump"] += 1
                path = out / (key + ".ktx")
                if not path.exists():
                    if gl:  # compressed
                        hdr = struct.pack("<12s13I", KTX_ID, 0x04030201, 0, 1, 0, gl, GL_RGBA, w, h, 0, 0, 1, 1, 0)
                        body = raw
                    else:  # uncompressed: KTX rows are 4-byte aligned
                        bpp = UNITY_PLAIN[fmt][2]
                        row = w * bpp
                        stride = (row + 3) // 4 * 4
                        body = b"".join(raw[y * row:(y + 1) * row] + b"\0" * (stride - row) for y in range(h))
                        hdr = struct.pack("<12s13I", KTX_ID, 0x04030201, glt, 1, glf, glf, glf, w, h, 0, 0, 1, 1, 0)
                    pad = (-len(body)) % 4
                    path.write_bytes(hdr + struct.pack("<I", len(body)) + body + b"\0" * pad)
                    stats["written"] += 1
    print(f"textures {stats['textures']} | unique {len(seen)} | new files {stats['written']} | "
          f"already dumped in game {stats['matched_dump']}/{len(known)} | duplicates {stats['dupes']} | "
          f"skipped (format) {stats['unsupported']}")
    print("Unity formats:", dict(sorted(formats.items())))
    print(f"-> {out}  (run: export --src dump_files, then upscale and push)")


# ------------------------------------------------------------------------------------------
# Commands

def cmd_pull(a):
    dst = Path(a.work) / "dump"
    dst.mkdir(parents=True, exist_ok=True)
    r = adb(["pull", DEVICE_DIR + "/dump/.", str(dst)], a)
    if r.returncode != 0:
        die("adb pull failed")
    print(f"{len(list(dst.glob('*.ktx')))} dumped textures in {dst}")


def cmd_export(a):
    Image = need_pil()
    src, dst = Path(a.work) / a.src, Path(a.work) / "png"
    dst.mkdir(parents=True, exist_ok=True)
    ok = fail = skipped = 0
    for ktx in sorted(src.glob("*.ktx")):
        out = dst / (ktx.stem + ".png")
        if out.exists() and not a.force:
            skipped += 1
            continue
        try:
            img = ktx_to_image(Image, ktx)
            if a.min_size and max(img.size) < a.min_size:
                skipped += 1
                continue
            img.save(out)
            ok += 1
        except Exception as e:  # keep going; report at the end
            fail += 1
            print(f"  {ktx.name}: {e}")
    print(f"exported {ok}, skipped {skipped}, failed {fail} -> {dst}")


def wrap_pad(Image, img, pad):
    """Surround img with `pad` pixels taken from its opposite edges (as if tiled), so a tiling
    texture upscales without seams. Harmless for atlases, whose edges are cropped off again."""
    w, h = img.size
    px, py = min(pad, w), min(pad, h)
    out = Image.new(img.mode, (w + 2 * px, h + 2 * py))
    for dx in (-1, 0, 1):
        for dy in (-1, 0, 1):
            out.paste(img, (px + dx * w, py + dy * h))
    return out, px, py


def cmd_upscale(a):
    """Upscales in batches; each finished batch is saved to work/hd straight away, so an
    interrupted run loses at most one batch and a re-run continues where it stopped."""
    import shutil
    Image = need_pil()
    src, dst = Path(a.work) / "png", Path(a.work) / "hd"
    pad_dir, up_dir = Path(a.work) / "_pad", Path(a.work) / "_up"
    if not a.esrgan or not Path(a.esrgan).exists():
        die("--esrgan must point to realesrgan-ncnn-vulkan.exe "
            "(https://github.com/xinntao/Real-ESRGAN/releases)")
    dst.mkdir(parents=True, exist_ok=True)

    names = []
    for p in sorted(src.glob("*.png")):
        if (dst / p.name).exists() and not a.force:
            continue
        with Image.open(p) as img:
            w, h = img.size
        if max(w, h) < a.min_size or min(w, h) < 8:
            continue  # lookup tables, gradients, tiny icons: leave them alone
        if max(w, h) > a.max_size:
            continue  # already high resolution (and 4x of it is too big to process)
        names.append(p.name)
    if not names:
        print("nothing to upscale (use --force to redo existing ones)")
        return
    total = len(names)
    print(f"upscaling {total} textures with {a.model} (4x -> {a.scale}x) in batches of {a.batch}", flush=True)
    esrgan = Path(a.esrgan)
    done = 0
    for start in range(0, total, a.batch):
        batch = names[start:start + a.batch]
        for d in (pad_dir, up_dir):
            shutil.rmtree(d, ignore_errors=True)
            d.mkdir(parents=True)
        # 1. Wrap-padded RGB copies (alpha is handled separately).
        meta = {}
        for name in batch:
            rgba = Image.open(src / name).convert("RGBA")
            padded, px, py = wrap_pad(Image, rgba.convert("RGB"), a.pad)
            padded.save(pad_dir / name)
            meta[name] = (rgba.size[0], rgba.size[1], px, py)
        # 2. Real-ESRGAN 4x (GPU, Vulkan).
        cmd = [str(esrgan), "-i", str(pad_dir), "-o", str(up_dir), "-s", "4", "-n", a.model, "-f", "png",
               "-m", str(esrgan.parent / "models")]
        r = subprocess.run(cmd, check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if r.returncode != 0:
            print(f"warning: realesrgan exited with {r.returncode}; keeping what it produced", flush=True)
        # 3. Crop the padding, resize to the target scale, put the alpha back.
        for name, (w, h, px, py) in meta.items():
            up = up_dir / name
            if not up.exists():
                print(f"  {name}: no upscaled output", flush=True)
                continue
            try:
                big = Image.open(up).convert("RGB").crop((px * 4, py * 4, px * 4 + w * 4, py * 4 + h * 4))
            except Exception as e:
                print(f"  {name}: skipped ({e})", flush=True)
                continue
            size = (w * a.scale, h * a.scale)
            rgb = big.resize(size, Image.LANCZOS)
            alpha = Image.open(src / name).convert("RGBA").getchannel("A")
            if alpha.getextrema() != (255, 255):
                rgb.putalpha(alpha.resize(size, Image.LANCZOS))
            tmp = dst / (name + ".part")
            rgb.save(tmp, format="PNG")
            tmp.replace(dst / name)
            done += 1
        print(f"  {min(start + a.batch, total)}/{total}", flush=True)
    shutil.rmtree(pad_dir, ignore_errors=True)
    shutil.rmtree(up_dir, ignore_errors=True)
    print(f"{done} HD textures in {dst} - delete any you don't want replaced, then push")


def bc7_ktx(Image, png_path):
    """Upright HD PNG -> KTX 1.1 bytes: BC7 (GL_COMPRESSED_RGBA_BPTC_UNORM), full mip chain, rows
    bottom-up as GL expects. The device picks the sRGB variant itself when the game's texture is sRGB."""
    import numpy as np
    import etcpak
    img = Image.open(png_path).convert("RGBA").transpose(Image.FLIP_TOP_BOTTOM)
    w, h = img.size
    levels, lw, lh, cur = [], w, h, img
    params = etcpak.BC7CompressBlockParams()
    while True:
        pw, ph = (lw + 3) // 4 * 4, (lh + 3) // 4 * 4
        arr = np.asarray(cur, dtype=np.uint8)
        if (pw, ph) != (lw, lh):
            arr = np.pad(arr, ((0, ph - lh), (0, pw - lw), (0, 0)), mode="edge")
        levels.append(etcpak.compress_bc7(arr.tobytes(), pw, ph, params))
        if lw == 1 and lh == 1:
            break
        lw, lh = max(1, lw // 2), max(1, lh // 2)
        # colour and alpha shrunk separately: an RGBA resize premultiplies by alpha, which turns
        # the colour black wherever alpha is 0 - and many game textures keep data (gloss, masks)
        # in alpha, so those mip levels came out black (distant surfaces drawn black in game)
        cur = img.convert("RGB").resize((lw, lh), Image.LANCZOS)
        cur.putalpha(img.getchannel("A").resize((lw, lh), Image.LANCZOS))
    hdr = struct.pack("<12s13I", KTX_ID, 0x04030201, 0, 1, 0, 0x8E8C, GL_RGBA, w, h, 0, 0, 1, len(levels), 0)
    body = b"".join(struct.pack("<I", len(d)) + d for d in levels)  # BC7 sizes are multiples of 16
    return hdr + body


_ASTC_CTX = None


def astc_ktx(Image, png_path):
    """Upright HD PNG -> KTX 1.1 bytes: ASTC 4x4 (GL_COMPRESSED_RGBA_ASTC_4x4_KHR, the phone GPU
    format; same 1 byte/pixel and quality class as BC7), full mip chain, rows bottom-up."""
    global _ASTC_CTX
    import astc_encoder as A
    if _ASTC_CTX is None:
        _ASTC_CTX = A.ASTCContext(A.ASTCConfig(A.ASTCProfile.LDR, 4, 4, 1, 60.0))  # 60 = medium
    swz = A.ASTCSwizzle.from_str("RGBA")
    img = Image.open(png_path).convert("RGBA").transpose(Image.FLIP_TOP_BOTTOM)
    w, h = img.size
    levels, lw, lh, cur = [], w, h, img
    while True:
        levels.append(_ASTC_CTX.compress(A.ASTCImage(A.ASTCType.U8, lw, lh, 1, cur.tobytes()), swz))
        if lw == 1 and lh == 1:
            break
        lw, lh = max(1, lw // 2), max(1, lh // 2)
        cur = img.convert("RGB").resize((lw, lh), Image.LANCZOS)  # colour and alpha separately
        cur.putalpha(img.getchannel("A").resize((lw, lh), Image.LANCZOS))
    hdr = struct.pack("<12s13I", KTX_ID, 0x04030201, 0, 1, 0, 0x93B0, GL_RGBA, w, h, 0, 0, 1, len(levels), 0)
    body = b"".join(struct.pack("<I", len(d)) + d for d in levels)  # ASTC sizes are multiples of 16
    return hdr + body


def _compress_one(args):
    src, dst, fmt = args
    from PIL import Image
    try:
        data = astc_ktx(Image, src) if fmt == "astc" else bc7_ktx(Image, src)
        tmp = dst.with_suffix(".part")
        tmp.write_bytes(data)
        tmp.replace(dst)
        return None
    except Exception as e:  # noqa: BLE001
        return f"{src.name}: {e}"


def cmd_compress(a):
    from concurrent.futures import ProcessPoolExecutor
    src, dst = Path(a.work) / "hd", Path(a.work) / ("hd_" + a.format)
    dst.mkdir(parents=True, exist_ok=True)
    todo = [(p, dst / (p.stem + ".ktx"), a.format) for p in sorted(src.glob("*.png"))
            if a.force or not (dst / (p.stem + ".ktx")).exists()]
    if not todo:
        print("nothing to compress (use --force to redo)")
        return
    print(f"compressing {len(todo)} HD textures to {a.format.upper()} with {a.jobs} workers", flush=True)
    bad = 0
    with ProcessPoolExecutor(a.jobs) as ex:
        for i, err in enumerate(ex.map(_compress_one, todo, chunksize=16), 1):
            if err:
                bad += 1
                print("  " + err, flush=True)
            if i % 1000 == 0:
                print(f"  {i}/{len(todo)}", flush=True)
    print(f"{len(todo) - bad} {a.format.upper()} textures in {dst} ({bad} failed) - now: push or pack")


def cmd_pack(a):
    """hd_<format>/*.ktx -> release/BlackBoxFX-HD-<PC|Phone>-partXofN.zip, each under GitHub's
    2 GiB asset limit. BlackBox's menu ("Install HD textures") unpacks them offline from Download/."""
    import zipfile
    src = Path(a.work) / ("hd_" + a.format)
    files = sorted(src.glob("*.ktx"))
    if not files:
        die(f"no .ktx in {src} - run: compress --format {a.format}")
    name = "PC" if a.format == "bc7" else "Phone"
    out = Path(a.work) / "release"
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob(f"BlackBoxFX-HD-{name}-part*.zip"):
        old.unlink()
    limit = int(a.part_gb * 1024 ** 3)
    parts, cur, size = [], [], 0
    for f in files:  # group by raw size; zipped they shrink to ~70%, so a part stays well under the limit
        s = f.stat().st_size
        if cur and size + s > limit / 0.75:
            parts.append(cur)
            cur, size = [], 0
        cur.append(f)
        size += s
    if cur:
        parts.append(cur)
    n = len(parts)
    for i, group in enumerate(parts, 1):
        path = out / f"BlackBoxFX-HD-{name}-part{i}of{n}.zip"
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for f in group:
                z.write(f, "replace/" + f.name)
        size = path.stat().st_size
        flag = "  <-- OVER GitHub's 2 GiB limit, lower --part-gb" if size >= 2 * 1024 ** 3 else ""
        print(f"  {path.name}: {len(group)} textures, {size / 1024 ** 3:.2f} GB{flag}", flush=True)
    print(f"{n} parts in {out}")


def cmd_push(a):
    src = Path(a.work) / ("hd_bc7" if a.format == "bc7" else "hd")
    files = sorted(src.glob("*.ktx" if a.format == "bc7" else "*.png"))
    if not files:
        die(f"no PNGs in {src}")
    adb(["shell", "mkdir", "-p", DEVICE_DIR + "/replace"], a)
    # One adb call for the whole folder (adb push <dir>/. copies its contents).
    r = adb(["push", str(src) + os.sep + ".", DEVICE_DIR + "/replace/"], a)
    if r.returncode != 0:
        die("adb push failed")
    print(f"pushed {len(files)} replacements - restart the game to load them")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--work", default=str(Path(__file__).resolve().parent / "texture_work"),
                   help="local working folder (default: tools/texture_work)")
    p.add_argument("--adb", default=os.environ.get("ADB", DEFAULT_ADB))
    p.add_argument("--serial", default=os.environ.get("ADB_SERIAL", DEFAULT_SERIAL))
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("pull")
    e = sub.add_parser("export")
    e.add_argument("--force", action="store_true", help="re-export existing PNGs")
    e.add_argument("--src", default="dump", help="dump (from the game) or dump_files (from extract)")
    e.add_argument("--min-size", type=int, default=0, help="skip textures smaller than this (pixels)")
    u = sub.add_parser("upscale")
    u.add_argument("--esrgan", required=True, help="path to realesrgan-ncnn-vulkan.exe")
    u.add_argument("--scale", type=int, default=2, choices=[2, 3, 4], help="final size vs the original")
    u.add_argument("--model", default="realesrgan-x4plus", help="a 4x Real-ESRGAN model")
    u.add_argument("--pad", type=int, default=16, help="wrap-around padding against tiling seams")
    u.add_argument("--min-size", type=int, default=32, help="skip textures smaller than this")
    u.add_argument("--force", action="store_true", help="redo textures already in work/hd")
    u.add_argument("--batch", type=int, default=300, help="textures per Real-ESRGAN run")
    u.add_argument("--max-size", type=int, default=2048, help="skip textures larger than this")
    pu = sub.add_parser("push")
    pu.add_argument("--format", choices=["bc7", "png"], default="bc7", help="which replacements to copy")
    c = sub.add_parser("compress", help="HD PNGs -> BC7 (PC/emulators) or ASTC (phones) .ktx "
                                         "(needs: pip install etcpak astc-encoder-py numpy)")
    c.add_argument("--format", choices=["bc7", "astc"], default="bc7")
    k = sub.add_parser("pack", help="split hd_<format> into BlackBoxFX-HD-<PC|Phone>-partXofN.zip for a release")
    k.add_argument("--format", choices=["bc7", "astc"], default="bc7")
    k.add_argument("--part-gb", type=float, default=1.8, help="largest part, GB (GitHub allows 2)")
    c.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    c.add_argument("--force", action="store_true")
    x = sub.add_parser("extract", help="read every texture straight from the game's APK files")
    x.add_argument("--apk", nargs="+", required=True, help="the game's APK / split APK files")
    a = p.parse_args()
    {"pull": cmd_pull, "export": cmd_export, "upscale": cmd_upscale, "push": cmd_push, "extract": cmd_extract,
     "compress": cmd_compress, "pack": cmd_pack}[a.cmd](a)


if __name__ == "__main__":
    main()
