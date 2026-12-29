#!/usr/bin/env python3
"""fw_a.bin fw_b.bin -> fw.bin: the build for BOOT0 plus what BOOT1 needs.

The two builds may only differ in addresses, all by the distance of the slots.
File: image A | table | footer. Table: distance in words from one address to the
next, one byte each (255 = go on 254 words, no address there; 0 = end). Footer:
"4HAB", image length, table length, 0, SHA-256 over everything before it."""
import hashlib, struct, sys

def main(fa, fb, out, dist=0x1F000 - 0x2000, limit=0x1D000, limit3=0x19C00):
    a, b = open(fa, 'rb').read(), open(fb, 'rb').read()
    if len(a) != len(b) or len(a) % 4: sys.exit('mkota: builds differ in length')
    n = len(a) // 4
    A, B = struct.unpack('<%dI' % n, a), struct.unpack('<%dI' % n, b)
    at = [i for i in range(n) if A[i] != B[i]]
    for i in at:
        if B[i] - A[i] != dist or not 0x2000 <= A[i] <= 0x2000 + len(a) + 1:
            sys.exit('mkota: word 0x%x differs by more than its slot: %08x %08x' % (i * 4, A[i], B[i]))
    t, last = bytearray(), 0
    for i in at:
        g = i - last
        while g > 254: t.append(255); g -= 254
        t.append(g); last = i
    t.append(0)
    while len(t) % 4: t.append(0)
    f = a + bytes(t) + b'4HAB' + struct.pack('<III', len(a), len(t), 0)
    f += hashlib.sha256(f).digest()
    if len(f) > limit: sys.exit('mkota: %d bytes, a slot has %d' % (len(f), limit))
    open(out, 'wb').write(f)
    print('fw.bin: %d bytes (image %d, %d addresses for BOOT1 in %d), %d free' % (len(f), len(a), len(at), len(t), limit - len(f)))
    if len(f) > limit3: print('mkota: more than the 103 KiB slots of the 1.16 bootloader: update that one first')

main(*sys.argv[1:4])
