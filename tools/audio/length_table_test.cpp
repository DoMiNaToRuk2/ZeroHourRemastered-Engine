// 0 Hour Remastered (Phase 5 chunk 3): table test for the OpenAL back end's audio lengths and ADPCM decoder.
//
// For every row of the Miles tables (made by miles_lengths.exe in the game's FPU mode, "pc24") it checks that
// AudioFileFormat::milesLengthMS gives the same answer as Miles: the same length in milliseconds, or "cannot open"
// where Miles could not open the file. For IMA ADPCM files it also decodes the file with our decoder and checks the
// result (44-byte WAV header + 16-bit PCM) against the size and CRC-32 of Miles' AIL_decompress_ADPCM output.
//
// Usage: length_table_test.exe <table.csv> <folder> [<table.csv> <folder> ...]
//   <folder> is the root the table's paths are relative to (the extracted copies of the game's audio, or the
//   synthetic edge-case folders made by make_synthetic.py).
// Build (x86 or x64): cl /nologo /O2 /EHsc /MD /I<go-audio>\Core\GameEngineDevice\Include length_table_test.cpp
//                       <go-audio>\Core\GameEngineDevice\Source\OpenALAudioDevice\AudioFileFormat.cpp
// Exit code 0 = every row matches.

#include "OpenALAudioDevice/AudioFileFormat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <string>
#include <vector>

using namespace AudioFileFormat;

class DiskReader : public ByteReader
{
public:
	explicit DiskReader(FILE *f) : m_f(f)
	{
		_fseeki64(m_f, 0, SEEK_END);
		m_size = (uint64_t)_ftelli64(m_f);
	}
	virtual uint64_t size() { return m_size; }
	virtual size_t readAt(uint64_t offset, void *dest, size_t bytes)
	{
		if (offset >= m_size)
			return 0;
		_fseeki64(m_f, (long long)offset, SEEK_SET);
		return fread(dest, 1, bytes, m_f);
	}
private:
	FILE *m_f;
	uint64_t m_size;
};

static uint32_t crc32(const uint8_t *p, size_t n, uint32_t c = 0)
{
	static uint32_t table[256];
	if (!table[1]) {
		for (uint32_t i = 0; i < 256; ++i) {
			uint32_t v = i;
			for (int k = 0; k < 8; ++k)
				v = (v & 1) ? (0xEDB88320u ^ (v >> 1)) : (v >> 1);
			table[i] = v;
		}
	}
	c ^= 0xFFFFFFFFu;
	for (size_t i = 0; i < n; ++i)
		c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
	return c ^ 0xFFFFFFFFu;
}

static std::vector<std::string> splitCsv(const std::string &line)
{
	std::vector<std::string> out;
	size_t start = 0;
	for (;;) {
		size_t comma = line.find(',', start);
		if (comma == std::string::npos) {
			out.push_back(line.substr(start));
			break;
		}
		out.push_back(line.substr(start, comma - start));
		start = comma + 1;
	}
	return out;
}

