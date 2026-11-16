/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered contributors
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

// D3D8on11: a small disassembler for D3D8 shader tokens (vs.1.1, ps.1.0-1.4), so a shader the legacy shader registry
// does not know is logged with its code (docs\DX11_DESIGN.md 5.4). Written from the documented D3D8 token format;
// it only prints, nothing is executed.

#include "d3d8on11_shaderdis.h"

#include <stdio.h>

namespace d3d8on11
{

namespace
{

struct OpInfo
{
	unsigned code;
	const char* name;
	int dst;	///< 1 when the instruction writes a register
	int src;	///< number of source parameters
};

const OpInfo s_ops[] =
{
	{ 0, "nop", 0, 0 }, { 1, "mov", 1, 1 }, { 2, "add", 1, 2 }, { 3, "sub", 1, 2 }, { 4, "mad", 1, 3 }, { 5, "mul", 1, 2 },
	{ 6, "rcp", 1, 1 }, { 7, "rsq", 1, 1 }, { 8, "dp3", 1, 2 }, { 9, "dp4", 1, 2 }, { 10, "min", 1, 2 }, { 11, "max", 1, 2 },
	{ 12, "slt", 1, 2 }, { 13, "sge", 1, 2 }, { 14, "exp", 1, 1 }, { 15, "log", 1, 1 }, { 16, "lit", 1, 1 }, { 17, "dst", 1, 2 },
	{ 18, "lrp", 1, 3 }, { 19, "frc", 1, 1 }, { 20, "m4x4", 1, 2 }, { 21, "m4x3", 1, 2 }, { 22, "m3x4", 1, 2 }, { 23, "m3x3", 1, 2 },
	{ 24, "m3x2", 1, 2 }, { 64, "texcoord", 1, 0 }, { 65, "texkill", 1, 0 }, { 66, "tex", 1, 0 }, { 67, "texbem", 1, 1 },
	{ 68, "texbeml", 1, 1 }, { 69, "texreg2ar", 1, 1 }, { 70, "texreg2gb", 1, 1 }, { 71, "texm3x2pad", 1, 1 }, { 72, "texm3x2tex", 1, 1 },
	{ 73, "texm3x3pad", 1, 1 }, { 74, "texm3x3tex", 1, 1 }, { 75, "texm3x3diff", 1, 1 }, { 76, "texm3x3spec", 1, 2 },
	{ 77, "texm3x3vspec", 1, 1 }, { 78, "expp", 1, 1 }, { 79, "logp", 1, 1 }, { 80, "cnd", 1, 3 }, { 81, "def", 1, 0 },
	{ 82, "texreg2rgb", 1, 1 }, { 83, "texdp3tex", 1, 1 }, { 84, "texm3x2depth", 1, 1 }, { 85, "texdp3", 1, 1 },
	{ 86, "texm3x3", 1, 1 }, { 87, "texdepth", 1, 0 }, { 88, "cmp", 1, 3 }, { 89, "bem", 1, 2 }, { 0xFFFD, "phase", 0, 0 },
};

const OpInfo* FindOp(unsigned code)
{
	for (const OpInfo& o : s_ops)
		if (o.code == code)
			return &o;
	return nullptr;
}

std::string Register(DWORD token, bool pixel)
{
	const unsigned type = ((token >> 28) & 7) | ((token >> 8) & 0x18);
	const unsigned num = token & 0x7FF;
	char buf[24];
	switch (type)
	{
	case 0: snprintf(buf, sizeof(buf), "r%u", num); break;
	case 1: snprintf(buf, sizeof(buf), "v%u", num); break;
	case 2: snprintf(buf, sizeof(buf), "c%u", num); break;
	case 3: snprintf(buf, sizeof(buf), pixel ? "t%u" : "a%u", num); break;
	case 4: snprintf(buf, sizeof(buf), "%s", num == 0 ? "oPos" : (num == 1 ? "oFog" : "oPts")); break;
	case 5: snprintf(buf, sizeof(buf), "oD%u", num); break;
	case 6: snprintf(buf, sizeof(buf), "oT%u", num); break;
	default: snprintf(buf, sizeof(buf), "?%u_%u", type, num); break;
	}
	return buf;
}

std::string Destination(DWORD token, bool pixel)
{
	std::string s = Register(token, pixel);
	const unsigned mask = (token >> 16) & 0xF;
	if (mask != 0xF)
	{
		s += ".";
		if (mask & 1) s += "x";
		if (mask & 2) s += "y";
		if (mask & 4) s += "z";
		if (mask & 8) s += "w";
	}
	return s;
}

std::string Source(DWORD token, bool pixel, bool relative)
{
	static const char* comps = "xyzw";
	const unsigned mod = (token >> 24) & 0xF;
	std::string r = Register(token, pixel);
	if (relative && ((token >> 28) & 7) == 2)
	{
		// vs.1.1 relative addressing: c[a0.x + n]
		r = "c[a0.x + " + std::to_string(token & 0x7FF) + "]";
	}
	const unsigned swz = (token >> 16) & 0xFF;
	std::string sw;
	if (swz != 0xE4)
	{
		sw = ".";
		for (int i = 0; i < 4; ++i)
			sw += comps[(swz >> (2 * i)) & 3];
	}
	switch (mod)
	{
	case 0: return r + sw;
	case 1: return "-" + r + sw;
	case 2: return r + "_bias" + sw;
	case 3: return "-" + r + "_bias" + sw;
	case 4: return r + "_bx2" + sw;
	case 5: return "-" + r + "_bx2" + sw;
	case 6: return "1-" + r + sw;
	case 7: return r + "_x2" + sw;
	case 8: return "-" + r + "_x2" + sw;
	case 9: return r + "_dz" + sw;
	case 10: return r + "_dw" + sw;
	default: return r + "_mod" + std::to_string(mod) + sw;
	}
}

} // namespace

std::string DisassembleShader(const DWORD* tokens, unsigned maxTokens)
{
	if (!tokens || maxTokens == 0)
		return "(no tokens)";
	std::string out;
	const DWORD version = tokens[0];
	const bool pixel = (version & 0xFFFF0000) == 0xFFFF0000;
	char buf[64];
	snprintf(buf, sizeof(buf), "%s.%u.%u", pixel ? "ps" : "vs", (unsigned)((version >> 8) & 0xFF), (unsigned)(version & 0xFF));
	out += buf;
	unsigned i = 1;
	while (i < maxTokens)
	{
		const DWORD t = tokens[i];
		const unsigned code = t & 0xFFFF;
		if (code == 0xFFFF)
			break;
		if (code == 0xFFFE)
		{
			const unsigned len = (t >> 16) & 0x7FFF;
			out += "; comment (" + std::to_string(len) + " tokens)";
			i += 1 + len;
			continue;
		}
		const OpInfo* op = FindOp(code);
		if (!op)
		{
			snprintf(buf, sizeof(buf), "; unknown opcode 0x%04X (token 0x%08lX)", code, (unsigned long)t);
			out += buf;
			break;
		}
		out += " | ";
		if (pixel && (t & 0x40000000))
			out += "+";
		out += op->name;
		++i;
		if (code == 81)
		{
			// def cN, f, f, f, f
			if (i + 5 > maxTokens)
				break;
			out += " " + Register(tokens[i], pixel);
			for (int k = 1; k <= 4; ++k)
			{
				float f;
				memcpy(&f, &tokens[i + k], 4);
				snprintf(buf, sizeof(buf), ", %g", f);
				out += buf;
			}
			i += 5;
			continue;
		}
		if (op->dst)
		{
			if (i >= maxTokens)
				break;
			const DWORD d = tokens[i++];
			const unsigned resultMod = (d >> 20) & 0xF;
			const unsigned shift = (d >> 24) & 0xF;
			if (shift == 1) out += "_x2";
			else if (shift == 2) out += "_x4";
			else if (shift == 3) out += "_x8";
			else if (shift == 15) out += "_d2";
			else if (shift == 14) out += "_d4";
			else if (shift == 13) out += "_d8";
			if (resultMod & 1)
				out += "_sat";
			out += " " + Destination(d, pixel);
		}
		for (int s = 0; s < op->src && i < maxTokens; ++s)
		{
			const DWORD src = tokens[i++];
			const bool relative = !pixel && (src & 0x2000) != 0;	// D3DVS_ADDRMODE_RELATIVE
			out += (op->dst || s) ? ", " : " ";
			out += Source(src, pixel, relative);
		}
	}
	return out;
}

std::string DescribeDeclaration(const DWORD* decl, unsigned maxTokens)
{
	if (!decl)
		return "(no declaration)";
	std::string out;
	char buf[64];
	for (unsigned i = 0; i < maxTokens; ++i)
	{
		const DWORD t = decl[i];
		if (t == 0xFFFFFFFF)
			break;
		const unsigned type = (t >> 29) & 7;
		if (type == 1)	// D3DVSD_TOKEN_STREAM
			snprintf(buf, sizeof(buf), "stream %lu", (unsigned long)(t & 0xF));
		else if (type == 2)	// D3DVSD_TOKEN_STREAMDATA
			snprintf(buf, sizeof(buf), "v%lu type %lu", (unsigned long)(t & 0x1F), (unsigned long)((t >> 16) & 0xF));
		else if (type == 4)	// D3DVSD_TOKEN_CONSTMEM
		{
			const unsigned count = (t >> 25) & 0xF;
			snprintf(buf, sizeof(buf), "const c%lu x%u", (unsigned long)(t & 0x7F), count);
			i += count * 4;
		}
		else
			snprintf(buf, sizeof(buf), "token 0x%08lX", (unsigned long)t);
		if (!out.empty())
			out += ", ";
		out += buf;
	}
	return out;
}

} // namespace d3d8on11
