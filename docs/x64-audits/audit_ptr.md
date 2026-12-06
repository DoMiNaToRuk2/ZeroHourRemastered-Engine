# Phase 5 (x64) prep: pointer-size and data-model audit

Worktree: `go-x64` (branch `x64`, commit 6641bfde0). Paths below are relative to it. Nothing in go-x64 was edited.
"FROZEN" means the path matches `tools\frozen-paths.txt`.

## How this was checked
1. Read-through by hand of the paths that decide CRCs, replays, saves and network packets. That covers GameLogic, Common/RTS, Thing, Xfer/XferCRC, Recorder, NetPacket*, NetworkDefs, GO NetworkBitstream/NextGenTransport, GameMemory, Dict and the hash-map adapter.
2. **x64 compile sweep (syntax only, no objects).** Every C++ TU in go-src's Release compile database (996 of 997; the last entry is not a cl.exe command) was compiled from the go-x64 copy with the x64 cl.exe 14.52 and `/Zs`. Each compile ran one at a time at IDLE priority, with no /MP. These warnings were turned on: C4311/C4312/C4302 (pointer truncation or widening), C4267 (size_t to int), C4477/C4313 (printf format), C4334, C4826.
   - Script: `scratchpad\phase9\X64\zs_sweep.py` (launcher `run_zs.cmd`). Raw log: `zs_all.log`.
   - Summaries: `zs_summary.txt` (truncation casts, deduped and marked [FROZEN]) and `zs_c4267.txt` (size_t truncations).
   - Results: 619 unique pointer-cast diagnostics, 413 unique C4267. Only 5 TUs fail to compile, all crash or debug stack walkers with x86 asm or CONTEXT fields: WWLib/Except.cpp, debug/debug_debug.cpp, debug/debug_except.cpp, debug/debug_stack.cpp and GeneralsMD/.../System/StackDump.cpp.

## Headline
**No pointer-size issue was found that changes the simulation, the logic CRC, the replay format or the network packet format.** Here is why:
- `XferCRC` (Core/GameEngine/Source/Common/System/XferCRC.cpp:94-125) hashes only what each `crc()` hands it. Every `crc()` on the CRC path hands over fixed-width data:
  - Object::crc (Object.cpp:3998-4115): Matrix3D, ObjectID, the upgrade BitFlags, Real, UnsignedInt and weapons.
  - Weapon::crc, Player::crc, PlayerList::crc, PartitionCell::crc (Short/ShroudLevel arrays).
  - Pathfinder::crc (AIPathfind.cpp:~11320-11362): IRegion2D, ObjectID arrays, Int.
  - AI::crc and AIGroup::crc (ObjectIDs from std::list, in insertion order).
  - AIUpdateInterface::crc, which calls the full xfer (AIUpdate.cpp:5069-5310): only enums, Coord3D and IDs. StateMachine::crc, Path::crc, TurretAI::crc and Locomotor::crc are empty.
- The Xfer API (Core/GameEngine/Include/Common/Xfer.h:142-179) uses only fixed-width types. `Int` and `UnsignedInt` are int32_t and uint32_t (Core/Libraries/Include/Lib/BaseTypeCore.h:115-125).
- No xferUser in a live code path passes a struct that holds a pointer or size_t. The only one is RadiusDecal (two pointers), at SpectreGunshipUpdate.cpp:884-888. It runs only for version<2 save data, so new saves never reach it.
- In logic, no ordered container is keyed by pointer value in a way that matters:
  - `std::map<const ThingTemplate*,…>` exists twice: ScoreKeeper.h:122 and ScriptEngine.h:102 (AttackPriorityMap). Both are used only for lookups, order-independent sums, and the save-file write order. Their `crc()` bodies are empty (ScriptEngine.cpp AttackPriorityInfo::crc, ScoreKeeper).
  - std::sort / qsort in logic: only PartitionSolver.cpp:91-94. It compares the value `.second` and uses the same MSVC STL algorithm on both architectures.
  - SimpleObjectIterator sorts by distance or cost value (SimpleObjectIterator.cpp:249-270).
  - No logic code compares `this` or object pointers with `<` or `>`.
