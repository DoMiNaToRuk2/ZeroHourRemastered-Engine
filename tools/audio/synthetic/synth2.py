# Second round of synthetic cases: header-field questions and random PCM/ADPCM/MP3 sizes for fitting the arithmetic.
import struct, os, sys, random
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
random.seed(12345)

def wav(name, fmt, ch, rate, avg, align, bits, datalen, extra_fmt=b'', actual=None):
    fmtc = struct.pack('<HHIIHH', fmt, ch, rate, avg, align, bits) + extra_fmt
    body = b'WAVE' + b'fmt ' + struct.pack('<I', len(fmtc)) + fmtc + (b'\0' if len(fmtc) & 1 else b'')
    n = datalen if actual is None else actual
    body += b'data' + struct.pack('<I', datalen) + b'\0' * n + (b'\0' if n & 1 else b'')
    with open(os.path.join(out, name), 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', len(body)) + body)

# ADPCM: header samples-per-block different from the one implied by the block size (512 mono -> 1017)
wav('adpcm_spb500.wav', 0x11, 1, 22050, 11100, 512, 4, 512 * 40, extra_fmt=struct.pack('<HH', 2, 500))
wav('adpcm_noext.wav', 0x11, 1, 22050, 11100, 512, 4, 512 * 40)
wav('adpcm_align256.wav', 0x11, 1, 22050, 11100, 256, 4, 256 * 77 + 13, extra_fmt=struct.pack('<HH', 2, 505))
wav('adpcm_align1024_st.wav', 0x11, 2, 44100, 0, 1024, 4, 1024 * 33 + 100, extra_fmt=struct.pack('<HH', 2, 1017))
wav('adpcm_rate11025.wav', 0x11, 1, 11025, 0, 256, 4, 256 * 51, extra_fmt=struct.pack('<HH', 2, 505))
# PCM other widths
wav('pcm_8bit_stereo.wav', 1, 2, 22050, 44100, 2, 8, 44100 * 3 + 7)
wav('pcm_24bit.wav', 1, 2, 48000, 288000, 6, 24, 288000)
wav('pcm_odd_align.wav', 1, 2, 22050, 88200, 4, 16, 88203)
# header claims more data than the file has
wav('pcm_truncated.wav', 1, 1, 22050, 44100, 2, 16, 441000, actual=1000)
# random PCM
rates = [8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 12345, 37800]
for i in range(150):
    r = random.choice(rates); ch = random.choice([1, 2]); bits = random.choice([8, 16])
    align = ch * bits // 8
    dl = random.randint(1, 1500000)
    wav('rnd_pcm_%03d.wav' % i, 1, ch, r, r * align, align, bits, dl)
# random ADPCM
for i in range(60):
    r = random.choice(rates); ch = random.choice([1, 2]); align = random.choice([256, 512, 1024, 2048]) * ch
    spb = (align - 4 * ch) * 8 // (4 * ch) + 1
    dl = random.randint(1, 1500000)
    wav('rnd_adpcm_%03d.wav' % i, 0x11, ch, r, r * align // spb, align, 4, dl, extra_fmt=struct.pack('<HH', 2, spb))

BR1 = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320]
BR2 = [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160]
SR = {3: [44100, 48000, 32000], 2: [22050, 24000, 16000], 0: [11025, 12000, 8000]}
def frame(ver, bri, sri, layer=1, pad=0):
    h = (0x7FF << 21) | (ver << 19) | (layer << 17) | (1 << 16) | (bri << 12) | (sri << 10) | (pad << 9) | (1 << 6)
    br = (BR1 if ver == 3 else BR2)[bri] * 1000; sr = SR[ver][sri]
    size = (144 if ver == 3 else 72) * br // sr + pad if bri else 417
    return struct.pack('>I', h) + b'\0' * (size - 4)
def id3(content):
    n = len(content)
    s = struct.pack('>BBBB', (n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127)
    return b'ID3\x03\x00\x00' + s + content
def mp3(name, body):
    with open(os.path.join(out, name), 'wb') as f: f.write(body)

f128 = frame(3, 9, 0)
fake320 = frame(3, 14, 0)[:4]
mp3('mp3_id3_fakesync.mp3', id3(b'\0' * 20 + fake320 + b'\0' * 200) + f128 * 50)
mp3('mp3_junk_fakesync.mp3', b'\0' * 5 + fake320 + b'\x11' * 50 + f128 * 50)
mp3('mp3_mpeg25_11k.mp3', frame(0, 8, 0) * 50)
mp3('mp3_layer2.mp3', frame(3, 9, 0, layer=2) * 50)
mp3('mp3_freeformat.mp3', frame(3, 0, 0) * 50)
mp3('mp3_48k.mp3', frame(3, 9, 1) * 50)
mp3('mp3_32k.mp3', frame(3, 9, 2) * 50)
mp3('mp3_twoid3.mp3', id3(b'\0' * 100) + id3(b'\0' * 100) + f128 * 50)
mp3('mp3_onlyid3.mp3', id3(b'\0' * 100))
for i in range(60):
    ver = random.choice([3, 2]); bri = random.randint(1, 14); sri = random.randint(0, 2)
    n = random.randint(1, 300)
    mp3('rnd_mp3_%03d.mp3' % i, frame(ver, bri, sri) * n + b'\0' * random.randint(0, 50))
print('ok')