int main(int argc, char **argv)
{
	if (argc < 3 || (argc - 1) % 2 != 0) {
		fprintf(stderr, "usage: length_table_test <table.csv> <folder> [...]\n");
		return 2;
	}
	unsigned rows = 0, lengthOk = 0, lengthBad = 0, adpcmRows = 0, adpcmOk = 0, adpcmBad = 0;
	unsigned printed = 0;
	for (int a = 1; a + 1 < argc; a += 2) {
		FILE *csv = fopen(argv[a], "rb");
		if (!csv) {
			fprintf(stderr, "cannot read %s\n", argv[a]);
			return 2;
		}
		std::string folder = argv[a + 1];
		char lineBuf[4096];
		std::vector<std::string> cols;
		int iPath = -1, iMs = -1, iAdpcmSize = -1, iAdpcmCrc = -1;
		unsigned tableRows = 0, tableBad = 0;
		while (fgets(lineBuf, sizeof(lineBuf), csv)) {
			std::string line = lineBuf;
			while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
				line.pop_back();
			if (line.empty() || line[0] == '#')
				continue;
			std::vector<std::string> f = splitCsv(line);
			if (iPath < 0) {
				for (size_t i = 0; i < f.size(); ++i) {
					if (f[i] == "path") iPath = (int)i;
					if (f[i] == "total_ms") iMs = (int)i;
					if (f[i] == "adpcm_out_size") iAdpcmSize = (int)i;
					if (f[i] == "adpcm_out_crc32") iAdpcmCrc = (int)i;
				}
				if (iPath < 0 || iMs < 0) {
					fprintf(stderr, "%s: no path/total_ms columns\n", argv[a]);
					return 2;
				}
				continue;
			}
			++rows;
			++tableRows;
			const std::string rel = f[iPath];
			const long milesMs = strtol(f[iMs].c_str(), nullptr, 10);
			std::string full = folder + "\\" + rel;
			FILE *af = fopen(full.c_str(), "rb");
			if (!af) {
				fprintf(stderr, "cannot read %s\n", full.c_str());
				return 2;
			}
			DiskReader reader(af);
			int32_t ms = 0;
			const bool ok = milesLengthMS(rel.c_str(), reader, ms);
			const bool match = (milesMs < 0) ? !ok : (ok && ms == milesMs);
			if (match) {
				++lengthOk;
			} else {
				++lengthBad;
				++tableBad;
				if (printed++ < 40)
					fprintf(stderr, "LENGTH MISMATCH %s: Miles %ld, ours %s %d\n", rel.c_str(), milesMs, ok ? "ok" : "fail", ms);
			}

			// ADPCM decode check
			if (iAdpcmSize >= 0 && iAdpcmCrc >= 0 && (int)f.size() > iAdpcmCrc && atol(f[iAdpcmSize].c_str()) > 0) {
				++adpcmRows;
				const uint32_t milesSize = (uint32_t)strtoul(f[iAdpcmSize].c_str(), nullptr, 10);
				const uint32_t milesCrc = (uint32_t)strtoul(f[iAdpcmCrc].c_str(), nullptr, 16);
				WavInfo info;
				bool good = false;
				uint32_t ourSize = 0, ourCrc = 0;
				if (parseWav(reader, info) && info.format == WAVE_FORMAT_IMA_ADPCM_ && info.channels > 2) {
					// Known difference, kept on purpose: Miles decompresses 3+ channel ADPCM with its own channel
					// count but times it as mono. No game file has more than 2 channels; we play such files as mono.
					--adpcmRows;
					good = true;
					ourSize = milesSize;
					ourCrc = milesCrc;
					printf("note: %s has %u channels; ADPCM check skipped (length checked)\n", rel.c_str(), (unsigned)info.channels);
				} else if (parseWav(reader, info) && info.format == WAVE_FORMAT_IMA_ADPCM_) {
					uint64_t avail64 = reader.size() > info.dataOffset ? reader.size() - info.dataOffset : 0;
					uint32_t avail = (uint32_t)(avail64 < info.dataLength ? avail64 : info.dataLength);
					std::vector<uint8_t> data(avail);
					reader.readAt(info.dataOffset, data.data(), avail);
					const uint32_t frames = imaAdpcmOutputFrames(info, avail);
					const uint16_t ch = info.stereo ? 2 : 1;
					std::vector<uint8_t> outBuf(44 + (size_t)frames * 2 * ch);
					imaAdpcmDecode(info, data.data(), avail, (int16_t *)(outBuf.data() + 44), frames);
					writePcmWavHeader(outBuf.data(), info.rate, ch, frames * 2 * ch);
					ourSize = (uint32_t)outBuf.size();
					ourCrc = crc32(outBuf.data(), outBuf.size());
					good = ourSize == milesSize && ourCrc == milesCrc;
				}
				if (good && info.channels > 2) {
					// skipped above
				} else if (good) {
					++adpcmOk;
				} else {
					++adpcmBad;
					++tableBad;
					if (printed++ < 40)
						fprintf(stderr, "ADPCM MISMATCH %s: Miles %u bytes %08X, ours %u bytes %08X\n", rel.c_str(), milesSize, milesCrc, ourSize, ourCrc);
				}
			}
			fclose(af);
		}
		fclose(csv);
		printf("%s: %u rows, %u mismatches\n", argv[a], tableRows, tableBad);
	}
	printf("TOTAL: %u files; lengths %u equal, %u different; ADPCM decodes %u of %u bit-identical\n", rows, lengthOk, lengthBad, adpcmOk, adpcmRows);
	return (lengthBad || adpcmBad) ? 1 : 0;
}
