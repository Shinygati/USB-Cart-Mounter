import struct, hashlib, sys
x = open(sys.argv[1],'rb').read(); n = open(sys.argv[2],'rb').read()
h = x[0x100:0x200]; assert h[:4] == b'HEAD'
root, rsz = struct.unpack_from('<QQ', h, 0x30)
assert hashlib.sha256(x[root:root+rsz]).digest() == h[0x40:0x60], 'root hash'
def hfs(off):
    c, st = struct.unpack_from('<II', x, off+4); hs = 0x10 + c*0x40 + st; out = {}
    for i in range(c):
        fo, fs, no, hz = struct.unpack_from('<QQII', x, off+0x10+i*0x40)
        nm = x[off+0x10+c*0x40+no:].split(b'\0')[0].decode()
        assert hashlib.sha256(x[off+hs+fo:off+hs+fo+hz]).digest() == x[off+0x10+i*0x40+0x20:off+0x10+i*0x40+0x40], nm
        out[nm] = (off+hs+fo, fs)
    return out
r = hfs(root); sec = hfs(r['secure'][0])
# compare against NSP contents
c, st = struct.unpack_from('<II', n, 4); ds = 0x10 + c*0x18 + st
for i in range(c):
    fo, fs, no, _ = struct.unpack_from('<QQII', n, 0x10+i*0x18)
    nm = n[0x10+c*0x18+no:].split(b'\0')[0].decode()
    if nm.endswith('.nca'):
        o, s = sec[nm]; assert s == fs and x[o:o+s] == n[ds+fo:ds+fo+fs], nm
print('independent check OK:', list(sec))
