/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered contributors
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// FILE: AudioFileFormat.cpp //////////////////////////////////////////////////////////////////////
// 0 Hour Remastered (Phase 5 chunk 3): see AudioFileFormat.h. No engine dependency (compiled alone by the table test).

#include "OpenALAudioDevice/AudioFileFormat.h"

#include <string.h>

namespace AudioFileFormat
{

//-------------------------------------------------------------------------------------------------
size_t MemoryReader::readAt(uint64_t offset, void *dest, size_t bytes)
{
	if (offset >= m_size)
		return 0;
	size_t n = (size_t)(m_size - offset);
	if (n > bytes)
		n = bytes;
	memcpy(dest, m_data + offset, n);
	return n;
}

static inline uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static int bitLength(uint64_t v)
{
	int n = 0;
	while (v) {
		++n;
		v >>= 1;
	}
	return n;
}

// Round a non-negative integer to 24 significant bits, ties to even (x87 precision control PC_24, round to nearest).
static uint64_t round24(uint64_t v)
{
	const int bits = bitLength(v);
	if (bits <= 24)
		return v;
	const int shift = bits - 24;
	uint64_t m = v >> shift;
	const uint64_t rem = v & ((1ull << shift) - 1);
	const uint64_t half = 1ull << (shift - 1);
	if (rem > half || (rem == half && (m & 1)))
		++m;
	return m << shift; // m may have become 2^24; the value is still exact
}

//-------------------------------------------------------------------------------------------------
int32_t milesMilliseconds(uint64_t length, uint32_t bytesPerSecond)
{
	if (bytesPerSecond == 0) {
		// Measured: Miles reports 1 ms for a PCM file whose rate is 0 (x87 division by zero, masked).
		return length ? 1 : 0;
	}
	if (length == 0)
		return 0;

	// P = round24(L * 1000): exact integer (L < 2^32, so P < 2^43).
	const uint64_t P = round24(length * 1000ull);
	const uint64_t B = bytesPerSecond;

	// Q = round24(P / B) = q * 2^e with 2^23 <= q < 2^24, rounded to nearest, ties to even.
	// num(e)/den(e) = P / (B * 2^e); every intermediate stays below 2^58.
	int e = bitLength(P) - bitLength(B) - 23;
	uint64_t q = 0, r = 0, den = 0;
	for (int guard = 0; guard < 8; ++guard) {
		uint64_t num;
		if (e >= 0) {
			num = P;
			den = B << e;
		} else {
			num = P << (-e);
			den = B;
		}
		q = num / den;
		r = num % den;
		if (q >= (1ull << 24)) {
			++e;
			continue;
		}
		if (q < (1ull << 23)) {
			--e;
			continue;
		}
		break;
	}
	// Round the quotient to nearest, ties to even.
	if (2 * r > den || (2 * r == den && (q & 1)))
		++q;
	if (q == (1ull << 24)) {
		q >>= 1;
		++e;
	}

	// fistp: round q * 2^e to an integer, ties to even.
	uint64_t result;
	if (e >= 0) {
		result = q << e;
	} else {
		const int s = -e;
		if (s >= 40)
			return 0; // below 2^-16: rounds to 0
		const uint64_t ip = q >> s;
		const uint64_t frac = q & ((1ull << s) - 1);
		const uint64_t half = 1ull << (s - 1);
		result = ip;
		if (frac > half || (frac == half && (ip & 1)))
			++result;
	}
	if (result > 0x7FFFFFFFull)
		return (int32_t)0x80000000; // fistp's "integer indefinite"; no real file comes near
	return (int32_t)result;
}

//-------------------------------------------------------------------------------------------------
bool parseWav(ByteReader &reader, WavInfo &info)
{
	memset(&info, 0, sizeof(info));
	uint8_t head[12];
	if (reader.readAt(0, head, 12) != 12)
		return false;
	if (memcmp(head, "RIFF", 4) != 0 || memcmp(head + 8, "WAVE", 4) != 0)
		return false; // the RIFF size itself is ignored (measured)

	const uint64_t fileSize = reader.size();
	uint64_t pos = 12;
	bool haveFmt = false;
	while (pos + 8 <= fileSize) {
		uint8_t ck[8];
		if (reader.readAt(pos, ck, 8) != 8)
			return false;
		const uint32_t ckSize = le32(ck + 4);
		if (memcmp(ck, "fmt ", 4) == 0) {
			uint8_t f[16];
			if (ckSize < 16 || reader.readAt(pos + 8, f, 16) != 16)
				return false;
			info.format = le16(f + 0);
			info.channels = le16(f + 2);
			info.rate = le32(f + 4);
			info.blockAlign = le16(f + 12);
			info.bits = le16(f + 14);
			haveFmt = true;
		} else if (memcmp(ck, "fact", 4) == 0 && ckSize >= 4) {
			uint8_t f[4];
			if (reader.readAt(pos + 8, f, 4) == 4) {
				info.factSamples = le32(f);
				info.hasFact = true;
			}
		} else if (memcmp(ck, "data", 4) == 0) {
			if (!haveFmt)
				return false; // measured: a data chunk before fmt fails
			info.dataOffset = pos + 8;
			info.dataLength = ckSize;
			break;
		}
		pos += 8 + (uint64_t)ckSize + (ckSize & 1);
	}
	if (!haveFmt || info.dataOffset == 0)
		return false;

	info.stereo = info.channels == 2;
	const uint32_t c = info.stereo ? 2 : 1;
	if (info.format == WAVE_FORMAT_PCM_) {
		if (info.bits != 8 && info.bits != 16)
			return false;
	} else if (info.format == WAVE_FORMAT_IMA_ADPCM_) {
		if (info.bits != 4)
			return false;
		if (info.blockAlign < 4 * c)
			return false;
		info.samplesPerBlock = (uint32_t)(info.blockAlign - 4 * c) * 8 / (4 * c) + 1;
	} else {
		return false;
	}
	return true;
}

//-------------------------------------------------------------------------------------------------
static bool hasMp3Extension(const char *name)
{
	if (!name)
		return false;
	size_t n = strlen(name);
	if (n < 4)
		return false;
	const char *e = name + n - 4;
	return e[0] == '.' && (e[1] | 0x20) == 'm' && (e[2] | 0x20) == 'p' && e[3] == '3';
}

static const int s_mp3BitrateV1[16] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
static const int s_mp3BitrateV2[16] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
static const int s_mp3RateV1[3] = { 44100, 48000, 32000 };
static const int s_mp3RateV2[3] = { 22050, 24000, 16000 };
static const int s_mp3RateV25[3] = { 11025, 12000, 8000 };

//-------------------------------------------------------------------------------------------------
bool parseMp3Header(const uint8_t *h, Mp3Header &out)
{
	if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0)
		return false;
	const int ver = (h[1] >> 3) & 3;   // 0 = 2.5, 1 = reserved, 2 = MPEG-2, 3 = MPEG-1
	const int layer = (h[1] >> 1) & 3; // 1 = layer III
	const int bri = (h[2] >> 4) & 15;
	const int sri = (h[2] >> 2) & 3;
	if (ver == 1 || layer != 1 || bri == 15 || sri == 3)
		return false;
	const bool mpeg1 = ver == 3;
	out.version = mpeg1 ? 1 : (ver == 2 ? 2 : 25);
	out.bitrateKbps = mpeg1 ? s_mp3BitrateV1[bri] : s_mp3BitrateV2[bri];
	out.sampleRate = mpeg1 ? s_mp3RateV1[sri] : (ver == 2 ? s_mp3RateV2[sri] : s_mp3RateV25[sri]);
	out.channels = ((h[3] >> 6) & 3) == 3 ? 1 : 2;
	out.samplesPerFrame = mpeg1 ? 1152 : 576;
	out.crc = (h[1] & 1) == 0;
	const int pad = (h[2] >> 1) & 1;
	out.frameBytes = out.bitrateKbps ? (mpeg1 ? 144000 : 72000) * out.bitrateKbps / out.sampleRate + pad : 0;
	return true;
}

