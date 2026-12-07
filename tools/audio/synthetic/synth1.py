# Synthetic edge-case audio files to pin down Miles' exact length arithmetic (rounding ties, 32-bit overflow,
# which header field is used, MP3 first-frame rules). Written into <out>; measured with miles_lengths.exe.
import struct, os, sys
out = sys.argv[1]
os.makedirs(out, exist_ok=True)

def wav(name, fmt, ch, rate, avg, align, bits, datalen, extra_fmt=b'', pre_chunks=b'', post=b'', fill=b'\0'):
    fmtc = struct.pack('<HHIIHH', fmt, ch, rate, avg, align, bits) + extra_fmt
    body = b'WAVE' + b'fmt ' + struct.pack('<I', len(fmtc)) + fmtc + (b'\0' if len(fmtc) & 1 else b'')
    body += pre_chunks
    data = (fill * (datalen // len(fill) + 1))[:datalen]
    body += b'data' + struct.pack('<I', datalen) + data + (b'\0' if datalen & 1 else b'') + post
    with open(os.path.join(out, name), 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', len(body)) + body)

# PCM 8 kHz 8-bit mono: avg 8000 -> ms = dl/8; ties at dl = 4 mod 8
for dl in (4, 12, 20, 28, 8004, 8012, 1000004, 4000004, 16000004):
    wav('pcm8k_tie_%d.wav' % dl, 1, 1, 8000, 8000, 1, 8, dl)
# PCM 44.1k 16-bit stereo, big files around the 32-bit overflow of dl*1000 (4294967 bytes)
for dl in (4294964, 4294968, 5000000, 10000000, 40000000):
    wav('pcm_big_%d.wav' % dl, 1, 2, 44100, 176400, 4, 16, dl)
# PCM with a wrong nAvgBytesPerSec header (does Miles use the header or rate*align?)
wav('pcm_wrongavg.wav', 1, 1, 22050, 10000, 2, 16, 100000)
wav('pcm_wrongalign.wav', 1, 1, 22050, 44100, 4, 16, 100000)
# PCM with odd chunks before data, and a LIST after data
wav('pcm_prechunk.wav', 1, 1, 22050, 44100, 2, 16, 44101, pre_chunks=b'LIST' + struct.pack('<I', 5) + b'abcde\0', post=b'LIST' + struct.pack('<I', 4) + b'abcd')
# IMA ADPCM with an avg chosen for ties: avg 8 -> ms = dl*125; avg 16000 -> ms = dl/16, tie at dl = 8 mod 16
spb = 1017
ext = struct.pack('<HH', 2, spb)
for dl in (512 * 3, 512 * 3 + 8, 1000008):
    wav('adpcm_avg16000_%d.wav' % dl, 0x11, 1, 22050, 16000, 512, 4, dl, extra_fmt=ext)
wav('adpcm_real_odd.wav', 0x11, 1, 22050, 11100, 512, 4, 512 * 7 + 100, extra_fmt=ext)
wav('adpcm_big.wav', 0x11, 2, 44100, 44359, 2048, 4, 9000000, extra_fmt=struct.pack('<HH', 2, 2041))
# Not a WAV / empty / unsupported format
with open(os.path.join(out, 'empty.wav'), 'wb') as f: pass
with open(os.path.join(out, 'garbage.wav'), 'wb') as f: f.write(b'hello world, this is not audio' * 10)
wav('fmt_mp3inwav.wav', 0x55, 1, 22050, 4000, 1, 0, 40000, extra_fmt=struct.pack('<H', 12) + b'\0' * 12)
wav('fmt_float.wav', 3, 1, 22050, 88200, 4, 32, 88200)

# MP3: header-only frames (zero payload)
def frame(ver, bri, sri, pad=0, br=None, sr=None):
    # ver: 3 = MPEG1, 2 = MPEG2; layer III, no CRC
    h = (0x7FF << 21) | (ver << 19) | (1 << 17) | (1 << 16) | (bri << 12) | (sri << 10) | (pad << 9) | (1 << 6)  # joint stereo
    size = (144 if ver == 3 else 72) * br // sr + pad
    return struct.pack('>I', h) + b'\0' * (size - 4)

def id3(n):
    s = struct.pack('>BBBB', (n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127)
    return b'ID3\x03\x00\x00' + s + b'\0' * n

def mp3(name, body):
    with open(os.path.join(out, name), 'wb') as f: f.write(body)

f128 = frame(3, 9, 0, 0, 128000, 44100)      # 417 bytes
f128p = frame(3, 9, 0, 1, 128000, 44100)
f320 = frame(3, 14, 0, 0, 320000, 44100)
mp3('mp3_noid3_100.mp3', f128 * 100)
mp3('mp3_id3_100.mp3', id3(1000) + f128 * 100)
mp3('mp3_junk_100.mp3', b'\x12\x34\x56' * 7 + f128 * 100)
mp3('mp3_vbr_first128.mp3', f128 + f320 * 100)
mp3('mp3_vbr_first320.mp3', f320 + f128 * 100)
for extra in range(0, 16):  # ties: size*8000/128000 = size/16 -> tie when size = 8 mod 16
    mp3('mp3_tie_%02d.mp3' % extra, f128 * 10 + b'\0' * extra)
xing = bytearray(f128)
xing[4 + 32:4 + 32 + 4] = b'Xing'
xing[4 + 36:4 + 40] = struct.pack('>I', 1)
xing[4 + 40:4 + 44] = struct.pack('>I', 50)  # 50 frames
mp3('mp3_xing50.mp3', bytes(xing) + f128 * 100)
mp3('mp3_mpeg2_22k_64k.mp3', frame(2, 8, 0, 0, 64000, 22050) * 100)
mp3('mp3_id3v1_tail.mp3', f128 * 100 + b'TAG' + b'\0' * 125)
print('ok')
