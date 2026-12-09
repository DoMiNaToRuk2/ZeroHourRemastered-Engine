// 0 Hour Remastered (x64 chunk 7): our own declarations of the D3DX8 maths types and functions, written from
// the public D3DX 8 API reference. Not derived from the Microsoft DirectX 8 SDK header files.
//
// The types are plain floats with the documented constructors and operators. The out-of-line functions are
// those our d3dx8compat library implements (X64Compat/D3DX8CompatMath.cpp); the small documented inline
// helpers are defined here.

#pragma once
#ifndef ZHR_DX8DECL_D3DX8MATH_H
#define ZHR_DX8DECL_D3DX8MATH_H

// Like the other D3DX8 headers, this one makes the whole D3DX8 API visible.
#include "d3dx8.h"
#include <math.h>
#include <string.h>

#pragma warning(push)
#pragma warning(disable : 4201) // nameless struct/union

#define D3DX_PI    ((FLOAT)3.141592654f)
#define D3DX_1BYPI ((FLOAT)0.318309886f)

#define D3DXToRadian(degree) ((degree) * (D3DX_PI / 180.0f))
#define D3DXToDegree(radian) ((radian) * (180.0f / D3DX_PI))

// D3DXVECTOR2 ---------------------------------------------------------------------------------------------------

typedef struct D3DXVECTOR2
{
#ifdef __cplusplus
public:
	D3DXVECTOR2() {}
	D3DXVECTOR2(CONST FLOAT* pf) { x = pf[0]; y = pf[1]; }
	D3DXVECTOR2(FLOAT fx, FLOAT fy) { x = fx; y = fy; }

	operator FLOAT*() { return (FLOAT*)&x; }
	operator CONST FLOAT*() const { return (CONST FLOAT*)&x; }

	D3DXVECTOR2& operator+=(CONST D3DXVECTOR2& v) { x += v.x; y += v.y; return *this; }
	D3DXVECTOR2& operator-=(CONST D3DXVECTOR2& v) { x -= v.x; y -= v.y; return *this; }
	D3DXVECTOR2& operator*=(FLOAT f) { x *= f; y *= f; return *this; }
	D3DXVECTOR2& operator/=(FLOAT f) { FLOAT fInv = 1.0f / f; x *= fInv; y *= fInv; return *this; }

	D3DXVECTOR2 operator+() const { return *this; }
	D3DXVECTOR2 operator-() const { return D3DXVECTOR2(-x, -y); }

	D3DXVECTOR2 operator+(CONST D3DXVECTOR2& v) const { return D3DXVECTOR2(x + v.x, y + v.y); }
	D3DXVECTOR2 operator-(CONST D3DXVECTOR2& v) const { return D3DXVECTOR2(x - v.x, y - v.y); }
	D3DXVECTOR2 operator*(FLOAT f) const { return D3DXVECTOR2(x * f, y * f); }
	D3DXVECTOR2 operator/(FLOAT f) const { FLOAT fInv = 1.0f / f; return D3DXVECTOR2(x * fInv, y * fInv); }

	friend D3DXVECTOR2 operator*(FLOAT f, CONST D3DXVECTOR2& v) { return D3DXVECTOR2(f * v.x, f * v.y); }

	BOOL operator==(CONST D3DXVECTOR2& v) const { return x == v.x && y == v.y; }
	BOOL operator!=(CONST D3DXVECTOR2& v) const { return x != v.x || y != v.y; }

public:
#endif
	FLOAT x, y;
} D3DXVECTOR2, *LPD3DXVECTOR2;

// D3DXVECTOR3 ---------------------------------------------------------------------------------------------------

