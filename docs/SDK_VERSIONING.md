# Adapting Affogato to Different `nnSdk` Versions

Affogato's defaults (`games/<slug>/lifter/sdklift_roots.txt`, `runtime/nvn_sdk.c`, `tools/agbuild/src/tables.rs`, and `tools/agbuild/src/nvn_procs.rs`) are calibrated against **nnSdk 13.3.2 (NVN API 55.12)**, with fallback support for older SDK 3.6.0 switch patterns in `tables.rs`. A game built with **nnSdk 7.3.2** (Luigi's Mansion 3) says `#define GAME_NNSDK 732` in its `project.h`, which gives `runtime/nvn_sdk.c` that version's layouts.

Because Switch titles ship with a wide range of `nnSdk` versions (from 1.x through 20.x+), porting a new game usually requires checking — and sometimes adapting — the SDK boundary described below.

---

## 1. Identify Your Game's `nnSdk` and NVN Versions

After converting your dump's ExeFS NSOs (`agbuild nso2elf` or `agbuild setup` through the `convert` step), inspect `targets/exefs/sdk.elf`:

```sh
strings targets/exefs/sdk.elf | grep -E 'SDK_nnSdk|SDK_NVN|SDK_movie'
```

Look for strings of the form:
- `SDK MW+Nintendo+NintendoSDK_nnSdk-13_3_2` -> nnSdk **13.3.2**
- `SDK MW+Nintendo+NintendoSDK_NVN-...` -> NVN driver build

You can also list all NVN entry points discovered in your `sdk.elf`:

```sh
tools/agbuild/target/release/agbuild nvn-procs targets/exefs/sdk.elf
```

---

## 2. How the SDK Boundary Works in Affogato

Affogato does **not** run Horizon kernel emulation or lift the entire `sdk` NSO. Instead, it combines three mechanisms generated during `agbuild tables` (into `runtime/gen/`):

1. **Host `nn::*` shims (`runtime/nn*.c`, `runtime/os_threads.c`, `runtime/nvn_*.c`)**: Re-implementations of OS, filesystem, HID, audio, movie, C++ runtime, and NVN APIs in C.
2. **Extracted SDK tables (`tools/agbuild/src/tables.rs` & `nvn_procs.rs`)**: Dump-derived constants and addresses (`image_layout.h`, `imports_all.txt`, `sdkdata.c`, `nvn_devinfo.h`, `nvn_sdk_addrs.h`), compiled into `game.so`/`game.dll` via `runtime/ag_tables.c` so the prebuilt runtime stays dump-free.
3. **Selective SDK lifting (`tools/agbuild/src/sdklift.rs`)**: Lifts a small, curated set of pure or texture-layout SDK functions from `targets/exefs/sdk.elf` into `runtime/gen/sdklift_gen.c`, mapped at `SDK_BASE` (`0x7500000000`) by `runtime/sdklift_rt.c`.

When targeting a new `nnSdk` version, check each of the five layers below in order.

---

## 3. Layer-by-Layer Adaptation Checklist

### Layer 1: `agbuild tables` and `nvn_devinfo.h` (`tools/agbuild/src/tables.rs`)

`agbuild tables` reads `targets/exefs/main.elf` and `targets/exefs/sdk.elf` and generates:

| Output in `runtime/gen/` | What it extracts | What can differ across SDKs |
| --- | --- | --- |
| `image_layout.h` | ELF `PT_LOAD` / `DYNAMIC` offsets and required `main.elf` exports (`nninitStartup`, `nnMain`, `aligned_alloc`, `free`, `_ZdlPv`) | Some games omit or statically hide `aligned_alloc` / `free` / `_ZdlPv` in `.dynsym`. If `tables` fails with `main.elf exports no ...`, verify how your game exports its allocator or provide fallbacks in `tables.rs`. |
| `imports_all.txt` | Every undefined `.dynsym` symbol imported by `main.elf` | Driven purely by ELF `.dynsym`; version-agnostic. |
| `sdkdata.c` | Read-only data symbols matching `_ZN2nn4util*` and `_ZN2nn3hid6NpadId*` imported from `sdk.elf` | If your game imports additional data constants from `sdk.elf` (for example under another `nn::` namespace), extend the filter in `tables.rs`. |
| `nvn_devinfo.h` | Constant `nvnDeviceGetInteger` answers extracted by scanning the switch table in `sdk.elf` | **Version-sensitive.** See below. |

