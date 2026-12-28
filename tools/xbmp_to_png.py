#!/usr/bin/env python3
"""Convert Area 51 .XBMP textures (PS2 / Xbox) to PNG, standard library only.

    python -I xbmp_to_png.py <out_dir> <file.xbmp> [...]
    python -I xbmp_to_png.py --sheet <sheet.png> --scale 4 <file.xbmp> [...]

Header (xCore/x_files/Implementation/x_bitmap_io.cpp, struct io_buffer):
  s32 DataSize, ClutSize, Width, Height, PW; u32 Flags; s32 NMips, Format
followed by DataSize bytes of pixels and ClutSize bytes of palette.

Supported formats (xbitmap::format in x_bitmap.hpp):
  P8 with a 32-bit palette (PS2 icons): the palette is in GS order when
      FLAG_PS2_CLUT_SWIZZLED is set (entries 8-15 and 16-23 of each 32 swapped),
      bytes are R,G,B,A in memory and alpha runs 0..128 (0x80 = opaque).
  DXT1 / DXT3 / DXT5 (Xbox), 32-bit ARGB (Xbox, little-endian BGRA bytes).
"""
import os
import struct
import sys
import zlib

FLAG_PS2_CLUT_SWIZZLED = 1 << 8
FLAG_XBOX_DATA_SWIZZLED = 1 << 12
P8_32BIT = set(range(25, 29)) | set(range(37, 41))
FMT_ARGB_8888, FMT_DXT1, FMT_DXT3, FMT_DXT5 = 3, 73, 75, 77


def write_png(path, w, h, rgba):
    raw = b"".join(b"\0" + bytes(rgba[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def ps2_clut_index(i):
    """GS CSM1 order: swap bits 3 and 4 of the 8-bit index."""
    return (i & 0xE7) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)


def rgb565(c):
    r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
    return (r * 255 // 31, g * 255 // 63, b * 255 // 31)


def dxt_colors(c0, c1, force4):
    p0, p1 = rgb565(c0), rgb565(c1)
    if c0 > c1 or force4:
        p2 = tuple((2 * a + b) // 3 for a, b in zip(p0, p1))
        p3 = tuple((a + 2 * b) // 3 for a, b in zip(p0, p1))
        return [p0 + (255,), p1 + (255,), p2 + (255,), p3 + (255,)]
    p2 = tuple((a + b) // 2 for a, b in zip(p0, p1))
    return [p0 + (255,), p1 + (255,), p2 + (255,), (0, 0, 0, 0)]


def decode_dxt(data, w, h, fmt):
    out = bytearray(w * h * 4)
    bsize = 8 if fmt == FMT_DXT1 else 16
    pos = 0
    for by in range(0, h, 4):
        for bx in range(0, w, 4):
            blk = data[pos:pos + bsize]
            pos += bsize
            alpha = None
            if fmt == FMT_DXT3:
                bits = int.from_bytes(blk[:8], "little")
                alpha = [((bits >> (4 * i)) & 15) * 17 for i in range(16)]
                blk = blk[8:]
            elif fmt == FMT_DXT5:
                a0, a1 = blk[0], blk[1]
                if a0 > a1:
                    tab = [a0, a1] + [((7 - i) * a0 + i * a1) // 7 for i in range(1, 7)]
                else:
                    tab = [a0, a1] + [((5 - i) * a0 + i * a1) // 5 for i in range(1, 5)] + [0, 255]
                bits = int.from_bytes(blk[2:8], "little")
                alpha = [tab[(bits >> (3 * i)) & 7] for i in range(16)]
                blk = blk[8:]
            c0, c1, idx = struct.unpack_from("<HHI", blk)
            cols = dxt_colors(c0, c1, fmt != FMT_DXT1)
            for i in range(16):
                x, y = bx + (i & 3), by + (i >> 2)
                if x < w and y < h:
                    r, g, b, a = cols[(idx >> (2 * i)) & 3]
                    if alpha is not None:
                        a = alpha[i]
                    out[(y * w + x) * 4:(y * w + x) * 4 + 4] = bytes((r, g, b, a))
    return out


def decode(path):
    b = open(path, "rb").read()
    ds, cs, w, h, pw, flags, nmips, fmt = struct.unpack_from("<iiiiiIii", b)
    data = b[32:32 + ds]
    clut = b[32 + ds:32 + ds + cs]
    if nmips:
        raise ValueError("mipmapped textures not handled yet (%d mips)" % nmips)
    if flags & FLAG_XBOX_DATA_SWIZZLED:
        raise ValueError("Xbox-swizzled pixel data not handled yet")
    out = bytearray(w * h * 4)
    if fmt in P8_32BIT:
        pal = []
        for i in range(256):
            j = ps2_clut_index(i) if flags & FLAG_PS2_CLUT_SWIZZLED else i
            r, g, bl, a = clut[4 * j:4 * j + 4]
            pal.append((r, g, bl, min(255, a * 255 // 128)))
        for y in range(h):
            for x in range(w):
                out[(y * w + x) * 4:(y * w + x) * 4 + 4] = bytes(pal[data[y * pw + x]])
    elif fmt in (FMT_DXT1, FMT_DXT3, FMT_DXT5):
        out = decode_dxt(data, w, h, fmt)
    elif fmt == FMT_ARGB_8888:
        for i in range(w * h):
            bl, g, r, a = data[4 * i:4 * i + 4]
            out[4 * i:4 * i + 4] = bytes((r, g, bl, a))
    else:
        raise ValueError("format %d not supported yet" % fmt)
    return w, h, out


def main():
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)
    if args[0] == "--sheet":
        sheet_path, scale = args[1], int(args[3]) if args[2] == "--scale" else 1
        files = args[4:] if args[2] == "--scale" else args[2:]
        imgs = [decode(f) for f in files]
        pad = 2 * scale
        cell = max(max(w, h) for w, h, _ in imgs) * scale + pad
        cols = min(len(imgs), 8)
        rows = (len(imgs) + cols - 1) // cols
        W, H = cols * cell, rows * cell
        sheet = bytearray([40, 40, 48, 255] * (W * H))  # dark backdrop shows alpha
        for n, (w, h, px) in enumerate(imgs):
            ox, oy = (n % cols) * cell + pad // 2, (n // cols) * cell + pad // 2
            for y in range(h * scale):
                for x in range(w * scale):
                    r, g, b, a = px[((y // scale) * w + x // scale) * 4:((y // scale) * w + x // scale) * 4 + 4]
                    o = ((oy + y) * W + ox + x) * 4
                    for k, c in enumerate((r, g, b)):
                        sheet[o + k] = (c * a + sheet[o + k] * (255 - a)) // 255
        write_png(sheet_path, W, H, sheet)
        print("sheet %dx%d, %d images -> %s" % (W, H, len(imgs), sheet_path))
        return
    out_dir = args[0]
    os.makedirs(out_dir, exist_ok=True)
    for f in args[1:]:
        w, h, px = decode(f)
        dst = os.path.join(out_dir, os.path.splitext(os.path.basename(f))[0] + ".png")
        write_png(dst, w, h, px)
        print("%3dx%-3d %s" % (w, h, dst))


if __name__ == "__main__":
    main()
