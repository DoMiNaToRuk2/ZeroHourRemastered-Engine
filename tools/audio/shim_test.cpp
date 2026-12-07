// 0 Hour Remastered (Phase 5 chunk 3): tests OpenALMilesShim (the Miles API on OpenAL Soft) without the game.
//
// It sets ALSOFT_DRIVERS=null before OpenAL32.dll loads, so OpenAL Soft mixes in real time into its null output:
// nothing is heard and no audio device is touched. Files are read through the same kind of file callbacks the game
// installs (here plain stdio on extracted copies of the game's audio).
//
// Checks:
//  1. AIL_open_stream + AIL_stream_ms_position give Miles' length for every row of the Miles table (through the file
//     callbacks, as getFileLengthMS does in the game), and fail where Miles fails.
//  2. 2-D and 3-D samples (PCM, stereo, IMA ADPCM) end with their end-of-sample callback after about their length;
//     a stopped (paused) sample does not end, and resumes; a released handle never calls back.
//  3. A WAV stream ends with its callback after about its length.
//  4. An MP3 stream (needs RTS_HAS_FFMPEG) with loop count 2: the loop count drops to 1 after one pass, and the
//     stream ends after two passes.
//  5. The quick API (mission briefing voice) loads, plays and unloads.
//  6. A sound freed while a voice still holds it is detached safely.
//
// Usage: shim_test.exe <miles_table.csv> <audio folder>   (run where OpenAL32.dll is next to the exe)
// Build (x86, VS prompt), see tools/audio/README.md.

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include "OpenALAudioDevice/OpenALMilesShim.h"

HWND ApplicationHWnd = nullptr;

using namespace OpenALAudio;

static std::string g_root;
static int g_failures = 0;

static void check(bool ok, const char *what)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok)
		++g_failures;
}

static U32 AILCALLBACK testOpen(char const *fileName, void **handle)
{
	std::string full = g_root + "\\" + fileName;
	FILE *f = fopen(full.c_str(), "rb");
	*handle = f;
	return f != nullptr;
}
static void AILCALLBACK testClose(void *handle)
{
	fclose((FILE *)handle);
}
static S32 AILCALLBACK testSeek(void *handle, S32 offset, U32 type)
{
	fseek((FILE *)handle, offset, type == 0 ? SEEK_SET : (type == 1 ? SEEK_CUR : SEEK_END));
	return (S32)ftell((FILE *)handle);
}
static U32 AILCALLBACK testRead(void *handle, void *buffer, U32 bytes)
{
	return (U32)fread(buffer, 1, bytes, (FILE *)handle);
}

static volatile LONG g_sampleDone = 0;
static volatile LONG g_3dDone = 0;
static volatile LONG g_streamDone = 0;
static void AILCALLBACK onSample(HSAMPLE) { InterlockedIncrement(&g_sampleDone); }
static void AILCALLBACK on3D(H3DSAMPLE) { InterlockedIncrement(&g_3dDone); }
static void AILCALLBACK onStream(HSTREAM) { InterlockedIncrement(&g_streamDone); }

// A callback that waits for the main thread, then does what the manager's notifyOfAudioCompletion does for the next
// loop or portion (init, callback, file, start) on its own handle.
static HANDLE g_cbEntered = nullptr;
static HANDLE g_cbGo = nullptr;
static void *g_cbSound = nullptr;
static volatile LONG g_cbRevokedSeen = -1;
static volatile LONG g_cbSetFile = -1;
static void AILCALLBACK onSampleRestart(HSAMPLE s)
{
	SetEvent(g_cbEntered);
	WaitForSingleObject(g_cbGo, 5000);
	g_cbRevokedSeen = AIL_shim_in_revoked_callback() ? 1 : 0;
	AIL_init_sample(s);
	AIL_register_EOS_callback(s, onSample);
	g_cbSetFile = AIL_set_sample_file(s, g_cbSound, 0);
	AIL_start_sample(s);
}

static std::vector<char> readFile(const std::string &rel)
{
	std::vector<char> data;
	FILE *f = fopen((g_root + "\\" + rel).c_str(), "rb");
	if (!f)
		return data;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	data.resize(n);
	fread(data.data(), 1, n, f);
	fclose(f);
	return data;
}

/// Loads like the manager's AudioFileCache: AIL_WAV_info, then AIL_decompress_ADPCM or AIL_shim_load_PCM.
static void *loadSound(const std::string &rel, int &channels)
{
	std::vector<char> data = readFile(rel);
	if (data.empty())
		return nullptr;
	AILSOUNDINFO info;
	AIL_WAV_info(data.data(), data.size(), &info);
	channels = info.channels;
	void *image = nullptr;
	if (info.format == WAVE_FORMAT_IMA_ADPCM) {
		U32 size = 0;
		AIL_decompress_ADPCM(&info, &image, &size);
	} else if (info.format == WAVE_FORMAT_PCM) {
		AIL_shim_load_PCM(&info, &image);
	}
	return image;
}