#### Adapting `nvnDeviceGetInteger` Extraction (`tables.rs` `devinfo()`)
- `tables.rs` tries two patterns:
  1. The SDK 3.6.0 offset pattern (`NVN_GETINT_ENTRY` / `NVN_GETINT`).
  2. A constant-based jump-table scan (`find_b3_getint()`) looking for an `adr`/`ldrb`/`br` jump table answering known Tegra X1 constants (`pname 4 -> 256`, `0xf -> 32`, `0x24 -> 1<<20`, `0x25 -> 4096`).
- If `agbuild tables` logs `nvn_devinfo: nvnDeviceGetInteger not found in this sdk: no fixed answers taken`:
  - The runtime falls back to `runtime/nvn_stub.c` (`g_devinfo`).
  - To extract your SDK's exact answers, locate `nvnDeviceGetInteger` with `agbuild nvn-procs targets/exefs/sdk.elf nvnDeviceGetInteger`, disassemble its switch table (e.g. in Ghidra), and update or extend the switch matcher in `tools/agbuild/src/tables.rs`.

---

### Layer 2: NVN Proc Table & GPU Model Discovery (`tools/agbuild/src/nvn_procs.rs`)

`nvn_procs::procs()` and `nvn_procs::gpu_model()` locate the following in `sdk.elf` without hardcoded addresses:
- **NVN proc table**: Searches for the `"\0DeviceGetInteger\0"` string, then scans nearby `adrp+add`, `adrp+ldr` (GOT), and `mov w23, #count - 1` instructions to recover the sorted name-offset table and function-pointer array.
- **Format table & count (`format_table`, `format_count`)**: Disassembles the start of `nvnTextureBuilderGetStorageAlignment` for the first `adrp+ldr` pointing at a relocated `0x30`-byte-stride format table.
- **Chip descriptor (`chip_descriptor`)**: Finds the relocated pointer to `"\0NVIDIA Tegra/Nintendo Switch\0"` with chip ID `0x12b` at `+0x10`.
- **Texture layout helper (`texture_layout`)**: Follows the first `BL` inside `nvnTextureBuilderGetStorageSize`.
- **C++ vtables (`vt_nvgpu_device`, `vt_hal_gm200`)**: Matches RTTI typeinfo strings `N8nvrm_gpu5nvgpu15NvRmNvgpuDeviceE` and `N8nvrm_gpu33NvRmGpu_HwHalFunctions_GM200_BaseE`.

If `agbuild nvn-procs` fails on a newer or older SDK:
1. Check whether `nvnDeviceGetProcAddress` uses a different register than `w23` for the binary-search upper bound (`0x52800017` in `nvn_procs.rs:69`).
2. Check whether the format table record stride changed from `0x30` (`FMT_REC` in `runtime/nvn_sdk.c` and `0x30` in `nvn_procs.rs:221`).
3. Verify the RTTI typeinfo names for `NvRmNvgpuDevice` and `NvRmGpu_HwHalFunctions_GM200_Base` in `strings targets/exefs/sdk.elf | grep NvRm`.

---

### Layer 3: Selective SDK Lifting (`games/<game>/lifter/sdklift_roots.txt` & `sdklift_install.txt`)

`sdklift` starts from the roots listed in `games/<game>/lifter/sdklift_roots.txt`, walks direct calls (`BL`) and relocated function-pointer tables inside `sdk.elf`, and emits lifted C into `runtime/gen/sdklift_gen.c` plus a summary in `runtime/gen/sdklift_report.txt`.

