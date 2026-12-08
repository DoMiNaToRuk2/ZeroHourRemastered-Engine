# Measures shim_levels.exe's cases in the wave file OpenAL Soft's wave writer made, and compares them with a
# miles_levels.exe output. Usage: python shim_levels.py <out.wav> <cases.txt> [miles_out.txt]
# Prints "<case> L <dB> R <dB>" like miles_levels.exe, plus the difference to Miles when its output is given.
import struct, sys, math
import numpy as np

def load(path):
    d = open(path, 'rb').read(); pos = 12; fmt = None; data = b''
    while pos + 8 <= len(d):
        cid = d[pos:pos + 4]; sz = struct.unpack('<I', d[pos + 4:pos + 8])[0]
        body = d[pos + 8:pos + 8 + sz]
        if cid == b'fmt ':
            tag, ch, sr, _, _, bits = struct.unpack('<HHIIHH', body[:16])
            if tag == 0xFFFE: tag = struct.unpack('<H', body[24:26])[0]
            fmt = (tag, ch, sr, bits)
        if cid == b'data': data = body if sz != 0xFFFFFFFF and sz else d[pos + 8:]
        pos += 8 + sz + (sz & 1)
        if sz == 0: break
    tag, ch, sr, bits = fmt
    if tag == 3: x = np.frombuffer(data[:len(data) // 4 * 4], dtype=np.float32).astype(np.float64)
    elif bits == 16: x = np.frombuffer(data[:len(data) // 2 * 2], dtype=np.int16) / 32768.0
    else: raise SystemExit('format %r' % (fmt,))
    return x[:len(x) // ch * ch].reshape(-1, ch), sr

def db(x): return 20 * math.log10(x) if x > 1e-12 else -240.0

x, sr = load(sys.argv[1])
miles = {}; milesHz = {}
if len(sys.argv) > 3:
    for line in open(sys.argv[3]):
        p = line.split()
        if ' L ' in line and len(p) >= 5 and p[-4] == 'L':
            miles[' '.join(p[:-4])] = (float(p[-3]), float(p[-1]))
        if ' freq ' in line and len(p) >= 4 and p[-3] == 'freq':
            milesHz[' '.join(p[:-3])] = float(p[-2])
worst = 0.0; worstHz = 0.0
for line in open(sys.argv[2]):
    if not line.startswith('case '): continue
    name, a, b, rms, hf = line[5:].strip().split('|')
    a = float(a) + 0.03; b = float(b) - 0.03; rms = float(rms)
    seg = x[int(a * sr):int(b * sr)]
    l = db(np.sqrt((seg[:, 0] ** 2).mean()) / rms); r = db(np.sqrt((seg[:, 1] ** 2).mean()) / rms)
    out = '%s L %.3f R %.3f' % (name, l, r)
    if name in miles:
        ml, mr = miles[name]
        dl = l - ml if ml > -200 or l > -200 else 0.0
        dr = r - mr if mr > -200 or r > -200 else 0.0
        if ml > -40 or mr > -40: worst = max(worst, abs(dl) if ml > -40 else 0, abs(dr) if mr > -40 else 0)
        out += '   vs Miles dL %+.2f dR %+.2f' % (dl, dr)
    if hf == '2':
        # tone frequency from the left channel's rising zero crossings (pitch cases)
        c = np.nonzero((seg[:-1, 0] < 0) & (seg[1:, 0] >= 0))[0]
        hz = (len(c) - 1) * sr / (c[-1] - c[0]) if len(c) > 1 else 0.0
        out += '   freq %.1f Hz' % hz
        if name in milesHz:
            out += ' (Miles %.1f)' % milesHz[name]
            worstHz = max(worstHz, abs(hz - milesHz[name]))
    if hf == '1':
        n = 4096; tot = a4 = a8 = 0.0
        for s in range(0, len(seg) - n, n):
            w = seg[s:s + n, 0] * np.hanning(n); p = np.abs(np.fft.rfft(w)) ** 2; f = np.fft.rfftfreq(n, 1 / sr)
            tot += p[1:].sum(); a4 += p[f > 4000].sum(); a8 += p[f > 8000].sum()
        out += '   hf4 %.2f%% hf8 %.2f%%' % (100 * a4 / tot, 100 * a8 / tot)
    print(out)
if miles: print('worst difference (channels above -40 dB): %.2f dB' % worst)
if milesHz: print('worst pitch difference: %.1f Hz' % worstHz)
