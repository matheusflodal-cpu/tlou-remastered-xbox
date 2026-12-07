# TLOU Xbox bring-up

Experimental branch based on ravencaio/tlou-remastered-pc (CUSA00552 update 1.11).
No game files are included. The desktop runtime remains unchanged.

## Milestone 0: compile/link probe

This is a WindowsStore-targeted D3D12 link probe, not an installable UWP app.
It has no activation host, manifest, signing, Vulkan driver, or guest loader.
It must not be advertised as a playable build.

On Windows with Visual Studio 2022 C++ UWP tooling and SDK 10.0.22621.0:
```powershell
cmake -S xbox -B out/xbox-probe -G "Visual Studio 17 2022" -A x64 -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0.22621.0
cmake --build out/xbox-probe --config Release
```

## Next milestones

1. Package a proper CoreApplication activation host with local logs.
2. Validate executable guest memory and System V ABI using clang-cl.
3. Compare gow3_pc/src runtime interfaces against Cosmo/gow3_xbox; preserve TLOU-specific red-zone, memory, input and rendering fixes.
4. Integrate Cosmo's UWP Dozen and test required Vulkan features before connecting the renderer.
5. Test owned 1.11 game data, 720p, real 30 FPS cap, cold/warm shader caches and memory budget on Series S.

References (no upstream code copied in this milestone):
- https://github.com/Cosmo/gow3_xbox/tree/xbox-on-upstream-2026-10-20-9749bd5/xbox
- https://github.com/Cosmo/mesa_ai_slop_version/tree/dozen-update
- https://github.com/ravencaio/tlou-remastered-pc

No benchmark or successful console execution is claimed.
