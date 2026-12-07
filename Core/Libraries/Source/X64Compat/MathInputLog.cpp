// 0 Hour Remastered (Phase 5, x64 chunk 2): maths input logging, diagnostic build only.
//
// Built only with the CMake option RTS_X64_MATH_INPUT_LOG=ON (never in a release exe). CrtFloatX64.cpp then
// calls these functions with every argument passed to sinf, cosf, tanf, asinf, acosf, atanf, atan2f, powf and
// to the double sin, cos, tan, asin, acos, atan, atan2, pow. Each distinct input is kept once. At exit the sets
// are written to the folder named by the environment variable ZHR_MATHLOG_DIR (nothing is written if it is not
// set), one file per function: <name>.<pid>.bin, raw little-endian records:
//   float functions   4 bytes (the float's bits)        two-float functions  8 bytes (first arg, second arg)
//   double functions  8 bytes (the double's bits)       two-double functions 16 bytes (first arg, second arg)
// The offline checker (root repo tools/x64/mathcheck.cpp) evaluates the logged inputs on x86 and x64 and
// compares the results bit for bit. Inputs are the same on both builds as long as the game runs in sync, so
// logging on x64 only is enough.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <windows.h>

namespace
{
enum Kind { K_F1, K_F2, K_D1, K_D2 };
struct Fn
{
	const char *name;
	Kind kind;
};
// Same order as the ZHR_ML_* ids in CrtFloatX64.cpp.
const Fn kFns[] =
{
	{ "sinf", K_F1 }, { "cosf", K_F1 }, { "tanf", K_F1 }, { "asinf", K_F1 }, { "acosf", K_F1 }, { "atanf", K_F1 },
	{ "atan2f", K_F2 }, { "powf", K_F2 },
	{ "sin", K_D1 }, { "cos", K_D1 }, { "tan", K_D1 }, { "asin", K_D1 }, { "acos", K_D1 }, { "atan", K_D1 },
	{ "atan2", K_D2 }, { "pow", K_D2 },
};
const int kNumFns = (int)(sizeof(kFns) / sizeof(kFns[0]));

struct PairHash
{
	size_t operator()(const std::pair<uint64_t, uint64_t> &p) const
	{
		return (size_t)(p.first * 0x9E3779B97F4A7C15ull ^ (p.second + 0x632BE59BD9B4E019ull + (p.first << 6)));
	}
};

struct Logger
{
	std::mutex lock;
	std::unordered_set<uint64_t> single[kNumFns];
	std::unordered_set<std::pair<uint64_t, uint64_t>, PairHash> pairs[kNumFns];
	bool written = false;

	~Logger() { write(); }

	void write()
	{
		std::lock_guard<std::mutex> guard(lock);
		if (written)
			return;
		written = true;
		char dir[1024];
		const DWORD n = GetEnvironmentVariableA("ZHR_MATHLOG_DIR", dir, sizeof(dir));
		if (n == 0 || n >= sizeof(dir))
			return;
		const DWORD pid = GetCurrentProcessId();
		for (int i = 0; i < kNumFns; ++i)
		{
			char path[1200];
			snprintf(path, sizeof(path), "%s\\%s.%lu.bin", dir, kFns[i].name, (unsigned long)pid);
			FILE *fp = fopen(path, "wb");
			if (fp == nullptr)
				continue;
			switch (kFns[i].kind)
			{
			case K_F1:
				for (uint64_t v : single[i]) { const uint32_t u = (uint32_t)v; fwrite(&u, 4, 1, fp); }
				break;
			case K_D1:
				for (uint64_t v : single[i]) fwrite(&v, 8, 1, fp);
				break;
			case K_F2:
				for (const auto &p : pairs[i]) { const uint32_t u[2] = { (uint32_t)p.first, (uint32_t)p.second }; fwrite(u, 4, 2, fp); }
				break;
			case K_D2:
				for (const auto &p : pairs[i]) { fwrite(&p.first, 8, 1, fp); fwrite(&p.second, 8, 1, fp); }
				break;
			}
			fclose(fp);
		}
	}
};

Logger &logger()
{
	static Logger *s_logger = new Logger();	// never destroyed by the CRT; written by the atexit hook below
	return *s_logger;
}

void writeAtExit()
{
	logger().write();
}

struct Register
{
	Register() { logger(); atexit(writeAtExit); }
};
Register s_register;

inline uint64_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
inline uint64_t dbits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
} // namespace

extern "C" void zhr_mathlog_f1(int id, float x)
{
	Logger &l = logger();
	std::lock_guard<std::mutex> guard(l.lock);
	l.single[id].insert(fbits(x));
}

extern "C" void zhr_mathlog_f2(int id, float y, float x)
{
	Logger &l = logger();
	std::lock_guard<std::mutex> guard(l.lock);
	l.pairs[id].insert(std::make_pair(fbits(y), fbits(x)));
}

extern "C" void zhr_mathlog_d1(int id, double x)
{
	Logger &l = logger();
	std::lock_guard<std::mutex> guard(l.lock);
	l.single[id].insert(dbits(x));
}

extern "C" void zhr_mathlog_d2(int id, double y, double x)
{
	Logger &l = logger();
	std::lock_guard<std::mutex> guard(l.lock);
	l.pairs[id].insert(std::make_pair(dbits(y), dbits(x)));
}
