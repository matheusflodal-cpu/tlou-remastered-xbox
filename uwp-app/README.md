# The Last of Us Remastered — UWP (Xbox Developer Mode)

A UWP version of [ravencaio/tlou-remastered-pc](https://github.com/ravencaio/tlou-remastered-pc)
(GPL-2.0), which runs the PS4 game's own x86-64 code with a runtime that supplies the PS4
libraries and a Vulkan renderer (shadPS4's video core). **No game files are included**: you need
your own dump of CUSA00552 and its update 1.11.

**Status: experimental, untested on a console.** The app, its launcher and the runtime DLL are
built by GitHub Actions; whether the game starts on an Xbox depends on the limits below.

## What changed for UWP

| PC version | UWP version |
| --- | --- |
| `TLOU Launcher.exe` / `tlou_launcher.pyw` | The app's own launcher (controller-driven): game folder, motion blur, align contact shadows, background shaders, draw pipeline, frame statistics, Vulkan driver |
| `TLOU Game.exe` / `run_game.py` | **Play** in the app (or Menu on the controller) |
| Copying the game by hand | **Setup-TLOU-Xbox.cmd** on the PC + **Receive files over Wi-Fi** in the app, or a USB drive |
| `gow3-probe.exe`, started by `probe_tlou.py` | `gow3-runtime.dll`, loaded and run inside the app (`gow3_uwp_run`) |
| Python preparation at every start | **Done by the app itself, in C++** (`prep/`), the first time you choose Play: no Python, no PC step |
| SDL3 window, gamepad, keyboard, audio | The app's CoreWindow, Windows.Gaming.Input, CoreWindow keys and XAudio2, behind an SDL3 stand-in (`gow3_pc/uwp/sdl`) |
| `VirtualAlloc`, `MapViewOfFile3`, … | The `*FromApp` versions (the `codeGeneration` capability allows executable pages) |
| Restart from the in-game menu | Not possible in an app: close the app and start it again |

This repository is a copy of upstream commit `fdaaccaf` with these changes made in place (the new
code is in `gow3_pc/uwp/` and `uwp-app/`; the edits to existing files are marked `GOW3_UWP`).

## Install

1. Put the console in Developer Mode and open Xbox Device Portal.
2. From the release (or the `tlou-uwp-package` artifact of a workflow run, under Actions), install the `.msix` with the
   dependency `.appx` files (Microsoft.VCLibs x64).
3. In Dev Home, set the app's type to **Game** (games get far more memory and GPU than apps; the
   runtime needs about 6 GB).

## Get the game onto the console

You need your own PS4 dump: the base game CUSA00552 and its update 1.11 (any folder names). The
Steam game, *The Last of Us Part I*, is a different game and cannot be used. Only the raw dump
goes to the console: **the app prepares it there by itself** (see *Preparation on the console*).

- **Wi-Fi, no PC tools:** on the Xbox, start the app and turn on **Receive files over Wi-Fi**: the
  TV shows an address (`http://192.168.…:8077`) and a six-digit code. Open the address in a PC
  browser, enter the code and pick the two folders (game and update).
- **Wi-Fi or USB, one click:** unzip `tlou-uwp-stage-kit-….zip` on a Windows PC with Python 3.10+
  and double-click **`Setup-TLOU-Xbox.cmd`**. It finds the game and the update on your drives by
  their `param.sfo` (or ask it with `--game` / `--update`), then sends them to the Xbox (enter the
  address and code) or copies them to a USB drive as `<drive>:\TLOU\CUSA00552` and `CUSA00552-patch`.
  Interrupted? Run it again: files already on the console are skipped, a half-sent file continues.
- **USB by hand:** copy the two folders to `<drive>:\TLOU\CUSA00552` and `<drive>:\TLOU\CUSA00552-patch`.

Files sent over Wi-Fi go to the app's own storage (`LocalState\TLOU`); the launcher looks there
and on every drive. The launcher's **file check** reads each `param.sfo` and tells you if the game
or the update version do not match; Play waits until they do.

## Preparation on the console

The PS4 executable cannot run as it is: it is unpacked from its SELF file, linked with the game's
own `libc.prx` and `libSceFios2.prx`, given its fixes and patches, and the instructions that use
the stack's red zone are moved so Windows exceptions cannot overwrite it. On the PC version Python
scripts do this at every start. Here **the app does it, in C++** (`prep/`, a port of those scripts:
`prepare.py`, `link_modules.py`, `content_profile.py`, `red_zone_table.py` on Zydis instead of
iced-x86, and `probe_tlou.py`'s patches), the way the Spider launcher keeps everything inside its app:

- The first **Play** prepares the game (a minute or so; the launcher shows each step), then starts it.
- The result is kept in `LocalState\prepared` and reused while the game files stay the same; new
  files (another update, another drive) are prepared again. **Prepare the game** in the menu
  redoes it on demand.
- The tests (`prep/tests`, run by the *C++ preparation tests* workflow) check that the C++ port
  writes the same files byte for byte as the Python scripts, and the same red-zone table as
  `red_zone_table.py` on iced-x86, including on real system libraries (13,000+ protected instructions).
- `tlou-prep.exe` in the release is the same preparation as a PC command line tool
  (`tlou-prep --game <CUSA00552> --out <folder>`), and `Setup-TLOU-Xbox.cmd --pc-prepare` still
  prepares with Python and sends a `stage` folder, which the app uses when it has not prepared one.

## Play

Start the app. The launcher shows which parts it found. **Play** starts the game. Saves,
settings (`tlou.ini`), the shader cache and `boot.log` are in the app's `LocalState` folder
(Device Portal → File explorer); after the game stops, the launcher shows the end of `boot.log`.

## Known limits

- **Rendering on Xbox (experimental).** The game draws with Vulkan, and the console has no Vulkan
  driver. The package carries Mesa's **Dozen** (`vulkan_dzn.dll`, Vulkan on Direct3D 12) in its Xbox
  UWP build from [rodrigoandrigo/Shadps4-UWP](https://github.com/rodrigoandrigo/Shadps4-UWP)
  (`externals/mesa-uwp`, Mesa 26.2.2 with UWP hooks; already rendering shadPS4 on consoles), built by
  the workflow. The driver hands its swapchain to the app, which shows it with Windows.UI.Composition.
  `dxil.dll` (DirectX Shader Compiler) signs the shaders. Untested with this game on a console:
  `boot.log` and `app.log` say what failed.
- **Stuck screen?** Hold **View + Menu for 3 seconds**: the app quits, and its next start shows the end
  of `boot.log` on the TV.
- **Memory.** The PC port needs about 6 GB; Developer Mode games get about 5 GiB. Expect the game to
  run out of memory until its settings are reduced for the console.
- **Write+execute memory.** If the console refuses pages that are writable and executable at
  once, the runtime falls back to execute-read and says so in `boot.log`.
- **DLLs the console may not have.** `runtime-imports.txt` in the release lists what each packaged
  DLL imports from the system. If the app reports error 126 when you press Play, one of those is
  missing on the console.
- No mouse, no touchpad; keyboard input works when a keyboard is connected.

## If nothing happens

The app writes `app.log` (each start, each step, what failed) and the game writes `boot.log`,
both in its `LocalState` folder: Device Portal → File explorer → LocalAppData → the app → LocalState.
When the game stops with an error the app closes; the next start shows the end of `boot.log`.

## Build it yourself

The workflow `.github/workflows/build-tlou-uwp.yml` does all of it on `windows-2022` at every push to `main`:

1. `gow3-runtime.dll`: MSYS2 CLANG64 with the packages in the port's
   `gow3_pc/packaging/windows/README.md` (no SDL3), then
   `cmake -S gpu -B out/gpu -G Ninja -DGOW3_UWP=ON && ninja -C out/gpu gow3-runtime` in `gow3_pc`.
2. The app: `cmake -S uwp-app -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_SYSTEM_NAME=WindowsStore
   -DCMAKE_SYSTEM_VERSION=10.0 -DGOW3_UWP_INCLUDE=<port>/gow3_pc/uwp -DGOW3_RUNTIME_DIR=<runtime DLLs>`,
   then `msbuild` with a certificate whose subject is `CN=TLOU-UWP`.

Not affiliated with Sony Interactive Entertainment, Naughty Dog or Microsoft.


## Lighter textures

The lighter texture copy (`uwp-app/src/Textures.cpp`) is adapted from [XStation UWP](https://github.com/BBCPrince/XStation-UWP) by BBCPrince (GPL-2.0-or-later).

Image views kept as Direct3D descriptors follow [Cosmo's Mesa fork](https://github.com/Cosmo/mesa_ai_slop_version) (dozen-perf, MIT), and textures that give way to a new one follow [gow3_xbox](https://github.com/Cosmo/gow3_xbox) (GPL-2.0), both by Devran Cosmo Uenal. The draw recording thread's own core (`gow3_pc/gpu/shim/gow3_own_core.h`) follows [KytyPS5 for the Xbox](https://github.com/Cosmo/KytyPS5) by Devran Cosmo Uenal (GPL-2.0).
