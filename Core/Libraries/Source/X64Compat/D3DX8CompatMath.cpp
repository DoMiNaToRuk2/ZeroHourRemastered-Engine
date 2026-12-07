// 0 Hour Remastered (Phase 5, x64): the D3DX8 maths functions the game uses.
//
// D3DX8 exists only as a 32-bit static library (min-dx8-sdk d3dx8.lib), so the x64 build provides its own
// versions of the few functions the game calls. Only built for x64 (cmake/x64-deps.cmake).
//
// Bit-exactness: D3DXVec4Transform is also used by logic code (Common/Bezier/BezierSegment.cpp and
// BezFwdIterator.cpp, for curved projectile paths), so its result must equal the 32-bit D3DX bit for bit.
// d3dx8.lib (its SSE path, which every CPU the game runs on takes) adds the four products in pairs:
// (x*m1 + y*m2) + (z*m3 + w*m4). Checked against the real x86 d3dx8.lib on 9,000,000 random vectors and
// matrices (random bit patterns including inf/NaN, game-sized values, and the Bezier basis matrix): 0
// differences for the pairwise order, against 1.4-1.6 million for the plain left-to-right order.
// The other functions are only used for rendering (shadows, water, terrain texture projection); their orders
// were checked the same way on 3,000,000 cases each: D3DXVec3Transform is pairwise too (0 differences),
// D3DXMatrixMultiply adds left to right (0 differences). D3DXMatrixInverse is a copy of the SSE original (below).

#include <d3dx8.h>
#include <math.h>
#include <xmmintrin.h>
#include "../WWVegas/WWLib/x87compat.h"

