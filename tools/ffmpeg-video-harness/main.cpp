#define NOMINMAX
// Harness: runs the real FFmpegVideoPlayer / FFmpegFile / FFmpegMovieAudio code of go-video on copies of the
// game's .bik files, with the exact call patterns of the game's callers (LoadScreen/ScoreScreen/Display,
// WindowVideoManager/InGameUI, LoadScreen's min-spec frameGoto). No game, no GameData access.
#include "VideoDevice/FFmpeg/FFmpegVideoPlayer.h"
#include "VideoDevice/FFmpeg/FFmpegMovieAudio.h"
#include "Common/FileSystem.h"
#include "Common/GameAudio.h"
#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"

#include <windows.h>
#include <mmsystem.h>
#include <math.h>
#include <chrono>
#include <thread>
#include <vector>

int g_harnessVerbose = 0;
const AsciiString AsciiString::TheEmptyString;
std::map<AsciiString, AsciiString> g_harnessOptions;
static FileSystem s_fs;
static AudioManager s_audio;
static GlobalData s_globalData;
FileSystem *TheFileSystem = &s_fs;
AudioManager *TheAudio = &s_audio;
GlobalData *TheGlobalData = &s_globalData;

// ---- a video buffer laid out like W3DVideoBuffer (texture padded to a power of two)
class TestBuffer : public VideoBuffer
{
public:
	TestBuffer(Type t, int w, int h, int bpp) : VideoBuffer(t), m_bpp(bpp)
	{
		m_width = w; m_height = h;
		m_textureWidth = 1; while ((int)m_textureWidth < w) m_textureWidth <<= 1;
		m_textureHeight = 1; while ((int)m_textureHeight < h) m_textureHeight <<= 1;
		m_pitch = m_textureWidth * bpp;
		m_mem.assign((size_t)m_pitch * m_textureHeight, 0xCD);
	}
	virtual void *lock() override { ++m_locks; return m_mem.data(); }
	virtual void unlock() override { ++m_unlocks; }
	uint64_t hash() const
	{
		uint64_t h = 1469598103934665603ull;
		for (UnsignedInt y = 0; y < m_height; ++y)
			for (UnsignedInt x = 0; x < m_width * (UnsignedInt)m_bpp; ++x) { h ^= m_mem[(size_t)y * m_pitch + x]; h *= 1099511628211ull; }
		return h;
	}
	const UnsignedByte *pixel(int x, int y) const { return &m_mem[(size_t)y * m_pitch + (size_t)x * m_bpp]; }
	std::vector<UnsignedByte> m_mem;
	int m_bpp;
	int m_locks = 0, m_unlocks = 0;
};

// ---- counting sound output (installed through the real factory hook)
struct CountingOutput : public MovieAudioOutput
{
	static Int64 s_total; static int s_rate, s_channels, s_flushes, s_opens; static Real s_gain; static bool s_reportDry;
	virtual Bool open(Int rate, Int ch) override { s_rate = rate; s_channels = ch; ++s_opens; return true; }
	virtual void queue(const float *samples, Int frames) override { (void)samples; s_total += frames; }
	virtual Int64 framesPending() override { return s_reportDry ? 0 : (1 << 30); }
	virtual void flush() override { ++s_flushes; }
	virtual void setGain(Real g) override { s_gain = g; }
	virtual void service() override {}
};
Int64 CountingOutput::s_total = 0; int CountingOutput::s_rate = 0, CountingOutput::s_channels = 0, CountingOutput::s_flushes = 0, CountingOutput::s_opens = 0;
Real CountingOutput::s_gain = -1; bool CountingOutput::s_reportDry = false;
static MovieAudioOutput *makeCounting() { return new CountingOutput; }

static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static void resetCounts() { CountingOutput::s_total = 0; CountingOutput::s_flushes = 0; CountingOutput::s_opens = 0; CountingOutput::s_gain = -1; }

