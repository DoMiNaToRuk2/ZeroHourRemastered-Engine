// 0 Hour Remastered (Phase 5, x64): D3DXAssembleShader, D3DXGetFVFVertexSize and D3DXGetErrorStringA.
//
// The game assembles four constant pixel shaders at run time (W3DWater.cpp x3, W3DProfilerFrameCapture.cpp;
// the D3D8on11 self-test assembles copies of the same four). There is no x64 D3DX assembler, so the token
// streams the 32-bit d3dx8.lib produces for them are stored here, recorded once with the real
// D3DXAssembleShader (MSVC 14.52 x86, min-dx8-sdk 7bddff8c, flags 0). A source is matched after removing
// comments and collapsing white space, so the game's strings and the self-test's copies both match; any
// other source fails with D3DERR_INVALIDCALL, which every caller already handles (the effect is skipped).
// Only built for x64 (cmake/x64-deps.cmake).

#include <d3dx8.h>
#include <stdio.h>
#include <string.h>
#include <string>

namespace
{

class ZhrD3DXBuffer final : public ID3DXBuffer
{
public:
	explicit ZhrD3DXBuffer(DWORD size) : m_refs(1), m_size(size), m_data(new unsigned char[size ? size : 1]) {}

	STDMETHOD(QueryInterface)(REFIID iid, LPVOID* ppv) override
	{
		static const GUID kIID_ID3DXBuffer = { 0x932e6a7e, 0xc68e, 0x45dd, { 0xa7, 0xbf, 0x53, 0xd1, 0x9c, 0x86, 0xdb, 0x1f } };
		if (!ppv)
			return E_POINTER;
		if (iid == __uuidof(IUnknown) || iid == kIID_ID3DXBuffer)
		{
			*ppv = static_cast<ID3DXBuffer*>(this);
			AddRef();
			return S_OK;
		}
		*ppv = nullptr;
		return E_NOINTERFACE;
	}
	STDMETHOD_(ULONG, AddRef)() override { return (ULONG)InterlockedIncrement(&m_refs); }
	STDMETHOD_(ULONG, Release)() override
	{
		const LONG refs = InterlockedDecrement(&m_refs);
		if (refs == 0)
			delete this;
		return (ULONG)refs;
	}
	STDMETHOD_(LPVOID, GetBufferPointer)() override { return m_data; }
	STDMETHOD_(DWORD, GetBufferSize)() override { return m_size; }

private:
	~ZhrD3DXBuffer() { delete[] m_data; }

