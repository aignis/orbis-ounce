# shadps4_shader (ME1 port copy)

shadPS4's GCN -> SPIR-V shader recompiler as a standalone static library, vendored as source.

## Provenance

- Copied from `C:\src\PS4Recomp\3rdparty\gcn-recompiler` (PS4Recomp commit `4516e7a`), the
  standalone extraction of shadPS4's `src/shader_recompiler` at shadPS4 commit `32021e4`.
  `../README.md` lists exactly which shadPS4 files were taken and every change PS4Recomp made
  (Xbyak SRT JIT replaced by a portable bytecode interpreter, guest-memory reader callback,
  asserts that throw, shims for shadPS4 infrastructure).
- Includes the local me1-sw2 patch of that tree: two `sizeof` tripwires in
  `src/api/gcn_shader_cache.cpp` are commented out for the Windows / MSVC-ABI build.
- Not copied: `build-me1/` (build output), the Objective-C++ Metal tools and tests (`*.mm`).
  No binaries are vendored.
- License: GPL-2.0-or-later (`../LICENSE`, shadPS4's text). The externals keep their own
  licenses: sirit + SPIRV-Headers (BSD-3 / MIT), fmt (MIT), magic_enum (MIT), Boost header
  subset (BSL-1.0).

## Build and test (Windows, LLVM clang + Ninja + Vulkan SDK)

    powershell -NoProfile -ExecutionPolicy Bypass -File third_party/shadps4_shader/me1/build_and_test.ps1

Builds `out/shadps4_shader-build/gcn_recompiler.lib` (SPIR-V only: `GCN_BUILD_MSL=OFF`,
`GCN_BUILD_TOOLS=OFF`), links `tools/framecap_gcn_probe.c` against it, compiles the VS/PS of the
draws in `out/gnm/frame.me1cap` (real captured ME1 shaders) and validates each module with
`spirv-val --target-env vulkan1.3`. `-SkipTest` builds only the library.

Not wired into the runtime yet.