#ifdef __cplusplus
typedef struct D3DXVECTOR3 : public D3DVECTOR
{
public:
	D3DXVECTOR3() {}
	D3DXVECTOR3(CONST FLOAT* pf) { x = pf[0]; y = pf[1]; z = pf[2]; }
	D3DXVECTOR3(CONST D3DVECTOR& v) { x = v.x; y = v.y; z = v.z; }
	D3DXVECTOR3(FLOAT fx, FLOAT fy, FLOAT fz) { x = fx; y = fy; z = fz; }

	operator FLOAT*() { return (FLOAT*)&x; }
	operator CONST FLOAT*() const { return (CONST FLOAT*)&x; }

	D3DXVECTOR3& operator+=(CONST D3DXVECTOR3& v) { x += v.x; y += v.y; z += v.z; return *this; }
	D3DXVECTOR3& operator-=(CONST D3DXVECTOR3& v) { x -= v.x; y -= v.y; z -= v.z; return *this; }
	D3DXVECTOR3& operator*=(FLOAT f) { x *= f; y *= f; z *= f; return *this; }
	D3DXVECTOR3& operator/=(FLOAT f) { FLOAT fInv = 1.0f / f; x *= fInv; y *= fInv; z *= fInv; return *this; }

	D3DXVECTOR3 operator+() const { return *this; }
	D3DXVECTOR3 operator-() const { return D3DXVECTOR3(-x, -y, -z); }

	D3DXVECTOR3 operator+(CONST D3DXVECTOR3& v) const { return D3DXVECTOR3(x + v.x, y + v.y, z + v.z); }
	D3DXVECTOR3 operator-(CONST D3DXVECTOR3& v) const { return D3DXVECTOR3(x - v.x, y - v.y, z - v.z); }
	D3DXVECTOR3 operator*(FLOAT f) const { return D3DXVECTOR3(x * f, y * f, z * f); }
	D3DXVECTOR3 operator/(FLOAT f) const { FLOAT fInv = 1.0f / f; return D3DXVECTOR3(x * fInv, y * fInv, z * fInv); }

	friend D3DXVECTOR3 operator*(FLOAT f, CONST struct D3DXVECTOR3& v) { return D3DXVECTOR3(f * v.x, f * v.y, f * v.z); }

	BOOL operator==(CONST D3DXVECTOR3& v) const { return x == v.x && y == v.y && z == v.z; }
	BOOL operator!=(CONST D3DXVECTOR3& v) const { return x != v.x || y != v.y || z != v.z; }
} D3DXVECTOR3, *LPD3DXVECTOR3;
#else
typedef struct _D3DVECTOR D3DXVECTOR3, *LPD3DXVECTOR3;
#endif

// D3DXVECTOR4 ---------------------------------------------------------------------------------------------------

typedef struct D3DXVECTOR4
{
#ifdef __cplusplus
public:
	D3DXVECTOR4() {}
	D3DXVECTOR4(CONST FLOAT* pf) { x = pf[0]; y = pf[1]; z = pf[2]; w = pf[3]; }
	D3DXVECTOR4(FLOAT fx, FLOAT fy, FLOAT fz, FLOAT fw) { x = fx; y = fy; z = fz; w = fw; }

	operator FLOAT*() { return (FLOAT*)&x; }
	operator CONST FLOAT*() const { return (CONST FLOAT*)&x; }

	D3DXVECTOR4& operator+=(CONST D3DXVECTOR4& v) { x += v.x; y += v.y; z += v.z; w += v.w; return *this; }
	D3DXVECTOR4& operator-=(CONST D3DXVECTOR4& v) { x -= v.x; y -= v.y; z -= v.z; w -= v.w; return *this; }
	D3DXVECTOR4& operator*=(FLOAT f) { x *= f; y *= f; z *= f; w *= f; return *this; }
	D3DXVECTOR4& operator/=(FLOAT f)
	{
		FLOAT fInv = 1.0f / f;
		x *= fInv; y *= fInv; z *= fInv; w *= fInv;
		return *this;
	}

	D3DXVECTOR4 operator+() const { return *this; }
	D3DXVECTOR4 operator-() const { return D3DXVECTOR4(-x, -y, -z, -w); }

	D3DXVECTOR4 operator+(CONST D3DXVECTOR4& v) const { return D3DXVECTOR4(x + v.x, y + v.y, z + v.z, w + v.w); }
	D3DXVECTOR4 operator-(CONST D3DXVECTOR4& v) const { return D3DXVECTOR4(x - v.x, y - v.y, z - v.z, w - v.w); }
	D3DXVECTOR4 operator*(FLOAT f) const { return D3DXVECTOR4(x * f, y * f, z * f, w * f); }
	D3DXVECTOR4 operator/(FLOAT f) const
	{
		FLOAT fInv = 1.0f / f;
		return D3DXVECTOR4(x * fInv, y * fInv, z * fInv, w * fInv);
	}

	friend D3DXVECTOR4 operator*(FLOAT f, CONST D3DXVECTOR4& v) { return D3DXVECTOR4(f * v.x, f * v.y, f * v.z, f * v.w); }

	BOOL operator==(CONST D3DXVECTOR4& v) const { return x == v.x && y == v.y && z == v.z && w == v.w; }
	BOOL operator!=(CONST D3DXVECTOR4& v) const { return x != v.x || y != v.y || z != v.z || w != v.w; }

public:
#endif
	FLOAT x, y, z, w;
} D3DXVECTOR4, *LPD3DXVECTOR4;

