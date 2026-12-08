import struct, os, sys
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
def hdr(ver=3, bri=9, mode=1):
    return struct.pack('>I', (0x7FF << 21) | (ver << 19) | (1 << 17) | (1 << 16) | (bri << 12) | (0 << 10) | (mode << 6))
# MPEG2 mono 64k 22.05k frames: 72*64000/22050 = 208 bytes
m2 = hdr(2, 8, 3) + b'\0' * 204
for k in range(4056, 4068):
    open(os.path.join(out, 'm2mono_%05d.mp3' % k), 'wb').write(b'\0' * k + m2 * 50)
# short files: a single header near the end of a short file
for size, pos in ((500, 460), (500, 464), (500, 465), (500, 470), (500, 496), (100, 60), (100, 64), (100, 65)):
    d = bytearray(size)
    d[pos:pos+4] = hdr()[:min(4, size - pos)]
    open(os.path.join(out, 'short_%d_%d.mp3' % (size, pos)), 'wb').write(bytes(d))
print('ok')
