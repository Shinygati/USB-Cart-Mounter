import struct, sys, os
def blz_decompress(data):
    # Nintendo BLZ (backwards LZ), as used by KIP1 segments
    comp_size, init_index, uncomp_add = struct.unpack('<III', data[-12:])
    out = bytearray(data) + bytearray(uncomp_add)
    cmp_start = len(data) - comp_size
    index = comp_size - init_index
    out_index = len(out) - cmp_start  # relative to cmp_start
    buf = out[cmp_start:]
    idx = index; oidx = len(buf)
    while oidx > 0:
        idx -= 1; ctrl = buf[idx]
        for _ in range(8):
            if oidx <= 0: break
            if ctrl & 0x80:
                idx -= 2
                v = buf[idx] | (buf[idx+1] << 8)
                seg_size = ((v >> 12) & 0xF) + 3
                seg_pos = (v & 0x0FFF) + 3
                if seg_size > oidx: seg_size = oidx
                oidx -= seg_size
                for j in range(seg_size):
                    buf[oidx + j] = buf[oidx + j + seg_pos]
            else:
                oidx -= 1; idx -= 1
                buf[oidx] = buf[idx]
            ctrl = (ctrl << 1) & 0xFF
    return bytes(out[:cmp_start]) + bytes(buf)
ini = open(sys.argv[1],'rb').read(); outdir = sys.argv[2]; os.makedirs(outdir, exist_ok=True)
magic, size, count = struct.unpack_from('<4sII', ini, 0)
print(magic, hex(size), count)
off = 0x10
for k in range(count):
    h = ini[off:off+0x100]
    name = h[4:16].rstrip(b'\0').decode()
    tid = struct.unpack_from('<Q', h, 0x10)[0]
    flags = h[0x1F]
    segs = [struct.unpack_from('<IIII', h, 0x20 + 0x10*i) for i in range(6)]
    p = off + 0x100; parts=[]
    for i in range(3):
        dst, dsize, csize, attr = segs[i]
        raw = ini[p:p+csize]; p += csize
        if flags & (1 << i) and csize:
            dec = blz_decompress(raw)
        else:
            dec = raw
        parts.append((dst, dsize, dec))
    # also write a decompressed kip1
    print(f"{name:12} tid={tid:016x} flags={flags:02x} " + " ".join(f"[{hex(s[0])} d={hex(s[1])} c={hex(s[2])}]" for s in segs[:3]))
    img = bytearray(max(d+len(x) for d,_,x in parts))
    for d,_,x in parts: img[d:d+len(x)] = x
    open(os.path.join(outdir, name + '.bin'), 'wb').write(img)
    open(os.path.join(outdir, name + '.hdr'), 'wb').write(h)
    off = p
