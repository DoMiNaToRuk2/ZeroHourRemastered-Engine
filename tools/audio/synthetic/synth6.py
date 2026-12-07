import struct, os, sys
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
def hdr(bri=9):
    return struct.pack('>I', (0x7FF << 21) | (3 << 19) | (1 << 17) | (1 << 16) | (bri << 12) | (0 << 10) | (1 << 6))
tail = (hdr() + b'\0' * 413) * 50
def id3(content):
    n = len(content)
    s = struct.pack('>BBBB', (n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127)
    return b'ID3' + bytes([3, 0, 0]) + s + content
for k in range(4033, 4084):
    open(os.path.join(out, 'z_%05d.mp3' % k), 'wb').write(b'\0' * k + tail)
    open(os.path.join(out, 'y_id3gap_%05d.mp3' % k), 'wb').write(id3(b'\0' * 5000) + b'\0' * k + tail)
print('ok')
