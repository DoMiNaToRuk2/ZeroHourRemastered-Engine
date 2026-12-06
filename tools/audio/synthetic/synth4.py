# Fourth round: how far into an MP3 file does Miles look for the first frame header?
import struct, os, sys
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
def hdr(ver=3, layer=1, bri=9, sri=0):
    return struct.pack('>I', (0x7FF << 21) | (ver << 19) | (layer << 17) | (1 << 16) | (bri << 12) | (sri << 10) | (1 << 6))
tail = (hdr() + b'\0' * 413) * 50
offs = list(range(1024, 4097, 64)) + [int(sys.argv[2]) + d for d in range(-6, 7)] if len(sys.argv) > 2 else list(range(1024, 4097, 64))
for k in sorted(set(offs)):
    with open(os.path.join(out, 'z_%05d.mp3' % k), 'wb') as f:
        f.write(b'\0' * k + tail)
def id3(n):
    s = struct.pack('>BBBB', (n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127)
    return b'ID3\x03\x00\x00' + s + b'\0' * n
for n in (2000, 5000, 10000, 100000):
    with open(os.path.join(out, 'id3big_%06d.mp3' % n), 'wb') as f:
        f.write(id3(n) + tail)
print('ok')