// D3DXMATRIX ----------------------------------------------------------------------------------------------------

#ifdef __cplusplus
typedef struct D3DXMATRIX : public D3DMATRIX
{
public:
	D3DXMATRIX() {}
	D3DXMATRIX(CONST FLOAT* pf) { memcpy(&_11, pf, sizeof(D3DXMATRIX)); }
	D3DXMATRIX(CONST D3DMATRIX& mat) { memcpy(&_11, &mat, sizeof(D3DXMATRIX)); }
	D3DXMATRIX(FLOAT f11, FLOAT f12, FLOAT f13, FLOAT f14,
		FLOAT f21, FLOAT f22, FLOAT f23, FLOAT f24,
		FLOAT f31, FLOAT f32, FLOAT f33, FLOAT f34,
		FLOAT f41, FLOAT f42, FLOAT f43, FLOAT f44)
	{
		_11 = f11; _12 = f12; _13 = f13; _14 = f14;
		_21 = f21; _22 = f22; _23 = f23; _24 = f24;
		_31 = f31; _32 = f32; _33 = f33; _34 = f34;
		_41 = f41; _42 = f42; _43 = f43; _44 = f44;
	}

	FLOAT& operator()(UINT Row, UINT Col) { return m[Row][Col]; }
	FLOAT operator()(UINT Row, UINT Col) const { return m[Row][Col]; }

	operator FLOAT*() { return (FLOAT*)&_11; }
	operator CONST FLOAT*() const { return (CONST FLOAT*)&_11; }

	inline D3DXMATRIX& operator*=(CONST D3DXMATRIX& mat);
	D3DXMATRIX& operator+=(CONST D3DXMATRIX& mat)
	{
		_11 += mat._11; _12 += mat._12; _13 += mat._13; _14 += mat._14;
		_21 += mat._21; _22 += mat._22; _23 += mat._23; _24 += mat._24;
		_31 += mat._31; _32 += mat._32; _33 += mat._33; _34 += mat._34;
		_41 += mat._41; _42 += mat._42; _43 += mat._43; _44 += mat._44;
		return *this;
	}
	D3DXMATRIX& operator-=(CONST D3DXMATRIX& mat)
	{
		_11 -= mat._11; _12 -= mat._12; _13 -= mat._13; _14 -= mat._14;
		_21 -= mat._21; _22 -= mat._22; _23 -= mat._23; _24 -= mat._24;
		_31 -= mat._31; _32 -= mat._32; _33 -= mat._33; _34 -= mat._34;
		_41 -= mat._41; _42 -= mat._42; _43 -= mat._43; _44 -= mat._44;
		return *this;
	}
	D3DXMATRIX& operator*=(FLOAT f)
	{
		_11 *= f; _12 *= f; _13 *= f; _14 *= f;
		_21 *= f; _22 *= f; _23 *= f; _24 *= f;
		_31 *= f; _32 *= f; _33 *= f; _34 *= f;
		_41 *= f; _42 *= f; _43 *= f; _44 *= f;
		return *this;
	}
	D3DXMATRIX& operator/=(FLOAT f)
	{
		FLOAT fInv = 1.0f / f;
		_11 *= fInv; _12 *= fInv; _13 *= fInv; _14 *= fInv;
		_21 *= fInv; _22 *= fInv; _23 *= fInv; _24 *= fInv;
		_31 *= fInv; _32 *= fInv; _33 *= fInv; _34 *= fInv;
		_41 *= fInv; _42 *= fInv; _43 *= fInv; _44 *= fInv;
		return *this;
	}

	D3DXMATRIX operator+() const { return *this; }
	D3DXMATRIX operator-() const
	{
		return D3DXMATRIX(-_11, -_12, -_13, -_14,
			-_21, -_22, -_23, -_24,
			-_31, -_32, -_33, -_34,
			-_41, -_42, -_43, -_44);
	}

	inline D3DXMATRIX operator*(CONST D3DXMATRIX& mat) const;
	D3DXMATRIX operator+(CONST D3DXMATRIX& mat) const
	{
		return D3DXMATRIX(_11 + mat._11, _12 + mat._12, _13 + mat._13, _14 + mat._14,
			_21 + mat._21, _22 + mat._22, _23 + mat._23, _24 + mat._24,
			_31 + mat._31, _32 + mat._32, _33 + mat._33, _34 + mat._34,
			_41 + mat._41, _42 + mat._42, _43 + mat._43, _44 + mat._44);
	}
	D3DXMATRIX operator-(CONST D3DXMATRIX& mat) const
	{
		return D3DXMATRIX(_11 - mat._11, _12 - mat._12, _13 - mat._13, _14 - mat._14,
			_21 - mat._21, _22 - mat._22, _23 - mat._23, _24 - mat._24,
			_31 - mat._31, _32 - mat._32, _33 - mat._33, _34 - mat._34,
			_41 - mat._41, _42 - mat._42, _43 - mat._43, _44 - mat._44);
	}
	D3DXMATRIX operator*(FLOAT f) const
	{
		return D3DXMATRIX(_11 * f, _12 * f, _13 * f, _14 * f,
			_21 * f, _22 * f, _23 * f, _24 * f,
			_31 * f, _32 * f, _33 * f, _34 * f,
			_41 * f, _42 * f, _43 * f, _44 * f);
	}
	D3DXMATRIX operator/(FLOAT f) const
	{
		FLOAT fInv = 1.0f / f;
		return D3DXMATRIX(_11 * fInv, _12 * fInv, _13 * fInv, _14 * fInv,
			_21 * fInv, _22 * fInv, _23 * fInv, _24 * fInv,
			_31 * fInv, _32 * fInv, _33 * fInv, _34 * fInv,
			_41 * fInv, _42 * fInv, _43 * fInv, _44 * fInv);
	}

	friend D3DXMATRIX operator*(FLOAT f, CONST D3DXMATRIX& mat)
	{
		return D3DXMATRIX(f * mat._11, f * mat._12, f * mat._13, f * mat._14,
			f * mat._21, f * mat._22, f * mat._23, f * mat._24,
			f * mat._31, f * mat._32, f * mat._33, f * mat._34,
			f * mat._41, f * mat._42, f * mat._43, f * mat._44);
	}

	BOOL operator==(CONST D3DXMATRIX& mat) const { return 0 == memcmp(this, &mat, sizeof(D3DXMATRIX)); }
	BOOL operator!=(CONST D3DXMATRIX& mat) const { return 0 != memcmp(this, &mat, sizeof(D3DXMATRIX)); }
} D3DXMATRIX, *LPD3DXMATRIX;
#else
typedef struct _D3DMATRIX D3DXMATRIX, *LPD3DXMATRIX;
#endif