// Miles' reading of a candidate header: only the version bit 19 picks MPEG-1 (measured: version "01" is read as MPEG-1).
static bool milesMp3Candidate(const uint8_t *buf, size_t avail, Mp3Header &out, bool &fail)
{
	fail = false;
	const uint8_t *h = buf;
	if (avail < 4 || h[0] != 0xFF || (h[1] & 0xE0) != 0xE0)
		return false;
	const int layer = (h[1] >> 1) & 3;
	const int bri = (h[2] >> 4) & 15;
	const int sri = (h[2] >> 2) & 3;
	if (layer != 1 || bri == 15 || sri == 3)
		return false;
	const bool mpeg1 = (h[1] & 0x08) != 0;
	const bool mpeg2 = !mpeg1 && (h[1] & 0x10) != 0;
	const bool mono = ((h[3] >> 6) & 3) == 3;
	// Header + side information must be in the bytes read (measured with MPEG-1 stereo and MPEG-2 mono; the CRC
	// word is counted too, as a decoder reads it first).
	size_t need = 4 + (mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17));
	if ((h[1] & 1) == 0)
		need += 2;
	if (avail < need)
		return false;
	out.version = mpeg1 ? 1 : (mpeg2 ? 2 : 25);
	out.bitrateKbps = mpeg1 ? s_mp3BitrateV1[bri] : s_mp3BitrateV2[bri];
	out.sampleRate = mpeg1 ? s_mp3RateV1[sri] : (mpeg2 ? s_mp3RateV2[sri] : s_mp3RateV25[sri]);
	out.channels = mono ? 1 : 2;
	out.samplesPerFrame = mpeg1 ? 1152 : 576;
	out.crc = (h[1] & 1) == 0;
	out.frameBytes = out.bitrateKbps ? (mpeg1 ? 144000 : 72000) * out.bitrateKbps / out.sampleRate + ((h[2] >> 1) & 1) : 0;
	if (out.bitrateKbps == 0)
		fail = true; // measured: a free-format header found by the scan fails the whole file
	return true;
}

