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

// FILE: AudioFileFormat.h ////////////////////////////////////////////////////////////////////////
// 0 Hour Remastered (Phase 5 chunk 3): the audio file knowledge the OpenAL Soft back end needs, written for this
// project (no third-party code): WAV parsing, the IMA ADPCM decoder, MP3 frame headers, and the length in
// milliseconds exactly as Miles reports it.
//
// The length matters for the simulation: the script conditions "speech/audio has completed" turn it into a number
// of logic frames (ScriptEngine -> AudioManager::getAudioLengthMS -> getFileLengthMS), so it must equal what
// MilesAudioManager::getFileLengthMS returns (AIL_open_stream + AIL_stream_ms_position) for every file, to the
// millisecond. The rules below were measured from Miles 6 (the mss32.dll the game ships) with
// tools/audio/miles_lengths.cpp on every audio file of the game and on edge-case files made to separate the
// possible formulas (docs in tools/audio/README.md):
//
//   WAV  (any extension but .mp3): "RIFF" .... "WAVE", chunks walked from byte 12; a "data" chunk before "fmt " fails.
//        PCM (format 1, 8 or 16 bits): bytes/second B = rate * bits/8 * (channels == 2 ? 2 : 1).
//        IMA ADPCM (format 0x11, 4 bits): c = (channels == 2 ? 2 : 1), samples per block
//        spb = (blockAlign - 4c) * 8 / (4c) + 1, B = rate * blockAlign / spb (integer divisions). The header's
//        nAvgBytesPerSec and samples-per-block fields are ignored.
//        L = the data chunk's size from its header (even when the file is shorter), cut down to a whole number of
//        units (PCM: bits/8 * c bytes; ADPCM: 4c bytes). Anything else (24/32-bit PCM, float, extensible,
//        MP3-in-WAV...) fails.
//   MP3  (.mp3, any case): the file size S and the bit rate of the first frame header Miles finds (below);
//        B = kbps * 125. Miles scans the first 4096 bytes; if it finds nothing and the file starts with an ID3v2
//        tag, it skips that one tag and scans 4096 bytes from there. A candidate is 0xFF, 0xE? with layer III,
//        bit rate index != 15 and sample rate index != 3, and the header plus side information
//        (MPEG-1: 17 mono / 32 otherwise; MPEG-2/2.5: 9 / 17 bytes) must fit in the bytes read. Bit rate index 0
//        (free format) fails the file. The version bit 19 alone picks the MPEG-1 table.
//   ms   = the x87 sequence fild L; fmul 1000; fidiv B; fistp under the game's FPU mode (setFPMode: 24-bit
//        precision, round to nearest even), i.e. round24(round24(L * 1000) / B) rounded to the nearest integer,
//        ties to even. Emulated here with integers, so it gives the same result on x86 and x64 whatever the FPU
//        mode is. (Under the default 53-bit mode Miles gives a different result in rare cases; the game runs in
//        24-bit mode when scripts ask, and no file of the game differs between the two modes.)
//   A file Miles cannot open gives "no length" (the game then uses 0).
//
// Everything here is plain C++ with no engine dependency, so the table test (tools/audio/length_table_test.cpp)
// compiles it on its own.

#pragma once

#include <stdint.h>
#include <stddef.h>

namespace AudioFileFormat
{

/// Random-access byte source (a File from TheFileSystem in the game, a disk file in the tests).
class ByteReader
{
public:
	virtual ~ByteReader() {}
	virtual uint64_t size() = 0;
	/// Reads up to `bytes` bytes at `offset`; returns how many were read (fewer at the end of the data).
	virtual size_t readAt(uint64_t offset, void *dest, size_t bytes) = 0;
};

/// A ByteReader over memory the caller owns.
class MemoryReader : public ByteReader
{
public:
	MemoryReader(const void *data, size_t size) : m_data((const uint8_t *)data), m_size(size) {}
	virtual uint64_t size() { return m_size; }
	virtual size_t readAt(uint64_t offset, void *dest, size_t bytes);
private:
	const uint8_t *m_data;
	size_t m_size;
};

enum
{
	WAVE_FORMAT_PCM_ = 1,
	WAVE_FORMAT_IMA_ADPCM_ = 0x11,
};

struct WavInfo
{
	uint16_t format;          ///< 1 = PCM, 0x11 = IMA ADPCM
	uint16_t channels;        ///< as in the header
	uint32_t rate;
	uint16_t bits;
	uint16_t blockAlign;
	uint32_t samplesPerBlock; ///< ADPCM: from the block size, as Miles (the header field is ignored)
	uint64_t dataOffset;      ///< where the data chunk's bytes start
	uint32_t dataLength;      ///< the data chunk size from its header (may exceed the file)
	uint32_t factSamples;     ///< the "fact" chunk's sample count, if any
	bool hasFact;
	bool stereo;              ///< channels == 2 (Miles plays anything else as mono)
};

/// Parses a RIFF WAVE header the way Miles does. Returns false where Miles fails to open the file.
bool parseWav(ByteReader &reader, WavInfo &info);

/// Miles-compatible length. Returns false if Miles cannot open the file (the game then gets 0 ms).
/// `fileName` only decides MP3 (".mp3", any case) or WAV (anything else), as Miles does.
bool milesLengthMS(const char *fileName, ByteReader &reader, int32_t &lengthMS);

/// The arithmetic part: round_even(round24(round24(L * 1000) / B)), with Miles' result for B == 0.
int32_t milesMilliseconds(uint64_t length, uint32_t bytesPerSecond);

// --- MP3 frame headers ---------------------------------------------------------------------------

struct Mp3Header
{
	int version;        ///< 1 = MPEG-1, 2 = MPEG-2, 25 = MPEG-2.5
	int bitrateKbps;    ///< 0 = free format
	int sampleRate;
	int channels;       ///< 1 or 2
	int samplesPerFrame;///< 1152 (MPEG-1) or 576
	int frameBytes;     ///< whole frame including the header (0 for free format)
	bool crc;
};

/// Decodes a 4-byte layer III frame header (as a decoder would, with the real version table).
bool parseMp3Header(const uint8_t *h, Mp3Header &out);

/// Finds the first frame the way Miles does (see the header comment). Returns false where Miles fails.
/// offset = file offset of that header; header = its fields as Miles reads them (bit rate from the version bit).
bool findMilesFirstMp3Frame(ByteReader &reader, uint64_t &offset, Mp3Header &header);

// --- IMA ADPCM -------------------------------------------------------------------------------------

/// Number of sample frames Miles' AIL_decompress_ADPCM produces for this file.
uint32_t imaAdpcmOutputFrames(const WavInfo &info, uint32_t dataBytesAvailable);

/// Decodes IMA ADPCM (Microsoft block layout) to interleaved 16-bit PCM. `out` holds
/// imaAdpcmOutputFrames(...) * (stereo ? 2 : 1) samples. Returns the frames written.
uint32_t imaAdpcmDecode(const WavInfo &info, const uint8_t *data, uint32_t dataBytes, int16_t *out, uint32_t outFrames);

/// Writes the canonical 44-byte WAV header Miles puts in front of decompressed ADPCM (PCM, 16 bits).
void writePcmWavHeader(uint8_t *dest44, uint32_t rate, uint16_t channels, uint32_t dataBytes);

} // namespace AudioFileFormat
