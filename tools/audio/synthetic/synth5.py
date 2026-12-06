# Fifth round: exact MP3 scan window and the ID3v2 rule.
import struct, os, sys
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
def hdr(bri=9):
    return struct.pack('>I', (0x7FF << 21) | (3 << 19) | (1 << 17) | (1 << 16) | (bri << 12) | (0 << 10) | (1 << 6))
tail = (hdr() + b'\0' * 413) * 50
fake = hdr(14)  # 320k
def id3(content, flags=0, ver=3):
    n = len(content)
    s = struct.pack('>BBBB', (n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127)
    return b'ID3' + bytes([ver, 0, flags]) + s + content
def w(name, data):
    with open(os.path.join(out, name), 'wb') as f: f.write(data)
for k in range(4084, 4097):
    w('z_%05d.mp3' % k, b'\0' * k + tail)
w('a_id3_5000_fake100.mp3', id3(b'\0' * 100 + fake + b'\0' * 4896) + tail)
w('b_id3_5000_fake4500.mp3', id3(b'\0' * 4500 + fake + b'\0' * 496) + tail)
w('c_id3_5000_gap5000.mp3', id3(b'\0' * 5000) + b'\0' * 5000 + tail)
w('d_id3_5000_gap4000.mp3', id3(b'\0' * 5000) + b'\0' * 4000 + tail)
w('e_id3_100_gap4500.mp3', id3(b'\0' * 100) + b'\0' * 4500 + tail)
w('f_id3_100_gap3900.mp3', id3(b'\0' * 100) + b'\0' * 3900 + tail)
w('g_id3_footer_5000.mp3', id3(b'\0' * 5000, flags=0x10, ver=4) + b'3DI' + b'\0' * 7 + tail)
w('h_id3_v4_5000.mp3', id3(b'\0' * 5000, ver=4) + tail)
w('i_two_id3_5000.mp3', id3(b'\0' * 5000) + id3(b'\0' * 5000) + tail)
w('j_junk10_id3_5000.mp3', b'\0' * 10 + id3(b'\0' * 5000) + tail)
w('k_id3_fake_after_frame.mp3', id3(b'\0' * 100) + tail[:417] + fake + tail)
print('ok')
