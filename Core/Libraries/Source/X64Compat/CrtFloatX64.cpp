// 0 Hour Remastered (Phase 5, x64): single-precision C runtime maths that gives the 32-bit game's bits.
//
// On x86 the UCRT header implements sinf, cosf, powf and the other float functions as inline wrappers
// around the double functions, e.g. sinf(x) is (float)sin((double)x) (Windows Kits 10.0.26100.0,
// ucrt/corecrt_math.h, the #else branches of the _M_X64 tests). On x64 the same names call separate
// float implementations in ucrtbase.dll, which differ by 1 ulp on a share of inputs (docs/x64-audits/
// audit_build.md, finding 1). Logic code calls them (also through the frozen WWMath headers), so a
// different bit would desync replays and multiplayer.
//
// This object is linked straight into the x64 exe (an OBJECT library, so it always wins over the import
// library). It defines both the functions and their __imp_ pointers, so every call, whether compiled as
// a direct call or through the dllimport pointer, lands here and does exactly what the x86 header does.
// Checked by dumpbin /imports on the exe: no float maths import from ucrtbase is left.
//
// It also turns off ucrtbase's FMA3 code paths for the double functions (_set_FMA3_enable(0)) before any
// game code runs, so the results do not depend on whether the CPU has FMA3.
//
// Not compiled for x86. Deliberately does not include <math.h>, whose dllimport declarations would
// clash with these definitions.

#if !defined(_M_X64)
#error CrtFloatX64.cpp is only for the x64 build
#endif

extern "C" {

__declspec(dllimport) double __cdecl acos(double);
__declspec(dllimport) double __cdecl asin(double);
__declspec(dllimport) double __cdecl atan(double);
__declspec(dllimport) double __cdecl atan2(double, double);
__declspec(dllimport) double __cdecl ceil(double);
__declspec(dllimport) double __cdecl cos(double);
__declspec(dllimport) double __cdecl cosh(double);
__declspec(dllimport) double __cdecl exp(double);
__declspec(dllimport) double __cdecl floor(double);
__declspec(dllimport) double __cdecl fmod(double, double);
__declspec(dllimport) double __cdecl log(double);
__declspec(dllimport) double __cdecl log10(double);
__declspec(dllimport) double __cdecl modf(double, double *);
__declspec(dllimport) double __cdecl pow(double, double);
__declspec(dllimport) double __cdecl sin(double);
__declspec(dllimport) double __cdecl sinh(double);
__declspec(dllimport) double __cdecl sqrt(double);
__declspec(dllimport) double __cdecl tan(double);
__declspec(dllimport) double __cdecl tanh(double);
__declspec(dllimport) int __cdecl _set_FMA3_enable(int);

#pragma function(acos, asin, atan, atan2, ceil, cos, cosh, exp, floor, fmod, log, log10, pow, sin, sinh, sqrt, tan, tanh)
// Declared without dllimport (these definitions replace the imports) so they can be taken out of the intrinsic set.
float __cdecl acosf(float);
float __cdecl asinf(float);
float __cdecl atan2f(float, float);
float __cdecl atanf(float);
float __cdecl ceilf(float);
float __cdecl cosf(float);
float __cdecl coshf(float);
float __cdecl expf(float);
float __cdecl floorf(float);
float __cdecl fmodf(float, float);
float __cdecl log10f(float);
float __cdecl logf(float);
float __cdecl modff(float, float *);
float __cdecl powf(float, float);
float __cdecl sinf(float);
float __cdecl sinhf(float);
float __cdecl sqrtf(float);
float __cdecl tanf(float);
float __cdecl tanhf(float);
#pragma function(acosf, asinf, atan2f, atanf, ceilf, cosf, coshf, expf, floorf, fmodf, log10f, logf, powf, sinf, sinhf, sqrtf, tanf, tanhf)

// Each function body is the x86 header's inline wrapper, word for word in effect.
float __cdecl acosf(float x) { return (float)acos(x); }
float __cdecl asinf(float x) { return (float)asin(x); }
float __cdecl atan2f(float y, float x) { return (float)atan2(y, x); }
float __cdecl atanf(float x) { return (float)atan(x); }
float __cdecl ceilf(float x) { return (float)ceil(x); }
float __cdecl cosf(float x) { return (float)cos(x); }
float __cdecl coshf(float x) { return (float)cosh(x); }
float __cdecl expf(float x) { return (float)exp(x); }
float __cdecl floorf(float x) { return (float)floor(x); }
float __cdecl fmodf(float x, float y) { return (float)fmod(x, y); }
float __cdecl log10f(float x) { return (float)log10(x); }
float __cdecl logf(float x) { return (float)log(x); }
float __cdecl modff(float x, float *y)
{
	double f, i;
	f = modf(x, &i);
	*y = (float)i;
	return (float)f;
}
float __cdecl powf(float x, float y) { return (float)pow(x, y); }
float __cdecl sinf(float x) { return (float)sin(x); }
float __cdecl sinhf(float x) { return (float)sinh(x); }
float __cdecl sqrtf(float x) { return (float)sqrt(x); }
float __cdecl tanf(float x) { return (float)tan(x); }
float __cdecl tanhf(float x) { return (float)tanh(x); }

// The import pointers that dllimport call sites (call [__imp_sinf]) read.
typedef float(__cdecl *ZhrFloat1)(float);
typedef float(__cdecl *ZhrFloat2)(float, float);
typedef float(__cdecl *ZhrFloatModf)(float, float *);

ZhrFloat1 __imp_acosf = acosf;
ZhrFloat1 __imp_asinf = asinf;
ZhrFloat2 __imp_atan2f = atan2f;
ZhrFloat1 __imp_atanf = atanf;
ZhrFloat1 __imp_ceilf = ceilf;
ZhrFloat1 __imp_cosf = cosf;
ZhrFloat1 __imp_coshf = coshf;
ZhrFloat1 __imp_expf = expf;
ZhrFloat1 __imp_floorf = floorf;
ZhrFloat2 __imp_fmodf = fmodf;
ZhrFloat1 __imp_log10f = log10f;
ZhrFloat1 __imp_logf = logf;
ZhrFloatModf __imp_modff = modff;
ZhrFloat2 __imp_powf = powf;
ZhrFloat1 __imp_sinf = sinf;
ZhrFloat1 __imp_sinhf = sinhf;
ZhrFloat1 __imp_sqrtf = sqrtf;
ZhrFloat1 __imp_tanf = tanf;
ZhrFloat1 __imp_tanhf = tanhf;

} // extern "C"

// Runs during C++ static initialisation (the "lib" group, before ordinary user objects), before WinMain
// and before any logic code.
#pragma warning(push)
#pragma warning(disable : 4073) // "initializers put in library initialization area": intended
#pragma init_seg(lib)
#pragma warning(pop)

namespace
{
struct ZhrDisableFma3
{
	ZhrDisableFma3() { _set_FMA3_enable(0); }
};
ZhrDisableFma3 g_zhrDisableFma3;
} // namespace
