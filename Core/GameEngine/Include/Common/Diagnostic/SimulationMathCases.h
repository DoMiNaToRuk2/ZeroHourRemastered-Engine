/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 TheSuperHackers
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

// 0 Hour Remastered (Phase 5, x64 chunk 2): the scalar maths that frozen game logic calls, as one table.
//
// Each entry evaluates one function on one input given as raw bits and returns the raw bits of the result,
// so two builds (x86 and x64) can hash identical input sets and compare. The list was taken from a scan of
// every frozen logic file (tools/frozen-paths.txt): WWMath (frozen wwmath.h), the Trig.cpp wrappers (which
// are sinf, cosf, tanf, acosf, asinf), the float C runtime functions and the double ones logic calls with
// float arguments (sqrt, sin, cos, atan2, pow, ...).
//
// Used by SimulationMathCrc::writeReport (inside the game, sampled inputs) and by the offline checker
// tools/x64/mathcheck.cpp in the root repo (exhaustive inputs, and inputs logged from real games). Header
// only, and it needs nothing but wwmath.h and the C runtime, so both can include it.
//
// It must be compiled with the game's floating-point flags (/fp:precise, no /arch:AVX2) so the calls are
// generated exactly as in the logic code.

#pragma once

#include "WWMath/wwmath.h"
#include <math.h>
#include <string.h>
#include <stdint.h>

