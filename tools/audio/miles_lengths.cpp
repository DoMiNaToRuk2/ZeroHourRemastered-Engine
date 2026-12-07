// 0 Hour Remastered (Phase 5 chunk 3): records what Miles reports for every audio file, so the OpenAL back end can be
// made to report exactly the same lengths (they reach game logic and the CRC through the "speech/audio complete" script
// conditions: ScriptEngine -> AudioManager::getAudioLengthMS -> getFileLengthMS).
//
// 32-bit only (Miles is 32-bit). It loads mss32.dll (and MSS\*.asi for MP3) from its working folder at run time, so it
// needs no Miles import library and links nothing of Miles at build time.
//
// It does exactly what MilesAudioManager does: AIL_startup, AIL_quick_startup with the game's AudioSettings.ini values
// (digital on, MIDI off, 44100 Hz, 16 bits, 2 channels), then for each file AIL_open_stream(dig, name, 0) and
// AIL_stream_ms_position(stream, &total, nullptr) (MilesAudioManager::getFileLengthMS). For WAV files it also records
// AIL_WAV_info, and for IMA ADPCM files the size and a CRC-32 of AIL_decompress_ADPCM's output, so our own ADPCM
// decoder can be checked bit for bit against Miles' (the sample cache plays that output).
//
// Usage: miles_lengths.exe <root folder> <output.csv> [pc24]
//   Every *.wav and *.mp3 under <root folder> (recursively) is measured; paths in the CSV are relative to it.
//   pc24: measure under the game's FPU mode (setFPMode in GameLogic.cpp: x87 precision 24 bits, round to nearest,
//   exceptions masked). This is what counts: scripts ask for audio lengths during the logic update, in that mode, and
//   Miles does its length arithmetic on the x87 of the calling thread. Without pc24 the default mode (53 bits) is used.
// Build (VS x86 prompt): cl /nologo /O2 /EHsc /MD miles_lengths.cpp
//
// Nothing is played: the digital driver is opened (as the game does) but no sample or stream is started.

#include <windows.h>
#include <float.h>
#include <stdio.h>
#include <stdint.h>
#include <string>
#include <vector>
#include <algorithm>

struct AILSOUNDINFO
{
	int format;
	const void *data_ptr;
	unsigned int data_len;
	unsigned int rate;
	int bits;
	int channels;
	unsigned int samples;
	unsigned int block_size;
	const void *initial_ptr;
};

typedef int (__stdcall *PFN_AIL_startup)(void);
typedef void (__stdcall *PFN_AIL_shutdown)(void);
typedef char *(__stdcall *PFN_AIL_set_redist_directory)(const char *dir);
typedef int (__stdcall *PFN_AIL_quick_startup)(int use_digital, int use_MIDI, unsigned int output_rate, int output_bits, int output_channels);
typedef void (__stdcall *PFN_AIL_quick_handles)(void **pdig, void **pmdi, void **pdls);
typedef void *(__stdcall *PFN_AIL_open_stream)(void *dig, const char *filename, int stream_mem);
typedef void (__stdcall *PFN_AIL_close_stream)(void *stream);
typedef void (__stdcall *PFN_AIL_stream_ms_position)(void *stream, long *total_ms, long *current_ms);
typedef void (__stdcall *PFN_AIL_stream_info)(void *stream, long *datarate, long *sndtype, long *length, long *memory);
typedef int (__stdcall *PFN_AIL_WAV_info)(const void *data, AILSOUNDINFO *info);
typedef int (__stdcall *PFN_AIL_decompress_ADPCM)(const AILSOUNDINFO *info, void **outdata, unsigned long *outsize);
typedef void (__stdcall *PFN_AIL_mem_free_lock)(void *ptr);
typedef char *(__stdcall *PFN_AIL_last_error)(void);
typedef char *(__stdcall *PFN_AIL_MSS_version)(char *buf, unsigned int len);

static HMODULE g_mss = nullptr;

// As setFPMode() in GeneralsMD/Code/GameEngine/Source/GameLogic/System/GameLogic.cpp.
static void setGameFPMode()
{
	_fpreset();
	unsigned int curVal = _statusfp();
	unsigned int newVal = curVal;
	newVal = (newVal & ~_MCW_RC) | (_RC_NEAR & _MCW_RC);
	newVal = (newVal & ~_MCW_PC) | (_PC_24 & _MCW_PC);
	_controlfp(newVal, _MCW_PC | _MCW_RC);
	unsigned int cw;
	_controlfp_s(&cw, _MCW_EM, _MCW_EM);
}