- Replays (Recorder.cpp): every field has a fixed width. `replay_time_t` is int32_t (:68), and GameMessage arguments are a union with no pointers (MessageStream.h:49-63).
- Network:
  - NetPacketStructs.h:187+ packed structs hold only UnsignedByte, Short, Int, UnsignedInt and Real.
  - TransportMessage and TransportMessageHeader (NetworkDefs.h:59-134) have fixed widths.
  - `CommandPacket` (NetworkDefs.h:103-110) is sized by `sizeof(GameMessage)`, which holds pointers, but the only file using it, NetMessageStream.cpp, is commented out of the build (GeneralsMD/Code/GameEngine/CMakeLists.txt:1130). The Core list still names it (Core/GameEngine/CMakeLists.txt:1139), but GeneralsMD builds its own list.
  - GO CBitStream (NetworkBitstream.h:113-145) writes `sizeof(T)` of the type it is given. Its only caller writes the enum packetID (4 bytes on both).
- time_t is 64-bit on both (no `_USE_32BIT_TIME_T` anywhere). `long` stays 32-bit (LLP64), so the W3D and WWLib `uint32 = unsigned long` file structs (WWLib/bittype.h:45) keep their layout.

The x64 determinism risks are therefore float and x87 code, which the inventory covers in sections 2a and 2b (wwmath.h asm, setFPMode `_MCW_PC`), plus CRT libm differences (see R2). They are not pointer size.

## Ranked findings

### Rank 1: determinism (logic, CRC, replay)
**D1. Hash-map iteration order changes with size_t width (save files only, not CRC).** Low.
`std::hash_map` maps to `std::unordered_map` (Dependencies/Utility/Utility/hash_map_adapter.h:28-39). It hashes with `std::hash`, whose FNV-1a result is 32 bits on x86 and 64 bits on x64, so bucket and iteration order can differ between the builds. Logic maps that are iterated:
- PlayerRelationMap::xfer (Player.cpp:255) and TeamRelationMap::xfer (Team.cpp:110)
- GameLogic m_thingTemplateBuildableOverrides and m_controlBarOverrides (GameLogic.cpp:5522, :5562)

All four iterate only to write the save file. The `crc()` bodies are empty (Player.cpp:222, Team.cpp:80), and loading rebuilds the maps by key. So x64 saves are not byte-identical to x86 saves, but saves load both ways and the CRC is unaffected. A save-file byte compare is therefore not a valid x86-vs-x64 test; compare the logic CRC after loading instead. The other logic hash maps (ThingFactory, Weapon, Armor and DamageFX templates) are lookup-only. ScriptEngine.cpp:9542/9759 iterates particle templates only for the debug particle editor.

**D2. Latent: `xferUser(this, sizeof(this))` in BitFlags CRC.** Not active.
GeneralsMD/Code/GameEngine/Include/Common/BitFlagsIO.h:218 CRCs `sizeof(this)` bytes, which is 4 on x86 and 8 on x64. It is used only `#if RETAIL_COMPATIBLE_CRC`, which is 0 for us because GENERALS_ONLINE is defined (Core/GameEngine/Include/Common/GameDefines.h:108-113; `-DGENERALS_ONLINE` is in the compile database). The active branch (:220) uses `sizeof(*this)`, which is std::bitset storage made of unsigned long or unsigned long long words. That is the same size on both builds (BitFlags.h:52 has no vptr). Not frozen. Optional hardening: add `static_assert(!RETAIL_COMPATIBLE_CRC || sizeof(void*)==4)`.