Supported directives in `sdklift_roots.txt`:
- `<mangled_symbol>` — lift an exported SDK function and its callees.
- `nvn <nvnName>` — resolve an NVN function by name via `nvn_procs::procs()` and lift it.
- `vmethod <typeinfo_name> <hex_offset> <label>` — resolve a virtual method from RTTI vtable + byte offset and lift it.
- `addr <hex_offset> [label]` — lift a function at a specific `sdk.elf` offset (last resort if no symbol/RTTI exists).
- `cut <mangled_symbol>` — stop recursion and route calls to the host runtime handler instead (critical for OS locks like `SdkMutexType::Lock/Unlock` that would otherwise issue `svcArbitrateLock`).
- `trap <mangled_symbol>` — emit a trap if a disallowed SDK path is reached.
- `lift <mangled_symbol>` — force lifting an SDK function even if the game imports a host handler for it.

`games/<game>/lifter/sdklift_install.txt` lists mangled import names whose **existing** host handler should be overridden with the lifted SDK version (imports with *no* host handler automatically bind to lifted SDK code via `register_sdklift_imports()` in `runtime/sdklift_rt.c`).

#### Adapting `sdklift_roots.txt` for a New SDK
1. Run `agbuild tables` and inspect `runtime/gen/sdklift_report.txt` for missing symbols, unresolved indirect calls, or unexpected `svc` instructions inside lifted code.
2. Check the `vmethod` byte offsets for `NvRmNvgpuDevice` (`+0x30` -> `get_hal`) and `NvRmGpu_HwHalFunctions_GM200_Base` (`+0x90`, `+0xa0`, `+0x120..0x170`). Virtual table layouts can shift between major NVN driver branches — inspect `NvRmGpuDeviceChooseKind` in Ghidra to verify every vtable slot offset.
3. For any pure utility/heap/string/vibration functions your game imports from `sdk.elf` that the host runtime does not implement, add their mangled names from `runtime/gen/imports_all.txt` to `sdklift_roots.txt`.
4. Always keep OS synchronization primitives (`_ZN2nn2os12SdkMutexType4LockEv`, `UnlockEv`, etc.) marked `cut` so lifted SDK code never attempts raw Horizon SVCs.

---

### Layer 4: NVN Struct & Device Model Layouts (`runtime/nvn_sdk.c`)

`runtime/nvn_sdk.c` constructs minimal fake `NVNdevice`, `NVNtextureBuilder`, and `NVNtexture` structs in memory before calling into the lifted NVN texture-storage functions (`nvnTextureBuilderGetStorageSize`, `GetStorageAlignment`, `GetStorageClass`, `GetSparseTileLayout`, etc.).

The layouts of 13.3.2 (the default) and 7.3.2 are there, chosen by `GAME_NNSDK`; another version goes beside them in the same way.

**These struct offsets are the single most common source of breakage across NVN versions.** Compare the comments in `runtime/nvn_sdk.c` against your `sdk.elf`'s disassembly of `nvnDeviceInitialize`, `nvnTextureBuilderSet*`, and `nvnTextureInitialize`:

