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

#include "d3d8on11_trace.h"
#include "D3D8on11.h"

#include <float.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace d3d8on11
{

static const char* const s_methodNames[M_COUNT] =
{
#define D3D8ON11_METHOD(name) #name,
#include "d3d8on11_methods.inl"
#undef D3D8ON11_METHOD
};

static Config s_config;
static std::string* s_lastError = new std::string;	// never freed: read during start-up and shutdown

struct TraceData
{
	unsigned long long calls[M_COUNT] = {};
	unsigned long long fpChanges[M_COUNT] = {};
	unsigned long long presents = 0;
	std::map<std::pair<DWORD, DWORD>, unsigned long long> renderStates;	// (state, value)
	std::map<unsigned long long, unsigned long long> textureStageStates;	// (stage << 48 | type << 32 | value)
	std::map<DWORD, unsigned long long> vertexShaders;	// SetVertexShader handle or FVF
	std::map<DWORD, unsigned long long> pixelShaders;
	std::map<std::string, unsigned long long> resources;
	std::map<std::string, unsigned long long> draws;
	std::map<std::string, std::string> notes;
	std::map<DWORD, std::string> shaderHandles;	// handle -> description of the created shader
	FpState lastAfterState = {};
	std::string lastFpChange;
};

static TraceData* s_trace = nullptr;

Config& GetConfig()
{
	return s_config;
}

bool TraceEnabled()
{
	return s_trace != nullptr;
}

const char* MethodName(Method m)
{
	return (m >= 0 && m < M_COUNT) ? s_methodNames[m] : "?";
}

FpState CaptureFpState()
{
	FpState s;
#if defined(_M_IX86)
	unsigned int x87 = 0, sse = 0;
	__control87_2(0, 0, &x87, &sse);
	s.x87 = x87;
	s.mxcsr = sse;
#else
	s.x87 = 0;
	s.mxcsr = _controlfp(0, 0);
#endif
	return s;
}

void TraceCall(Method m)
{
	if (s_trace)
		++s_trace->calls[m];
}

void TraceFpChange(Method m, const FpState& before, const FpState& after)
{
	if (!s_trace)
		return;
	if (before.x87 != after.x87 || before.mxcsr != after.mxcsr)
	{
		++s_trace->fpChanges[m];
		char buf[160];
		snprintf(buf, sizeof(buf), "%s x87 0x%08X->0x%08X mxcsr 0x%08X->0x%08X", MethodName(m), before.x87, after.x87, before.mxcsr, after.mxcsr);
		s_trace->lastFpChange = buf;
	}
}

void TraceRenderState(DWORD state, DWORD value)
{
	if (s_trace)
		++s_trace->renderStates[std::make_pair(state, value)];
}

void TraceTextureStageState(DWORD stage, DWORD type, DWORD value)
{
	if (s_trace)
		++s_trace->textureStageStates[((unsigned long long)stage << 48) | ((unsigned long long)type << 32) | value];
}

void TraceVertexShader(DWORD handle)
{
	if (s_trace)
		++s_trace->vertexShaders[handle];
}

void TracePixelShader(DWORD handle)
{
	if (s_trace)
		++s_trace->pixelShaders[handle];
}

unsigned long long HashShaderTokens(const DWORD* tokens, unsigned int* outTokenCount)
{
	unsigned long long h = 1469598103934665603ULL;
	unsigned int n = 0;
	if (tokens)
	{
		// The end token is 0x0000FFFF. Cap the scan for safety.
		for (; n < 65536; ++n)
		{
			const DWORD t = tokens[n];
			for (int b = 0; b < 4; ++b)
			{
				h ^= (t >> (8 * b)) & 0xFF;
				h *= 1099511628211ULL;
			}
			if (t == 0x0000FFFF)
			{
				++n;
				break;
			}
		}
	}
	if (outTokenCount)
		*outTokenCount = n;
	return h;
}

static unsigned int DeclarationTokenCount(const DWORD* decl)
{
	// D3DVSD_END() is 0xFFFFFFFF
	unsigned int n = 0;
	if (decl)
		while (n < 4096 && decl[n] != 0xFFFFFFFF)
			++n;
	return n + 1;
}

void TraceShaderCreated(bool pixel, const DWORD* function, const DWORD* declaration, DWORD handle)
{
	if (!s_trace)
		return;
	unsigned int tokens = 0;
	const unsigned long long hash = function ? HashShaderTokens(function, &tokens) : 0;
	char buf[192];
	if (pixel)
		snprintf(buf, sizeof(buf), "ps hash=%016llX tokens=%u version=0x%08lX", hash, tokens, function ? (unsigned long)function[0] : 0UL);
	else if (function)
		snprintf(buf, sizeof(buf), "vs hash=%016llX tokens=%u version=0x%08lX decltokens=%u", hash, tokens, (unsigned long)function[0], DeclarationTokenCount(declaration));
	else
		snprintf(buf, sizeof(buf), "vs fixed-function decltokens=%u", DeclarationTokenCount(declaration));
	s_trace->shaderHandles[handle | (pixel ? 0x80000000u : 0u)] = buf;
	++s_trace->resources[std::string(pixel ? "CreatePixelShader " : "CreateVertexShader ") + buf];
}

void TraceResource(const char* kind, D3DFORMAT format, DWORD usage, D3DPOOL pool, UINT width, UINT height, UINT levels)
{
	if (!s_trace)
		return;
	char buf[192];
	const bool pow2 = width && height && !(width & (width - 1)) && !(height & (height - 1));
	snprintf(buf, sizeof(buf), "%s fmt=%d usage=0x%lX pool=%d levels=%s %s", kind, (int)format, (unsigned long)usage, (int)pool,
		levels == 0 ? "all" : (levels == 1 ? "1" : "n"), pow2 ? "pow2" : "npot");
	++s_trace->resources[buf];
}

static const char* PrimName(D3DPRIMITIVETYPE t)
{
	switch (t)
	{
	case D3DPT_POINTLIST: return "POINTLIST";
	case D3DPT_LINELIST: return "LINELIST";
	case D3DPT_LINESTRIP: return "LINESTRIP";
	case D3DPT_TRIANGLELIST: return "TRIANGLELIST";
	case D3DPT_TRIANGLESTRIP: return "TRIANGLESTRIP";
	case D3DPT_TRIANGLEFAN: return "TRIANGLEFAN";
	default: return "?";
	}
}

void TraceDraw(Method m, D3DPRIMITIVETYPE type, UINT primitiveCount)
{
	if (!s_trace)
		return;
	std::string key = std::string(MethodName(m)) + " " + PrimName(type);
	++s_trace->draws[key];
	s_trace->draws[key + " primitives"] += primitiveCount;
}

void TraceNote(const char* section, const char* key, const char* value)
{
	if (s_trace)
		s_trace->notes[std::string(section) + ":" + key] = value;
}

void TracePresent()
{
	if (!s_trace)
		return;
	++s_trace->presents;
	if ((s_trace->presents % 600) == 0)
		TraceFlush();
}

static void WriteCsvField(FILE* f, const std::string& s)
{
	fputc('"', f);
	for (char c : s)
	{
		if (c == '"')
			fputc('"', f);
		fputc(c, f);
	}
	fputc('"', f);
}

void TraceFlush()
{
	if (!s_trace || s_config.traceFile.empty())
		return;
	const std::string tmp = s_config.traceFile + ".tmp";
	FILE* f = fopen(tmp.c_str(), "wb");
	if (!f)
		return;
	fprintf(f, "section,key,value,count\r\n");
	fprintf(f, "frame,presents,,%llu\r\n", s_trace->presents);
	for (int i = 0; i < M_COUNT; ++i)
		if (s_trace->calls[i])
			fprintf(f, "call,%s,,%llu\r\n", s_methodNames[i], s_trace->calls[i]);
	for (int i = 0; i < M_COUNT; ++i)
		if (s_trace->fpChanges[i])
			fprintf(f, "fpchange,%s,,%llu\r\n", s_methodNames[i], s_trace->fpChanges[i]);
	if (!s_trace->lastFpChange.empty())
	{
		fprintf(f, "fpchange,last,");
		WriteCsvField(f, s_trace->lastFpChange);
		fprintf(f, ",1\r\n");
	}
	for (const auto& rs : s_trace->renderStates)
		fprintf(f, "renderstate,%lu,%lu,%llu\r\n", (unsigned long)rs.first.first, (unsigned long)rs.first.second, rs.second);
	for (const auto& tss : s_trace->textureStageStates)
		fprintf(f, "tss,%u:%u,%lu,%llu\r\n", (unsigned)(tss.first >> 48), (unsigned)((tss.first >> 32) & 0xFFFF), (unsigned long)(tss.first & 0xFFFFFFFFu), tss.second);
	for (const auto& vs : s_trace->vertexShaders)
	{
		auto it = s_trace->shaderHandles.find(vs.first);
		fprintf(f, "setvertexshader,0x%08lX,", (unsigned long)vs.first);
		WriteCsvField(f, it != s_trace->shaderHandles.end() ? it->second : std::string(vs.first < 0x10000 ? "fvf" : "?"));
		fprintf(f, ",%llu\r\n", vs.second);
	}
	for (const auto& ps : s_trace->pixelShaders)
	{
		auto it = s_trace->shaderHandles.find(ps.first | 0x80000000u);
		fprintf(f, "setpixelshader,0x%08lX,", (unsigned long)ps.first);
		WriteCsvField(f, it != s_trace->shaderHandles.end() ? it->second : std::string(ps.first == 0 ? "none" : "?"));
		fprintf(f, ",%llu\r\n", ps.second);
	}
	for (const auto& r : s_trace->resources)
	{
		fprintf(f, "resource,");
		WriteCsvField(f, r.first);
		fprintf(f, ",,%llu\r\n", r.second);
	}
	for (const auto& d : s_trace->draws)
	{
		fprintf(f, "draw,");
		WriteCsvField(f, d.first);
		fprintf(f, ",,%llu\r\n", d.second);
	}
	for (const auto& n : s_trace->notes)
	{
		fprintf(f, "note,%s,", n.first.c_str());
		WriteCsvField(f, n.second);
		fprintf(f, ",1\r\n");
	}
	fclose(f);
	MoveFileExA(tmp.c_str(), s_config.traceFile.c_str(), MOVEFILE_REPLACE_EXISTING);
}

void Log(const char* format, ...)
{
	char buf[1024];
	va_list args;
	va_start(args, format);
	vsnprintf(buf, sizeof(buf) - 2, format, args);
	va_end(args);
	strcat(buf, "\n");
	OutputDebugStringA(buf);
	if (!s_config.logFile.empty())
	{
		static FILE* s_log = nullptr;
		if (!s_log)
			s_log = fopen(s_config.logFile.c_str(), "wb");
		if (s_log)
		{
			fputs(buf, s_log);
			fflush(s_log);
		}
	}
}

bool ForceFail(const char* stage)
{
	return !s_config.forceFail.empty() && _stricmp(s_config.forceFail.c_str(), stage) == 0;
}

void Fail(const char* format, ...)
{
	char buf[512];
	va_list args;
	va_start(args, format);
	vsnprintf(buf, sizeof(buf), format, args);
	va_end(args);
	*s_lastError = buf;
	Log("D3D8on11: %s", buf);
	TraceNote("device", "failure", buf);
}

void LogOnce(const char* key, const char* format, ...)
{
	static std::set<std::string>* s_seen = new std::set<std::string>;	// never freed: may be used during shutdown
	if (!s_seen->insert(key).second)
		return;
	char buf[1024];
	va_list args;
	va_start(args, format);
	vsnprintf(buf, sizeof(buf), format, args);
	va_end(args);
	Log("D3D8on11: %s (logged once)", buf);
	TraceNote("unsupported", key, buf);
}

} // namespace d3d8on11