int main(int argc, char **argv)
{
	if (argc < 3) { fprintf(stderr, "usage: harness <root> <mode> [movie...]\n"); return 2; }
	// Idle priority, except for timing runs (HARNESS_NORMAL_PRIORITY=1): an idle process on a busy PC is starved and
	// its pacing says nothing about the game, whose main thread runs at normal priority.
	SetPriorityClass(GetCurrentProcess(), getenv("HARNESS_NORMAL_PRIORITY") ? NORMAL_PRIORITY_CLASS : IDLE_PRIORITY_CLASS);
	// The game runs with a 1 ms timer (FramePacer, WW3D), so Sleep(1) in its video loops sleeps about 1 ms.
	timeBeginPeriod(1);
	s_fs.m_root = argv[1];
	const std::string mode = argv[2];
	g_harnessVerbose = getenv("HARNESS_VERBOSE") ? 1 : 0;
	int failures = 0;

	if (mode == "xaudio2") {
		// Real XAudio2 output at gain 0 (silent): open, queue 1 s in 20 chunks, wait for it to play out.
		FFmpegMovieAudio_SetFactory(nullptr);
		MovieAudioOutput *out = FFmpegMovieAudio_Create();
		Bool ok = out->open(44100, 2);
		out->setGain(0.0f);
		std::vector<float> silence(2205 * 2, 0.0f);
		for (int i = 0; ok && i < 20; ++i) out->queue(silence.data(), 2205);
		Int64 first = out->framesPending();
		double t0 = now(); Int64 pending = first;
		while (ok && pending > 0 && now() - t0 < 3.0) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); pending = out->framesPending(); }
		printf("xaudio2 open=%d queued=%lld drained_in=%.3fs remaining=%lld\n", (int)ok, (long long)first, now() - t0, (long long)pending);
		delete out;
		FFmpegMovieAudio_Shutdown();
		return ok && pending == 0 ? 0 : 1;
	}

	if (mode == "select") {
		// The run-time switch: default Bink, RemasterVideo = FFmpeg picks FFmpeg (32-bit build).
		VideoPlayerInterface *a = FFmpegVideoPlayer::createSelectedPlayer();
		g_harnessOptions[AsciiString("RemasterVideo")] = AsciiString(" ffmpeg ");
		VideoPlayerInterface *b = FFmpegVideoPlayer::createSelectedPlayer();
		g_harnessOptions[AsciiString("RemasterVideo")] = AsciiString("Bink");
		VideoPlayerInterface *c = FFmpegVideoPlayer::createSelectedPlayer();
		printf("select default=%s ffmpeg-key=%s bink-key=%s lgpl=%d\n", dynamic_cast<FFmpegVideoPlayer *>(a) ? "FFmpeg" : "Bink",
			dynamic_cast<FFmpegVideoPlayer *>(b) ? "FFmpeg" : "Bink", dynamic_cast<FFmpegVideoPlayer *>(c) ? "FFmpeg" : "Bink",
			(int)FFmpegVideoPlayer::librariesAreLGPL());
		return 0;
	}

	FFmpegMovieAudio_SetFactory(makeCounting);
	FFmpegVideoPlayer player;
	player.init();

	for (int i = 3; i < argc; ++i) {
		const char *title = argv[i];
		resetCounts();
		double t0 = now();
		VideoStreamInterface *s = player.open(AsciiString(title));
		if (!s) { printf("%s: OPEN FAILED\n", title); ++failures; continue; }
		const int count = s->frameCount(), w = s->width(), h = s->height();
		TestBuffer buf(VideoBuffer::TYPE_X8R8G8B8, w, h, 4);

		if (mode == "load") {
			// LoadScreen / ScoreScreen: while (frameIndex < frameCount - 1) { ready? decompress, render, next }
			// isFrameReady is honoured only with "pace"; here frames are taken as fast as they decode.
			int rendered = 0, guard = 0; uint64_t firstHash = 0, lastHash = 0; bool orderOk = true; int expect = 0;
			while (s->frameIndex() < s->frameCount() - 1) {
				if (++guard > count + 5) { orderOk = false; break; }
				if (s->frameIndex() != expect) orderOk = false;
				s->frameDecompress(); s->frameRender(&buf); s->frameNext(); ++expect;
				if (rendered == 0) firstHash = buf.hash();
				lastHash = buf.hash();
				++rendered;
			}
			// Display::update renders frameCount()-1 too before stopping.
			s->frameDecompress(); s->frameRender(&buf); uint64_t finalHash = buf.hash();
			Int64 samples = CountingOutput::s_total;
			bool ok = orderOk && rendered == count - 1 && s->frameIndex() == count - 1 && buf.m_locks == buf.m_unlocks;
			printf("%s: load frames=%d rendered=%d end_index=%d %dx%d fps=%d/%d audio=%s rate=%d ch=%d samples=%lld gain=%.4f first=%016llx last=%016llx final=%016llx %.2fs %s\n",
				title, count, rendered, s->frameIndex(), w, h, 0, 0, CountingOutput::s_opens ? "yes" : "no", CountingOutput::s_rate,
				CountingOutput::s_channels, (long long)samples, CountingOutput::s_gain, (unsigned long long)firstHash,
				(unsigned long long)lastHash, (unsigned long long)finalHash, now() - t0, ok ? "OK" : "FAIL");
			if (!ok) ++failures;
		}
		else if (mode == "loop") {
			// WindowVideoManager / InGameUI: render, next; frameIndex() == 0 means the movie wrapped.
			std::vector<uint64_t> pass1, pass2; int wraps = 0, steps = 0; Int64 audioPass1 = -1;
			while (wraps < 2 && steps < 3 * count + 10) {
				s->frameDecompress(); s->frameRender(&buf);
				(wraps == 0 ? pass1 : pass2).push_back(buf.hash());
				s->frameNext(); ++steps;
				if (s->frameIndex() == 0) { ++wraps; if (wraps == 1) audioPass1 = CountingOutput::s_total; }
			}
			Int64 audioPass2 = CountingOutput::s_total - audioPass1;
			bool ok = wraps == 2 && (int)pass1.size() == count && pass1 == pass2;
			printf("%s: loop frames=%d pass1=%zu pass2=%zu identical=%d audio_pass1=%lld audio_pass2=%lld %.2fs %s\n", title, count,
				pass1.size(), pass2.size(), (int)(pass1 == pass2), (long long)audioPass1, (long long)audioPass2, now() - t0, ok ? "OK" : "FAIL");
			if (!ok) ++failures;
		}
		else if (mode == "goto") {
			// LoadScreen min-spec: frameGoto(frameCount()) then wait for isFrameReady, decompress, render: the last frame.
			uint64_t lastSeq = 0;
			for (int f = 0; f < count; ++f) { s->frameDecompress(); s->frameRender(&buf); lastSeq = buf.hash(); if (f + 1 < count) s->frameNext(); }
			Int64 audioBefore = CountingOutput::s_total;
			s->frameGoto(0); s->frameDecompress(); s->frameRender(&buf); uint64_t first = buf.hash(); int idxFirst = s->frameIndex();
			s->frameGoto(s->frameCount());
			double tw = now(); while (!s->isFrameReady() && now() - tw < 5.0) Sleep(1);
			s->frameDecompress(); s->frameRender(&buf);
			bool ok = buf.hash() == lastSeq && s->frameIndex() == count - 1 && idxFirst == 0 && CountingOutput::s_total == audioBefore
				&& CountingOutput::s_flushes == (CountingOutput::s_opens > 0 ? 2 : 0);	// silent movies have no output to flush
			printf("%s: goto last_matches=%d index=%d goto0_index=%d first=%016llx audio_during_goto=%lld flushes=%d %s\n", title,
				(int)(buf.hash() == lastSeq), s->frameIndex(), idxFirst, (unsigned long long)first,
				(long long)(CountingOutput::s_total - audioBefore), CountingOutput::s_flushes, ok ? "OK" : "FAIL");
			if (!ok) ++failures;
		}
		else if (mode == "pace" || mode == "stall") {
			// Real pacing, load-screen loop with Sleep(1) as the game does; "stall" freezes the caller 1.5 s mid-way.
			int n = 0; bool stalled = false;
			double start = now();
			while (s->frameIndex() < s->frameCount() - 1) {
				if (!s->isFrameReady()) { Sleep(1); continue; }
				s->frameDecompress(); s->frameRender(&buf); s->frameNext(); ++n;
				if (mode == "stall" && !stalled && n == count / 2) { Sleep(1500); stalled = true; }
			}
			double took = now() - start;
			printf("%s: %s frames=%d took=%.3fs\n", title, mode.c_str(), count, took);
		}
		else if (mode == "formats") {
			// The four VideoBuffer formats: BGRA and BGR24 must hold the same colours, 565/555 their top bits.
			TestBuffer b32(VideoBuffer::TYPE_X8R8G8B8, w, h, 4), b24(VideoBuffer::TYPE_R8G8B8, w, h, 3);
			TestBuffer b565(VideoBuffer::TYPE_R5G6B5, w, h, 2), b555(VideoBuffer::TYPE_X1R5G5B5, w, h, 2);
			for (int f = 0; f < count / 2; ++f) s->frameNext();
			s->frameDecompress(); s->frameRender(&b32); s->frameRender(&b24); s->frameRender(&b565); s->frameRender(&b555);
			int bad24 = 0, bad565 = 0, bad555 = 0, alpha = 0, max565 = 0, max555 = 0;
			for (int y = 0; y < h; y += 7) for (int x = 0; x < w; x += 5) {
				const UnsignedByte *p = b32.pixel(x, y), *q = b24.pixel(x, y);
				if (p[0] != q[0] || p[1] != q[1] || p[2] != q[2]) ++bad24;
				if (p[3] != 255) ++alpha;
				const unsigned v = b565.pixel(x, y)[0] | (b565.pixel(x, y)[1] << 8);
				const int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
				const int d565 = std::max(abs(r - (p[2] >> 3)), std::max(abs(g - (p[1] >> 2)), abs(b - (p[0] >> 3))));
				max565 = std::max(max565, d565); if (d565 > 2) ++bad565;
				const unsigned u = b555.pixel(x, y)[0] | (b555.pixel(x, y)[1] << 8);
				const int d555 = std::max(abs((int)((u >> 10) & 31) - (p[2] >> 3)), std::max(abs((int)((u >> 5) & 31) - (p[1] >> 3)), abs((int)(u & 31) - (p[0] >> 3))));
				max555 = std::max(max555, d555); if (d555 > 2 || (u & 0x8000)) ++bad555;
			}
			// Write the BGRA frame as a PPM for a look by eye.
			char ppm[512]; snprintf(ppm, sizeof(ppm), "%s/frame_%s.ppm", getenv("HARNESS_OUT") ? getenv("HARNESS_OUT") : ".", title);
			if (FILE *f = fopen(ppm, "wb")) {
				fprintf(f, "P6\n%d %d\n255\n", w, h);
				for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { const UnsignedByte *p = b32.pixel(x, y); fputc(p[2], f); fputc(p[1], f); fputc(p[0], f); }
				fclose(f);
			}
			bool ok = bad24 == 0 && bad565 == 0 && bad555 == 0 && alpha == 0;
			printf("%s: formats bgr24_mismatch=%d rgb565_off=%d (max %d) rgb555_off=%d (max %d) alpha_not_255=%d %s\n", title, bad24, bad565, max565, bad555, max555, alpha, ok ? "OK" : "FAIL");
			if (!ok) ++failures;
		}
		else if (mode == "silent") {
			// The audio manager gave no movie handle (sound off / no device): no output is opened.
			s->close(); player.deinit();
			s_audio.m_haveMovieHandle = false;
			FFmpegVideoPlayer p2; p2.init();
			resetCounts();
			VideoStreamInterface *s2 = p2.open(AsciiString(title));
			for (int f = 0; f < 10 && s2; ++f) { s2->frameDecompress(); s2->frameNext(); }
			printf("%s: silent outputs_opened=%d samples=%lld %s\n", title, CountingOutput::s_opens, (long long)CountingOutput::s_total,
				CountingOutput::s_opens == 0 ? "OK" : "FAIL");
			if (CountingOutput::s_opens != 0) ++failures;
			if (s2) s2->close();
			s_audio.m_haveMovieHandle = true;
			continue;
		}
		else if (mode == "volume") {
			// Speech slider: setVolume on the player reaches every open stream; Bink's formula.
			s_audio.m_speechVolume = 0.5f;
			player.setVolume(0.5f);
			Real g = CountingOutput::s_gain;
			player.setVolume(0.0f);
			Real g0 = CountingOutput::s_gain;
			s_audio.m_speechVolume = 1.0f;
			const bool ok = fabsf(g - (32768 * 41 / 100) / 32768.0f) < 1e-6f && fabsf(g0 - (32768 * 1 / 100) / 32768.0f) < 1e-6f;
			printf("%s: volume gain@0.5=%.6f gain@0=%.6f %s\n", title, g, g0, ok ? "OK" : "FAIL");
			if (!ok) ++failures;
		}
		s->close();
	}
	player.deinit();
	printf("failures=%d\n", failures);
	return failures ? 1 : 0;
}
