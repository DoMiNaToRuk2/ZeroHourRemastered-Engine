import struct, os, sys
out = sys.argv[1]; os.makedirs(out, exist_ok=True)
def riff(chunks, form=b'WAVE'):
    body = form + b''.join(c + (b'\0' if len(c) & 1 else b'') for c in chunks)
    return b'RIFF' + struct.pack('<I', len(body)) + body
def ck(cid, data): return cid + struct.pack('<I', len(data)) + data
def fmt(f, ch, rate, align, bits, extra=b''): return ck(b'fmt ', struct.pack('<HHIIHH', f, ch, rate, rate * align, align, bits) + extra)
data = ck(b'data', b'\0' * 44100)
W = {
 'pcm_3ch.wav': riff([fmt(1, 3, 22050, 6, 16), data]),
 'pcm_6ch.wav': riff([fmt(1, 6, 22050, 12, 16), data]),
 'pcm_rate0.wav': riff([fmt(1, 1, 0, 2, 16), data]),
 'pcm_bits12.wav': riff([fmt(1, 1, 22050, 2, 12), data]),
 'pcm_bits32.wav': riff([fmt(1, 1, 22050, 4, 32), data]),
 'adpcm_bits3.wav': riff([fmt(0x11, 1, 22050, 512, 3, struct.pack('<HH', 2, 1017)), data]),
 'adpcm_3ch.wav': riff([fmt(0x11, 3, 22050, 1536, 4, struct.pack('<HH', 2, 1017)), data]),
 'adpcm_align4.wav': riff([fmt(0x11, 1, 22050, 4, 4, struct.pack('<HH', 2, 1)), data]),
 'nowave.wav': riff([fmt(1, 1, 22050, 2, 16), data], form=b'XXXX'),
 'fmt_after_data.wav': riff([data, fmt(1, 1, 22050, 2, 16)]),
 'no_data.wav': riff([fmt(1, 1, 22050, 2, 16)]),
 'data_zero.wav': riff([fmt(1, 1, 22050, 2, 16), ck(b'data', b'')]),
 'riff_size_wrong.wav': b'RIFF' + struct.pack('<I', 12) + riff([fmt(1, 1, 22050, 2, 16), data])[8:],
 'fact_before_fmt.wav': riff([ck(b'fact', b'\0\0\0\0'), fmt(1, 1, 22050, 2, 16), data]),
 'wav_named.mp3': riff([fmt(1, 1, 22050, 2, 16), data]),
 'pcm_extensible.wav': riff([ck(b'fmt ', struct.pack('<HHIIHHHHI', 0xFFFE, 1, 22050, 44100, 2, 16, 22, 16, 4) + b'\x01\x00\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71'), data]),
 'pcm_fmt18.wav': riff([fmt(1, 1, 22050, 2, 16, b'\0\0'), data]),
}
for n, d in W.items(): open(os.path.join(out, n), 'wb').write(d)
h = struct.pack('>I', (0x7FF << 21) | (3 << 19) | (1 << 17) | (1 << 16) | (9 << 12) | (0 << 10) | (1 << 6))
open(os.path.join(out, 'mp3_named.wav'), 'wb').write((h + b'\0' * 413) * 50)
open(os.path.join(out, 'mp3_upper.MP3'), 'wb').write((h + b'\0' * 413) * 50)
print('ok')
