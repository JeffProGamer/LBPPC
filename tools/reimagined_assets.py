#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""LBP3 Reimagined: the loading screens' pictures, read out of the player's own game (read only).

The loading screens (gpu/shim/lbp3_reimagined.cpp) play the game's own icons: the Earth turning
(ui/earth_spin_animation), the Moon (the fullmoon sticker) and the Pod (ui/animated/pod_decoration). They live in the
game's .farc archives, named by output/orbisguids.map. This reads them from the game and update folders the player
chose and writes PNGs to a folder of their own (by default E:/LBP3 REIMAGINED/reimagined_assets, outside the
checkout): nothing of the game is changed, copied into the repository or shipped with it.

    python tools/reimagined_assets.py <game folder> [<update folder>] [--out <folder>]

Formats: the map is big-endian (u32 version, u32 count; per file u16 length, path, u32 time, u32 size, sha1[20],
u32 guid). A .farc ends with [sha1[20], u32 offset, u32 size] * n, u32 n, "FARC". A texture resource is "GTF "
+ a PS3-style GTF header (format, mips, dimension, cubemap, u32 remap, u16 width, height, depth, ...) at 0x1c:
u16 1, u16 chunk count, [u16 compressed, u16 size] per chunk, then the zlib chunks.
"""
import io
import os
import struct
import sys
import zlib
from pathlib import Path

LOADING = 'gamedata/texture_library/ui/lbp_loading_screens/'
PICTURES = {  # file name -> (path in the game, how it is turned into the PNG)
    'loading_earth.png': ('gamedata/texture_library/ui/earth_spin_animation.tex', 'crisp4'),  # 8 x 4 frames of 128
    'loading_moon.png': ('gamedata_orbis/texture_library/stickers/fullmoon.tex', 'rgba'),
    'loading_pod.png': ('gamedata/texture_library/ui/animated/pod_decoration/pod_decorate_anim_sdf.tex', 'sdf2'),  # 8 x 4
    # the "Connecting... / Loading..." badge: the Pod (a rocket) flying through space in a scalloped frame
    'badge_rocket.png': (LOADING + 'loadanim_rocket.tex', 'crisp8'),
    'badge_jet.png': (LOADING + 'loadanim_jet_yellow.tex', 'rgba8'),
    'badge_cloud.png': (LOADING + 'loadanim_cloud.tex', 'crisp8'),
    'badge_space.png': (LOADING + 'loadanim_space_starwave.tex', 'crisp8'),
    'badge_frame.png': (LOADING + 'loadanim_frame_sdf.tex', 'sdf4'),
    'badge_window.png': (LOADING + 'loadanim_rocketwindow_sdf.tex', 'sdf8'),
    'badge_jet_glow.png': (LOADING + 'loadanim_jet_sdf.tex', 'glow4'),
}


def crisp(image, scale):
    """A small flat-coloured picture made big and sharp: the colours enlarged with Lanczos (and a light unsharp mask),
    the opacity enlarged smoothly and then cut steeply at its middle: clean edges at any size."""
    from PIL import Image, ImageFilter
    rgba = image.convert('RGBA')
    size = (image.width * scale, image.height * scale)
    # colours: spread under transparent pixels first, so the edges don't pull in black
    alpha = rgba.getchannel('A')
    solid = Image.new('RGBA', rgba.size)
    for radius in (0, 1, 2, 4):
        grown = rgba.filter(ImageFilter.MaxFilter(radius * 2 + 1)) if radius else rgba
        solid = Image.alpha_composite(grown, solid) if radius else rgba.copy()
    color = solid.convert('RGB').resize(size, Image.LANCZOS).filter(ImageFilter.UnsharpMask(radius=2, percent=60, threshold=2))
    big_alpha = alpha.resize(size, Image.BICUBIC)
    lut = [max(0, min(255, int((v - 96) * 255 / 64))) for v in range(256)]
    out = color.convert('RGBA')
    out.putalpha(big_alpha.point(lut))
    return out


def sharpen_field(image, scale):
    """A distance field (0.5 = the edge) enlarged, then cut at its edge with a one-pixel soft rim: crisp at any size."""
    from PIL import Image
    big = image.convert('L').resize((image.width * scale, image.height * scale), Image.BICUBIC)
    # the edge: halfway up the field's own range (most are 0..255 with the edge at 128; some outlines peak lower)
    top = max(1, big.getextrema()[1])
    lo, width = top * 0.42, max(1.0, top * 0.16)
    lut = [max(0, min(255, int((v - lo) * 255 / width))) for v in range(256)]
    alpha = big.point(lut)
    out = Image.new('RGBA', big.size, (255, 255, 255, 0))
    out.putalpha(alpha)
    return out


def read_map(folders):
    entries = {}
    for folder in folders:
        path = Path(folder) / 'output' / 'orbisguids.map'
        if not path.is_file():
            continue
        d = path.read_bytes()
        count = struct.unpack('>I', d[4:8])[0]
        off = 8
        for _ in range(count):
            length = struct.unpack('>H', d[off:off + 2])[0]
            name = d[off + 2:off + 2 + length].decode('latin1')
            off += 2 + length
            entries[name] = d[off + 8:off + 28].hex()  # time, size, then the sha1
            off += 32
    return entries


def find_resources(folders, wanted):
    """sha1 -> bytes, for the wanted sha1s, from every .farc under the folders."""
    found = {}
    for folder in folders:
        for farc in sorted(Path(folder).rglob('*.farc')):
            with open(farc, 'rb') as f:
                f.seek(-8, 2)
                n, magic = struct.unpack('>I4s', f.read(8))
                if magic != b'FARC':
                    continue
                f.seek(-8 - 28 * n, 2)
                table = f.read(28 * n)
                for i in range(n):
                    sha, at, size = struct.unpack('>20sII', table[i * 28:(i + 1) * 28])
                    key = sha.hex()
                    if key in wanted and key not in found:
                        here = f.tell()
                        f.seek(at)
                        found[key] = f.read(size)
                        f.seek(here)
            if len(found) == len(wanted):
                return found
    return found


def unswizzle(data, w, h, bpp):
    """PS3 GTF swizzle (Morton order, the shorter side's bits run out first) to rows."""
    lw, lh = w.bit_length() - 1, h.bit_length() - 1
    out = bytearray(w * h * bpp)
    for y in range(h):
        for x in range(w):
            z = bit = 0
            for i in range(max(lw, lh)):
                if i < lw:
                    z |= ((x >> i) & 1) << bit
                    bit += 1
                if i < lh:
                    z |= ((y >> i) & 1) << bit
                    bit += 1
            out[(y * w + x) * bpp:(y * w + x + 1) * bpp] = data[z * bpp:(z + 1) * bpp]
    return bytes(out)


def decode_texture(d):
    from PIL import Image
    if d[:4] != b'GTF ':
        raise ValueError('not a texture')
    fmt = d[4]
    w, h = struct.unpack('>HH', d[12:16])
    off = 0x1c
    count = struct.unpack('>H', d[off + 2:off + 4])[0]
    off += 4
    chunks = [struct.unpack('>HH', d[off + 4 * i:off + 4 * i + 4]) for i in range(count)]
    off += 4 * count
    raw = bytearray()
    for compressed, size in chunks:
        part = d[off:off + compressed]
        off += compressed
        raw += part if compressed == size else zlib.decompress(part)
    base = fmt & ~0x60  # without the linear / normalised flags
    if base in (0x86, 0x87, 0x88):  # DXT1 / 3 / 5: through a DDS header
        fourcc = {0x86: b'DXT1', 0x87: b'DXT3', 0x88: b'DXT5'}[base]
        size = max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * (8 if base == 0x86 else 16)
        header = struct.pack('<4sIIIIIII44sII4sIIIII5I', b'DDS ', 124, 0x1007 | 0x80000, h, w, size, 0, 1, b'\0' * 44,
                             32, 4, fourcc, 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0)
        return Image.open(io.BytesIO(header + bytes(raw[:size]))).convert('RGBA')
    if base == 0x81:  # one channel (the UI's distance fields)
        data = bytes(raw[:w * h])
        return Image.frombytes('L', (w, h), data if fmt & 0x20 else unswizzle(data, w, h, 1))
    if base == 0x85:  # A8R8G8B8
        data = bytes(raw[:w * h * 4])
        return Image.frombytes('RGBA', (w, h), data if fmt & 0x20 else unswizzle(data, w, h, 4), 'raw', 'ARGB')
    raise ValueError('texture format %#x' % fmt)


def extract(folders, out):
    from PIL import Image
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    names = read_map(folders)
    wanted = {names[path]: (file, how) for file, (path, how) in PICTURES.items() if path in names}
    resources = find_resources(folders, set(wanted))
    written = []
    for sha, (file, how) in wanted.items():
        if sha not in resources:
            continue
        image = decode_texture(resources[sha])
        if how.startswith('sdf'):  # white, cut at the field's edge, enlarged
            image = sharpen_field(image, int(how[3:]))
        elif how.startswith('crisp'):
            image = crisp(image, int(how[5:]))
        elif how.startswith('glow'):  # a soft one-channel picture: white, its value as the opacity, enlarged
            scale = int(how[4:])
            alpha = image.convert('L').resize((image.width * scale, image.height * scale), Image.BICUBIC)
            image = Image.new('RGBA', alpha.size, (255, 255, 255, 0))
            image.putalpha(alpha)
        elif how.startswith('rgba') and how[4:]:  # a small colour picture, enlarged smoothly
            scale = int(how[4:])
            image = image.resize((image.width * scale, image.height * scale), Image.LANCZOS)
        image.save(out / file)
        written.append(file)
    return written


def main(argv):
    out = Path(__file__).resolve().parents[2] / 'reimagined_assets'
    if '--out' in argv:
        at = argv.index('--out')
        out = Path(argv[at + 1])
        argv = argv[:at] + argv[at + 2:]
    if not argv:
        sys.exit(__doc__)
    written = extract(argv, out)
    print('Reimagined: loading screen pictures %s in %s' % (', '.join(written) or 'none found', out))
    return 0 if written else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