// D3DXQUATERNION ------------------------------------------------------------------------------------------------

typedef struct D3DXQUATERNION
{
#ifdef __cplusplus
public:
	D3DXQUATERNION() {}
	D3DXQUATERNION(CONST FLOAT* pf) { x = pf[0]; y = pf[1]; z = pf[2]; w = pf[3]; }
	D3DXQUATERNION(FLOAT fx, FLOAT fy, FLOAT fz, FLOAT fw) { x = fx; y = fy; z = fz; w = fw; }

	operator FLOAT*() { return (FLOAT*)&x; }
	operator CONST FLOAT*() const { return (CONST FLOAT*)&x; }

	D3DXQUATERNION& operator+=(CONST D3DXQUATERNION& q) { x += q.x; y += q.y; z += q.z; w += q.w; return *this; }
	D3DXQUATERNION& operator-=(CONST D3DXQUATERNION& q) { x -= q.x; y -= q.y; z -= q.z; w -= q.w; return *this; }
	D3DXQUATERNION& operator*=(FLOAT f) { x *= f; y *= f; z *= f; w *= f; return *this; }
	D3DXQUATERNION& operator/=(FLOAT f)
	{
		FLOAT fInv = 1.0f / f;
		x *= fInv; y *= fInv; z *= fInv; w *= fInv;
		return *this;
	}

	D3DXQUATERNION operator+() const { return *this; }
	D3DXQUATERNION operator-() const { return D3DXQUATERNION(-x, -y, -z, -w); }

	D3DXQUATERNION operator+(CONST D3DXQUATERNION& q) const { return D3DXQUATERNION(x + q.x, y + q.y, z + q.z, w + q.w); }
	D3DXQUATERNION operator-(CONST D3DXQUATERNION& q) const { return D3DXQUATERNION(x - q.x, y - q.y, z - q.z, w - q.w); }
	D3DXQUATERNION operator*(FLOAT f) const { return D3DXQUATERNION(x * f, y * f, z * f, w * f); }
	D3DXQUATERNION operator/(FLOAT f) const
	{
		FLOAT fInv = 1.0f / f;
		return D3DXQUATERNION(x * fInv, y * fInv, z * fInv, w * fInv);
	}

	friend D3DXQUATERNION operator*(FLOAT f, CONST D3DXQUATERNION& q)
	{
		return D3DXQUATERNION(f * q.x, f * q.y, f * q.z, f * q.w);
	}

	BOOL operator==(CONST D3DXQUATERNION& q) const { return x == q.x && y == q.y && z == q.z && w == q.w; }
	BOOL operator!=(CONST D3DXQUATERNION& q) const { return x != q.x || y != q.y || z != q.z || w != q.w; }

#endif
	FLOAT x, y, z, w;
} D3DXQUATERNION, *LPD3DXQUATERNION;

