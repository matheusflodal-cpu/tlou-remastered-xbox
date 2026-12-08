# TLOU Xbox bring-up

Experimental branch based on ravencaio/tlou-remastered-pc (CUSA00552 update 1.11).
No game files are included. The desktop runtime remains unchanged.

## Diagnostic host

The CoreApplication host queries the app memory budget, attempts D3D12 device creation and writes probe.log in LocalState after activation. No guest loader or Vulkan driver yet. The unpackaged x64 executable compiled and linked on Windows CI run 47933090612 (SDK 10.0.26100.0). This is not a playable build.

On Windows with Visual Studio 2022 C++ UWP tooling and a Windows 10 SDK:
```powershell
cmake -S xbox -B out/xbox-probe -G "Visual Studio 17 2022" -A x64 "-DCMAKE_SYSTEM_NAME=WindowsStore" "-DCMAKE_SYSTEM_VERSION=10.0"
cmake --build out/xbox-probe --config Release
./xbox/scripts/package-probe.ps1 -Exe out/xbox-probe/Release/tlou_uwp_probe.exe -Out out/xbox-package
```

Packaging uses MakeAppx and a fresh self-signed test certificate; the public certificate is exported with the APPX, never the private key. CI verifies with SignTool using temporary trust in the disposable hosted runner's LocalMachine Root store, then removes that specific certificate. Local builds do not automatically change root trust or perform trust verification. The package identity is separate from the game and the VCLibs dependency is bundled if present. CI run 47943212179 compiled, packed and signed the APPX, but timed out before trust verification and package upload. A native confirmation dialog during CurrentUser Root import is suspected, not proven. The next run tests a noninteractive CI-only verification path with explicit progress logging and a five-minute packaging timeout. This is only a diagnostic package, not a release. A new build uses a new signing certificate; in-place upgrades are not guaranteed. Use a trusted test device and only a certificate from a verified build. No console installation or activation has been verified.

## Next milestones

1. Validate packaging and, when a console is available, check activation and LocalState/probe.log in Dev Mode with App type Game.
2. Validate executable guest memory and System V ABI using clang-cl.
3. Compare gow3_pc/src runtime interfaces against Cosmo/gow3_xbox; preserve TLOU-specific red-zone, memory, input and rendering fixes.
4. Integrate Cosmo's UWP Dozen and test required Vulkan features before connecting the renderer.
5. Test owned 1.11 game data, 720p, real 30 FPS cap, cold/warm shader caches and memory budget on Series S.

References (no upstream code copied in this milestone):
- https://github.com/Cosmo/gow3_xbox/tree/xbox-on-upstream-2026-10-20-9749bd5/xbox
- https://github.com/Cosmo/mesa_ai_slop_version/tree/dozen-update
- https://github.com/ravencaio/tlou-remastered-pc

No benchmark or successful console execution is claimed.