static bool scanMilesWindow(ByteReader &reader, uint64_t base, uint64_t &offset, Mp3Header &header, bool &fail)
{
	enum { WINDOW = 4096 };
	uint8_t buf[WINDOW];
	const size_t n = reader.readAt(base, buf, WINDOW);
	fail = false;
	for (size_t p = 0; p + 4 <= n; ++p) {
		if (milesMp3Candidate(buf + p, n - p, header, fail)) {
			offset = base + p;
			return true;
		}
	}
	return false;
}

//-------------------------------------------------------------------------------------------------
bool findMilesFirstMp3Frame(ByteReader &reader, uint64_t &offset, Mp3Header &header)
{
	bool fail = false;
	if (scanMilesWindow(reader, 0, offset, header, fail))
		return !fail;

	// Nothing in the first window: skip one ID3v2 tag at the very start and look once more.
	uint8_t id3[10];
	if (reader.readAt(0, id3, 10) != 10 || memcmp(id3, "ID3", 3) != 0)
		return false;
	uint64_t tagEnd = 10 + (((uint64_t)(id3[6] & 0x7F) << 21) | ((uint64_t)(id3[7] & 0x7F) << 14) | ((uint64_t)(id3[8] & 0x7F) << 7) | (uint64_t)(id3[9] & 0x7F));
	if (id3[3] >= 4 && (id3[5] & 0x10))
		tagEnd += 10; // ID3v2.4 footer (cannot be told apart by measurement: a footer never looks like a frame)
	if (scanMilesWindow(reader, tagEnd, offset, header, fail))
		return !fail;
	return false;
}

//-------------------------------------------------------------------------------------------------
bool milesLengthMS(const char *fileName, ByteReader &reader, int32_t &lengthMS)
{
	lengthMS = 0;
	if (hasMp3Extension(fileName)) {
		uint64_t offset;
		Mp3Header header;
		if (!findMilesFirstMp3Frame(reader, offset, header))
			return false;
		lengthMS = milesMilliseconds(reader.size(), (uint32_t)header.bitrateKbps * 125u);
		return true;
	}

	WavInfo info;
	if (!parseWav(reader, info))
		return false;
	const uint32_t c = info.stereo ? 2 : 1;
	uint32_t unit, bytesPerSecond;
	if (info.format == WAVE_FORMAT_PCM_) {
		unit = (uint32_t)info.bits / 8 * c;
		bytesPerSecond = info.rate * unit;
	} else {
		unit = 4 * c;
		bytesPerSecond = (uint32_t)((uint64_t)info.rate * info.blockAlign / info.samplesPerBlock);
	}
	const uint64_t length = info.dataLength - info.dataLength % unit;
	lengthMS = milesMilliseconds(length, bytesPerSecond);
	return true;
}

