# Third round: which MP3 header fields does Miles check while scanning for the first frame?
# Each file = 10 zero bytes + one candidate header (4 bytes) + 30 bytes of 0x11 + 50 real MPEG-1 L3 128k frames.
# If Miles accepts the candidate, the length uses the candidate's bitrate; if it skips it, 128k; if it rejects the file, -1.
import struct, os, sys
out = sys.argv[1]
os.makedirs(out, exist_ok=True)

def hdr(sync=0x7FF, ver=3, layer=1, prot=1, bri=14, sri=0, pad=0, priv=0, mode=1, ext=0, copy=0, orig=0, emph=0):
    h = (sync << 21) | (ver << 19) | (layer << 17) | (prot << 16) | (bri << 12) | (sri << 10) | (pad << 9) | (priv << 8) | (mode << 6) | (ext << 4) | (copy << 3) | (orig << 2) | emph
    return struct.pack('>I', h)

real = hdr(bri=9) + b'\0' * 413   # 128k 44.1k MPEG1 L3, 417 bytes
tail = real * 50
cases = {
    'c_valid320': hdr(),
    'c_ver_reserved': hdr(ver=1),
    'c_mpeg2_l3_160': hdr(ver=2, bri=14),        # MPEG2 index 14 -> 160k
    'c_mpeg25_l3_160': hdr(ver=0, bri=14),
    'c_layer_reserved': hdr(layer=0),
    'c_layer2': hdr(layer=2),
    'c_layer1': hdr(layer=3),
    'c_bri0_free': hdr(bri=0),
    'c_bri15_bad': hdr(bri=15),
    'c_sri3_bad': hdr(sri=3),
    'c_sri1_48k': hdr(sri=1),
    'c_emph2_reserved': hdr(emph=2),
    'c_sync11only': struct.pack('>I', (0x7FF << 21) | (3 << 19) | (1 << 17) | (1 << 16) | (14 << 12))[:2] + b'\x00\x00',  # FFFB 0000 -> bitrate 0?
    'c_sync_ff_only': b'\xff',
    'c_sync_ffe0': b'\xff\xe0\x00\x00',
    'c_crc_prot0': hdr(prot=0),
    'c_mono320': hdr(mode=3),
}
for name, cand in cases.items():
    with open(os.path.join(out, name + '.mp3'), 'wb') as f:
        f.write(b'\0' * 10 + cand + b'\x11' * 30 + tail)
# a leading lone 0xFF right before the real frames (FF FF FB ...)
with open(os.path.join(out, 'c_lone_ff.mp3'), 'wb') as f:
    f.write(b'\xff' + tail)
# valid-looking candidate whose "next frame" is garbage (does Miles check the following frame?)
with open(os.path.join(out, 'c_valid320_nonext.mp3'), 'wb') as f:
    f.write(hdr() + b'\x11' * 2000 + tail)
# a 'TAG' or 'ID3' only at the end, data all zeros except frames far away (> 64 KB in): does Miles give up scanning?
for k in (4096, 65536, 131072, 1048576):
    with open(os.path.join(out, 'c_far_%d.mp3' % k), 'wb') as f:
        f.write(b'\0' * k + tail)
print('ok')