1. **`NVNdevice` (`build_model()` in `runtime/nvn_sdk.c`)**:
   - Big page size (`0x10000`): `+0xcc` in 13.3.2 (was `+0x80` in 3.6.0, `+0x90` in Smash's SDK).
   - GPU device object pointer (`NvRmNvgpuDevice*`): `+0x998` in 13.3.2.
   - Per-category compression flags / linear kind / compression-supported byte: `+0x1a10`, `+0x1a14`, `+0x1b30`, `+0x1b34` in 13.3.2.
   - `NvRmNvgpuDevice` -> HAL pointer offset: `+0xf0` in 13.3.2.
2. **`NVNtextureBuilder` (`real_builder()` in `runtime/nvn_sdk.c`)**:
   - Verify each field offset (`device`, `flags`, `target`, `width`, `height`, `depth`, `levels`, `format`, `samples`, `packaged layout`, `stride`, `glname`) against your SDK's `nvnTextureBuilderSet*` setters.
   - Note: In NVN 3.6.0 these fields sat 8 bytes lower (`device` at `+0` instead of `+8`) with `stride` and `glname` swapped.
3. **`NVNtexture` (`real_texture()` in `runtime/nvn_sdk.c`)**:
   - In NVN 13.3.2, `NVNtexture` is a packed bitfield record (`+0x18`, `+0x20`, `+0x28`) with the computed layout block written at `+0x48` (kind at `+0x59`, storage size at `+0x5a`). Older SDKs (like 3.6.0) copied the builder fields directly. Disassemble `nvnTextureInitialize` and `nvnTextureGetStorageSize` / `GetStorageClass` to verify.

---

### Layer 5: Host `nn::*` Shims, Struct Layouts, and Unregistered Imports

Once `agbuild tables`, `lift`, `compile`, and `link` succeed, run the game with diagnostics enabled to audit SDK symbol coverage:

1. **Check unregistered imports**:
   ```sh
   AG_DUMP_UNREG=1 ./build/<slug>-game targets/exefs/main.elf
   ```
   Any symbol `main.elf` imports that is neither handled in `runtime/` nor lifted via `sdklift` will be listed. Implement needed services in `runtime/` (or your game's `games/<game>/runtime/`) or add pure functions to `sdklift_roots.txt`.
2. **Verify OS synchronization & thread struct layouts**:
   - Across major `nnSdk` generations (notably pre-9.x vs. 9.x+ vs. 16.x+), internal fields inside `nn::os::MutexType`, `RecursiveMutexType`, `ConditionVariableType`, `EventType`, `SemaphoreType`, `ThreadType`, and `FiberType` can shift offsets or grow in size.
   - Check `runtime/os_threads.c` and `runtime/nnsdk.c` if threads deadlock, corrupt neighboring fields, or assert on mutex/event state bytes.
3. **Check `subsdk*` modules**:
   - Some titles split middleware (such as `movie` / multimedia libraries or custom engines) into `subsdk0`, `subsdk1`, etc. Ensure `games/<game>/agbuild/mod.rs` lists every required ExeFS module in `EXEFS` / `REQUIRED` and verify how its symbols link against `main.elf`.
4. **Run built-in runtime self-tests**:
   ```sh
   AG_CXXRT_SELFTEST=1 ./build/<slug>-game targets/exefs/main.elf
   AG_SDK_SELFTEST=1   ./build/<slug>-game targets/exefs/main.elf
   ```
   Verify that C++ exception handling (`nncxxrt.c` / `nnunwind.c`), TLS, and core SDK shims pass before debugging game-level crashes.

---

## 4. Quick Triage Table

| Symptom | Most Likely SDK-Version Cause | Where to Look |
| --- | --- | --- |
| `agbuild tables` fails: `no NVN proc table found` | `nvnDeviceGetProcAddress` codegen changed | `tools/agbuild/src/nvn_procs.rs` (`procs()`) |
| `agbuild tables` fails: `NVN format table or Tegra X1 descriptor not found` | Format table load sequence or stride changed | `tools/agbuild/src/nvn_procs.rs` (`gpu_model()`) |
| `agbuild tables` warns: `nvnDeviceGetInteger not found` | Switch jump-table encoding changed | `tools/agbuild/src/tables.rs` (`devinfo()`, `find_b3_getint()`) |
| Crash/trap inside `sdk_dispatch` during texture creation | `NVNdevice`, `NVNtextureBuilder`, `NVNtexture`, or HAL vtable offsets differ | `runtime/nvn_sdk.c`, `games/<game>/lifter/sdklift_roots.txt` |
| Unresolved symbol crash at boot | New `nn::*` or `libc++` import in `main.elf` | `runtime/gen/imports_all.txt`, `AG_DUMP_UNREG=1`, `sdklift_roots.txt` |
| Deadlock or memory corruption around locks/events | `nn::os::*Type` struct layout changed in newer/older nnSdk | `runtime/os_threads.c`, `runtime/nnsdk.c` |
