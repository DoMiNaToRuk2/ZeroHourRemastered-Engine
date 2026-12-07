// 0 Hour Remastered (Phase 5, x64 chunk 5): D3DXMatrixInverse exactly as the 32-bit d3dx8.lib computes it.
//
// d3dx8.lib (min-dx8-sdk) picks sse2_D3DXMatrixInverse (objf\i386\d3dxmathsse2.obj) on every CPU with SSE2. It
// is Intel's Cramer's-rule SSE inverse (application note AP-928) with a reciprocal estimate refined by one
// Newton-Raphson step. This is that function translated instruction by instruction into SSE intrinsics
// (registers x0-x7, stack slots s_NN = [esp+NNh]), so the same operations run in the same order and give the
// same bits on x64. rcpss is a hardware estimate, so like the original the result can differ between CPU
// vendors, but on one machine the 32-bit and 64-bit builds agree. Checked input by input against the real
// d3dx8.lib on x86 by the root repo's tools\x64\d3dxcheck.cpp.
//
// Generated from the dumpbin listing by a script (scratchpad, not shipped); do not reorder by hand.

#pragma once

#include <xmmintrin.h>

static inline D3DXMATRIX* zhr_D3DXMatrixInverse_sse2(D3DXMATRIX* pOut, FLOAT* pDeterminant, CONST D3DXMATRIX* pM)
{
	__m128 x0 = _mm_setzero_ps(), x1 = x0, x2 = x0, x3 = x0, x4 = x0, x5 = x0, x6 = x0, x7 = x0;
	__m128 s_10, s_20, s_30, s_40, s_50, s_60, s_70, s_080, s_090, s_0A0, s_0B0, s_0C0, s_0D0, s_0E0;
	x0 = _mm_loadl_pi(x0, (const __m64*)((const char*)pM + 8));
	x4 = _mm_loadl_pi(x4, (const __m64*)((const char*)pM + 40));
	x0 = _mm_loadh_pi(x0, (const __m64*)((const char*)pM + 24));
	x4 = _mm_loadh_pi(x4, (const __m64*)((const char*)pM + 56));
	x3 = _mm_loadl_pi(x3, (const __m64*)((const char*)pM + 32));
	x1 = _mm_loadl_pi(x1, (const __m64*)((const char*)pM + 0));
	x3 = _mm_loadh_pi(x3, (const __m64*)((const char*)pM + 48));
	x1 = _mm_loadh_pi(x1, (const __m64*)((const char*)pM + 16));
	x5 = x0;
	x0 = _mm_shuffle_ps(x0, x4, 0x88);
	x4 = _mm_shuffle_ps(x4, x5, 0x0DD);
	x5 = x4;
	x5 = _mm_mul_ps(x5, x0);
	x5 = _mm_shuffle_ps(x5, x5, 0x0B1);
	x6 = x5;
	x5 = _mm_shuffle_ps(x5, x5, 0x4E);
	x7 = x3;
	x3 = _mm_shuffle_ps(x3, x1, 0x0DD);
	x1 = _mm_shuffle_ps(x1, x7, 0x88);
	x7 = x3;
	x3 = _mm_mul_ps(x3, x5);
	x2 = _mm_setzero_ps();
	x5 = _mm_mul_ps(x5, x1);
	s_30 = x5;
	x5 = x7;
	x7 = _mm_mul_ps(x7, x6);
	x6 = _mm_mul_ps(x6, x1);
	x3 = _mm_sub_ps(x3, x7);
	x7 = x5;
	x5 = _mm_mul_ps(x5, x0);
	x0 = _mm_shuffle_ps(x0, x0, 0x4E);
	x5 = _mm_shuffle_ps(x5, x5, 0x0B1);
	s_40 = x6;
	x6 = x4;
	x6 = _mm_mul_ps(x6, x5);
	x6 = _mm_add_ps(x6, x3);
	x3 = x5;
	x5 = _mm_shuffle_ps(x5, x5, 0x4E);
	x3 = _mm_mul_ps(x3, x1);
	s_50 = x3;
	x3 = x4;
	x3 = _mm_mul_ps(x3, x5);
	x5 = _mm_mul_ps(x5, x1);
	x6 = _mm_sub_ps(x6, x3);
	x3 = x7;
	x7 = _mm_shuffle_ps(x7, x7, 0x4E);
	x7 = _mm_mul_ps(x7, x4);
	x7 = _mm_shuffle_ps(x7, x7, 0x0B1);
	s_60 = x5;
	x5 = x0;
	x0 = _mm_mul_ps(x0, x7);
	x0 = _mm_add_ps(x0, x6);
	x6 = x7;
	x7 = _mm_shuffle_ps(x7, x7, 0x4E);
	x6 = _mm_mul_ps(x6, x1);
	s_70 = x4;
	x4 = x5;
	x5 = _mm_mul_ps(x5, x7);
	x7 = _mm_mul_ps(x7, x1);
	x0 = _mm_sub_ps(x0, x5);
	x7 = _mm_sub_ps(x7, x6);
	x5 = x1;
	x1 = _mm_mul_ps(x1, x0);
	x7 = _mm_shuffle_ps(x7, x7, 0x4E);
	x6 = x1;
	x1 = _mm_shuffle_ps(x1, x1, 0x4E);
	s_20 = x0;
	x1 = _mm_add_ps(x1, x6);
	x0 = x1;
	x1 = _mm_shuffle_ps(x1, x1, 0x0B1);
	x1 = _mm_add_ss(x1, x0);
	s_10 = x1;
	x0 = x5;
	x5 = _mm_mul_ps(x5, x3);
	x5 = _mm_shuffle_ps(x5, x5, 0x0B1);
	x6 = x5;
	x5 = _mm_shuffle_ps(x5, x5, 0x4E);
	s_080 = x4;
	x4 = s_70;
	s_090 = x3;
	x3 = x4;
	x3 = _mm_mul_ps(x3, x6);
	x3 = _mm_add_ps(x3, x7);
	x7 = x4;
	x7 = _mm_mul_ps(x7, x5);
	x7 = _mm_sub_ps(x7, x3);
	x3 = x4;
	x3 = _mm_mul_ps(x3, x0);
	x3 = _mm_shuffle_ps(x3, x3, 0x0B1);
	s_0A0 = x5;
	x5 = s_090;
	s_0B0 = x6;
	x6 = x5;
	x5 = _mm_mul_ps(x5, x3);
	x5 = _mm_add_ps(x5, x7);
	x7 = x3;
	x3 = _mm_shuffle_ps(x3, x3, 0x4E);
	s_0C0 = x4;
	x4 = x6;
	x4 = _mm_mul_ps(x4, x3);
	s_0D0 = x6;
	x6 = x5;
	x6 = _mm_sub_ps(x6, x4);
	x4 = s_30;
	x5 = s_40;
	x4 = _mm_sub_ps(x4, x5);
	x4 = _mm_shuffle_ps(x4, x4, 0x4E);
	x5 = s_080;
	x7 = _mm_mul_ps(x7, x5);
	x3 = _mm_mul_ps(x3, x5);
	x4 = _mm_sub_ps(x4, x7);
	x0 = _mm_mul_ps(x0, x5);
	x4 = _mm_add_ps(x4, x3);
	x0 = _mm_shuffle_ps(x0, x0, 0x0B1);
	x3 = x0;
	x0 = _mm_shuffle_ps(x0, x0, 0x4E);
	x7 = s_0C0;
	s_0E0 = x6;
	x6 = x7;
	x7 = _mm_mul_ps(x7, x3);
	x6 = _mm_mul_ps(x6, x0);
	x4 = _mm_add_ps(x4, x7);
	x4 = _mm_sub_ps(x4, x6);
	x6 = s_60;
	x7 = s_50;
	x6 = _mm_sub_ps(x6, x7);
	x6 = _mm_shuffle_ps(x6, x6, 0x4E);
	x7 = s_0B0;
	x7 = _mm_mul_ps(x7, x5);
	x7 = _mm_sub_ps(x7, x6);
	x6 = s_0A0;
	x5 = _mm_mul_ps(x5, x6);
	x7 = _mm_sub_ps(x7, x5);
	x5 = s_0D0;
	x3 = _mm_mul_ps(x3, x5);
	x5 = _mm_mul_ps(x5, x0);
	x7 = _mm_sub_ps(x7, x3);
	x0 = x2;
	x2 = x5;
	x2 = _mm_add_ps(x2, x7);
	/* comiss x1,x0 ; je -> return nullptr (equal or unordered) */ { const float d_ = _mm_cvtss_f32(x1), z_ = _mm_cvtss_f32(x0); if (d_ == z_ || d_ != d_ || z_ != z_) return nullptr; }
	x6 = s_0E0;
	if (pDeterminant) {
	x0 = x1;
	*pDeterminant = _mm_cvtss_f32(x0); }
	x0 = x1;
	x1 = s_20;
	x3 = x0;
	x0 = _mm_rcp_ss(x0);
	x5 = x0;
	x0 = _mm_mul_ss(x0, x0);
	x3 = _mm_mul_ss(x3, x0);
	x5 = _mm_add_ss(x5, x5);
	x5 = _mm_sub_ss(x5, x3);
	x5 = _mm_shuffle_ps(x5, x5, 0x0);
	x1 = _mm_mul_ps(x1, x5);
	_mm_storel_pi((__m64*)((char*)pOut + 0), x1);
	_mm_storeh_pi((__m64*)((char*)pOut + 8), x1);
	x4 = _mm_mul_ps(x4, x5);
	_mm_storel_pi((__m64*)((char*)pOut + 16), x4);
	_mm_storeh_pi((__m64*)((char*)pOut + 24), x4);
	x6 = _mm_mul_ps(x6, x5);
	_mm_storel_pi((__m64*)((char*)pOut + 32), x6);
	_mm_storeh_pi((__m64*)((char*)pOut + 40), x6);
	x5 = _mm_mul_ps(x5, x2);
	_mm_storel_pi((__m64*)((char*)pOut + 48), x5);
	_mm_storeh_pi((__m64*)((char*)pOut + 56), x5);
	return pOut;
}