template <class T> static T getProc(const char *name)
{
	T p = (T)GetProcAddress(g_mss, name);
	if (!p) {
		fprintf(stderr, "mss32.dll has no export %s\n", name);
		ExitProcess(3);
	}
	return p;
}

static uint32_t crc32(const uint8_t *p, size_t n)
{
	static uint32_t table[256];
	if (!table[1]) {
		for (uint32_t i = 0; i < 256; ++i) {
			uint32_t c = i;
			for (int k = 0; k < 8; ++k)
				c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
			table[i] = c;
		}
	}
	uint32_t c = 0xFFFFFFFFu;
	for (size_t i = 0; i < n; ++i)
		c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
	return c ^ 0xFFFFFFFFu;
}

static void collect(const std::string &root, const std::string &rel, std::vector<std::string> &out)
{
	WIN32_FIND_DATAA fd;
	std::string pattern = root + "\\" + (rel.empty() ? std::string() : rel + "\\") + "*";
	HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		std::string name = fd.cFileName;
		if (name == "." || name == "..")
			continue;
		std::string sub = rel.empty() ? name : rel + "\\" + name;
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			collect(root, sub, out);
		} else {
			std::string lower = name;
			std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
			if (lower.size() > 4 && (lower.compare(lower.size() - 4, 4, ".wav") == 0 || lower.compare(lower.size() - 4, 4, ".mp3") == 0))
				out.push_back(sub);
		}
	} while (FindNextFileA(h, &fd));
	FindClose(h);
}

