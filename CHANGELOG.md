# Changelog of the libretro core

What changed in the libretro core of this fork, newest first. Changes that come with a merge of upstream Xenia Edge are in upstream's own history; a merge is noted here with the upstream commit it brought in.

## January 2027

- Achievements (Vulkan): Achievement Notification Style, Console (Core), shows an unlocked achievement as the console does (a grey pill, a ring of four quarters with the earning player's lit green, and a trophy) in place of Xenia Edge's own notification; Achievement Position places either one where the title asks or at a fixed corner, edge or the center; with Console an achievement.wav, .mp3 or .flac in system/Xenia-Edge plays with it, mixed into the game's sound (issue #5, Shoegzer).

## December 2026

- Achievements: the popup looks like the console's (Vulkan): a grey pill with the quarter of the player who earned it in green, and an X on a silver disc and a trophy that take turns every second; the gaps between the quarters are straight-sided. The quarters and the X are shaded as if lit from the top left, and the trophy's outline is one curve: a round bowl narrowing into the stem, which flares out into the foot. Core options > Emulation has Achievement Position: Per Title (the default; where the game asks, the bottom center when it asks for nothing) or a fixed corner, edge or the center. `achievement.wav` (or .mp3, .flac) in system/Xenia-Edge plays with the game's sound when an achievement is earned, and only then; without the file nothing plays (issue #5).
- Achievements: an earned one is shown with Xenia Edge's own popup, as in standalone (the profile's icon, "Achievement unlocked", gamerscore and name, sliding in where the title asks, or at the bottom), drawn into the frame on Vulkan. Elsewhere RetroArch's message stays (issue #5).
- Disc Control opens and closes the emulated drive's tray for the dashboard: the dashboard's Open Tray (or Eject Disc) leaves the tray open, and Load New Disc (an ISO or other disc image) then Insert Disc put the disc in the drive and close it, so the dashboard starts the disc as the console's does. A game's own disc is not touched (issue #5).
- Core options > Content has a Remove option for each title update and DLC package of the running game: set to "When the title is closed", the package is deleted from content once the emulator stops (the game closed, reset, or another title launched), since Xenia has it open while the game runs (issue #5).
- A title another title starts (an XBLA game from the dashboard, a game's second executable) and a game's exit to the dashboard are done the way a reset is: the emulator is stopped and the next title launched on RetroArch's thread. Xenia's own in-process relaunch crashed the core while it tore the emulator down, and an exit to the dashboard ended RetroArch (issue #5).
- The dashboard lists the installed XBLA games: it listed standalone's game library in their place, which the core does not have, so none showed. Content's Base Version is the disc's version, read from the game's executable, and no longer the title update's (issue #5).
- A package loaded with Load Content is installed as standalone's Install Content does it: an XBLA game (once) before it starts, so it is also on the dashboard; a title update or DLC, after which the dashboard starts, or RetroArch says it was installed when there is no dashboard. Loading a title update or DLC used to start it as a game, which crashed (issue #5).
- Core options > Content (named Title Information at first): the running game's title name, Title ID, Media ID, base version, title update version and DLC (each by name), there for as long as the game runs, notifications on or off (issue #5).
- Achievements: an earned one is shown by RetroArch ("Achievement unlocked: 10G - <name>"); the standalone's popup needs its window, which the core does not have (issue #5).
- At the start RetroArch shows the game's Title ID, Media ID and version, with the disc's version when a title update is applied, and the number of DLC packages installed for it; the log lists their names (issue #5).
- Start Core without content starts the dashboard of the installed system files (system/Xenia-Edge/system/flash/dash.xex, as standalone's Tools > Install System Files puts it), as standalone's Start Dashboard (issue #5).
- Linux, Android and macOS: when the core crashes, RetroArch's log gets a crash report: the signal and faulting address, where the code was (library and offset, the function when it is exported), the call chain, and Xenia's last 48 log lines of every level. On Android Xenia's own log goes only to the system log, which a tester can read only from a PC (SecondarySamuel).
- Android: games in a folder RetroArch reaches through Android's storage access (an SD card, a saf:// path) start: disc images (`.iso`, original Xbox ones too), executables (`.xex` with the game's folder) STFS/GOD packages and `.zar` archives are read through RetroArch's VFS. Until now the launch failed and RetroArch stopped responding (SecondarySamuel).
- Windows builds from the libretro buildbot build again: the music from host media apps that Xenia Edge 20261208.0 brought needs C++/WinRT headers, which the buildbot's Windows toolchain lacks, so those builds go without it (as on Linux, Android and macOS). The Windows builds from this repository's own CI keep it.

## November 2026

- Install Content as in standalone Xenia Edge: packages (DLC, title updates and others) put in system/Xenia-Edge/install, in its root or in subfolders, are installed into content at the next start of the core, with any game, and removed from install. A file that cannot be installed stays there and RetroArch shows its name (NNshi).
- Log Level has None, the new default: no xenia.log, and RetroArch's log gets only what the core says when a game starts (its version, the title ID, the Graphics API) and errors that stop it, without Xenia's run-time messages or the core's run stats (NNshi).
- Unlock Framerate has 30 fps: the core gives RetroArch 30 frames a second, two guest vblanks each, so the game still runs at 60 Hz; for games made for 30, or to run a 60 fps game at 30 (NNshi).
- GTA IV is off the framerate unlock list. The core never overwrites system/Xenia-Edge/xenia_framerate_unlock.txt, so an existing copy keeps it until the file is deleted (NNshi).
- The core makes system/Xenia-Edge/content/0000000000000000, the content folder of the console's no-profile user, when it is absent (NNshi).
- With Allow Cores to Switch the Video Driver off and a video driver other than the chosen Graphics API, the core does not start and the log says what to set, instead of running on the slow path with the picture read back from the GPU (NNshi).
- With a video driver other than vulkan (glcore, d3d11...), where the core hands RetroArch the picture read back from the GPU, red and blue are no longer swapped: the picture came as R G B bytes and was given as XRGB8888, which is B G R in memory (Akrido: GTA IV's red lights blue, its night scene brown).
- Direct3D 12 is offered only where it can run: edge's D3D12 renderer needs Shader Model 6.6, which the Direct3D 12 runtime of Windows 10 lacks (standalone edge brings a newer runtime, which only an executable can load for itself). Elsewhere Graphics API is hidden and the core runs on Vulkan. If a renderer still cannot start, the load stops with RetroArch's message; the core showed a Windows message box and then closed RetroArch (Akrido). No fatal error of the core shows a message box anymore.
- Upstream Xenia Edge merged up to 074d3f0 (the release of November 5), from 8dc77b0 (October 7): some five hundred commits, among them Vulkan pipeline, memexport and depth bias fixes, gamma resolves, XAM and kernel fixes, and system link networking (Akrido: GTA IV's red lights came out blue, which the standalone of this version draws right).

## October 2026

- Core info: no longer marked experimental (NNshi).
- Linux: the core exports only the libretro API (a version script); it exported some sixteen thousand of its own symbols, which could clash with libraries the frontend loads.
- Music Player Volume is 70% by default, as in standalone Xenia Edge; at 100% the music of a game that does not set its own volume could clip (NNshi).
- Emulation Speed is gone: it scaled Xenia's clock, but the game's frames come from RetroArch, so games did not get faster, and slower made the sound break up; RetroArch's Fast-Forward and Slow-Motion change the speed. License Mask is Full by default, so Xbox Live Arcade games run as their full version, not their trial. Frame Wait's description says it can make a game stutter, not slow down (NNshi).
- Core options: every option that takes effect only after Reset, or after the content is loaded again, says "(Restart)" in the name RetroArch shows; most said nothing, and the five that were marked had the mark only in the name RetroArch shows without categories. Mute Audio and Fuzzy Alpha Epsilon are gone: neither did anything (Xenia Edge no longer reads either setting in the core; RetroArch has its own mute, and Audio Output turns the sound off). The Debug category is gone too, and its one option is now Emulation > Log Level (NNshi).
- Wait for the Game's Frame is now called [Libretro] Frame Wait, which says that it is the core's and not a setting of the standalone. Its saved value carries over (NNshi).
- A full dump of an original Xbox disc (a Redump image, with the game partition at 0x18300000) is recognised as a disc image; only images rebuilt to hold the game partition alone were. Original Xbox games run through XeFu, the console's own emulator, as in upstream. No one has opened a full dump with it yet.
- Video > Widescreen is now Aspect Ratio, 16:9 (default) or 4:3, and with 4:3 the picture is shown at 4:3: RetroArch was told 16:9 whatever the option said, so a game with a native 4:3 mode came out stretched. A change while a game runs is passed on at once (NNshi).
- Dialog Notifications (Emulation): the notification that shows a system dialog's title and the answer the core gave can be turned off; it stays on by default (NNshi).
- A game opening the achievements list, the gamer card or the profile editor no longer crashes the core: those dialogs have no window to be shown in and are dismissed at once (NNshi, Dead or Alive 5 Ultimate's Achievements menu).
- Linux: the core no longer links libX11 and libxcb, and builds without the X11 and Wayland headers. They came with the standalone's Vulkan surface creation, which the core never does: the frontend owns the window. The core now loads where those libraries are absent.
- The libretro buildbot builds the Windows core too: its MSVC is too old for Xenia Edge, so the job cross-builds on Linux with clang-cl against the MSVC runtime and Windows SDK (`.ci/build-windows-cross.sh`). A GitHub workflow replays the job. The Windows builds from GitHub Actions are still made with MSVC.
- The core option texts can be translated through libretro's Crowdin project: the options header is on the standard template, with the `intl/` scripts and the upload and sync workflows. All texts are English until the first sync.

## 2026-10-10

### Video

- The Vulkan device is shared with RetroArch: the core makes it through RetroArch's context negotiation, Xenia renders on it and each frame goes GPU to GPU into RetroArch's image in the same frame, with no readback and upload. GPU load is on par with standalone.
- Wait for the Game's Frame (Graphics, off by default): removes one frame of input lag at the possible cost of the game slowing down.
- One guest vblank per retro_run, so frames are no longer doubled by two 60 Hz clocks drifting apart; the guest pauses when RetroArch stops running the core.
- The largest picture RetroArch is told to expect follows Draw Resolution Scale.
- Turnip (Adreno): frames are no longer black below their top 16 rows.

### Audio

- RetroArch gets one frame of audio per run, and the guest's audio waits once 64 ms is queued.
- Audio clients and the media player are mixed, each in its own format and rate; menu music is no longer static. An Audio Channels option (Surround 5.1).

### Games and data

- Per-game data: Unlock Framerate from NNshi's frame rate unlock list.
- Multi-disc games: an `.m3u` list and RetroArch's Disc Control, with the game's request for a disc answered from the list.
- Core options for the settings that game-optimized configurations use, and a Patch Manager; every option's value is logged at load.
- The standard drives are mounted as the standalone does; a missing `cache:` crashed Forza Horizon 2 at its first race.
- Keystrokes from the RetroPad, for titles that run their menus on them.

### Without a window

- Message boxes are answered the way a player would go on: an offline choice first, else the game's own default when it is not a way back, else the first button that is not Cancel, Back or No. What was asked and answered goes to the log and on screen.
- The keyboard and sign-in dialogs are answered too; the profile's name comes from `system/Xenia-Edge/xbl_profilename.txt`.
- No crash at an achievement popup.

### Other

- The core's version names upstream's commit and this repository's.
- lz4 is linked only where it is installed.

## 2026-10-08

- Xenia's log goes to `system/Xenia-Edge/xenia.log`, and its errors and warnings to RetroArch's log as well; a crash names the module it happened in.
- Everything the core keeps is in `system/Xenia-Edge/` (content, cache, D3D12), nothing beside RetroArch's executable. A core info file.
- Games no longer start to a black screen: graphics, audio and input are set up before the title starts.
- A Graphics API option: Vulkan, and on Windows Direct3D 12, shown only where it can be used. `dxil.dll` is carried inside the core.
- Games see the controllers: RetroPad port N is user N.
- Closing content stops the title's threads in order and no longer takes RetroArch with it.
- A profile is signed in for games that ask for a signed-in user, and made when there is none.

## 2026-10-07

- The core builds from upstream's CMake build, at upstream Xenia Edge 8dc77b0, and reports upstream's version. The repository holds the core only: the standalone app, its UI and packaging are removed (`.upstream-excluded`).
- Upstream's XAM dialogs are answered at once where there is no window.
- Linux ARM64 and Android builds, next to Linux x86_64 and Windows; macOS on Apple Silicon.

## February 2026

- libretro core integration, by danprice142: the original port this fork builds on.
