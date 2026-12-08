// 0 Hour Remastered (OpenAL loudness fix): measures Miles 6.5's mixer exactly, offline and silently, so the OpenAL
// back end can copy its volume, pan and 3-D distance curves.
//
// 32-bit only. Loads a copy of mss32.dll (and MSS\ for the 3-D providers) from the working folder, asks Miles for
// waveOut output (preference DIG_USE_WAVEOUT) and replaces mss32.dll's WINMM imports (waveOutOpen/Write/...) with
// fakes that take the mixed 44.1 kHz 16-bit stereo output into memory at real-time pace. Nothing reaches the sound
// card. Then it plays test tones the way MilesAudioManager does (2-D sample, stream, 3-D sample through the provider
// the game picks, quick API) and prints, per case, the gain of each output channel in dB relative to the input.
//
// Usage: miles_levels.exe <tmp folder for stream files> [provider name] [speaker type]
// Build (VS x86 prompt): cl /nologo /O2 /EHsc /MD miles_levels.cpp winmm.lib user32.lib
// Output lines: "<case> L <dB> R <dB>" (gain of a 1 kHz sine, -240 = silent), plus "<case> hf ..." for noise cases.

#include <windows.h>
#include <mmsystem.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <string>
#include <vector>
#include <deque>
#include <mutex>

typedef void *HDIG;
typedef void *HSMP;
typedef void *H3D;
typedef void *HPROV;
typedef void *HSTRM;
typedef void *HAUD;

static HMODULE g_mss;
template <class T> static T P(const char *name)
{
	T p = (T)GetProcAddress(g_mss, name);
	if (!p) { fprintf(stderr, "no export %s\n", name); ExitProcess(3); }
	return p;
}

// ---- fake waveOut ---------------------------------------------------------------------------------
static std::mutex g_lock;
static std::deque<WAVEHDR *> g_queue;
static DWORD_PTR g_cb, g_inst;
static DWORD g_cbType;
static WAVEFORMATEX g_fmt;
static std::vector<int16_t> g_cap;
static volatile bool g_capturing;
static volatile bool g_stop;
static HANDLE g_pump;

static void signalDone(WAVEHDR *h)
{
	h->dwFlags = (h->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE;
	switch (g_cbType & CALLBACK_TYPEMASK) {
	case CALLBACK_FUNCTION: ((void (CALLBACK *)(HWAVEOUT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR))g_cb)((HWAVEOUT)1, WOM_DONE, g_inst, (DWORD_PTR)h, 0); break;
	case CALLBACK_EVENT: SetEvent((HANDLE)g_cb); break;
	case CALLBACK_WINDOW: PostMessage((HWND)g_cb, MM_WOM_DONE, 1, (LPARAM)h); break;
	case CALLBACK_THREAD: PostThreadMessage((DWORD)g_cb, MM_WOM_DONE, 1, (LPARAM)h); break;
	}
}

static DWORD WINAPI pump(void *)
{
	LARGE_INTEGER f, t0, t;
	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&t0);
	double played = 0; // seconds of audio consumed
	while (!g_stop) {
		QueryPerformanceCounter(&t);
		double now = double(t.QuadPart - t0.QuadPart) / f.QuadPart;
		WAVEHDR *h = nullptr;
		{
			std::lock_guard<std::mutex> l(g_lock);
			if (!g_queue.empty() && played <= now + 0.02) {
				h = g_queue.front();
				g_queue.pop_front();
			}
		}
		if (!h) { Sleep(1); if (played < now - 0.2) played = now - 0.2; continue; }
		if (g_capturing && g_fmt.wBitsPerSample == 16)
			g_cap.insert(g_cap.end(), (int16_t *)h->lpData, (int16_t *)(h->lpData + h->dwBufferLength));
		played += double(h->dwBufferLength) / g_fmt.nAvgBytesPerSec;
		signalDone(h);
	}
	return 0;
}

