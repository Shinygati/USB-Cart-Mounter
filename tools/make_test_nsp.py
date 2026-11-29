import os, struct, sys, random
random.seed(1)
def rnd(n): return bytes(random.getrandbits(8) for _ in range(n)) if n < 70000 else os.urandom(n)
tik = bytearray(0x2C0); struct.pack_into('<I', tik, 0, 0x10004)
rid = bytes.fromhex('0100ABCD12340000') + bytes(7) + b'\x0c'; tik[0x140+0x160:0x140+0x170] = rid
files = [('0123456789abcdef0123456789abcdef.cnmt.nca', rnd(0x1E00)),
         ('aaaabbbbccccddddeeeeffff00001111.nca', os.urandom(5*1024*1024 + 0x123)),
         ('22223333444455556666777788889999.nca', os.urandom(0x3333)),
         ('0100abcd123400000000000000000000c.tik', bytes(tik)),
         ('0100abcd123400000000000000000000c.cert', rnd(0x700)),
         ('0123456789abcdef0123456789abcdef.cnmt.xml', b'<xml/>')]
names = b''; ents = b''; off = 0
for n, d in files:
    ents += struct.pack('<QQII', off, len(d), len(names), 0); names += n.encode() + b'\0'; off += len(d)
names += b'\0' * ((-len(names)) % 0x20)
with open(sys.argv[1], 'wb') as f:
    f.write(b'PFS0' + struct.pack('<III', len(files), len(names), 0) + ents + names)
    for _, d in files: f.write(d)
