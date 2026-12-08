# TLOU Xbox bring-up

Experimental branch based on ravencaio/tlou-remastered-pc (CUSA00552 update 1.11).
No game files are included. The desktop runtime remains unchanged.

## Diagnostic host

The CoreApplication host queries the app memory budget, attempts D3D12 device creation and writes and flushes probe.log checkpoints in LocalState starting before CoreApplication activation. No guest loader or Vulkan driver yet. The unpackaged x64 executable compiled and linked on Windows CI run 47933090612 (SDK 10.0.26100.0). This is not a playable build.

On Windows from a VS 2022 x64 developer prompt with C++ UWP tooling, clang-cl and a Windows SDK:
```powershell
cmake -S xbox -B out/xbox-probe -G "Visual Studio 17 2022" -A x64 "-DCMAKE_SYSTEM_NAME=WindowsStore" "-DCMAKE_SYSTEM_VERSION=10.0"
cmake --build out/xbox-probe --config Release
./xbox/scripts/package-probe.ps1 -Exe out/xbox-probe/Release/tlou_uwp_probe.exe -Out out/xbox-package
```

Packaging uses MakeAppx and a fresh self-signed test certificate; the public certificate is exported with the APPX, never the private key. CI verifies with SignTool using temporary trust in the disposable hosted runner's LocalMachine Root store, then removes that specific certificate. Local builds do not automatically change root trust or perform trust verification. The package identity is separate from the game and the VCLibs dependency is bundled if present. CI run 48074487903 successfully compiled, packed, signed, verified and uploaded diagnostic version 1.0.1.0 (commit 2cb2a1c). This is only a diagnostic package, not a release. A new build uses a new signing certificate; in-place upgrades are not guaranteed. Use a trusted test device and only a certificate from a verified build.

## Verified console results (2026-12-08)

User-tested on Xbox Series S in Dev Mode, App type Game:
- Build #9: activation, worker, memory query and D3D12 device creation passed; app memory limit 5120 MiB.
- Build #10 (1.0.1.0): same results plus VirtualAllocFromApp, RW-to-RX VirtualProtectFromApp and a synthetic x64 function returning 42. Final checkpoint: Diagnostics: PASS.
- Build #12: original CPU feature check plus synthetic integer, floating-point and callback System V ABI passed on the console.
- Build #13: fixed guest placeholders at 64 GiB, 16 KiB splits, live aliases, 4 KiB protection and remap preservation passed on the console.
- Build #14: the UWP low-address allocator for loader images, stacks and trampolines passed on the console.
- Build #15: the original reader-preferring region lock passed with a queued writer and nested read on the console.
- Build #17 (CI run 48081379802): actual TLOU direct/flexible memory API tests, 4608 MiB guest report, lazy commit, backing copies, aliases, protected writes, remap, zero-on-reuse, and controlled 16 KiB disk page-out/page-in all passed on Xbox Series S. Initial host memory usage 4 MiB, OS limit 5120 MiB. The full game and automatic paging were not exercised.
- Build #20 (CI run 48084456036): native MSVC scoped SEH recovered a first-touch page fault and a swapped-page fault, and the partial flexible unmap/sparse backing copy passed on the Series S. All previous diagnostics also passed.
- Build #21 (CI run 48085300376): a synthetic clang-cl System V guest call crossed the native MSVC SEH boundary, resolved a first-touch fault and pinned the guest-touched page. All previous diagnostics passed.
- These are bounded diagnostic results, not full guest loader, graphics presentation or game compatibility.

## Next milestones

1. Integrate the actual guest image/stack low-address allocator (UWP implementation in platform/low_map.c, selected by TLOU_UWP in runtime_memory.c); then the direct/flexible memory backend and guest loader. The low-address allocator passed build #14 and the direct/flexible memory component passed build #17; the complete guest loader is not yet linked.
2. Measure committed memory and distinguish virtual reservations from physical budget; preserve TLOU-specific behavior.
3. Compare gow3_pc/src runtime interfaces against Cosmo/gow3_xbox; preserve TLOU-specific red-zone, memory, input and rendering fixes.
4. Integrate Cosmo's UWP Dozen and test required Vulkan features before connecting the renderer.
5. Test owned 1.11 game data, 720p, real 30 FPS cap, cold/warm shader caches and memory budget on Series S.

References (guest_memory.inc and guest_swap.inc adapted from the pinned GPL-2.0 Cosmo source, with attribution in those files):
- https://github.com/Cosmo/gow3_xbox/tree/xbox-on-upstream-2026-10-20-9749bd5/xbox
- https://github.com/Cosmo/mesa_ai_slop_version/tree/dozen-update
- https://github.com/ravencaio/tlou-remastered-pc

No gameplay, rendering benchmark, or successful execution of game code is claimed.

## UWP paging integration notes