static MMRESULT WINAPI f_waveOutOpen(LPHWAVEOUT ph, UINT, LPCWAVEFORMATEX fmt, DWORD_PTR cb, DWORD_PTR inst, DWORD flags)
{
	if (flags & WAVE_FORMAT_QUERY)
		return MMSYSERR_NOERROR;
	g_fmt = *fmt; g_cb = cb; g_inst = inst; g_cbType = flags;
	printf("# waveOutOpen %u Hz %u bit %u ch, callback type %lx\n", fmt->nSamplesPerSec, fmt->wBitsPerSample, fmt->nChannels, flags & CALLBACK_TYPEMASK);
	if (ph) *ph = (HWAVEOUT)1;
	g_stop = false;
	g_pump = CreateThread(nullptr, 0, pump, nullptr, 0, nullptr);
	SetThreadPriority(g_pump, THREAD_PRIORITY_TIME_CRITICAL);
	if ((flags & CALLBACK_TYPEMASK) == CALLBACK_FUNCTION)
		((void (CALLBACK *)(HWAVEOUT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR))cb)((HWAVEOUT)1, WOM_OPEN, inst, 0, 0);
	return MMSYSERR_NOERROR;
}
static MMRESULT WINAPI f_waveOutClose(HWAVEOUT) { g_stop = true; WaitForSingleObject(g_pump, 2000); return 0; }
static MMRESULT WINAPI f_waveOutPrepareHeader(HWAVEOUT, LPWAVEHDR h, UINT) { if (getenv("ML_TRACE")) fprintf(stderr, "prep %p\n", h); h->dwFlags |= WHDR_PREPARED; return 0; }
static MMRESULT WINAPI f_waveOutUnprepareHeader(HWAVEOUT, LPWAVEHDR h, UINT) { h->dwFlags &= ~WHDR_PREPARED; return 0; }
static MMRESULT WINAPI f_waveOutWrite(HWAVEOUT, LPWAVEHDR h, UINT)
{
	if (getenv("ML_TRACE")) fprintf(stderr, "write %p %lu flags %lx\n", h, h->dwBufferLength, h->dwFlags);
	if (h->dwBufferLength <= 64) { // Miles' start-up probe: a tiny buffer it expects back at once
		h->dwFlags |= WHDR_DONE;
		return 0;
	}
	h->dwFlags = (h->dwFlags & ~WHDR_DONE) | WHDR_INQUEUE;
	std::lock_guard<std::mutex> l(g_lock);
	g_queue.push_back(h);
	return 0;
}
static MMRESULT WINAPI f_waveOutReset(HWAVEOUT)
{
	if (getenv("ML_TRACE")) fprintf(stderr, "reset\n");
	std::deque<WAVEHDR *> q;
	{ std::lock_guard<std::mutex> l(g_lock); q.swap(g_queue); }
	for (WAVEHDR *h : q) signalDone(h);
	return 0;
}
static MMRESULT WINAPI f_waveOutGetID(HWAVEOUT, LPUINT id) { if (id) *id = 0; return 0; }
static MMRESULT WINAPI f_waveOutGetDevCapsA(UINT_PTR, LPWAVEOUTCAPSA c, UINT n)
{
	WAVEOUTCAPSA w = {};
	strcpy_s(w.szPname, "capture");
	w.dwFormats = 0xFFFFF; w.wChannels = 2;
	memcpy(c, &w, n < sizeof(w) ? n : sizeof(w));
	return 0;
}

static HMODULE WINAPI f_LoadLibraryA(LPCSTR n)
{
	// no DirectSound: Miles then mixes to waveOut, which is captured above (nothing reaches the sound card)
	if (n && (strstr(n, "dsound") || strstr(n, "DSOUND"))) { SetLastError(ERROR_MOD_NOT_FOUND); return nullptr; }
	return LoadLibraryA(n);
}

