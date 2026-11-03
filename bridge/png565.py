"""RGB565 framebuffer rows -> PNG, stdlib only (no Pillow). Used by deckd and tools/deck preview."""
import struct
import sys
import zlib


def write_png(path, w, h, rows, rot):
    """RGB565 little-endian rows -> PNG (no Pillow needed). rot=2 -> rotate 180."""
    blank = b"\x00\x00" * w
    raw = bytearray()
    order = range(h - 1, -1, -1) if rot == 2 else range(h)
    for y in order:
        px = rows.get(y, blank)
        vals = struct.unpack("<%dH" % w, px[: w * 2].ljust(w * 2, b"\x00"))
        if rot == 2:
            vals = vals[::-1]
        raw.append(0)
        for v in vals:
            raw += bytes((((v >> 11) & 0x1F) * 255 // 31, ((v >> 5) & 0x3F) * 255 // 63, (v & 0x1F) * 255 // 31))

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) \
        + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


if __name__ == "__main__":
    # png565.py in.raw out.png [w h rot]  (raw = w*h little-endian RGB565, row-major)
    src, dst = sys.argv[1], sys.argv[2]
    w, h, rot = (int(x) for x in (sys.argv[3:6] or (480, 480, 0)))
    data = open(src, "rb").read()
    write_png(dst, w, h, {y: data[y * w * 2:(y + 1) * w * 2] for y in range(h)}, rot)
