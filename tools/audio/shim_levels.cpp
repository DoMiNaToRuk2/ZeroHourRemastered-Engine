// 0 Hour Remastered (OpenAL loudness fix): plays the same test cases as miles_levels.cpp through OpenALMilesShim,
// so the shim's levels, pan and distance curves can be compared with Miles' numbers offline.
//
// Run it with OpenAL Soft's wave writer as the output (nothing is heard):
//   set ALSOFT_DRIVERS=wave & set ALSOFT_CONF=<file with "[wave]\nfile=<out.wav>">
//   shim_levels.exe <tmp folder> > cases.txt
// It prints "case <name> <start s> <end s>" (seconds since the device opened); shim_levels.py then measures the
// windows in the written wave file and prints the same lines as miles_levels.exe.
// Build: as shim_test.cpp (tools/audio/README.md), with shim_levels.cpp in place of shim_test.cpp.

#include <windows.h>
#include <stdio.h>
#include <math.h>
#include <string>
#include <vector>

#include "OpenALAudioDevice/OpenALMilesShim.h"

HWND ApplicationHWnd = nullptr;

using namespace OpenALAudio;

static std::string g_root;
static U32 AILCALLBACK fOpen(char const *fileName, void **handle)
{
	FILE *f = fopen((g_root + "\\" + fileName).c_str(), "rb");
	*handle = f;
	return f != nullptr;
}
static void AILCALLBACK fClose(void *h) { fclose((FILE *)h); }
static S32 AILCALLBACK fSeek(void *h, S32 o, U32 t) { fseek((FILE *)h, o, t == 0 ? SEEK_SET : (t == 1 ? SEEK_CUR : SEEK_END)); return (S32)ftell((FILE *)h); }
static U32 AILCALLBACK fRead(void *h, void *b, U32 n) { return (U32)fread(b, 1, n, (FILE *)h); }

static std::vector<uint8_t> makeWav(int rate, int ch, double seconds, bool noise, double amp = 0.5)
{
	int n = int(rate * seconds);
	std::vector<uint8_t> w(44 + n * ch * 2);
	auto put32 = [&](int o, uint32_t v) { memcpy(&w[o], &v, 4); };
	auto put16 = [&](int o, uint16_t v) { memcpy(&w[o], &v, 2); };
	memcpy(&w[0], "RIFF", 4); put32(4, uint32_t(w.size() - 8)); memcpy(&w[8], "WAVEfmt ", 8);
	put32(16, 16); put16(20, 1); put16(22, ch); put32(24, rate); put32(28, rate * ch * 2); put16(32, ch * 2); put16(34, 16);
	memcpy(&w[36], "data", 4); put32(40, n * ch * 2);
	uint32_t seed = 12345;
	int16_t *s = (int16_t *)&w[44];
	for (int i = 0; i < n; ++i) {
		double v;
		if (noise) { seed = seed * 1664525u + 1013904223u; v = ((seed >> 8) / double(1 << 24) * 2 - 1) * amp; }
		else v = amp * sin(2 * 3.14159265358979 * 1000.0 * i / rate);
		for (int c = 0; c < ch; ++c) s[i * ch + c] = int16_t(lround(v * 32767));
	}
	return w;
}

static void *load(const std::vector<uint8_t> &w)
{
	AILSOUNDINFO info;
	AIL_WAV_info(w.data(), w.size(), &info);
	void *img = nullptr;
	AIL_shim_load_PCM(&info, &img);
	return img;
}

static LARGE_INTEGER g_f, g_t0;
static double now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart - g_t0.QuadPart) / g_f.QuadPart; }
static void capture(double settle, double seconds, const char *name, double inRms, int hf = 0)
{
	Sleep(DWORD(settle * 1000));
	double a = now();
	Sleep(DWORD(seconds * 1000));
	printf("case %s|%.4f|%.4f|%.6f|%d\n", name, a, now(), inRms, hf);
	fflush(stdout);
}