namespace SimMath
{

enum Kind
{
	KIND_F1,	// one float argument (input: low 32 bits)
	KIND_D1,	// one double argument (input: 64 bits)
	KIND_F2,	// two float arguments (input: high 32 bits = first, low 32 bits = second)
	KIND_D2,	// two double arguments, given as two floats as above (logic passes floats)
};

typedef uint64_t (*EvalFn)(uint64_t in);

struct Case
{
	const char *name;
	Kind kind;
	EvalFn eval;
};

inline float bitsToFloat(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
inline uint32_t floatToBits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
inline double bitsToDouble(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
inline uint64_t doubleToBits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }

#if defined(_MSC_VER)
#define ZHR_SIMMATH_NOINLINE __declspec(noinline)
#else
#define ZHR_SIMMATH_NOINLINE __attribute__((noinline))
#endif

#define ZHR_SIMMATH_F1(id, expr) \
	static ZHR_SIMMATH_NOINLINE uint64_t id(uint64_t in) { const float x = bitsToFloat((uint32_t)in); return floatToBits(expr); }
#define ZHR_SIMMATH_I1(id, expr) \
	static ZHR_SIMMATH_NOINLINE uint64_t id(uint64_t in) { const float x = bitsToFloat((uint32_t)in); return (uint32_t)(expr); }
#define ZHR_SIMMATH_D1(id, expr) \
	static ZHR_SIMMATH_NOINLINE uint64_t id(uint64_t in) { const double x = bitsToDouble(in); return doubleToBits(expr); }
#define ZHR_SIMMATH_D1F(id, expr) \
	static ZHR_SIMMATH_NOINLINE uint64_t id(uint64_t in) { const double x = bitsToDouble(in); return floatToBits((float)(expr)); }
#define ZHR_SIMMATH_D2F(id, expr) \
	static ZHR_SIMMATH_NOINLINE uint64_t id(uint64_t in) { const double y = bitsToFloat((uint32_t)(in >> 32)); const double x = bitsToFloat((uint32_t)in); return floatToBits((float)(expr)); }
#define ZHR_SIMMATH_F2(id, expr) \
	static ZHR_SIMMATH_NOINLINE uint64_t id(uint64_t in) { const float y = bitsToFloat((uint32_t)(in >> 32)); const float x = bitsToFloat((uint32_t)in); return floatToBits(expr); }
#define ZHR_SIMMATH_D2(id, expr) \
	static ZHR_SIMMATH_NOINLINE uint64_t id(uint64_t in) { const double y = bitsToFloat((uint32_t)(in >> 32)); const double x = bitsToFloat((uint32_t)in); return doubleToBits(expr); }

// WWMath (frozen wwmath.h; the x64 build uses the user-approved bit-identical replacements)
ZHR_SIMMATH_F1(wwSin, WWMath::Sin(x))
ZHR_SIMMATH_F1(wwCos, WWMath::Cos(x))
ZHR_SIMMATH_F1(wwSqrt, WWMath::Sqrt(x))
ZHR_SIMMATH_F1(wwInvSqrt, WWMath::Inv_Sqrt(x))
ZHR_SIMMATH_I1(wwFloatToLong, WWMath::Float_To_Long(x))
ZHR_SIMMATH_I1(wwFloatToIntChop, WWMath::Float_To_Int_Chop(x))
ZHR_SIMMATH_I1(wwFloatToIntFloor, WWMath::Float_To_Int_Floor(x))
ZHR_SIMMATH_F1(wwFastSin, WWMath::Fast_Sin(x))
ZHR_SIMMATH_F1(wwFastCos, WWMath::Fast_Cos(x))
ZHR_SIMMATH_F1(wwFastInvSin, WWMath::Fast_Inv_Sin(x))
ZHR_SIMMATH_F1(wwFastAcos, WWMath::Fast_Acos(x))
ZHR_SIMMATH_F1(wwFastAsin, WWMath::Fast_Asin(x))
ZHR_SIMMATH_F1(wwAcos, WWMath::Acos(x))
ZHR_SIMMATH_F1(wwAsin, WWMath::Asin(x))
ZHR_SIMMATH_F1(wwAtan, WWMath::Atan(x))
ZHR_SIMMATH_F1(wwFloor, WWMath::Floor(x))
ZHR_SIMMATH_F1(wwCeil, WWMath::Ceil(x))
ZHR_SIMMATH_F1(wwNormalizeAngle, WWMath::Normalize_Angle(x))
ZHR_SIMMATH_F2(wwAtan2, WWMath::Atan2(y, x))

// Float C runtime (on x86 these are the header's (float)f((double)x) wrappers; on x64 CrtFloatX64.cpp)
ZHR_SIMMATH_F1(crtSinf, sinf(x))
ZHR_SIMMATH_F1(crtCosf, cosf(x))
ZHR_SIMMATH_F1(crtTanf, tanf(x))
ZHR_SIMMATH_F1(crtAsinf, asinf(x))
ZHR_SIMMATH_F1(crtAcosf, acosf(x))
ZHR_SIMMATH_F1(crtAtanf, atanf(x))
ZHR_SIMMATH_F1(crtExpf, expf(x))
ZHR_SIMMATH_F1(crtLogf, logf(x))
ZHR_SIMMATH_F1(crtLog10f, log10f(x))
ZHR_SIMMATH_F1(crtSqrtf, sqrtf(x))
ZHR_SIMMATH_F1(crtSinhf, sinhf(x))
ZHR_SIMMATH_F1(crtCoshf, coshf(x))
ZHR_SIMMATH_F1(crtTanhf, tanhf(x))
ZHR_SIMMATH_F1(crtFloorf, floorf(x))
ZHR_SIMMATH_F1(crtCeilf, ceilf(x))
ZHR_SIMMATH_I1(crtLroundf, lroundf(x))
ZHR_SIMMATH_F2(crtAtan2f, atan2f(y, x))
ZHR_SIMMATH_F2(crtPowf, powf(y, x))
ZHR_SIMMATH_F2(crtFmodf, fmodf(y, x))

// Double C runtime, called by logic with float (or double) arguments
ZHR_SIMMATH_D1(crtSin, sin(x))
ZHR_SIMMATH_D1(crtCos, cos(x))
ZHR_SIMMATH_D1(crtTan, tan(x))
ZHR_SIMMATH_D1(crtAsin, asin(x))
ZHR_SIMMATH_D1(crtAcos, acos(x))
ZHR_SIMMATH_D1(crtAtan, atan(x))
ZHR_SIMMATH_D1(crtSqrt, sqrt(x))
ZHR_SIMMATH_D1(crtExp, exp(x))
ZHR_SIMMATH_D1(crtLog, log(x))
ZHR_SIMMATH_D1(crtLog10, log10(x))
ZHR_SIMMATH_D1(crtFloor, floor(x))
ZHR_SIMMATH_D1(crtCeil, ceil(x))
ZHR_SIMMATH_D2(crtAtan2, atan2(y, x))
ZHR_SIMMATH_D2(crtPow, pow(y, x))
ZHR_SIMMATH_D2(crtFmod, fmod(y, x))

// The same double functions with the result stored into a float (Real r = sin(x);), which is how logic
// mostly uses them: a 1-ulp difference in the double result only matters when it changes the float.
ZHR_SIMMATH_D1F(crtSinF, sin(x))
ZHR_SIMMATH_D1F(crtCosF, cos(x))
ZHR_SIMMATH_D1F(crtTanF, tan(x))
ZHR_SIMMATH_D1F(crtAsinF, asin(x))
ZHR_SIMMATH_D1F(crtAcosF, acos(x))
ZHR_SIMMATH_D1F(crtAtanF, atan(x))
ZHR_SIMMATH_D2F(crtAtan2F, atan2(y, x))
ZHR_SIMMATH_D2F(crtPowF, pow(y, x))

#undef ZHR_SIMMATH_F1
#undef ZHR_SIMMATH_I1
#undef ZHR_SIMMATH_D1
#undef ZHR_SIMMATH_F2
#undef ZHR_SIMMATH_D2
#undef ZHR_SIMMATH_D1F
#undef ZHR_SIMMATH_D2F

static const Case kCases[] =
{
	{ "ww_sin", KIND_F1, wwSin },
	{ "ww_cos", KIND_F1, wwCos },
	{ "ww_sqrt", KIND_F1, wwSqrt },
	{ "ww_inv_sqrt", KIND_F1, wwInvSqrt },
	{ "ww_float_to_long", KIND_F1, wwFloatToLong },
	{ "ww_float_to_int_chop", KIND_F1, wwFloatToIntChop },
	{ "ww_float_to_int_floor", KIND_F1, wwFloatToIntFloor },
	{ "ww_fast_sin", KIND_F1, wwFastSin },
	{ "ww_fast_cos", KIND_F1, wwFastCos },
	{ "ww_fast_inv_sin", KIND_F1, wwFastInvSin },
	{ "ww_fast_acos", KIND_F1, wwFastAcos },
	{ "ww_fast_asin", KIND_F1, wwFastAsin },
	{ "ww_acos", KIND_F1, wwAcos },
	{ "ww_asin", KIND_F1, wwAsin },
	{ "ww_atan", KIND_F1, wwAtan },
	{ "ww_floor", KIND_F1, wwFloor },
	{ "ww_ceil", KIND_F1, wwCeil },
	{ "ww_normalize_angle", KIND_F1, wwNormalizeAngle },
	{ "ww_atan2", KIND_F2, wwAtan2 },
	{ "sinf", KIND_F1, crtSinf },
	{ "cosf", KIND_F1, crtCosf },
	{ "tanf", KIND_F1, crtTanf },
	{ "asinf", KIND_F1, crtAsinf },
	{ "acosf", KIND_F1, crtAcosf },
	{ "atanf", KIND_F1, crtAtanf },
	{ "expf", KIND_F1, crtExpf },
	{ "logf", KIND_F1, crtLogf },
	{ "log10f", KIND_F1, crtLog10f },
	{ "sqrtf", KIND_F1, crtSqrtf },
	{ "sinhf", KIND_F1, crtSinhf },
	{ "coshf", KIND_F1, crtCoshf },
	{ "tanhf", KIND_F1, crtTanhf },
	{ "floorf", KIND_F1, crtFloorf },
	{ "ceilf", KIND_F1, crtCeilf },
	{ "lroundf", KIND_F1, crtLroundf },
	{ "atan2f", KIND_F2, crtAtan2f },
	{ "powf", KIND_F2, crtPowf },
	{ "fmodf", KIND_F2, crtFmodf },
	{ "sin", KIND_D1, crtSin },
	{ "cos", KIND_D1, crtCos },
	{ "tan", KIND_D1, crtTan },
	{ "asin", KIND_D1, crtAsin },
	{ "acos", KIND_D1, crtAcos },
	{ "atan", KIND_D1, crtAtan },
	{ "sqrt", KIND_D1, crtSqrt },
	{ "exp", KIND_D1, crtExp },
	{ "log", KIND_D1, crtLog },
	{ "log10", KIND_D1, crtLog10 },
	{ "floor", KIND_D1, crtFloor },
	{ "ceil", KIND_D1, crtCeil },
	{ "atan2", KIND_D2, crtAtan2 },
	{ "pow", KIND_D2, crtPow },
	{ "fmod", KIND_D2, crtFmod },
	{ "sin_f", KIND_D1, crtSinF },
	{ "cos_f", KIND_D1, crtCosF },
	{ "tan_f", KIND_D1, crtTanF },
	{ "asin_f", KIND_D1, crtAsinF },
	{ "acos_f", KIND_D1, crtAcosF },
	{ "atan_f", KIND_D1, crtAtanF },
	{ "atan2_f", KIND_D2, crtAtan2F },
	{ "pow_f", KIND_D2, crtPowF },
};

static const int kNumCases = (int)(sizeof(kCases) / sizeof(kCases[0]));

// 64-bit hash over (input, result) pairs, in input order. Multiply-xorshift rounds, so a difference in any bit
// (also the top bit, e.g. the sign of a NaN) reaches every bit of the hash; plain FNV-1a over 64-bit words
// does not carry high-bit differences downwards and two of them can cancel.
struct Hash
{
	uint64_t h;
	uint64_t n;
	Hash() : h(1469598103934665603ull), n(0) {}
	void add(uint64_t in, uint64_t out)
	{
		h = (h ^ in) * 0x9E3779B97F4A7C15ull;
		h ^= h >> 32;
		h = (h ^ out) * 0xBF58476D1CE4E5B9ull;
		h ^= h >> 29;
		++n;
	}
};

// Deterministic sample inputs for the in-game report (the offline checker goes exhaustive instead).
// Mixes game-like values (angles in radians and degrees, distances, unit-range values for asin/acos, small
// and large magnitudes) with random bit patterns. The same index gives the same input on every build.
inline uint64_t sampleInput(Kind kind, uint32_t i)
{
	uint64_t s = 0x9E3779B97F4A7C15ull * (uint64_t)(i + 1);
	s ^= s >> 31; s *= 0xBF58476D1CE4E5B9ull; s ^= s >> 27; s *= 0x94D049BB133111EBull; s ^= s >> 31;
	const uint32_t r = (uint32_t)s;
	const uint32_t r2 = (uint32_t)(s >> 32);
	float a;
	switch (i & 7)
	{
	case 0: a = (float)(int32_t)(r % 2000001u - 1000000) / 4096.0f; break;			// radians, |x| < 245
	case 1: a = (float)(int32_t)(r % 720001u - 360000) * 0.0174532925f / 100.0f; break;	// degrees to radians
	case 2: a = (float)(int32_t)(r % 4000001u - 2000000) / 2000000.0f; break;			// [-1, 1]
	case 3: a = (float)(r % 10000000u) / 16.0f; break;									// distances, squared distances
	case 4: a = bitsToFloat(r); break;													// any bit pattern
	case 5: a = bitsToFloat((r & 0x807FFFFFu) | ((100u + (r2 % 56u)) << 23)); break;	// magnitudes 2^-27 .. 2^28
	case 6: a = (float)(int32_t)r2 * (1.0f / 1048576.0f); break;						// |x| < 2048, fine steps
	default: a = bitsToFloat((r & 0x807FFFFFu) | ((60u + (r2 % 136u)) << 23)); break;	// 2^-67 .. 2^68
	}
	if (kind == KIND_D1)
		return doubleToBits((double)a);
	if (kind == KIND_F2 || kind == KIND_D2)
	{
		const float b = (i & 8) ? bitsToFloat(r2) : (float)(int32_t)(r2 % 2000001u - 1000000) / 1024.0f;
		return ((uint64_t)floatToBits(a) << 32) | floatToBits(b);
	}
	return floatToBits(a);
}

} // namespace SimMath
