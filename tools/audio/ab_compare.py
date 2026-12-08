"""0 Hour Remastered (OpenAL back end): compares two loopback recordings of the same game scene, Miles (A) against
OpenAL (B), for the in-game A/B list in docs/OPENAL_AUDIO.md. Our own code (Python 3 + numpy).

    python ab_compare.py <miles.wav> <openal.wav> [--from S] [--to S] [--tol-db 1.0] [--json out.json]

Reports, after lining B up with A (cross-correlation of the loudness envelopes, up to +-2 s):
  - level: overall RMS of each channel in dB FS, and B - A (the pass line is --tol-db, default 1 dB);
  - balance: left minus right in dB (2-D centre level, 3-D panning);
  - brightness: share of energy above 4 kHz (occlusion low-pass strength), B - A in percentage points;
  - clipping: samples at or above full scale (big battles: Miles clips, OpenAL Soft has no limiter either);
  - envelope match: correlation of the 50 ms loudness envelopes (same sounds at the same times).
Exit code 0 when level and balance differences are inside the tolerance, 1 otherwise. Game sound is never exactly
the same twice (random variants, timing), so compare scenes long enough to average out, or several takes.
"""
import argparse
import json
import struct
import sys

import numpy as np


def read_wav(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise SystemExit(f"{path}: not a WAV file")
    pos = 12
    fmt = None
    samples = None
    while pos + 8 <= len(data):
        cid = data[pos:pos + 4]
        size = struct.unpack_from("<I", data, pos + 4)[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, ch, rate, _, _, bits = struct.unpack_from("<HHIIHH", body, 0)
            if tag == 0xFFFE and len(body) >= 40:
                tag = struct.unpack_from("<H", body, 24)[0]
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            samples = body
        pos += 8 + size + (size & 1)
    if fmt is None or samples is None:
        raise SystemExit(f"{path}: no fmt or data chunk")
    tag, ch, rate, bits = fmt
    if tag == 3 and bits == 32:
        x = np.frombuffer(samples, dtype="<f4").astype(np.float64)
    elif tag == 1 and bits == 16:
        x = np.frombuffer(samples, dtype="<i2").astype(np.float64) / 32768.0
    else:
        raise SystemExit(f"{path}: unsupported format tag {tag}, {bits} bits")
    x = x[: (len(x) // ch) * ch].reshape(-1, ch)
    if ch == 1:
        x = np.repeat(x, 2, axis=1)
    return x[:, :2], rate


def envelope(x, rate, win_s=0.05):
    n = max(1, int(rate * win_s))
    m = (len(x) // n) * n
    e = np.sqrt(np.mean(x[:m].reshape(-1, n, x.shape[1]) ** 2, axis=(1, 2)))
    return e


def db(v):
    return 20.0 * np.log10(max(v, 1e-12))


def hf_share(x, rate, cutoff=4000.0):
    mono = x.mean(axis=1)
    n = 1 << 15
    if len(mono) < n:
        n = 1 << int(np.floor(np.log2(max(len(mono), 2))))
    hop = n // 2
    total = 0.0
    high = 0.0
    win = np.hanning(n)
    freqs = np.fft.rfftfreq(n, 1.0 / rate)
    for start in range(0, len(mono) - n + 1, hop):
        p = np.abs(np.fft.rfft(mono[start:start + n] * win)) ** 2
        total += p.sum()
        high += p[freqs >= cutoff].sum()
    return 100.0 * high / total if total > 0 else 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--from", dest="t0", type=float, default=0.0)
    ap.add_argument("--to", dest="t1", type=float, default=None)
    ap.add_argument("--tol-db", type=float, default=1.0)
    ap.add_argument("--json", default=None)
    args = ap.parse_args()

    a, ra = read_wav(args.a)
    b, rb = read_wav(args.b)
    if ra != rb:
        raise SystemExit(f"sample rates differ: {ra} and {rb}")
    rate = ra
    win = 0.05
    ea, eb = envelope(a, rate, win), envelope(b, rate, win)
    # Line B up with A: lag (in envelope steps) that best matches the loudness envelopes.
    max_lag = int(2.0 / win)
    best, best_lag = -2.0, 0
    for lag in range(-max_lag, max_lag + 1):
        if lag >= 0:
            x, y = ea[lag:], eb[: len(eb)]
        else:
            x, y = ea, eb[-lag:]
        n = min(len(x), len(y))
        if n < 20:
            continue
        x, y = x[:n], y[:n]
        if x.std() == 0 or y.std() == 0:
            continue
        c = float(np.corrcoef(x, y)[0, 1])
        if c > best:
            best, best_lag = c, lag
    shift = int(best_lag * win * rate)
    if shift >= 0:
        a2, b2 = a[shift:], b
    else:
        a2, b2 = a, b[-shift:]
    n = min(len(a2), len(b2))
    i0 = int(args.t0 * rate)
    i1 = n if args.t1 is None else min(n, int(args.t1 * rate))
    a2, b2 = a2[i0:i1], b2[i0:i1]
    if len(a2) == 0:
        raise SystemExit("nothing to compare in that window")

    res = {"lag_ms": best_lag * win * 1000.0, "envelope_correlation": best}
    for name, x in (("A", a2), ("B", b2)):
        rms = np.sqrt(np.mean(x ** 2, axis=0))
        res[name] = {
            "rms_db_left": db(rms[0]),
            "rms_db_right": db(rms[1]),
            "rms_db": db(float(np.sqrt(np.mean(x ** 2)))),
            "balance_db": db(rms[0]) - db(rms[1]),
            "hf_share_pct": hf_share(x, rate),
            "clipped_samples": int(np.sum(np.abs(x) >= 1.0)),
            "peak_db": db(float(np.max(np.abs(x)))),
        }
    d_level = res["B"]["rms_db"] - res["A"]["rms_db"]
    d_bal = res["B"]["balance_db"] - res["A"]["balance_db"]
    d_hf = res["B"]["hf_share_pct"] - res["A"]["hf_share_pct"]
    res["diff"] = {"level_db": d_level, "balance_db": d_bal, "hf_share_pct_points": d_hf}
    ok = abs(d_level) <= args.tol_db and abs(d_bal) <= args.tol_db
    res["pass"] = ok

    print(f"lined up: B shifted {res['lag_ms']:+.0f} ms, envelope correlation {best:.3f}, {len(a2) / rate:.1f} s compared")
    for name in ("A", "B"):
        r = res[name]
        print(f"{name}: level {r['rms_db']:6.2f} dB FS (L {r['rms_db_left']:6.2f}, R {r['rms_db_right']:6.2f}), "
              f"balance {r['balance_db']:+5.2f} dB, above 4 kHz {r['hf_share_pct']:5.2f} %, "
              f"peak {r['peak_db']:+6.2f} dB, clipped {r['clipped_samples']}")
    print(f"B - A: level {d_level:+.2f} dB, balance {d_bal:+.2f} dB, above 4 kHz {d_hf:+.2f} points -> "
          f"{'PASS' if ok else 'FAIL'} (tolerance {args.tol_db} dB)")
    if args.json:
        with open(args.json, "w") as f:
            # numpy bools/floats (e.g. the pass flags) are not JSON types: write them as plain Python values
            json.dump(res, f, indent=2, default=lambda o: o.item() if hasattr(o, "item") else str(o))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