int main(int argc, char **argv)
{
	g_root = argc > 1 ? argv[1] : ".";
	AIL_set_file_callbacks(fOpen, fClose, fSeek, fRead);
	AIL_startup();
	if (!AIL_quick_startup(1, 0, 44100, 16, 2)) { printf("startup failed\n"); return 2; }
	QueryPerformanceFrequency(&g_f); QueryPerformanceCounter(&g_t0);
	HDIGDRIVER dig; AIL_quick_handles(&dig, nullptr, nullptr);
	const double vols[] = {1.0, 0.9, 0.72, 0.56, 0.5, 0.4, 0.3, 0.2, 0.1, 0.05};
	char name[128];
	const double tone = 0.5 / sqrt(2.0);
	for (int ch = 1; ch <= 2; ++ch)
		for (int rate : {22050, 44100}) {
			std::vector<uint8_t> w = makeWav(rate, ch, 2.0, false);
			void *img = load(w);
			HSAMPLE s = AIL_allocate_sample_handle(dig);
			for (double v : vols) {
				AIL_init_sample(s); AIL_set_sample_file(s, img, 0); AIL_set_sample_volume_pan(s, float(v), 0.5f); AIL_start_sample(s);
				sprintf_s(name, "2d ch%d r%d v%.2f p0.50", ch, rate, v); capture(0.1, 0.3, name, tone);
				AIL_stop_sample(s);
			}
		}
	for (int rate : {11025, 22050}) {
		std::vector<uint8_t> w = makeWav(rate, 1, 3.0, true, 0.3);
		void *img = load(w);
		HSAMPLE s = AIL_allocate_sample_handle(dig);
		AIL_init_sample(s); AIL_set_sample_file(s, img, 0); AIL_set_sample_volume_pan(s, 1.0f, 0.5f); AIL_start_sample(s);
		sprintf_s(name, "noise2d r%d", rate); capture(0.1, 1.0, name, 0.3 / sqrt(3.0), true);
		AIL_stop_sample(s);
	}
	for (int ch = 1; ch <= 2; ++ch) {
		std::vector<uint8_t> w = makeWav(22050, ch, 3.0, false);
		std::string f = "tone" + std::to_string(ch) + ".wav";
		FILE *fp = fopen((g_root + "\\" + f).c_str(), "wb"); fwrite(w.data(), 1, w.size(), fp); fclose(fp);
		for (double v : vols) {
			HSTREAM st = AIL_open_stream(dig, f.c_str(), 0);
			if (!st) { printf("open_stream failed\n"); break; }
			AIL_set_stream_loop_count(st, 0); AIL_set_stream_volume_pan(st, float(v), 0.5f); AIL_start_stream(st);
			sprintf_s(name, "stream ch%d v%.2f p0.50", ch, v); capture(0.3, 0.3, name, tone);
			AIL_close_stream(st);
		}
		for (double v : {1.0, 0.7, 0.5, 0.25}) {
			HAUDIO q = AIL_quick_load_and_play(f.c_str(), 0, 0);
			if (!q) { printf("quick failed\n"); break; }
			AIL_quick_set_volume(q, float(v), 0.5f);
			sprintf_s(name, "quick ch%d v%.2f", ch, v); capture(0.2, 0.3, name, tone);
			AIL_quick_unload(q);
		}
	}
	// 3-D, as miles_levels.cpp
	HPROENUM next = HPROENUM_FIRST; HPROVIDER prov = nullptr, use = nullptr; char *pn = nullptr;
	while (AIL_enumerate_3D_providers(&next, &prov, &pn))
		if (strcmp(pn, "Miles Fast 2D Positional Audio") == 0) use = prov;
	AIL_open_3D_provider(use);
	AIL_set_3D_speaker_type(use, AIL_3D_2_SPEAKER);
	H3DPOBJECT lis = AIL_open_3D_listener(use);
	AIL_set_3D_orientation(lis, 0, 0.7071f, -0.7071f, 0, 0, -1);
	AIL_set_3D_position(lis, 0, 0, 0);
	std::vector<uint8_t> m22 = makeWav(22050, 1, 2.0, false);
	void *img22 = load(m22);
	H3DSAMPLE s3 = AIL_allocate_3D_sample_handle(use);
	struct { float mn, mx; const char *tag; } dists[] = {{5000, 500000, "global"}, {100, 600, "ev100_600"}, {200, 1000, "ev200_1000"}};
	for (auto &d : dists)
		for (float r : {0.0f, 10.0f, 50.0f, 100.0f, 150.0f, 200.0f, 300.0f, 450.0f, 600.0f, 800.0f, 1000.0f, 2000.0f, 5000.0f}) {
			AIL_set_3D_sample_file(s3, img22); AIL_set_3D_sample_distances(s3, d.mn, d.mx); AIL_set_3D_sample_volume(s3, 1.0f);
			AIL_set_3D_position(s3, 0, r * 0.7071f, -r * 0.7071f);
			AIL_start_3D_sample(s3);
			sprintf_s(name, "3d %s ahead r%.0f", d.tag, r); capture(0.1, 0.3, name, tone);
			AIL_stop_3D_sample(s3);
		}
	for (double v : vols) {
		AIL_set_3D_sample_file(s3, img22); AIL_set_3D_sample_distances(s3, 5000, 500000); AIL_set_3D_sample_volume(s3, float(v));
		AIL_set_3D_position(s3, 0, 10, 0); AIL_start_3D_sample(s3);
		sprintf_s(name, "3d vol v%.2f", v); capture(0.1, 0.3, name, tone);
		AIL_stop_3D_sample(s3);
	}
	{
		std::vector<uint8_t> nz = makeWav(44100, 1, 3.0, true, 0.3);
		void *imgN = load(nz);
		AIL_set_3D_orientation(lis, 0, 1, 0, 0, 0, -1);
		for (float o : {0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f}) {
			AIL_set_3D_sample_file(s3, imgN); AIL_set_3D_sample_distances(s3, 5000, 500000); AIL_set_3D_sample_volume(s3, 1.0f);
			AIL_set_3D_sample_occlusion(s3, o);
			AIL_set_3D_position(s3, 0, 100, 0); AIL_start_3D_sample(s3);
			sprintf_s(name, "occl %.2f", o); capture(0.1, 1.0, name, 0.3 / sqrt(3.0), true);
			AIL_stop_3D_sample(s3);
		}
		AIL_set_3D_sample_occlusion(s3, 0.0f);
	}
	std::vector<uint8_t> m44 = makeWav(44100, 1, 2.0, false);
	void *img44 = load(m44);
	AIL_set_3D_orientation(lis, 0, 1, 0, 0, 0, -1);
	for (float elev : {0.0f, 45.0f, -45.0f})
		for (int deg = 0; deg < 360; deg += 15) {
			float a = deg * 3.14159265f / 180, e = elev * 3.14159265f / 180, r = 100;
			AIL_set_3D_sample_file(s3, img44); AIL_set_3D_sample_distances(s3, 5000, 500000); AIL_set_3D_sample_volume(s3, 1.0f);
			AIL_set_3D_position(s3, r * cosf(e) * sinf(a), r * cosf(e) * cosf(a), r * sinf(e));
			AIL_start_3D_sample(s3);
			sprintf_s(name, "pan e%+.0f a%03d", elev, deg); capture(0.1, 0.2, name, tone);
			AIL_stop_3D_sample(s3);
		}
	// pitch, as miles_levels.exe ... pitch (the last field 2 = measure the tone frequency)
	{
		std::vector<uint8_t> w = makeWav(22050, 1, 2.0, false);
		void *img = load(w);
		HSAMPLE s = AIL_allocate_sample_handle(dig);
		for (double shift : {1.25, 0.8}) {
			AIL_init_sample(s); AIL_set_sample_volume_pan(s, 1.0f, 0.5f);
			AIL_set_sample_playback_rate(s, int(AIL_sample_playback_rate(s) * shift)); AIL_set_sample_file(s, img, 0); AIL_start_sample(s);
			sprintf_s(name, "pitch 2d rate-before-file x%.2f", shift); capture(0.1, 0.5, name, tone, 2);
			AIL_stop_sample(s);
			AIL_init_sample(s); AIL_set_sample_file(s, img, 0); AIL_set_sample_volume_pan(s, 1.0f, 0.5f);
			AIL_set_sample_playback_rate(s, int(AIL_sample_playback_rate(s) * shift)); AIL_start_sample(s);
			sprintf_s(name, "pitch 2d rate-after-file x%.2f", shift); capture(0.1, 0.5, name, tone, 2);
			AIL_stop_sample(s);
		}
		for (double shift : {1.25, 0.8, 1.05}) {
			AIL_set_3D_sample_file(s3, img22); AIL_set_3D_sample_distances(s3, 5000, 500000); AIL_set_3D_sample_volume(s3, 1.0f);
			AIL_set_3D_sample_playback_rate(s3, int(AIL_3D_sample_playback_rate(s3) * shift));
			AIL_set_3D_position(s3, 0, 100, 0); AIL_start_3D_sample(s3);
			sprintf_s(name, "pitch 3d x%.2f", shift); capture(0.1, 0.5, name, tone, 2);
			AIL_stop_3D_sample(s3);
		}
	}
	AIL_shutdown();
	return 0;
}