	LONG m_refs;
	DWORD m_size;
	unsigned char* m_data;
};

// The sources, exactly as d3d8on11_selftest_draw.cpp copies them from the game, and the tokens d3dx8.lib gives.
const char* const RIVER_WATER_PS = "ps.1.1\n "
	"\t\t\ttex t0 \n"
	"\t\t\ttex t1\t\n"
	"\t\t\ttex t2\t\n"
	"\t\t\ttex t3\n"
	"\t\t\tmul r0.rgb, v0, t0 ; blend vertex color into t0. \n"
	"\t\t\tmov r0.a, t0 ; keep vertex alpha from fading the base water. \n"
	"\t\t\tmul r1, t1, t2 ; mul\n"
	"\t\t\tadd r1.rgb, r1, t3\n"
	"\t\t\tmul r1.rgb, r1, v0.a\n"
	"\t\t\t+mul r0.a, r0, t3\n"
	"\t\t\tadd r0.rgb, r0, r1\n";
const DWORD RIVER_WATER_TOKENS[] =
{
	0xFFFF0101, 0x0009FFFE, 0x58443344, 0x68532038, 0x72656461, 0x73734120, 0x6C626D65, 0x56207265,
	0x69737265, 0x30206E6F, 0x0031392E, 0x00000042, 0xB00F0000, 0x00000042, 0xB00F0001, 0x00000042,
	0xB00F0002, 0x00000042, 0xB00F0003, 0x00000005, 0x80070000, 0x90E40000, 0xB0E40000, 0x00000001,
	0x80080000, 0xB0E40000, 0x00000005, 0x800F0001, 0xB0E40001, 0xB0E40002, 0x00000002, 0x80070001,
	0x80E40001, 0xB0E40003, 0x00000005, 0x80070001, 0x80E40001, 0x90FF0000, 0x40000005, 0x80080000,
	0x80E40000, 0xB0E40003, 0x00000002, 0x80070000, 0x80E40000, 0x80E40001, 0x0000FFFF,
};

const char* const BUMP_WATER_PS = "ps.1.1\n "
	"\t\t\ttex t0 \n"
	"\t\t\ttex t1\t\n"
	"\t\t\ttexbem t2, t1 ; use t1 as env map adjustment on t2.\n"
	"\t\t\tmul r0,v0,t0 ; blend vertex color into t0. \n"
	"\t\t\tmul r1.rgb,t2,c0 ; reduce t2 (environment mapped reflection) by constant\n"
	"\t\t\tadd r0.rgb, r0, r1";
const DWORD BUMP_WATER_TOKENS[] =
{
	0xFFFF0101, 0x0009FFFE, 0x58443344, 0x68532038, 0x72656461, 0x73734120, 0x6C626D65, 0x56207265,
	0x69737265, 0x30206E6F, 0x0031392E, 0x00000042, 0xB00F0000, 0x00000042, 0xB00F0001, 0x00000043,
	0xB00F0002, 0xB0E40001, 0x00000005, 0x800F0000, 0x90E40000, 0xB0E40000, 0x00000005, 0x80070001,
	0xB0E40002, 0xA0E40000, 0x00000002, 0x80070000, 0x80E40000, 0x80E40001, 0x0000FFFF,
};

const char* const TRAPEZOID_WATER_PS = "ps.1.1\n "
	"\t\t\ttex t0 ;get water texture\n"
	"\t\t\ttex t1 ;get white highlights on black background\n"
	"\t\t\ttex t2 ;get white highlights with more tiling\n"
	"\t\t\ttex t3\t; get black shroud \n"
	"\t\t\tmul r0,v0,t0 ; blend vertex color and alpha into base texture. \n"
	"\t\t\tmad r0.rgb, t1, t2, r0\t; blend sparkles and noise \n"
	"\t\t\tmul r0.rgb, r0, t3 ; blend in black shroud \n"
	"\t\t\t;\n";
const DWORD TRAPEZOID_WATER_TOKENS[] =
{
	0xFFFF0101, 0x0009FFFE, 0x58443344, 0x68532038, 0x72656461, 0x73734120, 0x6C626D65, 0x56207265,
	0x69737265, 0x30206E6F, 0x0031392E, 0x00000042, 0xB00F0000, 0x00000042, 0xB00F0001, 0x00000042,
	0xB00F0002, 0x00000042, 0xB00F0003, 0x00000005, 0x800F0000, 0x90E40000, 0xB0E40000, 0x00000004,
	0x80070000, 0xB0E40001, 0xB0E40002, 0x80E40000, 0x00000005, 0x80070000, 0x80E40000, 0xB0E40003,
	0x0000FFFF,
};

const char* const SWIZZLE_PS =
	"ps.1.4\n"
	"texld r0, t0\n"
	"mov r1.a, r0.r\n"
	"mov r2.a, r0.g\n"
	"mov r3.a, r0.b\n"
	"mul r0.rgb, r3.a, c0\n"
	"mad r0.rgb, r2.a, c1, r0\n"
	"mad r0.rgb, r1.a, c2, r0\n";
const DWORD SWIZZLE_TOKENS[] =
{
	0xFFFF0104, 0x0009FFFE, 0x58443344, 0x68532038, 0x72656461, 0x73734120, 0x6C626D65, 0x56207265,
	0x69737265, 0x30206E6F, 0x0031392E, 0x00000042, 0x800F0000, 0xB0E40000, 0x00000001, 0x80080001,
	0x80000000, 0x00000001, 0x80080002, 0x80550000, 0x00000001, 0x80080003, 0x80AA0000, 0x00000005,
	0x80070000, 0x80FF0003, 0xA0E40000, 0x00000004, 0x80070000, 0x80FF0002, 0xA0E40001, 0x80E40000,
	0x00000004, 0x80070000, 0x80FF0001, 0xA0E40002, 0x80E40000, 0x0000FFFF,
};

struct KnownShader
{
	const char* source;
	const DWORD* tokens;
	size_t count;
};

#define ZHR_SHADER(src, tok) { src, tok, sizeof(tok) / sizeof(tok[0]) }
const KnownShader KNOWN_SHADERS[] =
{
	ZHR_SHADER(RIVER_WATER_PS, RIVER_WATER_TOKENS),
	ZHR_SHADER(BUMP_WATER_PS, BUMP_WATER_TOKENS),
	ZHR_SHADER(TRAPEZOID_WATER_PS, TRAPEZOID_WATER_TOKENS),
	ZHR_SHADER(SWIZZLE_PS, SWIZZLE_TOKENS),
};
#undef ZHR_SHADER

// One instruction per line, comments (';' or '//') removed, runs of spaces and tabs collapsed to one space.
std::string NormalizeShaderSource(const char* src, size_t len)
{
	std::string out;
	std::string line;
	auto flushLine = [&]()
	{
		size_t a = 0;
		while (a < line.size() && line[a] == ' ')
			++a;
		size_t b = line.size();
		while (b > a && line[b - 1] == ' ')
			--b;
		if (b > a)
		{
			out.append(line, a, b - a);
			out.push_back('\n');
		}
		line.clear();
	};
	bool inComment = false;
	for (size_t i = 0; i < len && src[i] != '\0'; ++i)
	{
		char c = src[i];
		if (c == '\r' || c == '\n')
		{
			inComment = false;
			flushLine();
			continue;
		}
		if (inComment)
			continue;
		if (c == ';' || (c == '/' && i + 1 < len && src[i + 1] == '/'))
		{
			inComment = true;
			continue;
		}
		if (c == '\t')
			c = ' ';
		if (c == ' ' && !line.empty() && line.back() == ' ')
			continue;
		line.push_back(c);
	}
	flushLine();
	return out;
}

} // namespace

