#!/usr/bin/env python3
"""
USB Cart Mounter KIP tool.

  kip_tool.py extract <ini1.bin> <outdir>     unpack INI1 (hekate "Dump Package1/2" -> pkg2/ini1.bin):
                                              writes <name>.kip1 (as stored) and <name>.plain.kip
                                              (uncompressed KIP1, loadable by hekate kip1=)
  kip_tool.py info    <file.kip>              print header and segments
  kip_tool.py plain   <in.kip> <out.kip>      decompress a KIP1 into an uncompressed KIP1

The uncompressed FS is the base the hook is added to. Step one on hardware is booting the
plain, unmodified FS with `kip1=` to prove the hekate side works before any patch goes in.
"""
import hashlib
import os
import struct
import sys

SEG_NAMES = ("text", "rodata", "data")


def blz_decompress(data):
    """Nintendo backwards LZ, as used by KIP1 segments."""
    comp_size, init_index, uncomp_add = struct.unpack("<III", data[-12:])
    cmp_start = len(data) - comp_size
    buf = bytearray(data[cmp_start:]) + bytearray(uncomp_add)
    idx = comp_size - init_index
    oidx = len(buf)
    while oidx > 0:
        idx -= 1
        ctrl = buf[idx]
        for _ in range(8):
            if oidx <= 0:
                break
            if ctrl & 0x80:
                idx -= 2
                v = buf[idx] | (buf[idx + 1] << 8)
                size = ((v >> 12) & 0xF) + 3
                pos = (v & 0x0FFF) + 3
                if size > oidx:
                    size = oidx
                oidx -= size
                for j in range(size):
                    buf[oidx + j] = buf[oidx + j + pos]
            else:
                oidx -= 1
                idx -= 1
                buf[oidx] = buf[idx]
            ctrl = (ctrl << 1) & 0xFF
    return bytes(data[:cmp_start]) + bytes(buf)


class Kip:
    def __init__(self, raw):
        if raw[:4] != b"KIP1":
            raise ValueError("not a KIP1")
        self.header = bytearray(raw[:0x100])
        self.name = raw[4:16].rstrip(b"\0").decode()
        self.tid = struct.unpack_from("<Q", raw, 0x10)[0]
        self.flags = raw[0x1F]
        self.segs = [list(struct.unpack_from("<IIII", raw, 0x20 + 0x10 * i)) for i in range(6)]
        self.data = []
        p = 0x100
        for i in range(3):
            dst, dsize, csize, _ = self.segs[i]
            blob = raw[p:p + csize]
            p += csize
            if (self.flags >> i) & 1 and csize:
                blob = blz_decompress(blob)
            if len(blob) != dsize:
                raise ValueError(f"{self.name} {SEG_NAMES[i]}: decompressed 0x{len(blob):x} != 0x{dsize:x}")
            self.data.append(bytes(blob))
        self.size = p

    def plain(self):
        """Uncompressed KIP1 with identical segments."""
        h = bytearray(self.header)
        h[0x1F] = self.flags & ~0x7
        for i in range(3):
            struct.pack_into("<I", h, 0x20 + 0x10 * i + 8, len(self.data[i]))
        return bytes(h) + b"".join(self.data)

    def describe(self):
        lines = [f"{self.name} tid={self.tid:016x} flags=0x{self.flags:02x}"]
        for i in range(3):
            dst, dsize, csize, attr = self.segs[i]
            lines.append(f"  {SEG_NAMES[i]:6} at 0x{dst:06x} size 0x{dsize:06x} stored 0x{csize:06x} "
                         f"sha256 {hashlib.sha256(self.data[i]).hexdigest()[:16]}")
        bss = self.segs[3]
        lines.append(f"  bss    at 0x{bss[0]:06x} size 0x{bss[1]:06x}")
        return "\n".join(lines)


def parse_ini1(raw):
    magic, size, count = struct.unpack_from("<4sII", raw, 0)
    if magic != b"INI1":
        raise ValueError("not an INI1")
    off = 0x10
    kips = []
    for _ in range(count):
        k = Kip(raw[off:])
        kips.append((k, raw[off:off + k.size]))
        off += k.size
    return kips


def main(argv):
    if len(argv) >= 4 and argv[1] == "extract":
        raw = open(argv[2], "rb").read()
        os.makedirs(argv[3], exist_ok=True)
        for k, stored in parse_ini1(raw):
            open(os.path.join(argv[3], k.name + ".kip1"), "wb").write(stored)
            plain = k.plain()
            open(os.path.join(argv[3], k.name + ".plain.kip"), "wb").write(plain)
            # Round trip: the plain KIP must parse back to the same segments.
            again = Kip(plain)
            assert again.data == k.data, k.name
            print(k.describe())
        return 0
    if len(argv) >= 3 and argv[1] == "info":
        print(Kip(open(argv[2], "rb").read()).describe())
        return 0
    if len(argv) >= 4 and argv[1] == "plain":
        k = Kip(open(argv[2], "rb").read())
        open(argv[3], "wb").write(k.plain())
        print(Kip(open(argv[3], "rb").read()).describe())
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
