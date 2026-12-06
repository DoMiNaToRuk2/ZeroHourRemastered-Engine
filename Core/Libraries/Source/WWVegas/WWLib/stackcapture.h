/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

// 0 Hour Remastered (x64 prep): portable replacement for the inline-asm register capture
//
//     here:  lea eax,here / mov reg_eip,eax / mov reg_ebp,ebp / mov reg_esp,esp
//
// that seeds StackWalk in WWLib/Except.cpp, debug/debug_stack.cpp and StackDump.cpp. x64 MSVC has no inline
// asm. REMASTER_CAPTURE_REGS(outPc, outFp, outSp) stores the CALLING function's own program counter (an address inside
// it, just after the capture call), frame pointer register and stack pointer, which is what the asm stored.
// The 32-bit build keeps the original asm unless REMASTER_PORTABLE_ASM is defined; with it defined, the x86
// path below gives StackWalk the same start point (checked by the Phase 5 harness capture_test.cpp: identical walks
// from all four call sites, 25 call depths, with and without module symbols).
//
// REMASTER_CAPTURE_NOINLINE goes on the capturing function: a function with inline asm is never inlined and
// always has an EBP frame, so the portable version must match, or the walk could start one frame higher.

#pragma once

#include <windows.h>
#include <string.h>

// 0 Hour Remastered (x64 prep): helpers shared by the stack walkers.
//   REMASTER_CTX_PC/SP/FP(ctx)    program counter, stack pointer and frame pointer of a CONTEXT (Eip/Esp/Ebp on x86,
//                                 Rip/Rsp/Rbp on x64).
//   REMASTER_STACKWALK_MACHINE    the MachineType for StackWalk/StackWalk64.
//   REMASTER_STACKWALK_CONTEXT(c) the ContextRecord argument: x86 StackWalk keeps passing nullptr as before, while
//                                 x64 StackWalk64 needs a CONTEXT (which it updates as it unwinds).
// On x86 these expand to exactly the expressions the code used before, so the 32-bit build does not change.
#if defined(_M_X64) || defined(_M_AMD64) || defined(__x86_64__)
#define REMASTER_CTX_PC(ctx) ((ctx)->Rip)
#define REMASTER_CTX_SP(ctx) ((ctx)->Rsp)
#define REMASTER_CTX_FP(ctx) ((ctx)->Rbp)
#define REMASTER_STACKWALK_MACHINE IMAGE_FILE_MACHINE_AMD64
#define REMASTER_STACKWALK_CONTEXT(ctxPtr) (ctxPtr)
#elif defined(_M_IX86) || defined(__i386__)
#define REMASTER_CTX_PC(ctx) ((ctx)->Eip)
#define REMASTER_CTX_SP(ctx) ((ctx)->Esp)
#define REMASTER_CTX_FP(ctx) ((ctx)->Ebp)
#define REMASTER_STACKWALK_MACHINE IMAGE_FILE_MACHINE_I386
#define REMASTER_STACKWALK_CONTEXT(ctxPtr) nullptr
#else
#error "Unsupported architecture for the stack walkers"
#endif

#if !(defined(_M_IX86) || defined(__i386__)) || defined(REMASTER_PORTABLE_ASM)

#if defined(_MSC_VER) && defined(_M_IX86)
// x86: also keep an EBP frame in the capturing function, as the asm forced one there. Without module
// symbols, StackWalk follows the EBP chain and would otherwise skip that function's caller. (This stays in
// effect for the rest of the translation unit: harmless, it only stops frame-pointer omission.)
#define REMASTER_CAPTURE_NOINLINE __pragma(optimize("y", off)) __declspec(noinline)
#elif defined(_MSC_VER)
#define REMASTER_CAPTURE_NOINLINE __declspec(noinline)
#elif defined(__i386__)
#define REMASTER_CAPTURE_NOINLINE __attribute__((noinline, optimize("no-omit-frame-pointer")))
#else
#define REMASTER_CAPTURE_NOINLINE __attribute__((noinline))
#endif

#if defined(_M_IX86) || defined(__i386__)

struct RemasterCapturedRegs { ULONG_PTR pc, fp, sp; };

// x86 RtlCaptureContext does not report its direct caller: it reads its caller's EBP frame and returns the
// state of the caller's caller just after the caller returns ([ebp] -> Ebp, [ebp+4] -> Eip, ebp+8 -> Esp).
// So it is called from this out-of-line helper, which always has an EBP frame and takes its one argument in
// ECX (__fastcall: nothing is pushed). The result is exactly the capturing function's own state at the call:
// Eip = the return address into it, Ebp = its EBP register, Esp = its ESP.
#if defined(_MSC_VER)
#pragma optimize("y", off)	// keep the frame pointer in this helper
static __declspec(noinline) void __fastcall RemasterCaptureRegsX86(RemasterCapturedRegs *out)
#else
static __attribute__((noinline, fastcall, optimize("no-omit-frame-pointer"))) void RemasterCaptureRegsX86(RemasterCapturedRegs *out)
#endif
{
	CONTEXT ctx;
	memset(&ctx, 0, sizeof(ctx));
	RtlCaptureContext(&ctx);
	out->pc = ctx.Eip;
	out->fp = ctx.Ebp;
	out->sp = ctx.Esp;
}
#if defined(_MSC_VER)
#pragma optimize("", on)
#endif

#define REMASTER_CAPTURE_REGS(outPc, outFp, outSp) \
	do { RemasterCapturedRegs remasterRegs_; RemasterCaptureRegsX86(&remasterRegs_); \
		(outPc) = remasterRegs_.pc; (outFp) = remasterRegs_.fp; (outSp) = remasterRegs_.sp; } while (0)

#elif defined(_M_X64) || defined(_M_AMD64) || defined(__x86_64__)

// x64 RtlCaptureContext reports its direct caller: Rip = the return address into it, Rsp = its RSP after the
// call returns, Rbp = its RBP register. It must therefore be called directly in the capturing function (a
// macro, not a helper). StackWalk64 on x64 also needs this whole CONTEXT as its ContextRecord.
#define REMASTER_CAPTURE_REGS(outPc, outFp, outSp) \
	do { CONTEXT remasterCtx_; memset(&remasterCtx_, 0, sizeof(remasterCtx_)); RtlCaptureContext(&remasterCtx_); \
		(outPc) = remasterCtx_.Rip; (outFp) = remasterCtx_.Rbp; (outSp) = remasterCtx_.Rsp; } while (0)

#else
#error "Unsupported architecture for register capture"
#endif

#else

#define REMASTER_CAPTURE_NOINLINE

#endif