extern "C" {

HRESULT WINAPI D3DXAssembleShader(LPCVOID pSrcData, UINT SrcDataLen, DWORD Flags, LPD3DXBUFFER* ppConstants,
	LPD3DXBUFFER* ppCompiledShader, LPD3DXBUFFER* ppCompilationErrors)
{
	(void)Flags;
	if (ppConstants)
		*ppConstants = nullptr;
	if (ppCompiledShader)
		*ppCompiledShader = nullptr;
	if (ppCompilationErrors)
		*ppCompilationErrors = nullptr;
	if (!pSrcData)
		return D3DERR_INVALIDCALL;

	const std::string key = NormalizeShaderSource(static_cast<const char*>(pSrcData), SrcDataLen);
	for (const KnownShader& known : KNOWN_SHADERS)
	{
		if (NormalizeShaderSource(known.source, strlen(known.source)) != key)
			continue;
		if (ppCompiledShader)
		{
			ZhrD3DXBuffer* buffer = new ZhrD3DXBuffer((DWORD)(known.count * sizeof(DWORD)));
			memcpy(buffer->GetBufferPointer(), known.tokens, known.count * sizeof(DWORD));
			*ppCompiledShader = buffer;
		}
		return D3D_OK;
	}

	if (ppCompilationErrors)
	{
		static const char kMessage[] = "Zero Hour Remastered x64: D3DXAssembleShader only knows the game's built-in shaders";
		ZhrD3DXBuffer* buffer = new ZhrD3DXBuffer((DWORD)sizeof(kMessage));
		memcpy(buffer->GetBufferPointer(), kMessage, sizeof(kMessage));
		*ppCompilationErrors = buffer;
	}
	return D3DERR_INVALIDCALL;
}

UINT WINAPI D3DXGetFVFVertexSize(DWORD FVF)
{
	UINT size = 0;
	switch (FVF & D3DFVF_POSITION_MASK)
	{
	case D3DFVF_XYZ: size += 3 * sizeof(float); break;
	case D3DFVF_XYZRHW: size += 4 * sizeof(float); break;
	case D3DFVF_XYZB1: size += 4 * sizeof(float); break;
	case D3DFVF_XYZB2: size += 5 * sizeof(float); break;
	case D3DFVF_XYZB3: size += 6 * sizeof(float); break;
	case D3DFVF_XYZB4: size += 7 * sizeof(float); break;
	case D3DFVF_XYZB5: size += 8 * sizeof(float); break;
	default: break;
	}
	if (FVF & D3DFVF_NORMAL)
		size += 3 * sizeof(float);
	if (FVF & D3DFVF_PSIZE)
		size += sizeof(float);
	if (FVF & D3DFVF_DIFFUSE)
		size += sizeof(DWORD);
	if (FVF & D3DFVF_SPECULAR)
		size += sizeof(DWORD);

	const UINT texCount = (FVF & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
	for (UINT i = 0; i < texCount; ++i)
	{
		// Two bits per set starting at bit 16: 0 = 2 floats, 1 = 3, 2 = 4, 3 = 1 (D3DFVF_TEXCOORDSIZEn).
		switch ((FVF >> (16 + i * 2)) & 3)
		{
		case D3DFVF_TEXTUREFORMAT2: size += 2 * sizeof(float); break;
		case D3DFVF_TEXTUREFORMAT3: size += 3 * sizeof(float); break;
		case D3DFVF_TEXTUREFORMAT4: size += 4 * sizeof(float); break;
		case D3DFVF_TEXTUREFORMAT1: size += 1 * sizeof(float); break;
		}
	}
	return size;
}

HRESULT WINAPI D3DXGetErrorStringA(HRESULT hr, LPSTR pBuffer, UINT BufferLen)
{
	if (!pBuffer || BufferLen == 0)
		return D3DERR_INVALIDCALL;

	struct Name
	{
		HRESULT code;
		const char* text;
	};
	static const Name NAMES[] =
	{
		{ D3D_OK, "D3D_OK" },
		{ D3DERR_WRONGTEXTUREFORMAT, "D3DERR_WRONGTEXTUREFORMAT" },
		{ D3DERR_UNSUPPORTEDCOLOROPERATION, "D3DERR_UNSUPPORTEDCOLOROPERATION" },
		{ D3DERR_UNSUPPORTEDCOLORARG, "D3DERR_UNSUPPORTEDCOLORARG" },
		{ D3DERR_UNSUPPORTEDALPHAOPERATION, "D3DERR_UNSUPPORTEDALPHAOPERATION" },
		{ D3DERR_UNSUPPORTEDALPHAARG, "D3DERR_UNSUPPORTEDALPHAARG" },
		{ D3DERR_TOOMANYOPERATIONS, "D3DERR_TOOMANYOPERATIONS" },
		{ D3DERR_CONFLICTINGTEXTUREFILTER, "D3DERR_CONFLICTINGTEXTUREFILTER" },
		{ D3DERR_UNSUPPORTEDFACTORVALUE, "D3DERR_UNSUPPORTEDFACTORVALUE" },
		{ D3DERR_CONFLICTINGRENDERSTATE, "D3DERR_CONFLICTINGRENDERSTATE" },
		{ D3DERR_UNSUPPORTEDTEXTUREFILTER, "D3DERR_UNSUPPORTEDTEXTUREFILTER" },
		{ D3DERR_CONFLICTINGTEXTUREPALETTE, "D3DERR_CONFLICTINGTEXTUREPALETTE" },
		{ D3DERR_DRIVERINTERNALERROR, "D3DERR_DRIVERINTERNALERROR" },
		{ D3DERR_NOTFOUND, "D3DERR_NOTFOUND" },
		{ D3DERR_MOREDATA, "D3DERR_MOREDATA" },
		{ D3DERR_DEVICELOST, "D3DERR_DEVICELOST" },
		{ D3DERR_DEVICENOTRESET, "D3DERR_DEVICENOTRESET" },
		{ D3DERR_NOTAVAILABLE, "D3DERR_NOTAVAILABLE" },
		{ D3DERR_OUTOFVIDEOMEMORY, "D3DERR_OUTOFVIDEOMEMORY" },
		{ D3DERR_INVALIDDEVICE, "D3DERR_INVALIDDEVICE" },
		{ D3DERR_INVALIDCALL, "D3DERR_INVALIDCALL" },
		{ D3DERR_DRIVERINVALIDCALL, "D3DERR_DRIVERINVALIDCALL" },
		{ E_OUTOFMEMORY, "E_OUTOFMEMORY" },
		{ E_FAIL, "E_FAIL" },
		{ E_NOTIMPL, "E_NOTIMPL" },
		{ E_INVALIDARG, "E_INVALIDARG" },
		{ D3DXERR_INVALIDDATA, "D3DXERR_INVALIDDATA" },
	};
	for (const Name& n : NAMES)
	{
		if (n.code == hr)
		{
			snprintf(pBuffer, BufferLen, "%s", n.text);
			return D3D_OK;
		}
	}
	snprintf(pBuffer, BufferLen, "Unknown error 0x%08lX", (unsigned long)hr);
	return D3D_OK;
}

} // extern "C"
