# Phase 5 (x64) audit: inline assembly and x87 versus SSE

Worktree audited (read-only): `go-x64` (branch `x64`, at 6641bfde0). Nothing in go-x64, go-src or the root repo was changed.
Evidence came from the existing 32-bit Release objects in `go-src/build/win32-vcpkg` (read with dumpbin only), from x86 `ucrtbase.dll` (SysWOW64), and from small test programs. Everything was built at low priority, one compiler at a time, and run at Idle priority. No `-d3d11Profile` run was active at any point.

Files from this audit (all under `scratchpad\phase9\X64\`):
- `asm_audit\harness\fpu_harness.cpp`, `build.bat`, `fpcheck.cpp`: the bit-exactness harness (x86 and x64) and its build script.
- `asm_audit\harness\run_*.txt`: the results quoted below.
- `asm_audit\x87.txt`, `imports.txt`, `callsites.txt`: every x87 instruction, math-helper import and CRT math call site in 804 logic-side objects.
- `asm_audit\proposed\x87compat.h`: draft of the new header (non-frozen) that the wwmath.h patch uses. `tu_check.cpp` compile-checks it on x86 and x64.
- `frozen-proposals\wwmath_x64_asm.patch`: the proposed wwmath.h change (frozen; not applied). `git apply --check` passes on go-x64.

## 0. Summary

1. **The 32-bit build already does plain float math with SSE2, so x64 changes nothing there.** The 14.52 compiler's default is `/arch:SSE2 /fp:precise`, and both the flags and the generated code show it (section 1). This answers the PLAN.md question, but it is not the main risk.
2. **The 32-bit build still runs x87 code inside game logic in four ways.** x64 must reproduce each of them exactly:
   - (a) the wwmath.h asm: Inv_Sqrt, Sin/Cos, Sqrt, Float_To_Long;
   - (b) **`atan2`**. The MSVC x86 compiler turns every `atan2` into `_CIatan2`, which is the x87 `fpatan` instruction at 64-bit precision. It is used at 63 call sites in logic: Locomotor, PhysicsUpdate, Weapon, JetAIUpdate, Geometry and others;
   - (c) "ABI x87": 198 logic functions do `fmul`/`fadd`/`fdiv` on the x87 stack. This happens because x86 returns floats in ST0;
   - (d) the CRT's transcendental functions. These are **different code on x86 and x64**, and the x64 float versions (`sinf`, `cosf`, ...) disagree with the 32-bit results.
3. **(a) and (c) are only correct because `setFPMode()` sets x87 precision to 24 bits every logic frame.** Under that mode one x87 operation gives the same bits as one SSE single-precision operation. The only exception is when an intermediate value goes outside float's exponent range. Shown directly: x86 `Inv_Sqrt(2.0f)` is 0x3F3504F2 under setFPMode but 0x3F3504F3 under the default precision.
4. **Proposed replacements, already proven on large samples (exhaustive runs still to do):**

   | Item | Replacement | Sample tested | Mismatches |
   |---|---|---|---|
   | Float_To_Long (float) | `cvtss2si` | 16.7M floats | 0 |
   | Float_To_Long (double) | `cvtsd2si` | 26M doubles | 0 |
   | Sqrt | `sqrtss` | 16.7M | 0 |
   | Inv_Sqrt | software PC_24 model | 16.7M (includes 0, denormals, inf, NaN) | 0 |
   | Sin/Cos | fsin/fcos range rules plus a correctly rounded sin/cos | 16.7M (on AMD) | 0 |
   | Float-to-integer conversions | x64 default codegen | 1.19M | 0 |
   | asin, acos, atan, exp, log, log10, `pow(x,2)` | `(float)f((double)x)`. The x64 native float versions are wrong in 2 to 657 cases. | 1.19M | 0 |
   | sin, cos, tan | `(float)f((double)x)` | 1.19M | 0 for \|x\| < 2^27, but 29% wrong above that |
   | atan2 | `(float)atan2(double, double)` | 4M pairs | 0 for finite inputs, 11 NaN-payload differences |

   Plan: replace CRT reliance in x64 logic with a small self-contained deterministic math layer, and prove it exhaustively for every unary function.
5. **Correction to inventory.md section 2b.** The unmodified `setFPMode()` (GameLogic.cpp:201-224) works on x64. When built for x64, `_controlfp(newVal, _MCW_PC | _MCW_RC)` silently ignores `_MCW_PC`. It does not call the invalid-parameter handler. Tested with the release CRT: exit 0, MXCSR 0x1F80. So no frozen change is needed there.

## 1. Is 32-bit logic float math already SSE2? Yes (flags and generated code)

- The game is built by `tools\build-go.bat:17` with `vcvarsall x64_x86 -vcvars_ver=14.52`. The cache says CMAKE_CXX_COMPILER = `MSVC\14.52.37025\...\x86\cl.exe`, version 19.52.37029. Note: the script's header comment and the memory notes say 14.51. The compiler that actually runs is 14.52.
- The Release compile line for a logic file (e.g. Locomotor.cpp in compile_commands.json) is `/EHsc /O2 /Ob2 -std:c++20 -MD -Z7 /MP /Zc:__cplusplus /guard:cf /W3`. It has no `/arch` and no `/fp`, and `RTS_BUILD_OPTION_OPTIMIZED` is OFF (inventory section 1). So `cmake/config-build.cmake:57` (`/arch:SSE2`) is not used.
- Compiler defaults, checked by `fpcheck.cpp` with the same 14.52 compiler. The x86 result is `_M_IX86_FP == 2` (SSE2) and `FLT_EVAL_METHOD == 0` (float maths is done in float, not widened). No `/fp:fast`, `/fp:strict` or `/fp:contract` macro is defined. `_M_FP_PRECISE` is not defined either; that is normal when no `/fp` switch is given. x64 gives the same result.
- Generated code (dumpbin of the real objects):
  - `Trig.cpp.obj`: `Sin(Real)` is `movss` + `cvtps2pd` + `call __libm_sse2_sin_precise` + `cvtsd2ss` + `fld` (the return goes through ST0).
  - Logic objects use `movss/mulss/addss/cvtss2sd` everywhere. In 804 objects the only x87 code is what sections 2 and 3 list.
- `long double`: only in crash-dump code, at `Core/Libraries/Source/debug/debug_except.cpp:178` and `Core/Libraries/Source/WWVegas/WWLib/Except.cpp:725`. They do `(double)*(long double*)` on the 10-byte x87 register dump. MSVC `long double` is 8 bytes, so this prints wrong values even on x86. On x64 the `CONTEXT` has no `FloatSave`/`Eip`, so it will not compile. It is client-only, so it can be ported freely (decode 80-bit by hand, use `FltSave`/`Rip`). Not logic.
- x87-only intrinsics and helpers reached from logic (from `imports.txt`):

  | Helper | Count | x87 or SSE | Notes |
  |---|---|---|---|
  | `_CIatan2` | 63 sites | x87 | section 3 |
  | `__ftol2` | HelicopterSlowDeathUpdate.cpp:201, `UnsignedInt = Real` from ST0 | x87 | |
  | `__ftol3`, `__dtol3` | 85 and 10 | SSE2 helpers | |
  | `__ltof3`, `__ultof3`, `__ltod3`, `__ultod3` | mostly GO network/UI code | SSE2 helpers | |

  - `_CIfmod`, `_CIsinh`, `_CIcosh` and `_CItanh` appear only in the client (W3DMouse, W3DSnow) and in the SimulationMathCrc diagnostic.
  - The float-to-integer conversion results matched on x64 for all 1.19M sampled floats, including negative, out-of-range, inf and NaN: `cv_f2i`, `cv_f2u`, `cv_f2i64`, `cv_d2u` all had 0 mismatches.
  - `FPU control`: GameLogic.cpp:212-223 is the only logic use. The D3D8on11 tracer is already guarded.

## 2. Each inline-asm block

Two inventory claims were re-checked. The 24 files that match `_asm`/`__asm` are as listed in inventory.md section 2. The "dead" blocks (VC6-only, `#if 0`, `__ICL`, `MEMLOG_USE_FASTCRITICALSECTION 0`) do not appear in the objects.

### 2.1 wwmath.h (FROZEN). Active on x86; logic-relevant

| Item | File:line | What it does | Reaches CRC? | x64 replacement (proposal) | Proof |
|---|---|---|---|---|---|
| `Float_To_Long(float)` | wwmath.h:317-327 | `fld [f]` loads the float exactly. `fistp [i]` stores a 32-bit int **rounded with the x87 RC field**, which setFPMode sets to round-to-nearest-even (GameLogic.cpp:216). Precision control has no effect. Out of range or NaN: the "integer indefinite" 0x80000000 with the invalid flag (masked). x87 only, no SSE. The current x64 fallback (line 329, `(long)f`) **chops, which is wrong**. | **No logic users** in the build: there is no `fistp` in any of the 804 logic/engine/WWMath/WWLib objects. lookuptable.h:91,107 uses it but is not instantiated in logic. | `_mm_cvtss_si32(_mm_set_ss(f))`. MXCSR.RC is also nearest after setFPMode (x86 `_controlfp` sets both units; x64 sets MXCSR), and the out-of-range value is also 0x80000000. | asm vs replacement under setFPMode: 16.7M floats (stride 257), 0 mismatches (`run_asm_x86_s257.txt`). Exhaustive: `fpu_harness_x86 asm ftl 1`. |
| `Float_To_Long(double)` | wwmath.h:335-347 | `fld qword` then `fistp dword`, same rules. | Same: no logic users. | `_mm_cvtsd_si32(_mm_set_sd(f))` | 16.7M float-valued doubles + 6M halfway points k+0.5 + int32 edges + 20M random bit patterns: 0 mismatches. |
| `Cos(float)` | wwmath.h:354-363 | `fld`, `fcos`, `fstp float`. **Precision control does NOT apply to fcos/fsin** (Intel SDM 8.1.5.2 lists only add/sub/mul/div/sqrt). The result is a 64-bit-significand value rounded once more by fstp under RC nearest. Hardware rules: \|x\| >= 2^63 returns x unchanged (C2 set); ±inf gives the default NaN 0xFFC00000; NaN is quieted. Accuracy depends on the CPU vendor: Intel reduces with a 66-bit pi; AMD Zen 4 (this PC) matched a correctly rounded result on every sample. | **Yes**: GameLogic/Object/Behavior/CountermeasuresBehavior.cpp:331 `flareVector.Rotate(angle)` goes to vector2.h:390 then WWMath::Sin/Cos. The flare velocity then goes into physics. This is the only logic user (euler, quat and vehiclecurve are client/tools). | `X87Compat::Fcos`: the range rules above, then a **correctly rounded** float cos (self-contained, no CRT, no FMA). For logic inputs (\|angle\| <= ~2π, from INI VolleyArcAngle), Intel's 66-bit-pi error is about 2^-42 relative, far below float rounding. So "correctly rounded + range rules" matches both vendors except on vanishingly rare ties. | Asm vs "range rules + x86 CRT double cos" over 16.7M floats: 0 mismatches. The real candidate must be written, then run with stride 1 (exhaustive). Note: 32-bit GO itself differs between Intel and AMD for large \|x\| and near multiples of π. |
| `Sin(float)` | wwmath.h:376-385 | Same as Cos with `fsin`. | Same (CountermeasuresBehavior). | `X87Compat::Fsin` | Same: 0 / 16.7M. |
| `Sqrt(float)` | wwmath.h:566-575 | `fld`, `fsqrt` (rounded to 24 bits under PC_24; correctly rounded under any precision, because 53 >= 2·24+2), `fstp`. sqrt of a float is never a float denormal, so fstp does not round again. Negative input gives NaN 0xFFC00000, the same as sqrtss. SNaN is quieted by both. | Yes, as a value (Vector3::Length in DumbProjectileBehavior::calcFlightPath, colmath*, matrix3d Re_Orthogonalize, and others), but it is bit-identical anyway. | `_mm_cvtss_f32(_mm_sqrt_ss(...))`. The current fallback `(float)sqrt(val)` is also exact; this change only makes it explicit. | 0 / 16.7M. Exhaustive: `asm sqrt 1`. |
| `Inv_Sqrt(float)` | wwmath.h:614-662 | Integer seed: `eax = (0xBE6EB508 - bits(a)) >> 1`, and `a` gets `bits(a) - 0x800000` (a/2 through the exponent, written back into the argument's stack slot). Then three steps of x87 maths: `y=r*r*a/2`, `r=1.5-y`, `x*=r`, `y*=r*r`, ..., result `x3*(1.5-y3)`, then `fstp float`. **Every fmul/fsub is rounded to 24 bits because of PC_24, with the x87's wide 15-bit exponent** (so intermediates such as r*r for tiny or huge inputs do not overflow as they would in SSE single). It writes scratch values to `[esp-8]` and `[esp-12]`, below the stack pointer. That is only safe on x86 because nothing interrupts user mode there. The current x64 fallback `1/sqrt` gives different bits. | **Yes**: Vector2/Vector3/Vector4::Normalize (vector3.h:422,435; vector2.h:330,340). Inlined copies appear in Locomotor, Weapon, DumbProjectileBehavior, MissileAIUpdate, NeutronMissileUpdate, ParticleUplinkCannonUpdate, TerrainLogic, colmath*, obbox, matrix3d, quat. | `X87Compat::Inv_Sqrt_PC24`: the same integer seed, then each x87 operation computed in double and rounded to 24 bits, ties to even, with no exponent limit (`Round24`). The double product of two 24-bit values is exact, and the 53→24 double rounding is harmless for add/sub/mul. The x87 "two NaNs: the larger significand wins" rule is emulated, and the result is `(float)`. | **0 / 16.7M** (zero, denormals, inf, NaN, negatives included) under setFPMode. Also shown: at the default precision (PC_53) the asm gives a different answer (Inv_Sqrt(2) = 0x3F3504F3 instead of 0x3F3504F2, `proposed\tu_check.cpp`), so the model is right only where setFPMode is in force, which is true for all of logic. Exhaustive: `asm invsqrt 1`. |
| Declarations | wwmath.h:110-122 | The `_M_IX86` split. | - | No change needed. | - |

The proposed frozen patch is `frozen-proposals\wwmath_x64_asm.patch` (13 insertions, 6 deletions). It changes only the non-x86 `#else` branches, so the 32-bit build compiles to the same code. It includes the new non-frozen `WWLib/x87compat.h` (draft in `asm_audit\proposed\x87compat.h`). It compiles on x86 and x64 with the 14.52 compiler (`proposed\check.bat`). `X87Compat::SinCR`/`CosCR` still have to be written (see section 4).

**Superseded (review of 2026-12-06):** the Sin/Cos statements in the table above are out of date. SinCR/CosCR were written (they are in `frozen-proposals\wwmath_x64_asm.patch`), and the later harness showed that on this AMD Zen 4 PC fsin/fcos also reduce with the 66-bit pi: a true-pi (correctly rounded) model mismatches about 6.7% of a stride-31 sample (10.4M of 154.8M), while the 66-bit-pi model has 0 mismatches. The earlier "AMD matched a correctly rounded result" line was a comparison against the x86 CRT double cos, not against a true-pi reference, so it did not show that (a likely reason is that the x86 CRT itself agrees with the x87 on those inputs; not checked). The patch's model (66-bit pi, exact reduction) is the one to use.

### 2.2 Other active asm (not logic, not frozen). Plain replacements

| File:line | What it does | x64 replacement |
|---|---|---|
| Core/Libraries/Source/WWVegas/WWLib/Except.cpp:1336-1343 | Reads EIP (from the `lea eax,here` label), EBP and ESP to seed StackWalk. | `RtlCaptureContext(&ctx)`, then `StackWalk64(IMAGE_FILE_MACHINE_AMD64, ..., ctx.Rip/Rsp/Rbp)`. Also fix the `FloatSave`/`Eip` register dump around :700-735 (see section 1). |
| Core/Libraries/Source/debug/debug_debug.cpp:310-314 | `mov eax,[ebp+4]`: the caller's return address, which relies on a frame pointer. | `_ReturnAddress()` (`<intrin.h>`). |
| debug_debug.cpp:438, :712 | `int 3` | `__debugbreak()` |
| Core/Libraries/Source/debug/debug_stack.cpp:368-376 | Same EIP/EBP/ESP capture. Also `IMAGE_FILE_MACHINE_I386` and `ctx->Eip/Esp/Ebp` at :359-361. | `RtlCaptureContext` + AMD64 machine type + Rip/Rsp/Rbp, or `RtlCaptureStackBackTrace`. |
| GeneralsMD/Code/GameEngine/Source/Common/System/StackDump.cpp:73-82, :333-343 | Same capture (`IG_DEBUG_STACKTRACE` is on in our build). | Same as above. |
| Core/Libraries/Source/profile/profile_funclevel.cpp:50,67,82,121 | Naked `_penter`/`_pleave` hooks (`pushad`, return-address patching). Only in builds with `HAS_PROFILE`. | x64 cannot use naked inline asm. Use a separate MASM `.asm` with `_penter`/`_pexit`, or switch this feature off on x64 (recommended). |
| WWLib/cpudetect.cpp:139, mpu.cpp:115 | `ASM_RDTSC` macro, defined but never used (`_rdtsc()` is used). | Delete the macro or leave it; harmless. |

## 3. x87 code that is not in an `__asm` block, but is in logic (x64 must still match it)

### 3.1 `atan2` (63 logic call sites): x87 `fpatan`

- The x86 compiler emits `call _CIatan2` with the arguments on the x87 stack, for both `atan2(double,double)` and the `<cmath>` float overload. Disassembly of `?atan2@@YAMMM@Z` in PhysicsUpdate.cpp.obj: `fld qword; fld qword; call __CIatan2; fstp dword ptr`.
- What SysWOW64 `ucrtbase.dll` 10.0.26100.9711 does, from its disassembly:
  - `_CIatan2` (RVA 0x8D950) jumps to the shared `_CI` dispatcher (0x8D650). The dispatcher saves the caller's control word and loads **0x133F: 64-bit precision, round to nearest, all exceptions masked**.
  - The atan2 core (0x8DEA0) takes `fabs` of both arguments, runs `fpatan`, and for x<0 does `fldpi; fsubrp` (π − r, rounded to 64 bits). For y<0 it does `fchs`.
  - The epilogue (0x8D731) restores the caller's control word and **returns the 64-bit value in ST0**.
- So a site that stores to float rounds the 64-bit value **once** to float (`fstp dword`, 44 sites). A site that stores to double rounds it to 53 bits (`fstp qword`, 13 sites, e.g. Locomotor::rotateObjAroundLocoPivot, JetOrHeliTaxiState::onEnter, Weapon::computeApproachTarget and fireWeaponTemplate, RailroadBehavior::updatePositionTrackDistance), then continues in double SSE.
- Harness check on x86 (`run_dump_x86.txt`): the game form matched our own `fpatan` → float asm on 4,000,000/4,000,000 pairs.
- x64 today, against the 4M x86 results (`run_cmp_x64.txt`):

  | x64 form | Mismatches |
  |---|---|
  | `atan2f` (native float function) | 133 |
  | `(float)atan2(double, double)` | 11, all NaN-payload choice (x87: the larger significand wins) |

  Finite inputs never differed in this sample. That is not a proof: a double-rounding difference is expected roughly once per 2^29 inputs, so 4M samples cannot show one.
- **Proposal:** a self-contained `fpatan` model:
  1. atan(|y|/|x|) in double-double;
  2. round to a 64-bit significand;
  3. π64 − r rounded to 64 bits when x<0, then the sign;
  4. the NaN, zero and inf table cases copied from the dispatcher table at 0x10001560;
  5. **two entry points**: `float` = round 64→24 directly (for `atan2f` and the `<cmath>` float overload), and `double` = round 64→53 (for `atan2(double,double)`).

  Overload resolution is the same on x64, so routing `::atan2f` and `::atan2` to these entry points reproduces both kinds of call site.
  - Remaining risk: the real `fpatan` result may not be the correctly rounded 64-bit value. This only matters if that changes the float or double rounding, about 2^-40 per call or less. It is the same size of risk that GO already has between Intel and AMD players.
  - Proof: billions of random and structured pairs on a quiet PC, plus every atan2 input logged from the autotest and GO replays by a diagnostic 32-bit build.

### 3.2 CRT transcendentals (`__libm_sse2_*_precise` on x86): different code on x64

- x86 UCRT headers define `sinf`, `cosf`, `tanf`, `asinf`, `acosf`, `atanf`, `atan2f`, `expf`, `logf`, `log10f`, `powf`, `sqrtf` and others as inline `(float)f((double)x)` (`Windows Kits\10\Include\10.0.26100.0\ucrt\corecrt_math.h:643-805`, `#else` branches). x64 imports real float functions instead.
- On x86 the compiler calls `__libm_sse2_sin_precise` and similar functions in ucrtbase. That code checks that `(MXCSR & 0x7F80) == 0x1F80` and that the x87 control word has all exceptions masked. If not, it falls back to x87 code. setFPMode satisfies both checks, so logic always gets the SSE2 path.
- Every logic call site has a float argument (`cvtps2pd` or `cvtss2sd` just before the call) and a float result (`cvtsd2ss`). The exception is `pow<float,int>` in PartitionManager.cpp:5756-5840, whose result is used in double (`callsites.txt`).
  - So for sin, cos, tan, asin, acos, atan, exp, log and log10 there are only 2^32 possible inputs, and an exhaustive proof is possible.
  - Logic call counts: sin 103, cos 97, acos 11, asin 5, tan 2, pow 3, sqrt 426. Sources: Trig.cpp (Sin/Cos/Tan/ACos/ASin, not frozen), matrix3d.h/matrix3.h/vector3.h Rotate_* (frozen), WWMath::Acos/Asin/Atan2 (frozen).
- x64 results against x86 (1.19M sampled floats, FMA3 on and off gave the same counts):

  | Function | x64 native float function | x64 `(float)f((double)x)` |
  |---|---|---|
  | asin | 606 wrong | 0 |
  | acos | 177 wrong | 0 |
  | atan | 2 wrong | 0 |
  | exp | 5 wrong | 0 |
  | log | 60 wrong | 0 |
  | log10 | 657 wrong | 0 |
  | sqrt | 0 | 0 |
  | pow(x,2) | 0 | 0 |
  | sin | about 29% wrong, including 1-ulp errors at \|x\| ~ 0.66 | 0 for \|x\| < 2^27; differs above 2^27 |
  | cos | about 29% wrong | 0 for \|x\| < 2^27; differs above 2^27 |
  | tan | about 29% wrong | 0 for \|x\| < 2^31; differs above 2^31 |

- **Recommendation:**
  - x64 logic must **not** use the x64 CRT float functions.
  - The minimum fix is to route them to `(float)f((double)x)`.
  - The robust fix is our own self-contained, FMA-free implementations. This removes any dependence on the x64 ucrtbase version and on its FMA3 code path (`_set_FMA3_enable`). Each one must be **proven identical to the x86 results over all 2^32 inputs**, with an exception table for any input that differs.
  - Also call `_set_FMA3_enable(0)` at x64 start-up in case anything still calls the CRT.
  - How to reroute without touching frozen files: a force-included header (`/FI`), for the x64 preset only, that includes `<math.h>` and then `#define`s `sinf`, `cosf`, `tanf`, `asinf`, `acosf`, `atanf`, `atan2f`, `expf`, `logf`, `log10f`, `powf` (and `atan2`) to `zh_*` functions before `<cmath>` is first seen. `<cmath>`'s float overloads then call ours. This needs a careful test. The alternative is a frozen-path change (user OK).
- `pow(float,2)` returning double (PartitionManager): pow(x,2) is exact in double for any float x. The x86 and x64 float results matched, but an exhaustive run should also check the double result.

### 3.3 "ABI x87": compiler-generated x87 maths in 198 logic functions

- The x86 ABI returns `float` in ST0. MSVC (even with `/arch:SSE2`) therefore often keeps working on the x87 stack after such a call.
- Examples (SlavedUpdate.cpp.obj):
  - `call ?Cos@@YAMM@Z; fmul dword ptr [esp+28h]; fstp dword ptr [esp+28h]`;
  - `sqr<float>` is `fld; fmul st(0),st; ret`;
  - `Vector3::Dot_Product` is a 3×`fmul` + 2×`faddp` x87 chain;
  - `fdiv`/`fdivr` after `getMaxHealth()`-style calls in BridgeBehavior, HealContain, GarrisonContain, AssaultTransportAIUpdate, BattlePlanUpdate and others;
  - `fild dword; fstp dword` (int → float, rounded once, the same as `cvtsi2ss`).
- On x64 all of these become SSE single-precision operations. They give the same bits **only because PC_24 is active** (each x87 operation is rounded to 24 bits) **and every intermediate stays inside float range**. With x87 at 53 or 64 bits, the chains would round differently.
- Where they can still differ: an intermediate above FLT_MAX (x87 keeps it finite) or below FLT_MIN (x87 keeps 24 bits; the final `fstp` rounds to a denormal, which is double rounding).
- **Proof proposal (cheap):** in a diagnostic 32-bit build, read `_statusfp2(&x87, &sse)` at the end of each logic frame, before the next `setFPMode`, because its `_fpreset` clears the flags. Log the frame if the x87 underflow, overflow or invalid flags are set. If no autotest or GO replay ever sets them, every x87 operation in logic produced a float-range result, so SSE gives identical bits on that data. Also keep `setFPMode()` unchanged on x64 so MXCSR is reset (no FTZ/DAZ from drivers) every frame.

## 4. Proof plan (commands ready; run when the PC is quiet)

- Build: `asm_audit\harness\build.bat` (14.52, same defaults as the game; never `/fp:fast`, `/fp:contract` or `/arch:AVX2` for logic).
- `fpu_harness_x86.exe asm all 1 <threads>` checks every 2^32 float input for ftl, ftld, sqrt, invsqrt, sin and cos: wwmath.h asm against the replacement, each thread under setFPMode. It takes about 18 minutes on one thread (16.7M inputs took 4.3 s), or about 1 minute on 16 threads.
- `fpu_harness_x86.exe dump <dir> 1` writes the x86 "game form" results for sin, cos, tan, asin, acos, atan, exp, log, log10, sqrt, pow2, atan2 pairs and the conversions. Then `fpu_harness_x64.exe cmp <dir> 1` compares each x64 candidate bit for bit and prints the mismatches by exponent. At stride 1 the dump is 16 GiB per function. For the exhaustive run, switch the dump to chunk hashes (65,536 chunks of 65,536 inputs) and dump values only for chunks that differ.
- Then:
  - write `SinCR`/`CosCR` and the `zh_*` functions, add them as a third x64 candidate, and repeat until there are 0 mismatches, or generate the exception table from the mismatch list;
  - atan2: as large a random and structured run as time allows, plus inputs logged from replays;
  - run on at least one Intel machine too, to record where 32-bit GO itself differs between vendors (fsin/fcos for large \|x\|, possibly fpatan);
  - final acceptance (already in PLAN.md): autotest CRCs and GO replays, x64 against 32-bit.
- Extend `Core/GameEngine/Source/Common/Diagnostic/SimulationMathCrc.cpp` (not frozen) with WWMath::Inv_Sqrt, Float_To_Long, atan2 in float and double forms, and an x87 ABI chain such as `Vector3::Dot_Product`. Use it as a quick in-game x86-vs-x64 check.

## 5. Frozen-path items

- `Core/Libraries/Source/WWVegas/WWMath/wwmath.h`: needs the patch in `frozen-proposals\wwmath_x64_asm.patch`. It only touches the x64 branches; the x86 code is unchanged.
- WWMath functions that call the CRT directly (`wwmath.h:137` Atan2, `:519` Acos, `:556` Asin, matrix3d.h/matrix3.h/vector3.h `sinf`/`cosf`): no frozen edit is needed if the force-include reroute in 3.2 works. Otherwise they need a frozen-proposal.
- GameLogic.cpp `setFPMode()`: **no change needed** (section 0, item 5).