void D3D8on11_Configure(const D3D8on11Config& config)
{
	using namespace d3d8on11;
	s_config.traceFile = config.traceFile ? config.traceFile : "";
	s_config.oracleFile = config.oracleFile ? config.oracleFile : "";
	s_config.logFile = config.logFile ? config.logFile : "";
	s_config.debugLayer = config.debugLayer;
	s_config.profileFile = config.profileFile ? config.profileFile : "";
	s_config.frameLatency = config.frameLatency;
	s_config.noTearing = config.noTearing;
	s_config.forceFail = config.forceFail ? config.forceFail : "";
	s_config.forceDeviceLost = config.forceDeviceLost;
	s_config.warp = config.warp;
	s_config.adapterIndex = config.adapterIndex;
	s_config.vsync = config.vsync;
	s_config.swapBuffers = config.swapBuffers;
	s_config.swapModel = config.swapModel;
	s_config.latencyWaitAtBeginScene = config.latencyWaitAtBeginScene;
	s_config.profileSlowMs = config.profileSlowMs;
	s_config.msaaQuality = config.msaaQuality;
	s_config.pixelHistory = config.pixelHistory ? config.pixelHistory : "";
	if (!s_config.traceFile.empty() && !s_trace)
		s_trace = new TraceData;
}

const char* D3D8on11_LastError()
{
	return d3d8on11::s_lastError->c_str();
}

void D3D8on11_SetBorderless(bool borderless)
{
	d3d8on11::GetConfig().borderless = borderless;
}

bool D3D8on11_GetBorderless()
{
	return d3d8on11::GetConfig().borderless;
}

void D3D8on11_FlushTrace()
{
	d3d8on11::TraceFlush();
}
