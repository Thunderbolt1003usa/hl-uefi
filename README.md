# Half-Life-UEFI: A Native Port for the UEFI Shell

[![Watch I Ran Half-Life Without an OS on YouTube](docs/video-thumbnail.jpg)](https://www.youtube.com/watch?v=TwhRtyqm2mg)

I wanted to see how far I could get into Black Mesa before loading an operating system. On my ASUS Z790-F, I can start `halflife.efi` from the firmware shell, ride the tram with a USB keyboard and mouse, and quit back to the same shell.

This is a source release. You'll build the EFI application on Windows and supply the `valve` folder from your own Steam copy of Half-Life. The port runs the single-player game using Xash3D FWGS and HLSDK Portable. I've tested the opening maps on hardware. A complete run through the end credits is still unverified.

## What you need

| To build | To play |
| --- | --- |
| Windows x64, Git, Visual Studio Build Tools with the C++ workload and x64 MASM (`ml64`), CMake, Ninja, Python 3.10+ and NASM | An x64 UEFI Shell, a writable FAT32 USB drive and your Half-Life game files |
| The pinned upstream sources and EDK II BaseTools listed below | Firmware with Graphics Output Protocol (GOP) and support for a USB boot-protocol keyboard and mouse |

I built v0.1 with Visual Studio 2026 Build Tools (MSVC 14.51), CMake 4.3, Python 3.13 and NASM 2.16.03.

## Build on Windows

Open an **x64 Native Tools Command Prompt**. The commands below use `cmd.exe` syntax. Start in the extracted v0.1 source directory, alongside this README and the `source` folder. Use a short path without spaces, such as `C:\src\hl-uefi`, for the EDK II build.

### 1. Get the upstream sources

Run these from the same directory. The CMake project and linker find the checkouts by their folder names.

```bat
git clone https://github.com/FWGS/xash3d-fwgs.git
git -C xash3d-fwgs checkout --detach 364b08f1f654587df9f17bbc371607242894e2de
git -C xash3d-fwgs submodule update --init --recursive -- 3rdparty/mainui 3rdparty/library_suffix

git clone https://github.com/FWGS/hlsdk-portable.git
git -C hlsdk-portable checkout --detach b562490665c48d273f352d62228577cd003c4d92
git -C hlsdk-portable submodule update --init --recursive -- freevgui

git clone https://github.com/tianocore/edk2.git
git -C edk2 checkout --detach 06376ff96a49c1a1779ea40bc84bd4318a2f18ff
git -C edk2 submodule update --init

git clone https://github.com/tianocore/edk2-libc.git
git -C edk2-libc checkout --detach a0b0542bc280a10e123e0215aeef7182e7d7f2f3

git clone https://github.com/tianocore/edk2-BaseTools-win32.git
git -C edk2-BaseTools-win32 checkout --detach dc6be144884230c92390f529efdacf36aabbb8a5
```

### 2. Apply the port patches

Apply each patch once to a fresh checkout. Three patches target submodules directly.

```bat
git -C xash3d-fwgs apply "%CD%\source\fwgs.patch"
git -C xash3d-fwgs\3rdparty\library_suffix apply "%CD%\source\library-suffix.patch"
git -C xash3d-fwgs\3rdparty\mainui\miniutl apply "%CD%\source\miniutl.patch"
git -C hlsdk-portable apply "%CD%\source\hlsdk.patch"
git -C hlsdk-portable\freevgui apply "%CD%\source\freevgui.patch"
git -C edk2-libc apply "%CD%\source\edk2-libc.patch"
```

### 3. Build the runtime, then link the game

Put the directory containing `nasm.exe` on `PATH`. The first command below finds it and keeps the trailing backslash that EDK II expects. The `VS2022` tag is the EDK II toolchain definition used for this build, including with the newer MSVC compiler.

```bat
for %I in (nasm.exe) do @set "NASM_PREFIX=%~dp$PATH:I"
set "PACKAGES_PATH=%CD%\edk2-libc"
set "EDK_TOOLS_BIN=%CD%\edk2-BaseTools-win32"
set "VS2022_PREFIX=%VCToolsInstallDir%"
set "PYTHON_COMMAND=python"

pushd edk2
call edksetup.bat
python BaseTools\Source\Python\build\build.py -p AppPkg/AppPkg.dsc -m AppPkg/Applications/Main/Main.inf -a X64 -b RELEASE -t VS2022
popd
```

Once EDK II reports `Done`, compile the engine and game code with Ninja, then link them against the runtime you just built.

```bat
cmake -S source/native -B fwgs-uefi -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build fwgs-uefi
python source/native/link_native.py --msvc "%VCToolsInstallDir%bin\Hostx64\x64"
```

The file to copy is **`fwgs-uefi\halflife.efi`**.

## Run it from the UEFI Shell

1. Create a `halflife` directory on a writable FAT32 USB drive. Copy the EFI you just built into it.
2. In Steam, open Half-Life's **Manage → Browse local files**. Copy the entire `valve` folder next to `halflife.efi`. A fresh game configuration gives you the default Half-Life controls.
3. Plug in the drive and open your machine's **x64 UEFI Shell**. If the firmware doesn't include one, launch an x64 Shell EFI application using your firmware's file picker, if available. The game build is unsigned. For the ASUS test I temporarily disabled Secure Boot and ran the game from the shell.
4. Refresh the drive mappings. In the example below the stick is `fs1:`. Use `ls` to find the volume containing your `halflife` folder, then launch the game.

```text
map -r
ls fs1:\halflife
fs1:\halflife\halflife.efi
```

The game expects this layout on the stick:

```text
halflife\
  halflife.efi
  valve\
    liblist.gam
    maps\
      c0a0.bsp
    ...rest of the valve folder
```

Choose **New Game** to start the campaign. On a fresh config, use **WASD** to move, the **mouse** to look, **Mouse 1** to fire, **E** to use and **Space** to jump. Saves go in `halflife\valve\save`. Use **Esc → Quit** to flush the session log and return to the shell.

## What changed for UEFI

- **Video.** Xash3D's `ref_soft` draws each frame on the CPU. The UEFI backend scales the image if necessary and uses GOP's `Blt` call to put it on screen. That detail mattered on the ASUS, whose firmware only exposed blit modes. The default is 800 × 600 with a 60 FPS cap. `net_graph 3` shows the live frame rate from the start.
- **Input.** The port tracks USB keyboard presses and releases alongside mouse motion and buttons. It supports boot reports and reads the HID report layout on select wireless receivers for wider mouse axes and keyboard bitmaps. Firmware console input is also available for menu diagnostics.
- **Engine and game code.** The filesystem, software renderer, menu and HLSDK client and server are linked into one EFI application. The linker gives each module its own symbols and builds export tables for the engine. It keeps the names of server callbacks so the SDK can resolve them when loading a save.
- **HUD.** The software renderer has a fix for blending translucent HUD sprites.
- **Effects.** Additive 3D sprites retain the low-intensity color channels in effects such as the Gauss beam.
- **Logging.** Writing diagnostics to the stick during play caused pauses every few seconds on my machine. Startup diagnostics now reach disk at the first frame. The session log stays in RAM during play and is written on a clean exit.

## Tested hardware and limits

| System | What I tested |
| --- | --- |
| ASUS ROG Strix Z790-F Gaming WiFi, BIOS 3202. Core i9-14900K, GeForce RTX 4090 and Intel UHD 770 installed. | Manual launch from FAT32, simultaneous keyboard and mouse input, the tram ride through `c0a0`, `c0a0a` and `c0a0b`, switching between 800 × 600 and 1280 × 720, and quitting back to the shell. |
| QEMU x86-64 with OVMF | Boot to the shell, open the menu, play on `c1a0`, save and reload, use keyboard and mouse together, and quit. The final HUD blending change was checked here. |

This is the only physical board I've tested. GOP modes and the USB interfaces exposed by the firmware vary. Another machine may need changes to the video or input backend before it will run. v0.1 is single-player and has no sound.

![Half-Life running in QEMU with the pistol drawn and the net graph visible](docs/gameplay.png)

*Map `c1a0` running in QEMU/OVMF at 800 × 600.*

### If something goes wrong

- **The stick is missing from `map -r`.** Try `connect -r`, run `map -r` again, then check the `fsN:` mappings.
- **The game can't find its data.** Check for `halflife\valve\liblist.gam` and `halflife\valve\maps\c0a0.bsp`. A nested `valve\valve` directory puts the files one level too deep.
- **The menu animates but input is dead.** The `Input ready` line shows which input paths are available. To test the firmware keyboard and pointer without claiming USB receivers, launch `halflife.efi -uefi-console-input` from the game directory. The firmware keyboard reports key presses, so use the default mode for held keys during gameplay.
- **Mouse movement feels delayed.** Try 640 × 480 in the video menu if your firmware offers that GOP mode. A matching lower-resolution mode reduces the number of pixels the renderer and firmware process per frame. Leave `look_filter` at its default of `0` for immediate mouse movement.
- **Reporting a freeze or a display issue.** Include your motherboard, firmware version and the relevant lines from the newest file in `halflife\logs`. A clean quit records frame timing, GOP transfers and input activity. After a hard reset, the startup portion may be all that made it to disk.

## Optional QEMU test

The Windows test harness makes a virtual USB disk and exercises map loading, input, save/load and exit. It needs `qemu-system-x86_64.exe` and `qemu-img.exe` in the same folder, with `edk2-x86_64-code.fd` and `edk2-i386-vars.fd` in its `share` subdirectory. Supply an x64 UEFI Shell and the parent of your `valve` folder. Replace the example paths with yours.

```bat
python source/native/test_game.py --qemu "C:\tools\qemu\qemu-system-x86_64.exe" --shell "C:\tools\Shell.efi" --data "D:\Games\Half-Life" --stock --smoke
```

Captures and logs go into `source\test-runs`. Add `--hid-report` to exercise descriptor-based input on the emulated USB devices, or `--gauss` to capture primary fire during the smoke test.

## Disclaimer

This is an independent fan project, unaffiliated with Valve. Half-Life and its game content belong to Valve. The release provides the port sources and patches for local builds. You'll need your own copy of the game for its maps, models, sounds and other retail data.

The components retain their upstream licenses. The patch set includes changes to both Xash3D FWGS and Half-Life SDK code. Check the applicable terms before redistributing a linked EFI. [Included license notices](source/licenses/) · [Half-Life SDK license](source/licenses/hlsdk.txt) · [GNU GPL v3](source/licenses/gpl-3.0.txt)

## Tools and special thanks

Built with Visual Studio 2026 Build Tools (MSVC and MASM), CMake, Ninja, Python, NASM and TianoCore EDK II with EDK II libc. I used Git for the patches, QEMU/OVMF for testing and Codex during development.

- [FWGS](https://github.com/fwgs/xash3d-fwgs) for Xash3D FWGS and [HLSDK Portable](https://github.com/FWGS/hlsdk-portable).
- [csm.dev](https://csm.dev)
- [Mihagan](https://www.youtube.com/@Mihagan) & [community](https://discord.gg/u38qgxGfNF)