static void patchIAT(HMODULE m)
{
	BYTE *base = (BYTE *)m;
	IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
	IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	struct { const char *n; void *f; } map[] = {
		{"waveOutOpen", (void *)f_waveOutOpen}, {"waveOutClose", (void *)f_waveOutClose},
		{"waveOutPrepareHeader", (void *)f_waveOutPrepareHeader}, {"waveOutUnprepareHeader", (void *)f_waveOutUnprepareHeader},
		{"waveOutWrite", (void *)f_waveOutWrite}, {"waveOutReset", (void *)f_waveOutReset},
		{"waveOutGetID", (void *)f_waveOutGetID}, {"waveOutGetDevCapsA", (void *)f_waveOutGetDevCapsA}, {"LoadLibraryA", (void *)f_LoadLibraryA},
	};
	int patched = 0;
	for (; d->Name; ++d) {
		if (_stricmp((char *)(base + d->Name), "WINMM.dll") != 0 && _stricmp((char *)(base + d->Name), "KERNEL32.dll") != 0)
			continue;
		IMAGE_THUNK_DATA *nameT = (IMAGE_THUNK_DATA *)(base + d->OriginalFirstThunk);
		IMAGE_THUNK_DATA *addrT = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
		for (; nameT->u1.AddressOfData; ++nameT, ++addrT) {
			if (IMAGE_SNAP_BY_ORDINAL(nameT->u1.Ordinal)) continue;
			const char *fn = (char *)((IMAGE_IMPORT_BY_NAME *)(base + nameT->u1.AddressOfData))->Name;
			for (auto &e : map)
				if (strcmp(fn, e.n) == 0) {
					DWORD old;
					VirtualProtect(&addrT->u1.Function, 4, PAGE_READWRITE, &old);
					addrT->u1.Function = (DWORD_PTR)e.f;
					VirtualProtect(&addrT->u1.Function, 4, old, &old);
					++patched;
				}
		}
	}
	printf("# patched %d winmm imports\n", patched);
}

// ---- test signals ---------------------------------------------------------------------------------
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

static double g_inRms; // RMS of the test signal (per channel)
static bool g_freq;    // also print the tone frequency (pitch cases)

static void capture(double settle, double seconds, const char *name, bool hf = false)
{
	Sleep(DWORD((settle + 0.45) * 1000)); // Miles queues 5 x 50 ms waveOut buffers ahead
	g_cap.clear();
	g_capturing = true;
	Sleep(DWORD(seconds * 1000));
	g_capturing = false;
	Sleep(20);
	size_t frames = g_cap.size() / 2;
	double l = 0, r = 0;
	for (size_t i = 0; i < frames; ++i) { double a = g_cap[2 * i] / 32768.0, b = g_cap[2 * i + 1] / 32768.0; l += a * a; r += b * b; }
	l = frames ? sqrt(l / frames) : 0; r = frames ? sqrt(r / frames) : 0;
	auto db = [](double x) { return x > 0 ? 20 * log10(x) : -240.0; };
	printf("%s L %.3f R %.3f\n", name, db(l / g_inRms), db(r / g_inRms));
	if (g_freq && frames > 1) {
		// pitch cases: tone frequency from the left channel's rising zero crossings (pure tone)
		long first = -1, last = -1, n = 0;
		for (size_t i = 1; i < frames; ++i)
			if (g_cap[2 * (i - 1)] < 0 && g_cap[2 * i] >= 0) { if (first < 0) first = long(i); last = long(i); ++n; }
		double hz = n > 1 ? (n - 1) * double(g_fmt.nSamplesPerSec) / (last - first) : 0;
		printf("%s freq %.1f Hz\n", name, hz);
	}
	if (hf) {
		// share of energy above 4 kHz and above 8 kHz (left channel), by a simple DFT over 4096-frame blocks
		const int N = 4096; double tot = 0, a4 = 0, a8 = 0;
		for (size_t b = 0; b + N <= frames && b < 44100 * 2; b += N) {
			for (int k = 1; k < N / 2; k += 2) {
				double re = 0, im = 0;
				for (int i = 0; i < N; ++i) { double w = 0.5 - 0.5 * cos(2 * 3.14159265358979 * i / N); double x = g_cap[2 * (b + i)] / 32768.0 * w; re += x * cos(2 * 3.14159265358979 * k * i / N); im -= x * sin(2 * 3.14159265358979 * k * i / N); }
				double p = re * re + im * im, fq = k * 44100.0 / N;
				tot += p; if (fq > 4000) a4 += p; if (fq > 8000) a8 += p;
			}
		}
		printf("%s hf4 %.2f%% hf8 %.2f%%\n", name, tot ? 100 * a4 / tot : 0, tot ? 100 * a8 / tot : 0);
	}
	fflush(stdout);
}