// D3DXPLANE -----------------------------------------------------------------------------------------------------

typedef struct D3DXPLANE
{
#ifdef __cplusplus
public:
	D3DXPLANE() {}
	D3DXPLANE(CONST FLOAT* pf) { a = pf[0]; b = pf[1]; c = pf[2]; d = pf[3]; }
	D3DXPLANE(FLOAT fa, FLOAT fb, FLOAT fc, FLOAT fd) { a = fa; b = fb; c = fc; d = fd; }

	operator FLOAT*() { return (FLOAT*)&a; }
	operator CONST FLOAT*() const { return (CONST FLOAT*)&a; }

	D3DXPLANE operator+() const { return *this; }
	D3DXPLANE operator-() const { return D3DXPLANE(-a, -b, -c, -d); }

	BOOL operator==(CONST D3DXPLANE& p) const { return a == p.a && b == p.b && c == p.c && d == p.d; }
	BOOL operator!=(CONST D3DXPLANE& p) const { return a != p.a || b != p.b || c != p.c || d != p.d; }

#endif
	FLOAT a, b, c, d;
} D3DXPLANE, *LPD3DXPLANE;

// D3DXCOLOR -----------------------------------------------------------------------------------------------------

typedef struct D3DXCOLOR
{
#ifdef __cplusplus
public:
	D3DXCOLOR() {}
	D3DXCOLOR(DWORD argb)
	{
		CONST FLOAT f = 1.0f / 255.0f;
		r = f * (FLOAT)(unsigned char)(argb >> 16);
		g = f * (FLOAT)(unsigned char)(argb >> 8);
		b = f * (FLOAT)(unsigned char)(argb >> 0);
		a = f * (FLOAT)(unsigned char)(argb >> 24);
	}
	D3DXCOLOR(CONST FLOAT* pf) { r = pf[0]; g = pf[1]; b = pf[2]; a = pf[3]; }
	D3DXCOLOR(CONST D3DCOLORVALUE& c) { r = c.r; g = c.g; b = c.b; a = c.a; }
	D3DXCOLOR(FLOAT fr, FLOAT fg, FLOAT fb, FLOAT fa) { r = fr; g = fg; b = fb; a = fa; }

	operator DWORD() const
	{
		DWORD dwR = r >= 1.0f ? 0xff : r <= 0.0f ? 0x00 : (DWORD)(r * 255.0f + 0.5f);
		DWORD dwG = g >= 1.0f ? 0xff : g <= 0.0f ? 0x00 : (DWORD)(g * 255.0f + 0.5f);
		DWORD dwB = b >= 1.0f ? 0xff : b <= 0.0f ? 0x00 : (DWORD)(b * 255.0f + 0.5f);
		DWORD dwA = a >= 1.0f ? 0xff : a <= 0.0f ? 0x00 : (DWORD)(a * 255.0f + 0.5f);
		return (dwA << 24) | (dwR << 16) | (dwG << 8) | dwB;
	}

	operator FLOAT*() { return (FLOAT*)&r; }
	operator CONST FLOAT*() const { return (CONST FLOAT*)&r; }

	operator D3DCOLORVALUE*() { return (D3DCOLORVALUE*)&r; }
	operator CONST D3DCOLORVALUE*() const { return (CONST D3DCOLORVALUE*)&r; }

	operator D3DCOLORVALUE&() { return *((D3DCOLORVALUE*)&r); }
	operator CONST D3DCOLORVALUE&() const { return *((CONST D3DCOLORVALUE*)&r); }

	D3DXCOLOR& operator+=(CONST D3DXCOLOR& c) { r += c.r; g += c.g; b += c.b; a += c.a; return *this; }
	D3DXCOLOR& operator-=(CONST D3DXCOLOR& c) { r -= c.r; g -= c.g; b -= c.b; a -= c.a; return *this; }
	D3DXCOLOR& operator*=(FLOAT f) { r *= f; g *= f; b *= f; a *= f; return *this; }
	D3DXCOLOR& operator/=(FLOAT f)
	{
		FLOAT fInv = 1.0f / f;
		r *= fInv; g *= fInv; b *= fInv; a *= fInv;
		return *this;
	}

	D3DXCOLOR operator+() const { return *this; }
	D3DXCOLOR operator-() const { return D3DXCOLOR(-r, -g, -b, -a); }

	D3DXCOLOR operator+(CONST D3DXCOLOR& c) const { return D3DXCOLOR(r + c.r, g + c.g, b + c.b, a + c.a); }
	D3DXCOLOR operator-(CONST D3DXCOLOR& c) const { return D3DXCOLOR(r - c.r, g - c.g, b - c.b, a - c.a); }
	D3DXCOLOR operator*(FLOAT f) const { return D3DXCOLOR(r * f, g * f, b * f, a * f); }
	D3DXCOLOR operator/(FLOAT f) const
	{
		FLOAT fInv = 1.0f / f;
		return D3DXCOLOR(r * fInv, g * fInv, b * fInv, a * fInv);
	}

	friend D3DXCOLOR operator*(FLOAT f, CONST D3DXCOLOR& c) { return D3DXCOLOR(f * c.r, f * c.g, f * c.b, f * c.a); }

	BOOL operator==(CONST D3DXCOLOR& c) const { return r == c.r && g == c.g && b == c.b && a == c.a; }
	BOOL operator!=(CONST D3DXCOLOR& c) const { return r != c.r || g != c.g || b != c.b || a != c.a; }

#endif
	FLOAT r, g, b, a;
} D3DXCOLOR, *LPD3DXCOLOR;