Reference: Cosmo/gow3_xbox commit fe8c66ed3a9bf151557c8f0af57009bdc955b042, xbox/platform/guest_memory.inc and guest_swap.inc. Keep the TLOU VMA table, direct/flexible allocator semantics, reader-preference lock, timing hooks and GPU backing APIs. The reference UWP backend does not expose the TLOU-specific read_backing/copy_backing contract; these operations must avoid guest/GPU page faults, preserve protections and read valid data from committed, aliased, saved and swapped pages. Do not replace them with raw guest pointer reads. Keep the reported retail direct memory size (4608 MiB) distinct from the internal pool (5056 MiB default) and from the OS memory limit.

platform/pager_host.cpp provides a no-throw C boundary for app memory usage/limit, MTA initialization and a package-local swap path. A zero return is a failure, not a valid budget; the pager must not start on failure. Build #17 opened and closed the temporary swap file for a controlled one-page test. Automatic pressure paging remains disabled. Scoped MSVC SEH and sparse backing copies passed on build #20. The next milestone exercises a System V guest call crossing into the MSVC fault boundary and guest-code pinning. A process-wide handler and full loader are still pending. Do not infer performance from the current diagnostics.

The prepared-image header parser is now shared by the original loader and the UWP diagnostic (G3PROBE1–5). Tests use synthetic bytes only. Full module tables, relocations, image loading, red-zone rewriting, guest entry and graphics are not yet integrated in UWP.

The original loader and Xbox diagnostic now share module/TLS metadata, segment, import-name and relocation table parsing, and initial relocation value/write helpers. The UWP diagnostic builds a synthetic G3PROBE2 image, maps it through the low-address allocator, applies three relocation kinds and attempts an RX native entry returning 42. Real import resolution, module initializers, red-zone handling and owned game data loading are not yet integrated. The desktop loader refactor requires regression testing.

Build #23 compiled and signed successfully (CI run 48087091574); synthetic prepared-image execution has not yet been tested on Xbox. The next diagnostic adds G3PROBE5 linked metadata and calls the real memory direct-size export plus a synthetic linked native export through shared relocation resolution. Unsupported imports retain trap addresses and are not executed. This is not full import resolution or TLS initialization.

Build #24 compiled successfully (CI run 48087882836). Added the original red_zone.c to the UWP target and a memory-buffer entry point sharing its section validator. The synthetic red-zone test checks the original SHA-256 matcher, malformed-table rejection, changed-byte group skip, patch application, stub lookup, and native execution of a stack-adjusted stub. No actual TLOU red-zone table or code is included. A desktop loader refactor regression (undefined native binding count) was fixed, but the complete desktop build still needs validation.

Build #25 passed compilation and packaging (CI run 48088775386). Shared the original static TLS/TCB layout, lazy linked-module TLS and Windows GS-relative TCB load rewrite between the desktop runtime and Xbox diagnostic. The new test executes a rewritten synthetic TCB load on two native host threads, checks initial data, zero-fill and distinct values. The full ScePthread runtime, guest thread create/join/exit, module initialization and desktop regression testing remain pending.

Build #26 compiled and signed (CI run 48089634327). Original runtime_thread.c is now compiled for UWP with native SRWLOCK and CreateThread/WaitForSingleObject/CloseHandle branches, and the original non-unwinding Win64 jump bridge. The new test calls original thread NIDs to create/join returning and explicitly exiting guest threads, checking per-thread errno and duplicate join rejection. Guest key cleanup is a diagnostic-only stub (no keys registered); actual key destructors, full guest exception dispatch, scheduler tuning and gameplay are not validated. Mesa reference build uses vulkan_dzn.dll, dxil.dll and pinned dependency/license inputs; graphics integration remains pending.

Build #28 passed compilation and packaging (CI run 48090948795). The optional Dozen probe follows Cosmo's pinned UWP present_bridge.cpp direct ICD loading, with Vulkan-Headers v1.3.296 pinned to 29f979ee5aa58b7b005f805ea8df7a855c39ff37. It enumerates hardware devices, logs feature support, and creates a graphics queue. The normal CI package contains no driver; a trusted x64 UWP Dozen payload can be passed explicitly using package-probe.ps1 -DozenPayload <directory> with vulkan_dzn.dll, dxil.dll and ThirdParty license files. The Mesa fork branch dozen-update was inspected at 82804960ac7919b24dbf27d1cec2b4d637573731; a matching downloadable UWP binary has not been verified. No graphics success is claimed from compilation alone. Shared D3D12 image presentation and actual renderer integration remain pending.

Build #29 passed CI (48091590057) without a driver. The next CI downloads Cosmo/gow3_xbox alpha-1.0.26299.2139, pins its published SHA-256, extracts only the x64 vulkan_dzn.dll, dxil.dll and four required license files from the main APPX, and records per-DLL SHA256 plus origin in ThirdParty/Dozen-source.json. The launcher release identifies its own source commit, but the exact Mesa binary commit is not established; this must not be represented as a build from the current dozen-update HEAD. No launcher executable, game data, certificates or dependency APPX is imported. The next build requires successful extraction and packaging before console testing.

