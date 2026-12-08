# Original renderer integration gate

Physical probe v44 (#59) passed D32 and D32S8, stencil increment/rejection,
all 921600 pixels and presentation on Xbox Series S. This directory starts a
separate compile-only gate for 23 original renderer translation units: register
and format conversion, image metadata, Vulkan device, pipelines, scheduler,
synchronization, and persistent cache. Uses the original TLOU source, not the
Cosmo renderer; Vulkan-Headers, VMA and SDL revisions follow Cosmo's known
UWP build pins. No game data, no new appx, no claim of linked or tested renderer.
The existing probe and compiler builds retain their independent dependency pins.

Next gates: resolve actual compile errors, link original device/scheduler against
the packaged ICD (rather than desktop Vulkan loader), enforce optional features
(BDA/sparse unavailable) and validated mutable depth format, then real renderer
draw path and guest memory/PM4 bridge. The original shader archive and its
physical tests remain the baseline; full buffer/texture caches, rasterizer,
presentation and HLE integration are still pending.

CI #1 (48183548838) configured successfully but failed compiling cache_storage.cpp (missing miniz.h) and blob_pack.cpp (desktop-only CreateFileW / WIN32_MEMORY_RANGE_ENTRY). Fix: fetch exact original miniz gitlink 2948eebafc5b9f1c69bebed80333e403a09bd62d, build its static library through its own CMake (generated miniz_export.h), and use CreateFile2/CreateFileMappingFromApp/MapViewOfFileFromApp for UWP read-only pack mappings. Only optional desktop prefetch hint is omitted on UWP; pack validation/index/hash semantics and desktop paths preserved. Compile verification pending; no physical cache pack test or renderer link yet.

CI #2 (48184293682) succeeded: 23 original renderer translation units and miniz static archive compiled, tlou_renderer_core.lib generated. Next compile gate adds the 24th unit vk_platform.cpp. UWP CreateInstance now initializes the original Vulkan-Hpp dispatcher from the packaged vulkan_dzn.dll ICD, negotiates interface version 5, creates a headless Vulkan 1.2 instance without desktop layers, and retains the library for process lifetime. Desktop path is unchanged. This is compile-only: the original logical-device path still assumes Vulkan 1.3 and desktop-required features and is not ready to execute. Need adapt device feature negotiation, allocator and descriptor fallbacks before linking and testing on Xbox.

CI #3 (48185079791) succeeded: 24 original renderer units including the packaged ICD loader. Next gate adapts original Instance::CreateDevice for UWP with Vulkan 1.2, required KHR dynamic rendering/synchronization2/external memory Win32, queried shader/timeline features, one graphics+compute queue, no sparse or BDA, optional copy commands2 and memory budget, core-to-KHR dispatch aliases, and VMA without BDA. Desktop device path retained. Legacy format flags are preserved and desktop tooling skipped. This conservative initialization is not a complete renderer feature policy: descriptor fallback, memory budget integration, optional features and all draw paths still need verification. Compile-only, not yet linked or physically tested.

CI #5 (48186605722) succeeded: all 24 original renderer units compiled after fixing the headless Win32 extension name. Next gate uses the existing conventional DescriptorHeap path (push descriptor maximum remains zero), omits UPDATE_AFTER_BIND pool flag on UWP, preserves timeline-based retirement, and conditionally queries/enables EXT_robustness2/nullDescriptor. Null resources are rejected explicitly before descriptor updates when unsupported; no type-incorrect dummy substitution. Typed fallback and physical descriptor/scheduler validation remain pending. No new package is required for this compile-only gate.

CI #6 (48187340052) succeeded: conventional descriptor compatibility changes compile with the original renderer archive; probe regression build #63 also compiled. Next gate links a separate executable using the actual original headless Instance and VMA with the same UWP flags, WindowsApp import library, and function-level dead-code elimination. The test contains a mapped-buffer allocation/flush check for later packaged execution. Only test-local log/assert support and the empty image-reaper hook (no images/cache instantiated) are supplied; unexpected GPU memory diagnostics abort. No scheduler, texture cache or rasterizer execution is claimed. CI does not run the executable or package it. Link verification pending.

CI #7 (48188451518) compiled the renderer archive and device test object, then failed executable linking with 14 unresolved NumberUtils conversion symbols. Add the original common/number_utils.cpp to the renderer archive; the existing half include path supplies its dependency. No substitute implementations and no changes to runtime behavior. Link verification pending.

CI #8 (48189034571) passed the original Instance/VMA executable link after NumberUtils was added; probe #64 also compiled. v45 packages the same original device/VMA test as a C ABI archive inside the UWP probe, following successful v44 graphics regressions. The test reuses the original GCN diagnostic logger via a scoped thread-local sink, uses the renderer's independent pinned Vulkan headers, and checks original headless device creation and a mapped 4 KiB VMA buffer allocation/flush. Diagnostic image reaper hook remains empty because no texture cache or images are created in this test. No full scheduler, rasterizer or game loaded. APPX build and physical validation pending.

Physical probe #65 v45 passed all prior diagnostics and the original Vulkan Instance/VMA initialization on Dozen 26.2.99 / Vulkan 1.2.363, integrated hardware GPU, mapped 4 KiB allocation/flush. Driver has no null descriptors; format warnings include StorageReadWithoutFormat and D16S8 attachment support. Next CI gate links the original Scheduler, Semaphore, CommandPool, GPU profiler and Gow3Copy implementation. The hosted-only executable now records two distinct 4096-byte GPU fills, waits using the original scheduler timeline, invalidates the VMA allocation and verifies every dword. CPU stack-sampling profiler is disabled only on UWP (desktop APIs), and hosted-only thread-name/absent rasterizer diagnostic hooks are scoped to the test. Packaged v45 entry remains unchanged; the scheduler test is not executed by CI and is not yet packaged. Link verification pending.