//-------------------------------------------------------------------------------------------------
// IMA ADPCM
//-------------------------------------------------------------------------------------------------
static const int16_t s_imaStep[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
	130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
	1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
	7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
static const int8_t s_imaIndex[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

struct ImaState
{
	int predictor;
	int index;
};

static inline int16_t imaStep(ImaState &s, int nibble)
{
	const int step = s_imaStep[s.index];
	int diff = step >> 3;
	if (nibble & 1)
		diff += step >> 2;
	if (nibble & 2)
		diff += step >> 1;
	if (nibble & 4)
		diff += step;
	if (nibble & 8)
		s.predictor -= diff;
	else
		s.predictor += diff;
	if (s.predictor > 32767)
		s.predictor = 32767;
	else if (s.predictor < -32768)
		s.predictor = -32768;
	s.index += s_imaIndex[nibble];
	if (s.index < 0)
		s.index = 0;
	else if (s.index > 88)
		s.index = 88;
	return (int16_t)s.predictor;
}

//-------------------------------------------------------------------------------------------------
uint32_t imaAdpcmOutputFrames(const WavInfo &info, uint32_t dataBytes)
{
	// Measured against AIL_decompress_ADPCM: the fact chunk's count when there is one (every file of the game has
	// one), else whole blocks, a partial last block counting as a whole one.
	if (info.hasFact)
		return info.factSamples;
	const uint32_t blocks = dataBytes / info.blockAlign + (dataBytes % info.blockAlign ? 1 : 0);
	return blocks * info.samplesPerBlock;
}

//-------------------------------------------------------------------------------------------------
uint32_t imaAdpcmDecode(const WavInfo &info, const uint8_t *data, uint32_t dataBytes, int16_t *out, uint32_t outFrames)
{
	const uint32_t c = info.stereo ? 2 : 1;
	const uint32_t align = info.blockAlign;
	uint32_t written = 0;
	uint32_t pos = 0;
	uint8_t partial[65536];
	while (written < outFrames && pos < dataBytes) {
		const uint8_t *b = data + pos;
		if (dataBytes - pos < align) {
			// A partial last block decodes as if the missing bytes were zero.
			if (align > sizeof(partial))
				break;
			memset(partial, 0, align);
			memcpy(partial, b, dataBytes - pos);
			b = partial;
		}
		ImaState st[2];
		for (uint32_t ch = 0; ch < c; ++ch) {
			st[ch].predictor = (int16_t)le16(b + ch * 4);
			st[ch].index = b[ch * 4 + 2];
			if (st[ch].index > 88)
				st[ch].index = 88;
			out[written * c + ch] = (int16_t)st[ch].predictor;
		}
		++written;
		const uint8_t *d = b + 4 * c;
		const uint32_t payload = align - 4 * c;
		if (c == 1) {
			for (uint32_t i = 0; i < payload && written < outFrames; ++i) {
				out[written++] = imaStep(st[0], d[i] & 15);
				if (written < outFrames)
					out[written++] = imaStep(st[0], d[i] >> 4);
			}
		} else {
			// Stereo: groups of 4 bytes (8 samples) per channel, alternating.
			const uint32_t groups = payload / 8;
			for (uint32_t g = 0; g < groups && written < outFrames; ++g) {
				int16_t tmp[2][8];
				for (uint32_t ch = 0; ch < 2; ++ch) {
					const uint8_t *q = d + g * 8 + ch * 4;
					for (int k = 0; k < 4; ++k) {
						tmp[ch][k * 2] = imaStep(st[ch], q[k] & 15);
						tmp[ch][k * 2 + 1] = imaStep(st[ch], q[k] >> 4);
					}
				}
				for (int k = 0; k < 8 && written < outFrames; ++k) {
					out[written * 2] = tmp[0][k];
					out[written * 2 + 1] = tmp[1][k];
					++written;
				}
			}
		}
		pos += align;
	}
	// Anything the data did not cover (a fact count longer than the data) is silence.
	for (uint32_t i = written * c; i < outFrames * c; ++i)
		out[i] = 0;
	return written;
}

//-------------------------------------------------------------------------------------------------
void writePcmWavHeader(uint8_t *h, uint32_t rate, uint16_t channels, uint32_t dataBytes)
{
	const uint16_t align = (uint16_t)(channels * 2);
	const uint32_t avg = rate * align;
	const uint32_t riff = 36 + dataBytes;
	memcpy(h, "RIFF", 4);
	h[4] = (uint8_t)riff; h[5] = (uint8_t)(riff >> 8); h[6] = (uint8_t)(riff >> 16); h[7] = (uint8_t)(riff >> 24);
	memcpy(h + 8, "WAVEfmt ", 8);
	h[16] = 16; h[17] = h[18] = h[19] = 0;
	h[20] = 1; h[21] = 0;
	h[22] = (uint8_t)channels; h[23] = (uint8_t)(channels >> 8);
	h[24] = (uint8_t)rate; h[25] = (uint8_t)(rate >> 8); h[26] = (uint8_t)(rate >> 16); h[27] = (uint8_t)(rate >> 24);
	h[28] = (uint8_t)avg; h[29] = (uint8_t)(avg >> 8); h[30] = (uint8_t)(avg >> 16); h[31] = (uint8_t)(avg >> 24);
	h[32] = (uint8_t)align; h[33] = (uint8_t)(align >> 8);
	h[34] = 16; h[35] = 0;
	memcpy(h + 36, "data", 4);
	h[40] = (uint8_t)dataBytes; h[41] = (uint8_t)(dataBytes >> 8); h[42] = (uint8_t)(dataBytes >> 16); h[43] = (uint8_t)(dataBytes >> 24);
}

} // namespace AudioFileFormat