**D3. Frozen logic casts that round-trip an int through `void*`.** Warnings only; behaviour is identical on x64.
The compiler flags each of these. Each puts a 32-bit value into a `void*` callback argument and reads it back, so truncating back to 32 bits returns the exact original value:
- Common/Thing/ThingTemplate.cpp:530, :637 (FROZEN): INI userData
- GameLogic/AI/AIStates.cpp:1240 (FROZEN)
- GameLogic/Object/Collide/CrateCollide/SabotageInternetCenterCrateCollide.cpp:121, 132, 182, 191 (FROZEN): frame number
- GameLogic/Object/PartitionManager.cpp:4060, 4125, 4164, 4186 store the player index; :5677, 5694, 5711, 5728 read it back (FROZEN)
- Core/GameEngine/Source/Common/INI/INI.cpp:654 (FROZEN) `parseBitInInt32`: the bit mask comes in as userData.

These need no change, because the build uses /W3 and not /WX. **No frozen-path patch is required by this audit**, so `frozen-proposals\` holds nothing from me.

**D4. size_t-to-Int truncations in frozen logic (90 unique sites, see zs_c4267.txt).** Safe.
They are all `Int n = container.size()` or `strlen` patterns with small values. I spot-checked these:
- CrateSystem.cpp:46, AIStates.cpp:137, SlowDeathBehavior.cpp:348, PartitionManager.cpp:4729, Weapon.cpp:2019, DockUpdate.cpp:590
- GameLogic.cpp:3112 `Int last = m_sleepyUpdates.size() - 1;`: on an empty list this gives -1 on both builds, because the low 32 bits are identical.

A grep for `size()-k` converted to float, or compared after subtraction, in logic found nothing. Behaviour matches as long as no container passes 2^31 elements.

**D5. TurretAI.cpp:315 (FROZEN).** Cosmetic.
`sprintf(smbuf, "TurretStateMachine for tur %08lx slot %d", this, tur)` prints only the low 32 bits of `this` into the state machine's debug name. On x64 each vararg is an 8-byte slot, so `tur` is still read correctly and the output cannot overflow (8 hex digits at most). The name is never xfered or CRC'd. StateMachine.cpp:336/594/761 and AIStates.cpp:934 have the same debug-log-only pattern.

### Rank 2: crashes or wrong behaviour on x64 (client, not logic)
**C1. `WindowMsgData` is 32-bit but carries pointers. CRITICAL: the whole GUI would crash.**
Core/GameEngine/Include/GameClient/GameWindow.h:76 `typedef UnsignedInt WindowMsgData;`. Window messages pass `GameWindow*`, `UnicodeString*`, `Bool*`, `Image*` and similar through it: 509 unique truncation diagnostics in 64 files, such as Gadget*.cpp, InGameUI.cpp:7002/7009 and HotKey.cpp:175. It also appears in the FROZEN Core/GameEngine/Source/GameLogic/System/GameLogicDispatch.cpp:247 `(WindowMsgData)button`.
- Fix: `typedef uintptr_t WindowMsgData;` in GameWindow.h (not frozen). That one change makes the frozen GameLogicDispatch.cpp cast correct with no edit to it.
- Callbacks that cast `mData1` back to Int (e.g. `(Int)mData1`) keep working.
- Re-run the sweep afterwards and look for leftover C4311 in GUI code.

**C2. Miles handles truncated to UnsignedInt.** Superseded by OpenAL.
- MilesAudioManager.cpp:3040/3046/3052 `notifyOfAudioCompletion((UnsignedInt)handle,…)`, read back at :1593/1604/1615
- Interface GameAudio.h:203, MilesAudioManager.h:198/384

The OpenAL device should use a `uintptr_t` or an opaque ID in `notifyOfAudioCompletion`. Change the GameAudio.h signature to uintptr_t (not frozen). MilesAudioManager.cpp:238/293/2908/2918 store an index in a pointer slot; that is a harmless round trip. WWAudio (`MILES_HANDLE` = uint32: AudibleSound.cpp:951, WWAudio.cpp:112-2114, SoundScene.cpp:202, SoundSceneObj.h:245) is not linked into the game (inventory section 3), so it can be ignored.

**C3. Texture lock pointer truncated.** High: crash.
Core/Libraries/Source/WWVegas/WW3D2/surfaceclass.cpp:628 and :707 use `(unsigned char*)((unsigned int)lock_rect.pBits + …)`. On x64 the heap sits above 4 GB, so this pointer is wrong. Fix: use `(unsigned char*)lock_rect.pBits + …`.

**C4. Memory pool alignment is 4 bytes.** Medium: alignment and performance, possibly a crash.
GeneralsMD/Code/GameEngine/Source/Common/System/GameMemory.cpp:202-224 sets `MEM_BOUND_ALIGNMENT 4` (with a "@todo make this work for 8" comment). It is used for every pool and DMA allocation, and the global `operator new` routes there (RTS_GAMEMEMORY_ENABLE ON, cmake/config-memory.cmake:2). On x64 the header MemoryPoolSingleBlock has 3 or more pointers (:396-418), and allocation sizes rounded to 4 can leave objects with pointer members only 4-aligned. x64 tolerates misaligned loads, but `std::atomic<int64>`, Interlocked*64 and any alignas(16) or SSE member are unsafe, and MSVC x64 assumes `operator new` returns 16-aligned memory.
- Fix (not frozen): make it 16 on `_WIN64` and check that the header size is a multiple of 16.
- No logic effect, because no logic orders by address. Pool block counts come from object counts (GameMemoryInit.cpp), not bytes.

**C5. `ThreadClass::handle` is `volatile unsigned long`.** Medium-low.
Core/Libraries/Source/WWVegas/WWLib/thread.h:94 receives the `_beginthread` result (uintptr_t) at thread.cpp:94 and is cast back to HANDLE at :95/107/121. Kernel handles fit in 32 bits, so this works in practice. Change it to uintptr_t anyway.

**C6. Crash and stack-dump code does not compile for x64.** Required for the build to link.
- WWLib/Except.cpp: asm at :1336; Eip/Esp/Ebp/Eax… CONTEXT fields at :555-566, :675-693, :1366-1368; FloatSave at :691; `(unsigned long)` address truncation at :451, :770, :1175, :1273, :1278; format mismatch at :559.
- debug/debug_debug.cpp: :903, :935, :1013, :1015 plus the asm at :310/438/712.
- debug/debug_stack.cpp: :96-287 store DWORD addresses and handles, plus the asm at :368.
- debug_except.cpp.
- GeneralsMD/.../System/StackDump.cpp: :281, :295 `(DWORD)` address, plus the asm at :73/333.

Port these to CONTEXT Rip/Rsp/Rbp, `DWORD64` with `SymFromAddr`/`StackWalk64` using IMAGE_FILE_MACHINE_AMD64, or `RtlCaptureStackBackTrace`. None of these files are frozen. A simpler first step is to compile the x86-only parts out under `_M_IX86` and rely on MiniDumper (Core/GameEngine/Source/Common/System/MiniDumper.cpp), which is already x64-clean.

**C7. Smaller truncations.** Low; fix during the port.
- Core/GameEngine/Source/Common/System/LocalFile.cpp:453, :466: `writeChar` returns `(Int)character`, a pointer as a success code. Used by Recorder::writeChar. It goes wrong only if the low 32 bits are 0xFFFFFFFF (equal to EOF). Return 1 instead.
- Core/GameEngine/Source/GameNetwork/FirewallHelper.cpp:694: `ntohl((UnsignedInt)mangler_addresses[m])` converts a pointer value, and the result is discarded. It was already a no-op bug on x86; LAN/GameSpy NAT only.
- Core/Libraries/Source/Compression/EAC/huffencode.cpp:1053-1054: `(long)ptr1 - (long)ptr2`. The modulo-2^32 difference is still right for buffers under 2 GB. Use ptrdiff_t.
- GeneralsMD/.../W3DAssetManager.cpp:774 and GeneralsMD/Code/Libraries/Source/WWVegas/WW3D2/assetmgr.cpp:802: `(int)mesh_name - (int)name`. The difference is right modulo 2^32; use pointer subtraction.
- WW3D2/dx8webbrowser.cpp:196: `reinterpret_cast<long>(hWnd)`, legacy WOL browser, dead in offline builds.
- Core/GameEngine/Include/GameClient/WindowVideoManager.h:152: hash of a truncated pointer, harmless.
- Core/GameEngine/Source/GameClient/Input/Keyboard.cpp:365: `(UnsignedInt)HKL & 0xFFFF`, harmless.
- WWLib/registry.cpp:82-327: HKEY stored in `int`. Predefined keys sign-extend correctly. Harmless but noisy.
- WWLib/verchk.cpp:239: harmless.
- Core/GameEngineDevice/Source/VideoDevice/Bink/BinkVideoPlayer.cpp:312: Bink is being replaced by FFmpeg.
- GameSpy (Core/GameEngine/Source/GameNetwork/GameSpy/*.cpp, LobbyUtils.cpp:268…, MainMenuUtils.cpp:328…, BuddyThread.cpp:129, Chat.cpp:314) and LAN/GUIUtil (GeneralsMD/.../GameNetwork/GUIUtil.cpp:233-541, LANAPICallbacks.cpp:636/644): int stored in listbox `void*` item data, harmless round trips. The external GamespySDK (`_deps/gamespy-src`) has not been audited; it needs its own x64 compile.
- profile_funclevel.h:185: profile builds only.

### Rank 3: Win32 and 32-bit-only APIs
- No `SetWindowLong`/`GetWindowLong` with GWL_WNDPROC, GWL_USERDATA or DWL_* in game code. Only GWL_STYLE is used (debug_debug.cpp:1673, dx8wrapper.cpp:1070), which is fine on x64.
- WndProc (GeneralsMD/Code/Main/WinMain.cpp:525-656) only narrows WPARAM/LPARAM through LOWORD/HIWORD or key codes, which is fine. Win32MouseEvent keeps WPARAM/LPARAM (Win32Mouse.h:97-98).
- FindFirstFile handles are typed HANDLE everywhere (GameState.cpp:1294, GameStateMap.cpp:471, Directory.cpp:64, Win32LocalFileSystem.cpp:127/190). There is no `_findfirst` stored in `long`.
- D3D8on11 shader handles are table indices, not pointers (d3d8on11_device.cpp:2370-2525), so the D3D8 `DWORD` handle API is safe. The custom `operator new` header uses two `void*` in 16 bytes (:110-125), which is fine for x64.
- vcpkg/prebuilt x86-only binaries are covered in inventory section 5.

### Related risk outside this audit's scope, worth flagging
**R2. CRT math on x64 differs from x86.** HIGH risk to determinism.
Logic calls CRT float functions: `sinf`/`cosf` via fallbacks, `atan2f`, `acosf`, `powf`, `log10f` (SimulationMathCrc.cpp already checks some of them). The x86 and x64 UCRT use different implementations (x86 sends float through double and SSE2 dispatch; x64 has its own float paths), so the last bit can differ. This is not a pointer issue, but it is the most likely cause of a CRC mismatch after the wwmath.h asm. Recommendation: extend Core/GameEngine/Source/Common/Diagnostic/SimulationMathCrc.cpp to every libm function used in frozen logic, and compare x86 and x64 results over a large input set before any replay runs.

## Suggested x64 change list (all outside frozen paths)
1. GameWindow.h:76 to `uintptr_t` (C1).
2. GameAudio.h:203 `notifyOfAudioCompletion` to `uintptr_t`; the new OpenAL device should be pointer-clean from the start (C2).
3. surfaceclass.cpp:628/707 (C3).
4. GameMemory.cpp MEM_BOUND_ALIGNMENT 16 on `_WIN64`, plus a static_assert on the header size (C4).
5. thread.h:94 to `uintptr_t` (C5).
6. Except.cpp, debug_*.cpp and StackDump.cpp: x64 port or `_M_IX86` guards (C6).
7. C7 clean-ups.
8. Optional: static_assert in BitFlagsIO.h for D2.

The frozen code needs no x64 change for pointer size. The frozen changes that are needed (wwmath.h, setFPMode) are floating-point items from the inventory.
