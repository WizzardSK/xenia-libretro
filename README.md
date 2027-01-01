# Xenia libretro core

A [libretro](https://www.libretro.com/) core of [Xenia Edge](https://github.com/has207/xenia-edge), the Xbox 360 emulator, for RetroArch and other libretro frontends.

The emulator is upstream's: this repository follows xenia-edge and adds the libretro frontend in `libretro/`. It holds the core only; upstream's standalone UI, packaging and CI are not part of it (the paths are listed in `.upstream-excluded`). The version the core reports is upstream's, with the upstream commit it is merged to (`upstream.version`). The core is currently on xenia-edge 20261208.0, commit 8662c3baf of 8 December 2026.

## Downloads

The core is built by libretro's buildbot for Windows, Linux (x86_64, arm64) and Android (arm64-v8a, x86_64), and is installed from RetroArch: Online Updater > Core Downloader. Every push to the `libretro` branch is also built in [Actions](https://github.com/WizzardSK/xenia-libretro/actions/workflows/libretro.yml), macOS (Apple Silicon) included; the builds are the artifacts of a run, and downloading them needs a GitHub login.

- **Windows:** `xenia_edge_libretro.dll`, which needs the Visual C++ 2015-2022 runtime. It carries `dxil.dll`, Direct3D 12's shader validator, inside and writes it to `system/Xenia-Edge/D3D12/` on start.
- **Linux:** `xenia_edge_libretro.so`, glibc 2.35 or newer; besides the C/C++ runtime it uses only lz4 and fontconfig; no X11 or Wayland libraries. ARM64 uses the a64 CPU backend.
- **macOS:** `xenia_edge_libretro.dylib`, Apple Silicon only. The x64 CPU backend needs the address space below 4 GB, which a core loaded into RetroArch cannot free, so there is no Intel build.
- **Android:** `xenia_edge_libretro_android.so`.

## Video

The core option Graphics API picks Xenia's GPU backend: Vulkan, or on Windows Direct3D 12. The core asks RetroArch for that kind of context, and RetroArch switches its video driver to match when it is allowed to (Settings > Video > Output). Direct3D 12 runs on the system's Direct3D 12 runtime: the Agility SDK runtime that standalone Xenia uses can only be loaded by an executable that exports it, which RetroArch does not.

## Content

Xbox 360 games as a disc image (`.iso`), an executable (`.xex`), or a `.zar` / `.xcp` package. No BIOS or firmware is needed. On Android the game can also be in a folder RetroArch opens through the storage access framework (saf://, such as an SD card).

Original Xbox games run through XeFu, the Xbox 360's own emulator of the original Xbox, which upstream Xenia Edge can run. It needs XeFu's files from a console (`xbox.xex` and the `xefu*.xex` builds of the system partition's `Compatibility` folder) in `<system>/Xenia-Edge/xefu/`; the game is opened as a disc image (`.iso`), a full dump or one rebuilt to the game partition alone. Only the games the console itself could run have a chance.

Everything the core keeps is in `system/Xenia-Edge/`: saves, title updates and DLC under `content/`, laid out as in standalone Xenia's content folder; the shader and other caches under `cache/`; and Xenia's log, `xenia.log` (none with Log Level None, the default). Errors and warnings from it also appear in RetroArch's log. The core option Apply Title Updates turns updates off.

A sound for earned achievements can be put there too, as `system/Xenia-Edge/achievement.wav` (or `.mp3`, `.flac`): it plays with the game's sound each time one is earned. The core has none of its own, so without the file nothing plays.

Games that need a signed-in profile get one: the core signs in the first profile under `content/`, or creates one when there is none, named after the first line of `system/Xenia-Edge/xbl_profilename.txt` ("Player" if the file is missing, which the core then writes there).

### DLC and add-ons

To install DLC, title updates or other add-on packages, put the files in `system/Xenia-Edge/install/`, the folder the core makes when it starts. They can be in its root or in any subfolders, so a download can be copied in with its own folder structure.

At the next start of the core, with any game, the core installs every package it finds there into `content/`, as standalone Xenia Edge's Install Content does, and then deletes it from `install/` along with the folders left empty. This happens before the game starts, so DLC for the game being started works right away. A file that is not a package, or fails to install, stays in `install/`, and RetroArch shows its name (the reason is in the log).

## Building

With upstream's build dependencies (see upstream's documentation), from a checkout with its submodules:

```
git clone --recursive https://github.com/WizzardSK/xenia-libretro.git
cd xenia-libretro
./xenia-build.py slang
./xenia-build.py fetchdata
./xenia-build.py build --config=Release --target=xenia-libretro
```

The CI workflow `.github/workflows/libretro.yml` builds every platform, including the Android cross build.

## Updating from upstream

Upstream is [Xenia Edge](https://github.com/has207/xenia-edge), branch `edge`. Upstream is merged in full, not commit by commit, when it has something worth taking (a release, compatibility fixes), and not on a schedule. Each merge is built on a test branch and tested before it reaches the `libretro` branch, as an upstream change can break the libretro side of the core even when it builds.

After a merge, `upstream.version` names the upstream version merged, which is the version the core reports, along with the version named at the top of this file, and a new release is built. The paths in `.upstream-excluded` (the standalone's parts) were deleted on purpose and stay deleted. Right after merging, run `git rm -r -q --ignore-unmatch --pathspec-from-file=.upstream-excluded`, and never resolve a conflict on one of those paths by restoring the file.

## License

BSD, as Xenia. See [LICENSE](LICENSE).