static bool readFile(const std::string &path, std::vector<uint8_t> &data)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (!f)
		return false;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	data.resize(n > 0 ? n : 0);
	size_t got = n > 0 ? fread(data.data(), 1, n, f) : 0;
	fclose(f);
	return got == (size_t)(n > 0 ? n : 0);
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: miles_lengths <root folder> <output.csv>\n");
		return 1;
	}
	std::string root = argv[1];
	const bool pc24 = argc > 3 && strcmp(argv[3], "pc24") == 0;
	while (!root.empty() && (root.back() == '\\' || root.back() == '/'))
		root.pop_back();

	g_mss = LoadLibraryA("mss32.dll");
	if (!g_mss) {
		fprintf(stderr, "cannot load mss32.dll from the working folder\n");
		return 2;
	}
	PFN_AIL_startup AIL_startup = getProc<PFN_AIL_startup>("_AIL_startup@0");
	PFN_AIL_shutdown AIL_shutdown = getProc<PFN_AIL_shutdown>("_AIL_shutdown@0");
	PFN_AIL_set_redist_directory AIL_set_redist_directory = getProc<PFN_AIL_set_redist_directory>("_AIL_set_redist_directory@4");
	PFN_AIL_quick_startup AIL_quick_startup = getProc<PFN_AIL_quick_startup>("_AIL_quick_startup@20");
	PFN_AIL_quick_handles AIL_quick_handles = getProc<PFN_AIL_quick_handles>("_AIL_quick_handles@12");
	PFN_AIL_open_stream AIL_open_stream = getProc<PFN_AIL_open_stream>("_AIL_open_stream@12");
	PFN_AIL_close_stream AIL_close_stream = getProc<PFN_AIL_close_stream>("_AIL_close_stream@4");
	PFN_AIL_stream_ms_position AIL_stream_ms_position = getProc<PFN_AIL_stream_ms_position>("_AIL_stream_ms_position@12");
	PFN_AIL_stream_info AIL_stream_info = getProc<PFN_AIL_stream_info>("_AIL_stream_info@20");
	PFN_AIL_WAV_info AIL_WAV_info = getProc<PFN_AIL_WAV_info>("_AIL_WAV_info@8");
	PFN_AIL_decompress_ADPCM AIL_decompress_ADPCM = getProc<PFN_AIL_decompress_ADPCM>("_AIL_decompress_ADPCM@12");
	PFN_AIL_mem_free_lock AIL_mem_free_lock = getProc<PFN_AIL_mem_free_lock>("_AIL_mem_free_lock@4");
	PFN_AIL_last_error AIL_last_error = getProc<PFN_AIL_last_error>("_AIL_last_error@0");
	PFN_AIL_MSS_version AIL_MSS_version = (PFN_AIL_MSS_version)GetProcAddress(g_mss, "_AIL_MSS_version@8");

	// As MilesAudioManager::openDevice.
	AIL_set_redist_directory("MSS\\");
	AIL_startup();
	int ok = AIL_quick_startup(1, 0, 44100, 16, 2);
	void *dig = nullptr;
	AIL_quick_handles(&dig, nullptr, nullptr);
	if (!ok || !dig) {
		fprintf(stderr, "AIL_quick_startup failed: %s\n", AIL_last_error());
		return 4;
	}

	std::vector<std::string> files;
	collect(root, std::string(), files);
	std::sort(files.begin(), files.end());

	FILE *out = fopen(argv[2], "wb");
	if (!out) {
		fprintf(stderr, "cannot write %s\n", argv[2]);
		return 5;
	}
	char version[128] = "unknown";
	if (AIL_MSS_version)
		AIL_MSS_version(version, sizeof(version));
	fprintf(out, "# Miles %s; AIL_quick_startup(1,0,44100,16,2); total_ms from AIL_open_stream + AIL_stream_ms_position; FPU %s\n", version,
		pc24 ? "game mode (x87 PC_24, round to nearest)" : "default (x87 PC_53)");
	fprintf(out, "path,size,total_ms,stream_datarate,stream_type,stream_length,wav_format,wav_rate,wav_bits,wav_channels,wav_data_len,wav_samples,wav_block_size,adpcm_out_size,adpcm_out_crc32\n");

	int failed = 0;
	for (size_t i = 0; i < files.size(); ++i) {
		const std::string &rel = files[i];
		std::string full = root + "\\" + rel;
		std::vector<uint8_t> data;
		if (!readFile(full, data)) {
			fprintf(stderr, "cannot read %s\n", full.c_str());
			++failed;
			continue;
		}

		long totalMs = 0, datarate = -1, sndtype = -1, length = -1, memory = -1;
		if (pc24)
			setGameFPMode();
		void *stream = AIL_open_stream(dig, full.c_str(), 0);
		if (stream) {
			AIL_stream_ms_position(stream, &totalMs, nullptr);
			AIL_stream_info(stream, &datarate, &sndtype, &length, &memory);
			AIL_close_stream(stream);
		} else {
			totalMs = -1; // the game would report 0 here
			fprintf(stderr, "AIL_open_stream failed for %s: %s\n", rel.c_str(), AIL_last_error());
		}

		AILSOUNDINFO info;
		memset(&info, 0, sizeof(info));
		int wavOk = 0;
		unsigned long adpcmSize = 0;
		uint32_t adpcmCrc = 0;
		std::string lower = rel;
		std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
		if (lower.compare(lower.size() - 4, 4, ".wav") == 0) {
			wavOk = AIL_WAV_info(data.data(), &info);
			// Only decompress when the data chunk really is in the file (test files may claim more than they hold).
			const bool inFile = wavOk && (const uint8_t *)info.data_ptr >= data.data()
				&& (size_t)((const uint8_t *)info.data_ptr - data.data()) + info.data_len <= data.size();
			if (inFile && info.format == 0x11) {
				void *dec = nullptr;
				if (AIL_decompress_ADPCM(&info, &dec, &adpcmSize) && dec) {
					adpcmCrc = crc32((const uint8_t *)dec, adpcmSize);
					AIL_mem_free_lock(dec);
				}
			}
		}

		if (wavOk) {
			fprintf(out, "%s,%u,%ld,%ld,%ld,%ld,%d,%u,%d,%d,%u,%u,%u,%lu,%08X\n", rel.c_str(), (unsigned)data.size(), totalMs,
				datarate, sndtype, length, info.format, info.rate, info.bits, info.channels, info.data_len, info.samples,
				info.block_size, adpcmSize, adpcmCrc);
		} else {
			fprintf(out, "%s,%u,%ld,%ld,%ld,%ld,,,,,,,,,\n", rel.c_str(), (unsigned)data.size(), totalMs, datarate, sndtype, length);
		}
		if ((i % 500) == 0)
			fprintf(stderr, "%u/%u\n", (unsigned)i, (unsigned)files.size());
	}
	fclose(out);
	AIL_shutdown();
	fprintf(stderr, "done: %u files, %d unreadable\n", (unsigned)files.size(), failed);
	return failed ? 6 : 0;
}