extern "C" {

D3DXVECTOR4* WINAPI D3DXVec3Transform(D3DXVECTOR4* pOut, CONST D3DXVECTOR3* pV, CONST D3DXMATRIX* pM)
{
	const D3DXVECTOR3 v = *pV;
	D3DXVECTOR4 r;
	// Same pairwise order as D3DXVec4Transform with w = 1 (rendering only).
	r.x = (v.x * pM->_11 + v.y * pM->_21) + (v.z * pM->_31 + pM->_41);
	r.y = (v.x * pM->_12 + v.y * pM->_22) + (v.z * pM->_32 + pM->_42);
	r.z = (v.x * pM->_13 + v.y * pM->_23) + (v.z * pM->_33 + pM->_43);
	r.w = (v.x * pM->_14 + v.y * pM->_24) + (v.z * pM->_34 + pM->_44);
	*pOut = r;
	return pOut;
}

D3DXVECTOR4* WINAPI D3DXVec4Transform(D3DXVECTOR4* pOut, CONST D3DXVECTOR4* pV, CONST D3DXMATRIX* pM)
{
	const D3DXVECTOR4 v = *pV;
	D3DXVECTOR4 r;
	r.x = (v.x * pM->_11 + v.y * pM->_21) + (v.z * pM->_31 + v.w * pM->_41);
	r.y = (v.x * pM->_12 + v.y * pM->_22) + (v.z * pM->_32 + v.w * pM->_42);
	r.z = (v.x * pM->_13 + v.y * pM->_23) + (v.z * pM->_33 + v.w * pM->_43);
	r.w = (v.x * pM->_14 + v.y * pM->_24) + (v.z * pM->_34 + v.w * pM->_44);
	*pOut = r;
	return pOut;
}

D3DXMATRIX* WINAPI D3DXMatrixTranspose(D3DXMATRIX* pOut, CONST D3DXMATRIX* pM)
{
	const D3DXMATRIX m = *pM;
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
			pOut->m[i][j] = m.m[j][i];
	return pOut;
}

D3DXMATRIX* WINAPI D3DXMatrixMultiply(D3DXMATRIX* pOut, CONST D3DXMATRIX* pM1, CONST D3DXMATRIX* pM2)
{
	const D3DXMATRIX a = *pM1;
	const D3DXMATRIX b = *pM2;
	for (int i = 0; i < 4; ++i)
		for (int j = 0; j < 4; ++j)
			pOut->m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
	return pOut;
}

D3DXMATRIX* WINAPI D3DXMatrixInverse(D3DXMATRIX* pOut, FLOAT* pDeterminant, CONST D3DXMATRIX* pM)
{
	// Instruction-for-instruction copy of d3dx8.lib's sse_D3DXMatrixInverse (the variant D3DXMatrixInverse
	// dispatches to on every SSE CPU; sse2_ gives the same bits). It is Intel's AP-928 cofactor inverse: the
	// reciprocal of the determinant is rcpss plus one Newton step, (r + r) - det * (r * r). Each line below is
	// one SSE instruction of the original, same registers, same operand order (that also keeps NaN payloads).
	// A determinant of 0 or NaN returns null and leaves pOut and *pDeterminant untouched, as the original does.
	// Matched bit for bit against the x86 d3dx8.lib (docs/X64_PLAN.md, chunk 5).
	const float* src = &pM->_11;
	__m128 x0, x1, x2, x3, x4, x5, x6, x7;
	__m128 s20, s30, s40, s50, s60, s70, s80, s90, sA0, sB0, sC0, sD0, sE0;
	const __m128 z = _mm_setzero_ps();
	x0 = _mm_loadh_pi(_mm_loadl_pi(z, (const __m64*)(src + 2)), (const __m64*)(src + 6));
	x4 = _mm_loadh_pi(_mm_loadl_pi(z, (const __m64*)(src + 10)), (const __m64*)(src + 14));
	x3 = _mm_loadh_pi(_mm_loadl_pi(z, (const __m64*)(src + 8)), (const __m64*)(src + 12));
	x1 = _mm_loadh_pi(_mm_loadl_pi(z, (const __m64*)(src + 0)), (const __m64*)(src + 4));
	x5 = x0;
	x0 = _mm_shuffle_ps(x0, x4, 0x88);
	x4 = _mm_shuffle_ps(x4, x5, 0xDD);
	x5 = x4;
	x5 = _mm_mul_ps(x5, x0);
	x5 = _mm_shuffle_ps(x5, x5, 0xB1);
	x6 = x5;
	x5 = _mm_shuffle_ps(x5, x5, 0x4E);
	x7 = x3;
	x3 = _mm_shuffle_ps(x3, x1, 0xDD);
	x1 = _mm_shuffle_ps(x1, x7, 0x88);
	x7 = x3;
	x3 = _mm_mul_ps(x3, x5);
	x2 = _mm_setzero_ps();
	x5 = _mm_mul_ps(x5, x1);
	s30 = x5;
	x5 = x7;
	x7 = _mm_mul_ps(x7, x6);
	x6 = _mm_mul_ps(x6, x1);
	x3 = _mm_sub_ps(x3, x7);
	x7 = x5;
	x5 = _mm_mul_ps(x5, x0);
	x0 = _mm_shuffle_ps(x0, x0, 0x4E);
	x5 = _mm_shuffle_ps(x5, x5, 0xB1);
	s40 = x6;
	x6 = x4;
	x6 = _mm_mul_ps(x6, x5);
	x6 = _mm_add_ps(x6, x3);
	x3 = x5;
	x5 = _mm_shuffle_ps(x5, x5, 0x4E);
	x3 = _mm_mul_ps(x3, x1);
	s50 = x3;
	x3 = x4;
	x3 = _mm_mul_ps(x3, x5);
	x5 = _mm_mul_ps(x5, x1);
	x6 = _mm_sub_ps(x6, x3);
	x3 = x7;
	x7 = _mm_shuffle_ps(x7, x7, 0x4E);
	x7 = _mm_mul_ps(x7, x4);
	x7 = _mm_shuffle_ps(x7, x7, 0xB1);
	s60 = x5;
	x5 = x0;
	x0 = _mm_mul_ps(x0, x7);
	x0 = _mm_add_ps(x0, x6);
	x6 = x7;
	x7 = _mm_shuffle_ps(x7, x7, 0x4E);
	x6 = _mm_mul_ps(x6, x1);
	s70 = x4;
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
	s20 = x0;
	x1 = _mm_add_ps(x1, x6);
	x0 = x1;
	x1 = _mm_shuffle_ps(x1, x1, 0xB1);
	x1 = _mm_add_ss(x1, x0);
	x0 = x5;
	x5 = _mm_mul_ps(x5, x3);
	x5 = _mm_shuffle_ps(x5, x5, 0xB1);
	x6 = x5;
	x5 = _mm_shuffle_ps(x5, x5, 0x4E);
	s80 = x4;
	x4 = s70;
	s90 = x3;
	x3 = x4;
	x3 = _mm_mul_ps(x3, x6);
	x3 = _mm_add_ps(x3, x7);
	x7 = x4;
	x7 = _mm_mul_ps(x7, x5);
	x7 = _mm_sub_ps(x7, x3);
	x3 = x4;
	x3 = _mm_mul_ps(x3, x0);
	x3 = _mm_shuffle_ps(x3, x3, 0xB1);
	sA0 = x5;
	x5 = s90;
	sB0 = x6;
	x6 = x5;
	x5 = _mm_mul_ps(x5, x3);
	x5 = _mm_add_ps(x5, x7);
	x7 = x3;
	x3 = _mm_shuffle_ps(x3, x3, 0x4E);
	sC0 = x4;
	x4 = x6;
	x4 = _mm_mul_ps(x4, x3);
	sD0 = x6;
	x6 = x5;
	x6 = _mm_sub_ps(x6, x4);
	x4 = s30;
	x5 = s40;
	x4 = _mm_sub_ps(x4, x5);
	x4 = _mm_shuffle_ps(x4, x4, 0x4E);
	x5 = s80;
	x7 = _mm_mul_ps(x7, x5);
	x3 = _mm_mul_ps(x3, x5);
	x4 = _mm_sub_ps(x4, x7);
	x0 = _mm_mul_ps(x0, x5);
	x4 = _mm_add_ps(x4, x3);
	x0 = _mm_shuffle_ps(x0, x0, 0xB1);
	x3 = x0;
	x0 = _mm_shuffle_ps(x0, x0, 0x4E);
	x7 = sC0;
	sE0 = x6;
	x6 = x7;
	x7 = _mm_mul_ps(x7, x3);
	x6 = _mm_mul_ps(x6, x0);
	x4 = _mm_add_ps(x4, x7);
	x4 = _mm_sub_ps(x4, x6);
	x6 = s60;
	x7 = s50;
	x6 = _mm_sub_ps(x6, x7);
	x6 = _mm_shuffle_ps(x6, x6, 0x4E);
	x7 = sB0;
	x7 = _mm_mul_ps(x7, x5);
	x7 = _mm_sub_ps(x7, x6);
	x6 = sA0;
	x5 = _mm_mul_ps(x5, x6);
	x7 = _mm_sub_ps(x7, x5);
	x5 = sD0;
	x3 = _mm_mul_ps(x3, x5);
	x5 = _mm_mul_ps(x5, x0);
	x7 = _mm_sub_ps(x7, x3);
	x0 = x2;
	x2 = x5;
	x2 = _mm_add_ps(x2, x7);
	x6 = sE0;
	// comiss xmm1, xmm0 / je: equal or unordered (NaN) returns null.
	const float det = _mm_cvtss_f32(x1);
	if (det == 0.0f || det != det)
		return nullptr;
	if (pDeterminant)
		_mm_store_ss(pDeterminant, x1);
	x0 = x1;
	x1 = s20;
	x3 = x0;
	x0 = _mm_rcp_ss(x0);
	x5 = x0;
	x0 = _mm_mul_ss(x0, x0);
	x3 = _mm_mul_ss(x3, x0);
	x5 = _mm_add_ss(x5, x5);
	x5 = _mm_sub_ss(x5, x3);
	x5 = _mm_shuffle_ps(x5, x5, 0);
	float* dst = &pOut->_11;
	x1 = _mm_mul_ps(x1, x5);
	_mm_storel_pi((__m64*)(dst + 0), x1);
	_mm_storeh_pi((__m64*)(dst + 2), x1);
	x4 = _mm_mul_ps(x4, x5);
	_mm_storel_pi((__m64*)(dst + 4), x4);
	_mm_storeh_pi((__m64*)(dst + 6), x4);
	x6 = _mm_mul_ps(x6, x5);
	_mm_storel_pi((__m64*)(dst + 8), x6);
	_mm_storeh_pi((__m64*)(dst + 10), x6);
	x5 = _mm_mul_ps(x5, x2);
	_mm_storel_pi((__m64*)(dst + 12), x5);
	_mm_storeh_pi((__m64*)(dst + 14), x5);
	return pOut;
}

D3DXMATRIX* WINAPI D3DXMatrixScaling(D3DXMATRIX* pOut, FLOAT sx, FLOAT sy, FLOAT sz)
{
	D3DXMatrixIdentity(pOut);
	pOut->_11 = sx;
	pOut->_22 = sy;
	pOut->_33 = sz;
	return pOut;
}

D3DXMATRIX* WINAPI D3DXMatrixTranslation(D3DXMATRIX* pOut, FLOAT x, FLOAT y, FLOAT z)
{
	D3DXMatrixIdentity(pOut);
	pOut->_41 = x;
	pOut->_42 = y;
	pOut->_43 = z;
	return pOut;
}

// d3dx8.lib uses the x87 fsincos here (any FPU precision gives the same result), so the cosine and sine are the
// x87 models from x87compat.h (66-bit pi argument reduction, as the hardware does), not the CRT's cosf/sinf.
// For |Angle| >= 2^63 fsincos leaves the angle in st(0) and pushes nothing: d3dx8.lib then stores the angle as
// the cosine, and the next fstp underflows the x87 stack and stores the default NaN (0xFFC00000), which its
// fchs turns into 0x7FC00000. Checked against the real x86 d3dx8.lib on all 2^32 angles (tools\x64\rotzcheck.cpp,
// x87 precision 24, 53 and 64 bits): 0 differences. Only caller: pointgr.cpp (particle rendering).
D3DXMATRIX* WINAPI D3DXMatrixRotationZ(D3DXMATRIX* pOut, FLOAT Angle)
{
	float c = X87Compat::Fcos(Angle);
	float s = X87Compat::Fsin(Angle);
	float negS = -s;
	const uint32_t bits = X87Compat::FBits(Angle);
	if ((bits & 0x7FFFFFFFu) >= 0x5F000000u && (bits & 0x7F800000u) != 0x7F800000u)
	{
		c = Angle;
		s = X87Compat::BitsF(0xFFC00000u);
		negS = X87Compat::BitsF(0x7FC00000u);
	}
	D3DXMatrixIdentity(pOut);
	pOut->_11 = c;
	pOut->_12 = s;
	pOut->_21 = negS;
	pOut->_22 = c;
	return pOut;
}

} // extern "C"
