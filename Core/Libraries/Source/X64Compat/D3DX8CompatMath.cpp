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
// D3DXMatrixMultiply adds left to right (0 differences). D3DXMatrixInverse is not matched yet (chunk 5).

#include <d3dx8.h>
#include <math.h>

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
	// Cofactor expansion (the adjugate divided by the determinant).
	const float* m = &pM->_11;
	float inv[16];

	inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
	inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
	inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
	inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
	inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
	inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
	inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
	inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
	inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
	inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
	inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
	inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
	inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
	inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
	inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
	inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];

	const float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
	if (pDeterminant)
		*pDeterminant = det;
	if (det == 0.0f || !_finite(det))
		return nullptr;

	const float invDet = 1.0f / det;
	float* o = &pOut->_11;
	for (int i = 0; i < 16; ++i)
		o[i] = inv[i] * invDet;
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

D3DXMATRIX* WINAPI D3DXMatrixRotationZ(D3DXMATRIX* pOut, FLOAT Angle)
{
	const float c = cosf(Angle);
	const float s = sinf(Angle);
	D3DXMatrixIdentity(pOut);
	pOut->_11 = c;
	pOut->_12 = s;
	pOut->_21 = -s;
	pOut->_22 = c;
	return pOut;
}

} // extern "C"
