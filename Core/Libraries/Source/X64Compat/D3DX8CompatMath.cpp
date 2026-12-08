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
// D3DXMatrixMultiply adds left to right (0 differences). D3DXMatrixInverse is our own plain cofactor inverse (below).

#include <d3dx8.h>
#include <math.h>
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
	// Our own plain inverse: adjugate (cofactor) matrix divided by the determinant, written from the textbook
	// formula. Rendering only (shadow, water and terrain texture projection), so it does not have to match the
	// 32-bit d3dx8.lib bit for bit; the last bits may differ. A determinant of 0 or NaN returns null and leaves
	// pOut and *pDeterminant untouched, as D3DX does.
	const D3DXMATRIX m = *pM;
	// 2x2 minors of the bottom two rows and the top two rows.
	const float b0 = m._31 * m._42 - m._32 * m._41;
	const float b1 = m._31 * m._43 - m._33 * m._41;
	const float b2 = m._31 * m._44 - m._34 * m._41;
	const float b3 = m._32 * m._43 - m._33 * m._42;
	const float b4 = m._32 * m._44 - m._34 * m._42;
	const float b5 = m._33 * m._44 - m._34 * m._43;
	const float a0 = m._11 * m._22 - m._12 * m._21;
	const float a1 = m._11 * m._23 - m._13 * m._21;
	const float a2 = m._11 * m._24 - m._14 * m._21;
	const float a3 = m._12 * m._23 - m._13 * m._22;
	const float a4 = m._12 * m._24 - m._14 * m._22;
	const float a5 = m._13 * m._24 - m._14 * m._23;
	const float det = a0 * b5 - a1 * b4 + a2 * b3 + a3 * b2 - a4 * b1 + a5 * b0;
	if (det == 0.0f || det != det)
		return nullptr;
	if (pDeterminant)
		*pDeterminant = det;
	const float r = 1.0f / det;
	D3DXMATRIX o;
	o._11 = ( m._22 * b5 - m._23 * b4 + m._24 * b3) * r;
	o._12 = (-m._12 * b5 + m._13 * b4 - m._14 * b3) * r;
	o._13 = ( m._42 * a5 - m._43 * a4 + m._44 * a3) * r;
	o._14 = (-m._32 * a5 + m._33 * a4 - m._34 * a3) * r;
	o._21 = (-m._21 * b5 + m._23 * b2 - m._24 * b1) * r;
	o._22 = ( m._11 * b5 - m._13 * b2 + m._14 * b1) * r;
	o._23 = (-m._41 * a5 + m._43 * a2 - m._44 * a1) * r;
	o._24 = ( m._31 * a5 - m._33 * a2 + m._34 * a1) * r;
	o._31 = ( m._21 * b4 - m._22 * b2 + m._24 * b0) * r;
	o._32 = (-m._11 * b4 + m._12 * b2 - m._14 * b0) * r;
	o._33 = ( m._41 * a4 - m._42 * a2 + m._44 * a0) * r;
	o._34 = (-m._31 * a4 + m._32 * a2 - m._34 * a0) * r;
	o._41 = (-m._21 * b3 + m._22 * b1 - m._23 * b0) * r;
	o._42 = ( m._11 * b3 - m._12 * b1 + m._13 * b0) * r;
	o._43 = (-m._41 * a3 + m._42 * a1 - m._43 * a0) * r;
	o._44 = ( m._31 * a3 - m._32 * a1 + m._33 * a0) * r;
	*pOut = o;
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
