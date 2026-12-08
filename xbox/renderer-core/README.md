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
