/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

// 0 Hour Remastered (Phase 5, x64): bit-exact software models of the x87 inline asm that the 32-bit
// (Generals Online compatible) build runs in WWMath (wwmath.h). Used by wwmath.h only when the x86 asm
// branch is not compiled (x64). Plain C++ on doubles and integers: no inline asm, no CRT maths, no FMA,
// so the result does not depend on the CPU, the C runtime version or its FMA3 code path.
//
// Every function here is checked by the Phase 5 harness (asmtest/wwmath_test.cpp) against the real x87
// asm, run under the game's FPU mode (setFPMode: x87 precision 24 bits, round to nearest, all exceptions
// masked).

#pragma once

#include <stdint.h>
#include <string.h>

// a*b+c must stay two roundings: no FMA contraction (MSVC /fp:precise, the game's setting, does not contract).
#if defined(_M_FP_FAST) || defined(_M_FP_CONTRACT)
#error "x87compat.h needs /fp:precise without /fp:contract (FMA contraction would change the results)"
#endif

namespace X87Compat
{
	inline uint32_t FBits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
	inline float BitsF(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
	inline uint64_t DBits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
	inline double BitsD(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }

	// ---------------------------------------------------------------------------------------------------
	// Inv_Sqrt

	// x87 arithmetic under precision control PC_24 (what setFPMode() selects): the result is rounded to a
	// 24-bit significand, ties to even, but keeps the x87's wide exponent (no float overflow/underflow).
	// Valid for any finite double input.
	inline double Round24(double d)
	{
		uint64_t u = DBits(d);
		if (((u >> 52) & 0x7FF) == 0x7FF) return d;
		u += 0x0FFFFFFFull + ((u >> 29) & 1);
		u &= ~0x1FFFFFFFull;
		return BitsD(u);
	}

	// Two NaN operands: the x87 returns the one with the larger significand; SSE returns the first one.
	inline double PickNaN(double a, double b)
	{
		uint64_t ua = DBits(a), ub = DBits(b);
		uint64_t r = ((ub & 0x000FFFFFFFFFFFFFull) > (ua & 0x000FFFFFFFFFFFFFull)) ? ub : ua;
		return BitsD(r | 0x0008000000000000ull);
	}
	inline double Mul24(double a, double b) { return (a != a && b != b) ? PickNaN(a, b) : Round24(a * b); }
	inline double Sub24(double a, double b) { return (a != a && b != b) ? PickNaN(a, b) : Round24(a - b); }

	// WWMath::Inv_Sqrt (wwmath.h x86 asm): integer seed, three refinement steps, every x87 op rounded
	// under PC_24, final fstp to float. A product of two 24-bit significands is exact in double; for
	// subtraction the double rounding 53 -> 24 bits is harmless (53 >= 2*24+2), so Round24(double op)
	// equals the PC_24 x87 result.
	inline float Inv_Sqrt_PC24(float a)
	{
		const uint32_t ab = FBits(a);
		const double x1 = (double)BitsF((0xBE6EB508u - ab) >> 1);	// mov eax,0be6eb508h / sub eax,[a] / shr eax,1
		const double y0 = (double)BitsF(ab - 0x00800000u);			// sub [a],800000h (a/2 through the exponent)
		const double y1 = Mul24(Mul24(x1, x1), y0);
		const double r1 = Sub24(1.5, y1);
		const double y2 = Mul24(Mul24(y1, r1), r1);
		const double x2 = Mul24(x1, r1);
		const double r2 = Sub24(1.5, y2);
		const double y3 = Mul24(Mul24(y2, r2), r2);
		const double x3 = Mul24(x2, r2);
		const double r3 = Sub24(1.5, y3);
		return (float)Mul24(x3, r3);
	}

	// ---------------------------------------------------------------------------------------------------
	// Sin / Cos (fsin / fcos, then fstp to float)
	//
	// fsin/fcos are not affected by the precision control. Range rules the hardware applies first:
	// |x| >= 2^63 -> operand returned unchanged; +-inf -> default NaN 0xFFC00000; NaN -> the same NaN,
	// quieted. Inside |x| < 2^63 the x87 reduces x with a 66-bit pi (ReducePi66), so for large |x|, and
	// near multiples of pi, its answer is NOT the float nearest to the true sin(x)/cos(x). The model here
	// is: exact reduction by pi66/2, then sin/cos of the remainder rounded to float. The harness found
	// 0 mismatches with this model and about 1.8% of all float inputs wrong with the true pi.
	//
	// The model is checked on an AMD Zen 4 CPU. Intel documents the same 66-bit pi for fsin/fcos; an
	// Intel run of the harness is still to do.

	struct DD { double h, l; };

	inline DD TwoSum(double a, double b) { double s = a + b; double bb = s - a; DD r = { s, (a - (s - bb)) + (b - bb) }; return r; }
	inline DD FastTwoSum(double a, double b) { double s = a + b; DD r = { s, b - (s - a) }; return r; }
	inline void Split(double a, double &hi, double &lo) { double c = 134217729.0 * a; hi = c - (c - a); lo = a - hi; }
	inline DD TwoProd(double a, double b)
	{
		double p = a * b, ah, al, bh, bl;
		Split(a, ah, al); Split(b, bh, bl);
		DD r = { p, ((ah * bh - p) + ah * bl + al * bh) + al * bl };
		return r;
	}
	inline DD DDMul(DD a, DD b) { DD p = TwoProd(a.h, b.h); p.l += a.h * b.l + a.l * b.h; return FastTwoSum(p.h, p.l); }
	inline DD DDAdd(DD a, DD b) { DD s = TwoSum(a.h, b.h); s.l += a.l + b.l; return FastTwoSum(s.h, s.l); }
	inline double Pow2(int k) { return BitsD((uint64_t)(k + 1023) << 52); }	// -1022 <= k <= 1023

	// Bits of 2/pi after the binary point, most significant first (0.A2F9836E 4E441529 ...).
	static const uint32_t kTwoOverPi[20] = {
		0xA2F9836Eu, 0x4E441529u, 0xFC2757D1u, 0xF534DDC0u, 0xDB629599u, 0x3C439041u, 0xFE5163ABu, 0xDEBBC561u,
		0xB7246E3Au, 0x424DD2E0u, 0x06492EEAu, 0x09D1921Cu, 0xFE1DEB1Cu, 0xB129A73Eu, 0xE88235F5u, 0x2EBB4484u,
		0xE99C7026u, 0xB45F7E41u, 0x3991D639u, 0x835339F4u };

	// Bit 'pos' (0 = least significant) of a little-endian 7 x 32-bit number.
	inline uint32_t Bit224(const uint32_t *p, int pos) { return (pos < 0 || pos >= 224) ? 0u : (p[pos >> 5] >> (pos & 31)) & 1u; }
	// 64 bits whose most significant bit is bit 'top' of p (bits below 0 read as 0).
	inline uint64_t Bits64(const uint32_t *p, int top)
	{
		uint64_t r = 0;
		for (int i = 0; i < 64; ++i) r = (r << 1) | Bit224(p, top - i);
		return r;
	}

	// Verification only (the true-pi model the harness compares against; the game model is ReducePi66).
	// Payne-Hanek reduction of |x| (a float, pi/4 < |x| < 2^63): |x| = q*(pi/2) + r with |r| <= pi/4,
	// r as a double-double accurate to about 2^-100 relative. Returns q mod 4.
	inline int ReducePiOver2(float ax, DD &r)
	{
		const uint32_t u = FBits(ax);
		const uint32_t m = (u & 0x007FFFFFu) | 0x00800000u;	// |x| = m * 2^e, m has 24 bits (|x| is normal here)
		const int e = (int)((u >> 23) & 0xFF) - 150;
		const int i0 = (e - 1 > 1) ? e - 1 : 1;					// bits of 2/pi before i0 only add multiples of 4
		const int off = i0 - 1, wi = off >> 5, sh = off & 31;
		uint32_t w[6];											// bits i0 .. i0+191 of 2/pi, most significant first
		for (int k = 0; k < 6; ++k)
			w[k] = sh ? (kTwoOverPi[wi + k] << sh) | (kTwoOverPi[wi + k + 1] >> (32 - sh)) : kTwoOverPi[wi + k];
		uint32_t p[7];											// p = m * w, little-endian 32-bit limbs
		uint64_t carry = 0;
		for (int k = 0; k < 6; ++k) {
			uint64_t t = (uint64_t)m * w[5 - k] + carry;
			p[k] = (uint32_t)t; carry = t >> 32;
		}
		p[6] = (uint32_t)carry;
		const int F = i0 + 191 - e;								// p has F fraction bits: |x|*2/pi = p * 2^-F
		int q = (int)(Bit224(p, F) | (Bit224(p, F + 1) << 1));
		bool neg = Bit224(p, F - 1) != 0;						// fraction >= 1/2: round q up, r negative
		if (neg) {												// fraction := 2^F - fraction (two's complement)
			q = (q + 1) & 3;
			uint64_t borrow = 0;
			for (int k = 0; k < 7; ++k) {
				uint64_t t = (uint64_t)0 - p[k] - borrow;
				p[k] = (uint32_t)t; borrow = (t >> 32) & 1;
			}
		}
		// keep only the F fraction bits
		for (int k = 0; k < 7; ++k) {
			int lo = k * 32;
			if (lo >= F) p[k] = 0;
			else if (lo + 32 > F) p[k] &= (F - lo == 32) ? 0xFFFFFFFFu : ((1u << (F - lo)) - 1u);
		}
		int top = F - 1;
		while (top >= 0 && !Bit224(p, top)) --top;
		if (top < 0) { r.h = 0.0; r.l = 0.0; return q; }
		const uint64_t A = Bits64(p, top), B = Bits64(p, top - 64);
		const double hi = (double)(A & ~0x7FFull);
		const double mid = (double)(A & 0x7FFull) + (double)(B >> 11) * Pow2(-53);
		DD f = FastTwoSum(hi, mid);
		const double sc = Pow2(top - 63 - F);
		f.h *= sc; f.l *= sc;
		const DD pio2 = { 0x1.921fb54442d18p+0, 0x1.1a62633145c07p-54 };
		DD rr = DDMul(f, pio2);
		rr.l += f.h * -0x1.f1976b7ed8fbcp-110;
		rr = FastTwoSum(rr.h, rr.l);
		if (neg) { rr.h = -rr.h; rr.l = -rr.l; }
		r = rr;
		return q;
	}

	// sin / cos of a reduced double-double |r| <= pi/4, as a double-double (about 2^-100 relative).
	inline DD SinDD(DD r)
	{
		static const DD S[13] = {
			{ -0x1.5555555555555p-3, -0x1.5555555555555p-57 }, { 0x1.1111111111111p-7, 0x1.1111111111111p-63 },
			{ -0x1.a01a01a01a01ap-13, -0x1.a01a01a01a01ap-73 }, { 0x1.71de3a556c734p-19, -0x1.c154f8ddc6c00p-73 },
			{ -0x1.ae64567f544e4p-26, 0x1.c062e06d1f209p-80 }, { 0x1.6124613a86d09p-33, 0x1.f28e0cc748ebep-87 },
			{ -0x1.ae7f3e733b81fp-41, -0x1.1d8656b0ee8cbp-97 }, { 0x1.952c77030ad4ap-49, 0x1.ac981465ddc6cp-103 },
			{ -0x1.2f49b46814157p-57, -0x1.2650f61dbdcb4p-112 }, { 0x1.71b8ef6dcf572p-66, -0x1.d043ae40c4647p-120 },
			{ -0x1.761b41316381ap-75, 0x1.3423c7d91404fp-130 }, { 0x1.3f3ccdd165fa9p-84, -0x1.58ddadf344487p-139 },
			{ -0x1.d1ab1c2dccea3p-94, -0x1.054d0c78aea14p-149 } };
		const DD z = DDMul(r, r);
		DD p = S[12];
		for (int k = 11; k >= 0; --k) p = DDAdd(DDMul(p, z), S[k]);
		return DDAdd(r, DDMul(DDMul(r, z), p));		// r + r*z*(S1 + S2 z + ...)
	}
	inline DD CosDD(DD r)
	{
		static const DD C[14] = {
			{ -0x1.0000000000000p-1, 0.0 }, { 0x1.5555555555555p-5, 0x1.5555555555555p-59 },
			{ -0x1.6c16c16c16c17p-10, 0x1.f49f49f49f49fp-65 }, { 0x1.a01a01a01a01ap-16, 0x1.a01a01a01a01ap-76 },
			{ -0x1.27e4fb7789f5cp-22, -0x1.cbbc05b4fa99ap-76 }, { 0x1.1eed8eff8d898p-29, -0x1.2aec959e14c06p-83 },
			{ -0x1.93974a8c07c9dp-37, -0x1.05d6f8a2efd1fp-92 }, { 0x1.ae7f3e733b81fp-45, 0x1.1d8656b0ee8cbp-101 },
			{ -0x1.6827863b97d97p-53, -0x1.eec01221a8b0bp-107 }, { 0x1.e542ba4020225p-62, 0x1.ea72b4afe3c2fp-120 },
			{ -0x1.0ce396db7f853p-70, 0x1.aebcdbd20331cp-124 }, { 0x1.f2cf01972f578p-80, -0x1.9ada5fcc1ab14p-135 },
			{ -0x1.88e85fc6a4e5ap-89, 0x1.71c37ebd16540p-143 }, { 0x1.0a18a2635085dp-98, 0x1.b9e2e28e1aa54p-153 } };
		const DD z = DDMul(r, r);
		DD p = C[13];
		for (int k = 12; k >= 0; --k) p = DDAdd(DDMul(p, z), C[k]);
		const DD one = { 1.0, 0.0 };
		return DDAdd(one, DDMul(z, p));				// 1 + z*(C1 + C2 z + ...)
	}

	// Round the exact value h + l to float, ties to even (|l| <= ulp(h)/2, h finite and not 0, |h| <= 1).
	// The answer is (float)h or one of its two neighbours. Each midpoint test is exact: h - mid is exact
	// (Sterbenz) and a rounded sum always has the sign of the exact sum.
	inline float RoundDDToFloat(double h, double l)
	{
		if (l == 0.0) return (float)h;
		const bool negv = h < 0.0;
		if (negv) { h = -h; l = -l; }
		const float f = (float)h;
		const uint32_t fb = FBits(f);
		const double fd = (double)f;
		uint32_t rb = fb;
		const double up = (double)BitsF(fb + 1u);
		const double su = (h - (fd + up) * 0.5) + l;			// > 0: above the upper midpoint
		if (su > 0.0 || (su == 0.0 && (fb & 1u)))
			rb = fb + 1u;
		else if (fb != 0u) {
			const double dn = (double)BitsF(fb - 1u);
			const double sd = (h - (fd + dn) * 0.5) + l;		// < 0: below the lower midpoint
			if (sd < 0.0 || (sd == 0.0 && (fb & 1u)))
				rb = fb - 1u;
		}
		return BitsF(rb | (negv ? 0x80000000u : 0u));
	}

	// Round a double-double h+l (|l| <= ulp(h)/2) to float.
	// x87Double = false: direct round-to-nearest-even of the exact value (correctly rounded float).
	// x87Double = true : first to a 64-bit significand (a correctly rounded fsin/fcos result in st(0)),
	//                    then to 24 bits (fstp float).
	inline float SinCosRound(double h, double l, bool x87Double)
	{
		if (x87Double && l != 0.0) {
			const uint64_t hb = DBits(h);
			int eh = (int)((hb >> 52) & 0x7FF) - 1023;
			if ((hb & 0x000FFFFFFFFFFFFFull) == 0 && (l < 0.0) != (h < 0.0)) --eh;	// value just below a power of 2
			const double g = Pow2(eh - 63);			// spacing of 64-bit significands around h + l
			const double magic = 0x1.8p52;			// |l/g| <= 2^11: (v + magic) - magic rounds v to an integer, ties to even
			const double n = (l / g + magic) - magic;
			l = n * g;								// h is a multiple of 2g, so this is ties-to-even on the 64-bit value
		}
		return RoundDDToFloat(h, l);
	}

	// sin(r) or cos(r) for |r| <= pi/4, rounded to float. Fast double evaluation first; the double-double
	// path is used only when the fast result is too close to a rounding boundary (Ziv's test).
	inline float SinCosKernel(DD r, bool wantCos, bool x87Double)
	{
		const double rh = r.h, rl = r.l, z = rh * rh;
		double y;
		if (!wantCos) {
			double p = 0x1.71b8ef6dcf572p-66;
			p = p * z + -0x1.2f49b46814157p-57; p = p * z + 0x1.952c77030ad4ap-49; p = p * z + -0x1.ae7f3e733b81fp-41;
			p = p * z + 0x1.6124613a86d09p-33; p = p * z + -0x1.ae64567f544e4p-26; p = p * z + 0x1.71de3a556c734p-19;
			p = p * z + -0x1.a01a01a01a01ap-13; p = p * z + 0x1.1111111111111p-7; p = p * z + -0x1.5555555555555p-3;
			y = rh + (rh * z * p + rl * (1.0 - 0.5 * z));
		} else {
			double p = 0x1.e542ba4020225p-62;
			p = p * z + -0x1.6827863b97d97p-53; p = p * z + 0x1.ae7f3e733b81fp-45; p = p * z + -0x1.93974a8c07c9dp-37;
			p = p * z + 0x1.1eed8eff8d898p-29; p = p * z + -0x1.27e4fb7789f5cp-22; p = p * z + 0x1.a01a01a01a01ap-16;
			p = p * z + -0x1.6c16c16c16c17p-10; p = p * z + 0x1.5555555555555p-5; p = p * z + -0.5;
			y = 1.0 + (z * p - rh * rl);
		}
		const double err = (y < 0 ? -y : y) * 0x1.0p-45;	// far above the real error (< 2^-50 relative)
		const float a = (float)(y - err), b = (float)(y + err);
		if (FBits(a) == FBits(b))
			return a;
		const DD s = wantCos ? CosDD(r) : SinDD(r);
		return SinCosRound(s.h, s.l, x87Double);
	}

	// The x87 fsin/fcos reduce the argument with a 66-bit approximation of pi, not with pi itself:
	// pi66 = 0x3.243F6A8885A308D3 (pi rounded to 66 significant bits), so pi66/2 = P * 2^-65 with
	// P = 0x3243F6A8885A308D3. The reduction itself is exact: |x| = q*(pi66/2) + r with |r| <= pi66/4.
	// This is the documented x87 behaviour (Intel SDM: "a 66-bit approximation of pi"), and it is what
	// makes fsin(x) differ from the true sin(x) for large |x| and near multiples of pi.
	// Exact integer arithmetic: X = m * 2^(e+65) has at most 128 bits; long division by P, bit by bit.
	inline int ReducePi66(float ax, DD &r)
	{
		const uint64_t Ph = 0x3ull, Pl = 0x243F6A8885A308D3ull;
		const uint32_t u = FBits(ax);
		const uint32_t m = (u & 0x007FFFFFu) | 0x00800000u;	// |x| = m * 2^e (|x| > pi/4, so normal)
		const int e = (int)((u >> 23) & 0xFF) - 150;			// -24 .. 39
		const int nbits = 24 + e + 65;							// bits of X = m << (e+65), at most 128
		uint64_t Rh = 0, Rl = 0;
		unsigned q = 0;
		for (int i = nbits - 1; i >= 0; --i) {
			const uint64_t bit = (i >= e + 65) ? (uint64_t)((m >> (i - (e + 65))) & 1u) : 0u;
			Rh = (Rh << 1) | (Rl >> 63);
			Rl = (Rl << 1) | bit;
			q <<= 1;
			if (Rh > Ph || (Rh == Ph && Rl >= Pl)) {				// R >= P: subtract, quotient bit 1
				const uint64_t borrow = (Rl < Pl) ? 1u : 0u;
				Rl -= Pl; Rh -= Ph + borrow;
				q |= 1u;
			}
		}
		// round the quotient to nearest: if 2R > P, use q+1 and r = -(P - R) (2R == P is impossible, P is odd)
		const uint64_t R2h = (Rh << 1) | (Rl >> 63), R2l = Rl << 1;
		bool neg = false;
		if (R2h > Ph || (R2h == Ph && R2l > Pl)) {
			const uint64_t borrow = (Pl < Rl) ? 1u : 0u;
			Rl = Pl - Rl; Rh = Ph - Rh - borrow;
			++q; neg = true;
		}
		// R < 2^65 -> exact double-double, then * 2^-65
		double hi, lo;
		if (Rh == 0 && (Rl >> 53) == 0) { hi = (double)Rl; lo = 0.0; }
		else {
			int t = 63; while (t > 0 && !((Rl >> t) & 1u)) --t;
			if (Rh) t = 64;										// Rh <= 1 here
			const int sh = t - 52;								// bits below the top 53
			const uint64_t lowMask = (1ull << sh) - 1ull;
			const uint64_t lowBits = Rl & lowMask;
			const uint64_t top = (Rh ? (Rl >> sh) | (Rh << (64 - sh)) : (Rl >> sh));	// top 53 bits
			hi = (double)top * Pow2(sh); lo = (double)lowBits;
		}
		const double s = Pow2(-65);
		r = FastTwoSum(hi * s, lo * s);
		if (neg) { r.h = -r.h; r.l = -r.l; }
		return (int)(q & 3u);
	}

	// float sin/cos of x (finite, |x| < 2^63), rounded to float.
	//   pi66 = true : argument reduced like the x87 (66-bit pi, see ReducePi66); false: with the true pi.
	//   x87Double   : see SinCosRound (direct rounding, or via a 64-bit significand).
	inline float SinCosCR(float x, bool wantCos, bool x87Double = false, bool pi66 = true)
	{
		const uint32_t u = FBits(x);
		const uint32_t au = u & 0x7FFFFFFFu;
		if (au == 0) return wantCos ? 1.0f : x;				// sin(+-0) = +-0, cos(+-0) = 1
		DD r; int q;
		if (au <= 0x3F490FDAu) { r.h = (double)x; r.l = 0.0; q = 0; }	// |x| <= pi/4 (no reduction, keeps the sign)
		else {
			q = pi66 ? ReducePi66(BitsF(au), r) : ReducePiOver2(BitsF(au), r);
			if (u & 0x80000000u) {							// x < 0: x = -(q*pi/2 + r)
				r.h = -r.h; r.l = -r.l; q = (4 - q) & 3;
			}
		}
		// sin(q*pi/2 + r) and cos(q*pi/2 + r)
		int which = (q + (wantCos ? 1 : 0)) & 3;			// 0: sin r, 1: cos r, 2: -sin r, 3: -cos r
		float v = SinCosKernel(r, (which & 1) != 0, x87Double);
		return (which & 2) ? -v : v;
	}
	inline float SinCR(float x) { return SinCosCR(x, false); }
	inline float CosCR(float x) { return SinCosCR(x, true); }

	inline float FsinFcos(float x, bool isCos)
	{
		const uint32_t u = FBits(x);
		if ((u & 0x7F800000u) == 0x7F800000u)
			return (u & 0x007FFFFFu) ? BitsF(u | 0x00400000u) : BitsF(0xFFC00000u);
		if ((u & 0x7FFFFFFFu) >= 0x5F000000u)	// |x| >= 2^63
			return x;
		return isCos ? CosCR(x) : SinCR(x);
	}
	inline float Fsin(float x) { return FsinFcos(x, false); }
	inline float Fcos(float x) { return FsinFcos(x, true); }
}