static long tableLength(const char *csvPath, const std::string &rel)
{
	FILE *csv = fopen(csvPath, "rb");
	char line[4096];
	long ms = -2;
	while (csv && fgets(line, sizeof(line), csv)) {
		if (strncmp(line, rel.c_str(), rel.size()) == 0 && line[rel.size()] == ',') {
			const char *p = strchr(line, ',');
			p = strchr(p + 1, ',');
			ms = strtol(p + 1, nullptr, 10);
			break;
		}
	}
	if (csv)
		fclose(csv);
	return ms;
}

static DWORD waitFor(volatile LONG *counter, LONG target, DWORD timeoutMs)
{
	const DWORD start = GetTickCount();
	while (*counter < target && GetTickCount() - start < timeoutMs)
		Sleep(1);
	return GetTickCount() - start;
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: shim_test <miles_table.csv> <audio folder>\n");
		return 2;
	}
	const char *csvPath = argv[1];
	g_root = argv[2];
	SetEnvironmentVariableA("ALSOFT_DRIVERS", "null"); // silent output; set before OpenAL32.dll loads

	check(isOpenALAvailable(), "OpenAL32.dll loads from the exe's folder");
	AIL_startup();
	check(AIL_quick_startup(1, 0, 44100, 16, 2) == 1, "AIL_quick_startup opens a device");
	HDIGDRIVER dig = nullptr;
	AIL_quick_handles(&dig, nullptr, nullptr);
	check(dig != nullptr, "AIL_quick_handles gives a driver");
	AIL_set_file_callbacks(testOpen, testClose, testSeek, testRead);

	// 1. lengths through the stream API, for every row of the table
	{
		FILE *csv = fopen(csvPath, "rb");
		char line[4096];
		int rows = 0, bad = 0, pathCol = -1, msCol = -1;
		while (csv && fgets(line, sizeof(line), csv)) {
			if (line[0] == '#')
				continue;
			std::vector<std::string> cols;
			std::string cur;
			for (char *p = line; *p && *p != '\r' && *p != '\n'; ++p) {
				if (*p == ',') {
					cols.push_back(cur);
					cur.clear();
				} else {
					cur += *p;
				}
			}
			cols.push_back(cur);
			if (pathCol < 0) {
				for (size_t i = 0; i < cols.size(); ++i) {
					if (cols[i] == "path") pathCol = (int)i;
					if (cols[i] == "total_ms") msCol = (int)i;
				}
				continue;
			}
			++rows;
			const long miles = strtol(cols[msCol].c_str(), nullptr, 10);
			HSTREAM s = AIL_open_stream(dig, cols[pathCol].c_str(), 0);
			S32 ms = -1;
			if (s) {
				AIL_stream_ms_position(s, &ms, nullptr);
				AIL_close_stream(s);
			}
			const bool ok = miles < 0 ? (s == nullptr) : (s != nullptr && ms == miles);
			if (!ok && bad++ < 20)
				printf("  length mismatch %s: Miles %ld, shim %ld\n", cols[pathCol].c_str(), miles, (long)ms);
		}
		if (csv)
			fclose(csv);
		char msg[200];
		sprintf(msg, "AIL_stream_ms_position equals Miles for %d of %d table rows", rows - bad, rows);
		check(rows > 0 && bad == 0, msg);
	}

	// 2. samples
	const std::string pcmStereo = "AudioZH.big\\Data\\Audio\\Sounds\\csqulo2d.wav";
	const std::string adpcmMono = "Audio.big\\Data\\Audio\\Sounds\\abirj01d.wav";
	const std::string pcmMono = "AudioEnglish.big\\Data\\Audio\\Sounds\\English\\vpousea.wav";
	{
		HSAMPLE s2d = AIL_allocate_sample_handle(dig);
		HPROENUM next = HPROENUM_FIRST;
		HPROVIDER prov = nullptr, fast2D = nullptr;
		char *name = nullptr;
		while (AIL_enumerate_3D_providers(&next, &prov, &name)) {
			if (strcmp(name, "Miles Fast 2D Positional Audio") == 0)
				fast2D = prov;
		}
		check(fast2D != nullptr && AIL_open_3D_provider(fast2D) == 0, "\"Miles Fast 2D Positional Audio\" is listed and opens");
		H3DSAMPLE s3d = AIL_allocate_3D_sample_handle(fast2D);
		H3DPOBJECT listener = AIL_open_3D_listener(fast2D);
		check(s2d && s3d && listener, "2-D, 3-D sample and listener handles");

		int ch = 0;
		void *stereo = loadSound(pcmStereo, ch);
		check(stereo != nullptr && ch == 2, "stereo PCM file loads");
		AIL_init_sample(s2d);
		AIL_register_EOS_callback(s2d, onSample);
		AIL_set_sample_volume_pan(s2d, 0.8f, 0.5f);
		AIL_set_sample_playback_rate(s2d, 44100); // set before the file, as the manager does: the file resets it
		AIL_set_sample_file(s2d, stereo, 0);
		check(AIL_sample_playback_rate(s2d) == 22050, "AIL_set_sample_file resets the playback rate to the file's");
		AIL_start_sample(s2d);
		const long len2d = tableLength(csvPath, pcmStereo);
		DWORD t = waitFor(&g_sampleDone, 1, 10000);
		printf("  2-D stereo PCM: Miles length %ld ms, callback after %lu ms\n", len2d, (unsigned long)t);
		check(g_sampleDone == 1 && (long)t >= len2d - 30 && (long)t <= len2d + 120, "2-D sample ends with its callback after its length");

		void *adpcm = loadSound(adpcmMono, ch);
		check(adpcm != nullptr && ch == 1, "mono IMA ADPCM file loads");
		AIL_set_3D_position(listener, 100.0f, 100.0f, 50.0f);
		AIL_set_3D_orientation(listener, 0.0f, 0.7f, -0.7f, 0.0f, 0.0f, -1.0f);
		AIL_set_3D_sample_file(s3d, adpcm);
		AIL_register_3D_EOS_callback(s3d, on3D);
		AIL_set_3D_sample_distances(s3d, 50.0f, 400.0f);
		AIL_set_3D_position(s3d, 140.0f, 120.0f, 0.0f);
		AIL_set_3D_sample_volume(s3d, 0.7f);
		AIL_set_3D_sample_playback_rate(s3d, AIL_3D_sample_playback_rate(s3d)); // pitch 1
		AIL_set_3D_sample_occlusion(s3d, 0.5f);
		AIL_start_3D_sample(s3d);
		Sleep(300);
		AIL_stop_3D_sample(s3d);
		Sleep(1500);
		check(g_3dDone == 0, "a stopped (paused) 3-D sample does not end");
		AIL_resume_3D_sample(s3d);
		const long len3d = tableLength(csvPath, adpcmMono);
		t = waitFor(&g_3dDone, 1, 10000);
		printf("  3-D ADPCM: Miles length %ld ms, played 300 ms, resumed, callback after %lu ms more\n", len3d, (unsigned long)t);
		check(g_3dDone == 1 && (long)t >= len3d - 300 - 40 && (long)t <= len3d - 300 + 150, "3-D sample resumes and ends with its callback");

		// released handle: no callback
		void *mono = loadSound(pcmMono, ch);
		AIL_init_sample(s2d);
		AIL_register_EOS_callback(s2d, onSample);
		AIL_set_sample_file(s2d, mono, 0);
		AIL_start_sample(s2d);
		Sleep(100);
		AIL_register_EOS_callback(s2d, nullptr);
		AIL_stop_sample(s2d);
		Sleep(1500);
		check(g_sampleDone == 1, "a sample whose callback was removed never calls back");

		// 6. a sound freed while still attached
		AIL_init_sample(s2d);
		AIL_set_sample_file(s2d, mono, 0);
		AIL_start_sample(s2d);
		Sleep(50);
		AIL_mem_free_lock(mono);
		Sleep(50);
		AIL_init_sample(s2d);
		AIL_set_sample_file(s2d, stereo, 0);
		AIL_register_EOS_callback(s2d, onSample);
		AIL_start_sample(s2d);
		t = waitFor(&g_sampleDone, 2, 10000);
		check(g_sampleDone == 2, "after a held sound is freed, the voice plays the next file normally");

		// 7. a callback already running when the main thread takes its handle away (the manager's releaseMilesHandles)
		// is revoked, not waited for: its calls on that handle do nothing. Control: unrevoked, it restarts the sound.
		g_cbEntered = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		g_cbGo = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		g_cbSound = stereo;
		for (int revoke = 0; revoke < 2; ++revoke) {
			const LONG done = g_sampleDone;
			g_cbRevokedSeen = -1;
			g_cbSetFile = -1;
			AIL_init_sample(s2d);
			AIL_register_EOS_callback(s2d, onSampleRestart);
			AIL_set_sample_file(s2d, stereo, 0);
			AIL_start_sample(s2d);
			const bool entered = WaitForSingleObject(g_cbEntered, 10000) == WAIT_OBJECT_0;
			const U32 started = AIL_shim_callbacks_started();
			check(entered && (S32)(AIL_shim_callbacks_finished() - started) < 0, "the end callback is running (serials show it)");
			if (revoke)
				AIL_register_EOS_callback(s2d, nullptr); // returns at once: nothing waits for the callback
			SetEvent(g_cbGo);
			const DWORD t0 = GetTickCount();
			while ((S32)(AIL_shim_callbacks_finished() - started) < 0 && GetTickCount() - t0 < 5000)
				Sleep(1);
			check((S32)(AIL_shim_callbacks_finished() - started) >= 0, "the callback's serial is finished after it returns");
			waitFor(&g_sampleDone, done + 1, (DWORD)len2d + 400);
			if (revoke) {
				check(g_cbRevokedSeen == 1 && g_cbSetFile == 0 && g_sampleDone == done,
					"revoked callback: AIL_shim_in_revoked_callback, its file and start on the handle are dropped");
			} else {
				check(g_cbRevokedSeen == 0 && g_cbSetFile == 1 && g_sampleDone == done + 1,
					"unrevoked callback restarts its own handle (next loop) and that ends normally");
			}
		}
		CloseHandle(g_cbEntered);
		CloseHandle(g_cbGo);

		// 8. a freed sound is refused by a voice (the cache can free a file a callback has just opened)
		void *gone = loadSound(pcmMono, ch);
		AIL_mem_free_lock(gone);
		AIL_init_sample(s2d);
		check(AIL_set_sample_file(s2d, gone, 0) == 0, "AIL_set_sample_file refuses a sound the cache has freed");

		AIL_mem_free_lock(stereo);
		AIL_mem_free_lock(adpcm);
		AIL_release_sample_handle(s2d);
		AIL_release_3D_sample_handle(s3d);
		AIL_close_3D_listener(listener);
	}

	// 3. WAV stream
	{
		const std::string speech = "AudioEnglish.big\\Data\\Audio\\Sounds\\English\\vradmod.wav";
		HSTREAM s = AIL_open_stream(dig, speech.c_str(), 0);
		check(s != nullptr, "WAV stream opens");
		if (s) {
			AIL_set_stream_volume_pan(s, 0.9f, 0.5f);
			AIL_register_stream_callback(s, onStream);
			AIL_start_stream(s);
			DWORD t = waitFor(&g_streamDone, 1, 10000);
			S32 ms = 0;
			AIL_stream_ms_position(s, &ms, nullptr);
			printf("  WAV stream: Miles length %ld ms, callback after %lu ms\n", (long)ms, (unsigned long)t);
			check(g_streamDone == 1 && (long)t >= ms - 30 && (long)t <= ms + 200, "WAV stream ends with its callback after its length");
			AIL_close_stream(s);
		}
	}

	// 4. MP3 stream with two passes
