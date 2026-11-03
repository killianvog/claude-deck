"""RGB565 frames from the simulator -> looping animated GIF, stdlib only (no Pillow).
Used by `tools/deck gif`. Each frame stores only the box that changed since the previous one,
so a screen where just the robots move stays small.

  gif565.py out.gif delay_ms frame0.raw frame1.raw ...   (480x480 little-endian RGB565)
GIF_SCALE=2 doubles every pixel (crisp pixel art for social posts).
"""
import os
import struct
import sys

W = H = 480


def load(path):
    data = open(path, "rb").read()
    return struct.unpack("<%dH" % (W * H), data[: W * H * 2])


def rgb(v):
    return (((v >> 11) & 0x1F) * 255 // 31, ((v >> 5) & 0x3F) * 255 // 63, (v & 0x1F) * 255 // 31)


def lzw(indices, min_size):
    """GIF's variable-width LZW, packed LSB-first into 255-byte sub-blocks."""
    clear, end = 1 << min_size, (1 << min_size) + 1
    table = {(i,): i for i in range(clear)}
    nxt, size = end + 1, min_size + 1
    bits = nbits = 0
    out = bytearray()

    def emit(code):
        nonlocal bits, nbits
        bits |= code << nbits
        nbits += size
        while nbits >= 8:
            out.append(bits & 0xFF)
            bits >>= 8
            nbits -= 8

    emit(clear)
    w = ()
    for k in indices:
        wk = w + (k,)
        if wk in table:
            w = wk
            continue
        emit(table[w])
        if nxt < 4096:
            table[wk] = nxt
            nxt += 1
            if nxt > (1 << size) and size < 12:
                size += 1
        else:  # table full: start over
            emit(clear)
            table = {(i,): i for i in range(clear)}
            nxt, size = end + 1, min_size + 1
        w = (k,)
    if w:
        emit(table[w])
    emit(end)
    if nbits:
        out.append(bits & 0xFF)
    blocks = bytearray()
    for i in range(0, len(out), 255):
        chunk = out[i:i + 255]
        blocks += bytes((len(chunk),)) + chunk
    return bytes(blocks) + b"\x00"


def main():
    out, delay, paths = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
    k = int(os.environ.get("GIF_SCALE", "1"))
    frames = [load(p) for p in paths]
    colours = sorted({v for f in frames for v in f})
    if len(colours) > 256:
        sys.exit(f"gif565: {len(colours)} colours, GIF holds 256")
    index = {c: i for i, c in enumerate(colours)}
    depth = max(1, (len(colours) - 1).bit_length())
    palette = b"".join(bytes(rgb(c)) for c in colours) + b"\x00\x00\x00" * ((1 << depth) - len(colours))

    gif = bytearray(b"GIF89a" + struct.pack("<HHBBB", W * k, H * k, 0x80 | 0x70 | (depth - 1), 0, 0) + palette)
    gif += b"\x21\xff\x0bNETSCAPE2.0\x03\x01\x00\x00\x00"  # loop forever
    prev = None
    for f in frames:
        if prev is None:
            x0, y0, x1, y1 = 0, 0, W - 1, H - 1
        else:
            diff = [i for i in range(W * H) if f[i] != prev[i]]
            if not diff:
                diff = [0]
            ys = [i // W for i in diff]
            xs = [i % W for i in diff]
            x0, y0, x1, y1 = min(xs), min(ys), max(xs), max(ys)
        w, h = x1 - x0 + 1, y1 - y0 + 1
        px = []
        for y in range(y0, y1 + 1):
            row = [index[f[y * W + x]] for x in range(x0, x1 + 1) for _ in range(k)]
            px += row * k
        # graphic control: keep the previous frame underneath, delay in 1/100 s
        gif += b"\x21\xf9\x04\x04" + struct.pack("<H", max(2, delay // 10)) + b"\x00\x00"
        gif += b"\x2c" + struct.pack("<HHHHB", x0 * k, y0 * k, w * k, h * k, 0)
        min_size = max(2, depth)
        gif += bytes((min_size,)) + lzw(px, min_size)
        prev = f
    gif += b"\x3b"
    open(out, "wb").write(gif)
    print(out, f"{len(gif) // 1024} KB, {len(frames)} frames, {len(colours)} colours")


if __name__ == "__main__":
    main()
