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

#include "PreRTS.h"

#include "Common/Diagnostic/SimulationMathCrc.h"
#include "Common/XferCRC.h"
#include "WWMath/matrix3d.h"
#include "WWMath/wwmath.h"
#include "GameLogic/FPUControl.h"
#include "Common/Diagnostic/SimulationMathCases.h"
#include "WWMath/vector3.h"
#include <d3dx8math.h>
#include <stdio.h>

#include <math.h>

static void appendSimulationMathCrc(XferCRC &xfer)
{
    Matrix3D matrix;
    Matrix3D factorsMatrix;

    matrix.Set(
        4.1f, 1.2f, 0.3f, 0.4f,
        0.5f, 3.6f, 0.7f, 0.8f,
        0.9f, 1.0f, 2.1f, 1.2f);

    factorsMatrix.Set(
        WWMath::Sinf(0.7f) * WWMath::Log10f(2.3f),
        WWMath::Cosf(1.1f) * WWMath::Powf(1.1f, 2.0f),
        WWMath::Tanf(0.3f),
        WWMath::Asinf(0.967302263f),
        WWMath::Acosf(0.967302263f),
        WWMath::Atanf(0.967302263f) * WWMath::Powf(1.1f, 2.0f),
        WWMath::Atan2f(0.4f, 1.3f),
        WWMath::Sinhf(0.2f),
        WWMath::Coshf(0.4f) * WWMath::Tanhf(0.5f),
        WWMath::Sqrtf(55788.84375f),
        WWMath::Expf(0.1f) * WWMath::Log10f(2.3f),
        WWMath::Logf(1.4f));

    Matrix3D::Multiply(matrix, factorsMatrix, &matrix);
    matrix.Get_Inverse(matrix);

    xfer.xferMatrix3D(&matrix);
}

UnsignedInt SimulationMathCrc::calculate()
{
    XferCRC xfer;
    xfer.open("SimulationMathCrc");

    setFPMode();

    appendSimulationMathCrc(xfer);

    _fpreset();

    xfer.close();

    return xfer.getCRC();
}

// ---------------------------------------------------------------------------------------------------------------
// 0 Hour Remastered (Phase 5, x64 chunk 2): per-function report for the x86 / x64 comparison.

namespace
{
const UnsignedInt kSamplesPerCase = 1u << 20;

float sampleFloat(UnsignedInt i)
{
	return SimMath::bitsToFloat((uint32_t)SimMath::sampleInput(SimMath::KIND_F1, i));
}

// Matrix3D maths the logic uses for object transforms (multiply, inverse, rotations, vector transforms).
void hashMatrixOps(SimMath::Hash &h)
{
	for (UnsignedInt i = 0; i < 65536; ++i)
	{
		const UnsignedInt b = i * 16;
		Matrix3D m(true);
		m.Rotate_Z(sampleFloat(b + 0));
		m.Rotate_X(sampleFloat(b + 1) * 0.001f);
		m.Rotate_Y(sampleFloat(b + 2) * 0.001f);
		m.Set_Translation(Vector3((float)(i % 4000), (float)(i % 3000), (float)(i % 97)));
		Matrix3D n(true);
		n.Rotate_Z(sampleFloat(b + 3));
		Matrix3D prod;
		Matrix3D::Multiply(m, n, &prod);
		Matrix3D inv;
		prod.Get_Inverse(inv);
		Vector3 v(sampleFloat(b + 4) * 0.01f, sampleFloat(b + 5) * 0.01f, sampleFloat(b + 6) * 0.01f);
		Vector3 out;
		Matrix3D::Transform_Vector(inv, v, &out);
		const float len = out.Length();
		Vector3 nrm = out;
		nrm.Normalize();
		const float vals[] = { prod[0][0], prod[0][1], prod[0][3], prod[1][2], prod[2][3], inv[0][0], inv[1][3],
			inv[2][1], out.X, out.Y, out.Z, len, nrm.X, nrm.Y, nrm.Z, m.Get_Z_Rotation() };
		for (int k = 0; k < (int)(sizeof(vals) / sizeof(vals[0])); ++k)
			h.add((uint64_t)b + k, SimMath::floatToBits(vals[k]));
	}
}

// D3DXVec4Transform with the Bezier basis (BezierSegment.cpp, logic) and with general matrices.
void hashD3DX(SimMath::Hash &h)
{
	const D3DXMATRIX bez(-1, 3, -3, 1, 3, -6, 3, 0, -3, 3, 0, 0, 1, 0, 0, 0);
	for (UnsignedInt i = 0; i < 65536; ++i)
	{
		const UnsignedInt b = i * 24;
		const D3DXVECTOR4 v(sampleFloat(b), sampleFloat(b + 1), sampleFloat(b + 2), sampleFloat(b + 3));
		const float t = (float)(i & 1023) / 1023.0f;
		const D3DXVECTOR4 tv(t * t * t, t * t, t, 1);
		D3DXMATRIX g;
		for (int k = 0; k < 16; ++k)
			g.m[k / 4][k % 4] = sampleFloat(b + 4 + k) * 0.001f;
		D3DXVECTOR4 r1, r2, r3;
		D3DXVec4Transform(&r1, &v, &bez);
		D3DXVec4Transform(&r2, &tv, &bez);
		D3DXVec4Transform(&r3, &v, &g);
		const float vals[] = { r1.x, r1.y, r1.z, r1.w, r2.x, r2.y, r2.z, r2.w, r3.x, r3.y, r3.z, r3.w,
			D3DXVec4Dot(&v, &r2) };
		for (int k = 0; k < (int)(sizeof(vals) / sizeof(vals[0])); ++k)
			h.add((uint64_t)b + k, SimMath::floatToBits(vals[k]));
	}
}
} // namespace