#ifdef RTS_HAS_FFMPEG
	{
		const std::string music = "Music.big\\Data\\Audio\\Tracks\\End_GLAf.mp3";
		HSTREAM s = AIL_open_stream(dig, music.c_str(), 0);
		check(s != nullptr, "MP3 stream opens");
		if (s) {
			S32 ms = 0;
			AIL_stream_ms_position(s, &ms, nullptr);
			LONG before = g_streamDone;
			AIL_set_stream_loop_count(s, 2);
			AIL_register_stream_callback(s, onStream);
			AIL_start_stream(s);
			const DWORD start = GetTickCount();
			DWORD firstPass = 0;
			while (g_streamDone == before && GetTickCount() - start < (DWORD)(ms * 2 + 5000)) {
				if (!firstPass && AIL_stream_loop_count(s) == 1)
					firstPass = GetTickCount() - start;
				Sleep(5);
			}
			const DWORD total = GetTickCount() - start;
			printf("  MP3 stream: Miles length %ld ms; loop count fell to 1 after %lu ms; ended after %lu ms\n", (long)ms, (unsigned long)firstPass, (unsigned long)total);
			check(firstPass > 0 && (long)firstPass >= ms - 300 && (long)firstPass <= ms + 400, "MP3 loop count drops after one pass");
			check(g_streamDone == before + 1 && (long)total >= 2 * ms - 600 && (long)total <= 2 * ms + 600, "MP3 stream ends after two passes");
			AIL_close_stream(s);
		}
	}
#else
	printf("SKIP: MP3 stream (built without RTS_HAS_FFMPEG)\n");
#endif

	// 5. quick API
	{
		HAUDIO q = AIL_quick_load_and_play("AudioEnglish.big\\Data\\Audio\\Sounds\\English\\irancld.wav", 1, 0);
		check(q != nullptr, "AIL_quick_load_and_play plays a file");
		AIL_quick_set_volume(q, 0.5f, 0.5f);
		Sleep(200);
		AIL_quick_unload(q);
	}

	AIL_shutdown();
	check(true, "AIL_shutdown returns");
	printf("%s (%d failures)\n", g_failures ? "FAILED" : "ALL PASSED", g_failures);
	return g_failures ? 1 : 0;
}