int main(int argc, char **argv)
{
	const char *tmp = argc > 1 ? argv[1] : ".";
	const char *wantProv = argc > 2 ? argv[2] : "Miles Fast 2D Positional Audio";
	int speaker = argc > 3 ? atoi(argv[3]) : 0;
	setvbuf(stdout, nullptr, _IOFBF, 1 << 16);
	g_mss = LoadLibraryA("mss32.dll");
	if (!g_mss) return 2;
	patchIAT(g_mss);
	auto redist = P<char *(__stdcall *)(const char *)>("_AIL_set_redist_directory@4");
	auto startup = P<int(__stdcall *)()>("_AIL_startup@0");
	auto pref = P<int(__stdcall *)(unsigned, int)>("_AIL_set_preference@8");
	auto qs = P<int(__stdcall *)(int, int, unsigned, int, int)>("_AIL_quick_startup@20");
	auto qh = P<void(__stdcall *)(HDIG *, void **, void **)>("_AIL_quick_handles@12");
	auto alloc = P<HSMP(__stdcall *)(HDIG)>("_AIL_allocate_sample_handle@4");
	auto initS = P<void(__stdcall *)(HSMP)>("_AIL_init_sample@4");
	auto setFile = P<int(__stdcall *)(HSMP, const void *, int)>("_AIL_set_sample_file@12");
	auto volPan = P<void(__stdcall *)(HSMP, float, float)>("_AIL_set_sample_volume_pan@12");
	auto loopS = P<void(__stdcall *)(HSMP, int)>("_AIL_set_sample_loop_count@8");
	auto startS = P<void(__stdcall *)(HSMP)>("_AIL_start_sample@4");
	auto endS = P<void(__stdcall *)(HSMP)>("_AIL_end_sample@4");
	auto openStr = P<HSTRM(__stdcall *)(HDIG, const char *, int)>("_AIL_open_stream@12");
	auto strVolPan = P<void(__stdcall *)(HSTRM, float, float)>("_AIL_set_stream_volume_pan@12");
	auto strLoop = P<void(__stdcall *)(HSTRM, int)>("_AIL_set_stream_loop_count@8");
	auto startStr = P<void(__stdcall *)(HSTRM)>("_AIL_start_stream@4");
	auto closeStr = P<void(__stdcall *)(HSTRM)>("_AIL_close_stream@4");
	auto enum3D = P<int(__stdcall *)(unsigned *, HPROV *, char **)>("_AIL_enumerate_3D_providers@12");
	auto open3D = P<int(__stdcall *)(HPROV)>("_AIL_open_3D_provider@4");
	auto spk = P<void(__stdcall *)(HPROV, int)>("_AIL_set_3D_speaker_type@8");
	auto openL = P<H3D(__stdcall *)(HPROV)>("_AIL_open_3D_listener@4");
	auto alloc3 = P<H3D(__stdcall *)(HPROV)>("_AIL_allocate_3D_sample_handle@4");
	auto file3 = P<int(__stdcall *)(H3D, const void *)>("_AIL_set_3D_sample_file@8");
	auto vol3 = P<void(__stdcall *)(H3D, float)>("_AIL_set_3D_sample_volume@8");
	auto dist3 = P<void(__stdcall *)(H3D, float, float)>("_AIL_set_3D_sample_distances@12");
	auto pos3 = P<void(__stdcall *)(H3D, float, float, float)>("_AIL_set_3D_position@16");
	auto ori3 = P<void(__stdcall *)(H3D, float, float, float, float, float, float)>("_AIL_set_3D_orientation@28");
	auto loop3 = P<void(__stdcall *)(H3D, unsigned)>("_AIL_set_3D_sample_loop_count@8");
	auto start3 = P<void(__stdcall *)(H3D)>("_AIL_start_3D_sample@4");
	auto stop3 = P<void(__stdcall *)(H3D)>("_AIL_stop_3D_sample@4");
	auto qload = P<HAUD(__stdcall *)(const char *, unsigned, int)>("_AIL_quick_load_and_play@12");
	auto qvol = P<void(__stdcall *)(HAUD, float, float)>("_AIL_quick_set_volume@12");
	auto qunload = P<void(__stdcall *)(HAUD)>("_AIL_quick_unload@4");

	redist("MSS\\");
	startup();
	printf("# DIG_USE_WAVEOUT old %d\n", pref(15, 1));
	if (!qs(1, 0, 44100, 16, 2)) { printf("quick_startup failed: %s\n", P<char *(__stdcall *)()>("_AIL_last_error@0")()); return 4; }
	HDIG dig = nullptr;
	qh(&dig, nullptr, nullptr);
	Sleep(300);
	if (!g_fmt.nSamplesPerSec) { printf("Miles did not open waveOut: stopping before anything plays\n"); return 6; }

	const double vols[] = {1.0, 0.9, 0.72, 0.56, 0.5, 0.4, 0.3, 0.2, 0.1, 0.05};
	const double pans[] = {0.0, 0.25, 0.5, 0.75, 1.0};
	char name[128];
	g_inRms = 0.5 / sqrt(2.0);

	const bool pitchMode = argc > 4 && strcmp(argv[4], "pitch") == 0;
	const bool panOnly = argc > 4 && (strcmp(argv[4], "pan") == 0 || strcmp(argv[4], "occl") == 0 || pitchMode); // 3-D cases only
	if (pitchMode) {
		// 2-D pitch as MilesAudioManager::playSample: init, volume/pan, rate = rate * shift (initFilters), THEN the file
		auto rateS = P<int(__stdcall *)(HSMP)>("_AIL_sample_playback_rate@4");
		auto setRateS = P<void(__stdcall *)(HSMP, int)>("_AIL_set_sample_playback_rate@8");
		g_freq = true;
		std::vector<uint8_t> w = makeWav(22050, 1, 2.0, false);
		HSMP s = alloc(dig);
		for (double shift : {1.25, 0.8}) {
			initS(s); volPan(s, 1.0f, 0.5f); setRateS(s, int(rateS(s) * shift)); setFile(s, w.data(), 0); loopS(s, 0); startS(s);
			sprintf_s(name, "pitch 2d rate-before-file x%.2f", shift); capture(0.15, 0.5, name);
			endS(s);
			// and after the file (not what the game does; shows Miles honours a rate set after the file)
			initS(s); setFile(s, w.data(), 0); loopS(s, 0); volPan(s, 1.0f, 0.5f); setRateS(s, int(rateS(s) * shift)); startS(s);
			sprintf_s(name, "pitch 2d rate-after-file x%.2f", shift); capture(0.15, 0.5, name);
			endS(s);
		}
	}
	// 2-D samples: mono and stereo at 22050 and 44100 Hz
	for (int ch = 1; ch <= 2 && !panOnly; ++ch)
		for (int rate : {22050, 44100}) {
			std::vector<uint8_t> w = makeWav(rate, ch, 2.0, false);
			HSMP s = alloc(dig);
			for (double v : vols) {
				initS(s); setFile(s, w.data(), 0); loopS(s, 0); volPan(s, float(v), 0.5f); startS(s);
				sprintf_s(name, "2d ch%d r%d v%.2f p0.50", ch, rate, v); capture(0.15, 0.3, name);
				endS(s);
			}
			for (double p : pans) {
				initS(s); setFile(s, w.data(), 0); loopS(s, 0); volPan(s, 1.0f, float(p)); startS(s);
				sprintf_s(name, "2d ch%d r%d v1.00 p%.2f", ch, rate, p); capture(0.15, 0.3, name);
				endS(s);
			}
		}

	// brightness: white noise at 22050 and 11025 Hz mono, 2-D, volume 1
	for (int rate : {11025, 22050, 44100}) {
		if (panOnly) break;
		std::vector<uint8_t> w = makeWav(rate, 1, 3.0, true, 0.3);
		g_inRms = 0.3 / sqrt(3.0);
		HSMP s = alloc(dig);
		initS(s); setFile(s, w.data(), 0); loopS(s, 0); volPan(s, 1.0f, 0.5f); startS(s);
		sprintf_s(name, "noise2d r%d", rate); capture(0.15, 1.0, name, true);
		endS(s);
	}
	g_inRms = 0.5 / sqrt(2.0);

	// streams from files
	for (int ch = 1; ch <= 2 && !panOnly; ++ch) {
		std::vector<uint8_t> w = makeWav(22050, ch, 3.0, false);
		std::string f = std::string(tmp) + "\\tone" + std::to_string(ch) + ".wav";
		FILE *fp = nullptr; fopen_s(&fp, f.c_str(), "wb"); fwrite(w.data(), 1, w.size(), fp); fclose(fp);
		for (double v : vols) {
			HSTRM st = openStr(dig, f.c_str(), 0);
			if (!st) { printf("open_stream failed\n"); break; }
			strLoop(st, 0); strVolPan(st, float(v), 0.5f); startStr(st);
			sprintf_s(name, "stream ch%d v%.2f p0.50", ch, v); capture(0.4, 0.3, name);
			closeStr(st);
		}
		for (double p : pans) {
			HSTRM st = openStr(dig, f.c_str(), 0);
			strLoop(st, 0); strVolPan(st, 1.0f, float(p)); startStr(st);
			sprintf_s(name, "stream ch%d v1.00 p%.2f", ch, p); capture(0.4, 0.3, name);
			closeStr(st);
		}
		// quick API (briefing voice): volume, pan
		for (double v : {1.0, 0.7, 0.5, 0.25}) {
			HAUD q = qload(f.c_str(), 0, 0);
			if (!q) { printf("quick load failed\n"); break; }
			qvol(q, float(v), 0.5f);
			sprintf_s(name, "quick ch%d v%.2f", ch, v); capture(0.3, 0.3, name);
			qunload(q);
		}
	}

	// 3-D samples
	unsigned next = 0; HPROV prov = nullptr, use = nullptr; char *pn = nullptr;
	while (enum3D(&next, &prov, &pn))
		if (strcmp(pn, wantProv) == 0) use = prov;
	if (!use || open3D(use) != 0) { printf("provider %s not opened\n", wantProv); return 5; }
	spk(use, speaker);
	H3D lis = openL(use);
	// as the game: orientation (face, up = 0,0,-1); a camera looking along +y, tilted down
	float fx = 0, fy = 0.7071f, fz = -0.7071f;
	ori3(lis, fx, fy, fz, 0, 0, -1);
	pos3(lis, 0, 0, 0);
	std::vector<uint8_t> m = makeWav(44100, 1, 2.0, false);
	H3D s3 = alloc3(use);
	if (argc > 4 && strcmp(argv[4], "occl") == 0) {
		// occlusion (the game: 1 - LowPassCutoff) on white noise straight ahead
		auto occ3 = P<void(__stdcall *)(H3D, float)>("_AIL_set_3D_sample_occlusion@8");
		std::vector<uint8_t> nz = makeWav(44100, 1, 3.0, true, 0.3);
		g_inRms = 0.3 / sqrt(3.0);
		ori3(lis, 0, 1, 0, 0, 0, -1);
		for (float o : {0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f}) {
			file3(s3, nz.data()); loop3(s3, 0); dist3(s3, 5000, 500000); vol3(s3, 1.0f); occ3(s3, o);
			pos3(s3, 0, 100, 0); start3(s3);
			sprintf_s(name, "occl %.2f", o); capture(0.1, 1.0, name, true);
			stop3(s3);
		}
		return 0;
	}
	if (pitchMode) {
		// 3-D pitch as initFilters3D: file, volume, rate = rate * shift, start
		auto rate3 = P<int(__stdcall *)(H3D)>("_AIL_3D_sample_playback_rate@4");
		auto setRate3 = P<void(__stdcall *)(H3D, int)>("_AIL_set_3D_sample_playback_rate@8");
		std::vector<uint8_t> m22 = makeWav(22050, 1, 2.0, false);
		ori3(lis, 0, 1, 0, 0, 0, -1);
		for (double shift : {1.25, 0.8, 1.05}) {
			file3(s3, m22.data()); loop3(s3, 0); dist3(s3, 5000, 500000); vol3(s3, 1.0f);
			setRate3(s3, int(rate3(s3) * shift));
			pos3(s3, 0, 100, 0); start3(s3);
			sprintf_s(name, "pitch 3d x%.2f", shift); capture(0.15, 0.5, name);
			stop3(s3);
		}
		return 0;
	}
	if (panOnly) {
		// level listener looking along +y, up (0,0,-1) as the game; sources on a circle of radius 100, then raised
		ori3(lis, 0, 1, 0, 0, 0, -1);
		for (float elev : {0.0f, 45.0f, -45.0f})
			for (int deg = 0; deg < 360; deg += 15) {
				float a = deg * 3.14159265f / 180, e = elev * 3.14159265f / 180, r = 100;
				file3(s3, m.data()); loop3(s3, 0); dist3(s3, 5000, 500000); vol3(s3, 1.0f);
				pos3(s3, r * cosf(e) * sinf(a), r * cosf(e) * cosf(a), r * sinf(e));
				start3(s3);
				sprintf_s(name, "pan e%+.0f a%03d", elev, deg); capture(0.1, 0.2, name);
				stop3(s3);
			}
		return 0;
	}
	struct { float mn, mx; const char *tag; } dists[] = {{5000, 500000, "global"}, {100, 600, "ev100_600"}, {200, 1000, "ev200_1000"}};
	for (auto &d : dists) {
		for (float r : {0.0f, 10.0f, 50.0f, 100.0f, 150.0f, 200.0f, 300.0f, 450.0f, 600.0f, 800.0f, 1000.0f, 2000.0f, 5000.0f}) {
			file3(s3, m.data()); loop3(s3, 0); dist3(s3, d.mn, d.mx); vol3(s3, 1.0f);
			pos3(s3, 0, r * 0.7071f, -r * 0.7071f); // straight ahead along the facing vector
			start3(s3);
			sprintf_s(name, "3d %s ahead r%.0f", d.tag, r); capture(0.15, 0.3, name);
			stop3(s3);
		}
	}
	for (double v : vols) {
		file3(s3, m.data()); loop3(s3, 0); dist3(s3, 5000, 500000); vol3(s3, float(v));
		pos3(s3, 0, 10, 0); start3(s3);
		sprintf_s(name, "3d vol v%.2f", v); capture(0.15, 0.3, name);
		stop3(s3);
	}
	// side positions: right vector for face (0,.707,-.707), up (0,0,-1)
	for (float ang : {-90.f, -60.f, -30.f, 0.f, 30.f, 60.f, 90.f, 180.f}) {
		float a = ang * 3.14159265f / 180, r = 100;
		for (int sx : {1, -1}) {
			file3(s3, m.data()); loop3(s3, 0); dist3(s3, 5000, 500000); vol3(s3, 1.0f);
			pos3(s3, sx * r * sinf(a), r * cosf(a), 0);
			start3(s3);
			sprintf_s(name, "3d angle %+.0f x%+d", ang, sx); capture(0.15, 0.3, name);
			stop3(s3);
		}
	}
	return 0;
}