namespace
{
char s_requestedReport[1024] = "";
}

void SimulationMathCrc::requestReport(const char *path)
{
	strncpy(s_requestedReport, path, sizeof(s_requestedReport) - 1);
	s_requestedReport[sizeof(s_requestedReport) - 1] = 0;
}

Bool SimulationMathCrc::runRequestedReport()
{
	if (s_requestedReport[0] == 0)
		return FALSE;
	writeReport(s_requestedReport);
	s_requestedReport[0] = 0;
	return TRUE;
}

Bool SimulationMathCrc::writeReport(const char *path)
{
	FILE *fp = fopen(path, "w");
	if (fp == nullptr)
		return FALSE;

	setFPMode();

#if defined(_WIN64)
	fprintf(fp, "# SimulationMathCrc report, x64 build\n");
#else
	fprintf(fp, "# SimulationMathCrc report, x86 build\n");
#endif
	fprintf(fp, "# name kind samples hash\n");
	// The table-based WWMath functions read tables that WWMath::Init fills when the engine starts.
	fprintf(fp, "# fast_tables_initialised=%s\n", _FastSinTable[1] != 0.0f ? "yes" : "no");
	for (int c = 0; c < SimMath::kNumCases; ++c)
	{
		const SimMath::Case &cs = SimMath::kCases[c];
		SimMath::Hash h;
		for (UnsignedInt i = 0; i < kSamplesPerCase; ++i)
		{
			const uint64_t in = SimMath::sampleInput(cs.kind, i);
			h.add(in, cs.eval(in));
		}
		fprintf(fp, "%s %d %llu %016llX\n", cs.name, (int)cs.kind, (unsigned long long)h.n, (unsigned long long)h.h);
	}

	SimMath::Hash hm;
	hashMatrixOps(hm);
	fprintf(fp, "matrix3d - %llu %016llX\n", (unsigned long long)hm.n, (unsigned long long)hm.h);

	SimMath::Hash hd;
	hashD3DX(hd);
	fprintf(fp, "d3dx_vec4_transform - %llu %016llX\n", (unsigned long long)hd.n, (unsigned long long)hd.h);

	// The original TheSuperHackers check value as well.
	fprintf(fp, "simulation_math_crc - 1 %08X\n", calculate());

	_fpreset();
	setFPMode();
	fclose(fp);
	return TRUE;
}
