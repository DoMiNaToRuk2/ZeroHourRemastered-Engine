# Eighth round: cases that tell the 24-bit arithmetic variants apart (WAV with header-claimed data lengths, MP3 sizes).
import struct, os, sys, random
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from f24lib import r24, rint, F  # noqa: E402
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
random.seed(777)

def wv(L, B):
    return {
        'v1': rint(r24(r24(L * 1000) / B)),
        'v2': rint(r24(r24(F(L, B)) * 1000)),
        'v3': rint(r24(L * r24(F(1000, B)))),
        'v4': rint(r24(L / r24(F(B, 1000)))),
    }

def wav(name, fmt, ch, rate, align, bits, claimed, extra=b''):
    avg = rate * align
    fmtc = struct.pack('<HHIIHH', fmt, ch, rate, avg, align, bits) + extra
    body = b'WAVE' + b'fmt ' + struct.pack('<I', len(fmtc)) + fmtc + b'data' + struct.pack('<I', claimed) + b'\0' * 64
    open(os.path.join(out, name), 'wb').write(b'RIFF' + struct.pack('<I', len(body)) + body)

found = 0; tries = 0
while found < 80 and tries < 400000:
    tries += 1
    if random.random() < 0.5:
        rate = random.choice([8000, 11025, 22050, 44100, 48000]); ch = random.choice([1, 2]); bits = random.choice([8, 16])
        unit = ch * bits // 8; B = rate * unit; fmt = 1; align = unit; extra = b''
    else:
        rate = random.choice([11025, 22050, 44100]); ch = random.choice([1, 2]); align = random.choice([256, 512, 1024, 2048]) * ch
        spb = (align - 4 * ch) * 8 // (4 * ch) + 1; B = rate * align // spb; unit = 4 * ch; fmt = 0x11; bits = 4
        extra = struct.pack('<HH', 2, spb)
    L = random.randint(1, 2 ** 31 - 1)
    L -= L % unit
    v = wv(L, B)
    if len(set(v.values())) > 1:
        wav('w_%03d.wav' % found, fmt, ch, rate, align, bits, L, extra)
        found += 1
print('wav cases', found, 'tries', tries)

# MP3: candidate formulas on (size, kbps)
BR1 = [32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320]
def mv(S, K):
    return {
        'm1': rint(r24(r24(S * 8000) / (K * 1000))),
        'm2': rint(r24(r24(S * 8) / K)),
        'm4': rint(r24(S / r24(F(K, 8)))),
        'm5': rint(r24(F(S * 8, K))),
        'm6': rint(r24(r24(S * 1000) / (K * 125))),
        'm7': rint(F(S * 8, K)),
    }
hdr = lambda bri: struct.pack('>I', (0x7FF << 21) | (3 << 19) | (1 << 17) | (1 << 16) | (bri << 12) | (0 << 10) | (1 << 6))
found = 0; tries = 0
while found < 30 and tries < 400000:
    tries += 1
    bri = random.randint(1, 14); K = BR1[bri - 1]
    S = random.randint(2 * 10 ** 6, 12 * 10 ** 6)
    v = mv(S, K)
    if len(set(v.values())) > 1:
        open(os.path.join(out, 'm_%03d.mp3' % found), 'wb').write(hdr(bri) + b'\0' * (S - 4))
        found += 1
print('mp3 cases', found, 'tries', tries)
