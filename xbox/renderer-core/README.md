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