// Out-of-line functions (implemented by d3dx8compat) -------------------------------------------------------------

#ifdef __cplusplus
extern "C" {
#endif

D3DXVECTOR4* WINAPI D3DXVec3Transform(D3DXVECTOR4* pOut, CONST D3DXVECTOR3* pV, CONST D3DXMATRIX* pM);
D3DXVECTOR4* WINAPI D3DXVec4Transform(D3DXVECTOR4* pOut, CONST D3DXVECTOR4* pV, CONST D3DXMATRIX* pM);

D3DXMATRIX* WINAPI D3DXMatrixTranspose(D3DXMATRIX* pOut, CONST D3DXMATRIX* pM);
D3DXMATRIX* WINAPI D3DXMatrixMultiply(D3DXMATRIX* pOut, CONST D3DXMATRIX* pM1, CONST D3DXMATRIX* pM2);
D3DXMATRIX* WINAPI D3DXMatrixInverse(D3DXMATRIX* pOut, FLOAT* pDeterminant, CONST D3DXMATRIX* pM);
D3DXMATRIX* WINAPI D3DXMatrixScaling(D3DXMATRIX* pOut, FLOAT sx, FLOAT sy, FLOAT sz);
D3DXMATRIX* WINAPI D3DXMatrixTranslation(D3DXMATRIX* pOut, FLOAT x, FLOAT y, FLOAT z);
D3DXMATRIX* WINAPI D3DXMatrixRotationZ(D3DXMATRIX* pOut, FLOAT Angle);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
inline D3DXMATRIX& D3DXMATRIX::operator*=(CONST D3DXMATRIX& mat)
{
	D3DXMatrixMultiply(this, this, &mat);
	return *this;
}

inline D3DXMATRIX D3DXMATRIX::operator*(CONST D3DXMATRIX& mat) const
{
	D3DXMATRIX matT;
	D3DXMatrixMultiply(&matT, this, &mat);
	return matT;
}
#endif

// Documented inline helpers -------------------------------------------------------------------------------------

inline FLOAT D3DXVec2Length(CONST D3DXVECTOR2* pV) { return sqrtf(pV->x * pV->x + pV->y * pV->y); }
inline FLOAT D3DXVec2LengthSq(CONST D3DXVECTOR2* pV) { return pV->x * pV->x + pV->y * pV->y; }
inline FLOAT D3DXVec2Dot(CONST D3DXVECTOR2* pV1, CONST D3DXVECTOR2* pV2) { return pV1->x * pV2->x + pV1->y * pV2->y; }
inline FLOAT D3DXVec2CCW(CONST D3DXVECTOR2* pV1, CONST D3DXVECTOR2* pV2) { return pV1->x * pV2->y - pV1->y * pV2->x; }

inline D3DXVECTOR2* D3DXVec2Add(D3DXVECTOR2* pOut, CONST D3DXVECTOR2* pV1, CONST D3DXVECTOR2* pV2)
{
	pOut->x = pV1->x + pV2->x;
	pOut->y = pV1->y + pV2->y;
	return pOut;
}
inline D3DXVECTOR2* D3DXVec2Subtract(D3DXVECTOR2* pOut, CONST D3DXVECTOR2* pV1, CONST D3DXVECTOR2* pV2)
{
	pOut->x = pV1->x - pV2->x;
	pOut->y = pV1->y - pV2->y;
	return pOut;
}
inline D3DXVECTOR2* D3DXVec2Scale(D3DXVECTOR2* pOut, CONST D3DXVECTOR2* pV, FLOAT s)
{
	pOut->x = pV->x * s;
	pOut->y = pV->y * s;
	return pOut;
}

inline FLOAT D3DXVec3Length(CONST D3DXVECTOR3* pV) { return sqrtf(pV->x * pV->x + pV->y * pV->y + pV->z * pV->z); }
inline FLOAT D3DXVec3LengthSq(CONST D3DXVECTOR3* pV) { return pV->x * pV->x + pV->y * pV->y + pV->z * pV->z; }
inline FLOAT D3DXVec3Dot(CONST D3DXVECTOR3* pV1, CONST D3DXVECTOR3* pV2)
{
	return pV1->x * pV2->x + pV1->y * pV2->y + pV1->z * pV2->z;
}
inline D3DXVECTOR3* D3DXVec3Cross(D3DXVECTOR3* pOut, CONST D3DXVECTOR3* pV1, CONST D3DXVECTOR3* pV2)
{
	D3DXVECTOR3 v;
	v.x = pV1->y * pV2->z - pV1->z * pV2->y;
	v.y = pV1->z * pV2->x - pV1->x * pV2->z;
	v.z = pV1->x * pV2->y - pV1->y * pV2->x;
	*pOut = v;
	return pOut;
}
inline D3DXVECTOR3* D3DXVec3Add(D3DXVECTOR3* pOut, CONST D3DXVECTOR3* pV1, CONST D3DXVECTOR3* pV2)
{
	pOut->x = pV1->x + pV2->x;
	pOut->y = pV1->y + pV2->y;
	pOut->z = pV1->z + pV2->z;
	return pOut;
}
inline D3DXVECTOR3* D3DXVec3Subtract(D3DXVECTOR3* pOut, CONST D3DXVECTOR3* pV1, CONST D3DXVECTOR3* pV2)
{
	pOut->x = pV1->x - pV2->x;
	pOut->y = pV1->y - pV2->y;
	pOut->z = pV1->z - pV2->z;
	return pOut;
}
inline D3DXVECTOR3* D3DXVec3Scale(D3DXVECTOR3* pOut, CONST D3DXVECTOR3* pV, FLOAT s)
{
	pOut->x = pV->x * s;
	pOut->y = pV->y * s;
	pOut->z = pV->z * s;
	return pOut;
}

inline FLOAT D3DXVec4Length(CONST D3DXVECTOR4* pV)
{
	return sqrtf(pV->x * pV->x + pV->y * pV->y + pV->z * pV->z + pV->w * pV->w);
}
inline FLOAT D3DXVec4LengthSq(CONST D3DXVECTOR4* pV) { return pV->x * pV->x + pV->y * pV->y + pV->z * pV->z + pV->w * pV->w; }
inline FLOAT D3DXVec4Dot(CONST D3DXVECTOR4* pV1, CONST D3DXVECTOR4* pV2)
{
	return pV1->x * pV2->x + pV1->y * pV2->y + pV1->z * pV2->z + pV1->w * pV2->w;
}
inline D3DXVECTOR4* D3DXVec4Add(D3DXVECTOR4* pOut, CONST D3DXVECTOR4* pV1, CONST D3DXVECTOR4* pV2)
{
	pOut->x = pV1->x + pV2->x;
	pOut->y = pV1->y + pV2->y;
	pOut->z = pV1->z + pV2->z;
	pOut->w = pV1->w + pV2->w;
	return pOut;
}
inline D3DXVECTOR4* D3DXVec4Subtract(D3DXVECTOR4* pOut, CONST D3DXVECTOR4* pV1, CONST D3DXVECTOR4* pV2)
{
	pOut->x = pV1->x - pV2->x;
	pOut->y = pV1->y - pV2->y;
	pOut->z = pV1->z - pV2->z;
	pOut->w = pV1->w - pV2->w;
	return pOut;
}
inline D3DXVECTOR4* D3DXVec4Scale(D3DXVECTOR4* pOut, CONST D3DXVECTOR4* pV, FLOAT s)
{
	pOut->x = pV->x * s;
	pOut->y = pV->y * s;
	pOut->z = pV->z * s;
	pOut->w = pV->w * s;
	return pOut;
}

inline D3DXMATRIX* D3DXMatrixIdentity(D3DXMATRIX* pOut)
{
	pOut->m[0][1] = pOut->m[0][2] = pOut->m[0][3] =
	pOut->m[1][0] = pOut->m[1][2] = pOut->m[1][3] =
	pOut->m[2][0] = pOut->m[2][1] = pOut->m[2][3] =
	pOut->m[3][0] = pOut->m[3][1] = pOut->m[3][2] = 0.0f;

	pOut->m[0][0] = pOut->m[1][1] = pOut->m[2][2] = pOut->m[3][3] = 1.0f;
	return pOut;
}

inline BOOL D3DXMatrixIsIdentity(CONST D3DXMATRIX* pM)
{
	return pM->m[0][0] == 1.0f && pM->m[0][1] == 0.0f && pM->m[0][2] == 0.0f && pM->m[0][3] == 0.0f &&
		pM->m[1][0] == 0.0f && pM->m[1][1] == 1.0f && pM->m[1][2] == 0.0f && pM->m[1][3] == 0.0f &&
		pM->m[2][0] == 0.0f && pM->m[2][1] == 0.0f && pM->m[2][2] == 1.0f && pM->m[2][3] == 0.0f &&
		pM->m[3][0] == 0.0f && pM->m[3][1] == 0.0f && pM->m[3][2] == 0.0f && pM->m[3][3] == 1.0f;
}

inline FLOAT D3DXPlaneDot(CONST D3DXPLANE* pP, CONST D3DXVECTOR4* pV)
{
	return pP->a * pV->x + pP->b * pV->y + pP->c * pV->z + pP->d * pV->w;
}
inline FLOAT D3DXPlaneDotCoord(CONST D3DXPLANE* pP, CONST D3DXVECTOR3* pV)
{
	return pP->a * pV->x + pP->b * pV->y + pP->c * pV->z + pP->d;
}
inline FLOAT D3DXPlaneDotNormal(CONST D3DXPLANE* pP, CONST D3DXVECTOR3* pV)
{
	return pP->a * pV->x + pP->b * pV->y + pP->c * pV->z;
}

#pragma warning(pop)

#endif // ZHR_DX8DECL_D3DX8MATH_H