Physical console validation of build #30 (v19): all CPU, ABI, memory, prepared-image, linked import, red-zone, TLS and original thread diagnostics passed. Dozen initialized Microsoft Direct3D12 (SraKmd_arden), Vulkan 1.2.363; BDA=0, sparse=0, robust=1, dynamic=1, sync2=1. The next diagnostic creates a real 1280x720 RGBA8 image, clears it through a Vulkan command buffer, copies into a host-visible buffer, waits on a bounded fence, and checks all 921600 pixels. It is an offscreen transfer test, not a shader, swapchain, renderer or FPS test. No driver version change.

Build #31 physical v20 passed all previous tests plus real 1280x720 Vulkan clear, fence completion and full 921600-pixel readback. Build #32 retains that test, then uses a second exportable image, VK_KHR_external_memory_win32, dedicated D3D12-resource allocation, external queue-family release, matching adapter LUID, OpenSharedHandle and a CoreWindow swapchain, following Cosmo's pinned present_bridge.cpp. The native swapchain remains alive for the single-frame diagnostic. This is not continuous presentation, game rendering or a performance benchmark; repeated acquire/release and shader/pipeline work remain pending. Driver binary unchanged.

Physical build #32 v21 passed both readbacks, matching adapter LUID, shared D3D12 resource, 720p CoreWindow swapchain and Present. The next test uses two original synthetic GLSL shaders, a SHA256-pinned glslang 16.5.0 host compiler, Vulkan dynamic rendering, graphics PSO and vkCmdDraw. It retains the non-shader readback, then validates the shared output (blue left half, green right half) across all pixels before presenting. No game shaders, continuous rendering, persistent shader cache or FPS benchmark yet.

Physical build #33 v22 passed shader module creation, graphics PSO, dynamic rendering and vkCmdDraw, all-pixel blue/green readback, and CoreWindow presentation. Build #34 adds a bounded 16 MiB diagnostic pipeline cache in LocalState with Vulkan header/vendor/device/UUID and driver-version checks, outer size/checksum, fallback to empty cache, exported data roundtrip verification, and measured PSO creation time. Direct writes are deliberately diagnostic-only; interrupted files are rejected, but production needs atomic replacement. A header-only cache or successful reload does not prove a driver cache hit or improved gameplay. To check persistence, launch twice without uninstalling and save both logs. No game shaders or renderer integration yet.

Physical build #34 v23: persistent cache exported and reloaded 5480 bytes, PSO creation 19.224 ms on first launch and 16.707 ms on second; all graphics tests passed. Two samples do not establish a cache hit or gameplay benefit. Next build compiles the actual unchanged renderer fs_tri.vert and buffer_multi_copy.comp (original renderer source) with the pinned host tool and executes both: graphics draw/pixel check and compute PSO with three storage-buffer descriptors, push constants, four workgroups for three regions, 147 copied and 109 untouched dwords checked. This is the first original renderer shader integration, not the full renderer library or a guest shader translation test. Original CMake needs a separate UWP toolchain/dependency path and the renderer's Vulkan 1.3/desktop swapchain requirements must be adapted rather than globally disabled. Preserve TLOU-specific shaders and rendering code. Do not substitute Cosmo's complete renderer.

Build #35 physical v24 passed original buffer_multi_copy.comp compute pipeline and dispatch (147 copied dwords, 109 untouched), original fs_tri.vert and 720p shader draw/readback/presentation. New cache payload 5132 bytes; first PSO creation 19.264 ms. Build #36 adds original C++ GCN decoder, format tables, instruction helpers and IR type implementation to the UWP host as a clang-cl static library. Pinned fmt follows Cosmo's dependency manifest; magic_enum follows this repository's gitlink. The diagnostic decodes synthetic S_ADD_U32/S_BRANCH/S_ENDPGM and checks branch target, operand metadata and IR type compatibility. A diagnostic-only log sink and throwing assertion handler are not intended for production renderer linkage. No game shader compilation or full backend yet. CI now triggers when original renderer source changes.

Physical build #36 v25 passed original GCN decoder and IR checks and all previous graphics diagnostics. Build #37 adds the original control_flow_graph.cpp, Boost 1.88.0 headers using the adapted Cosmo fetch script (release-tag pinned, not per-module content hashes), and original vendored Sirit assembler. A synthetic branch diamond checks both branch destinations, merge predecessor count, exit block and DOT output. The Sirit module constructs a blue fragment shader in memory; Dozen must create the pipeline and reproduce the same checked blue/green framebuffer. This validates CFG and SPIR-V assembly separately, not TranslateProgram/EmitSPIRV end-to-end. The full translator and renderer remain pending.

Physical build #37 v26 passed original CFG, original Sirit runtime assembly, all-pixel graphics readback and presentation; cache 5116 bytes, PSO creation 17.845 ms. Build #38 extends the linked original compiler library with IR values, instructions, block management, emitter, dominators, post-order traversal and constant propagation. The diagnostic creates a synthetic diamond CFG, validates dominators/frontiers and folds 19+23+213 into 255; that optimized value drives the blue fragment output assembled by Sirit. The original full GCN TranslateProgram and EmitSPIRV backend remain unlinked. This is an IR-to-test-output bridge, not a replacement shader translator or evidence of game rendering.
