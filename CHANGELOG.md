# Changelog

Changes made in this fork by [jasjudge](https://github.com/jasjudge), compared to the [original iSH](https://github.com/ish-app/ish). The fork is based on commit [`2ff21d88`](https://github.com/ish-app/ish/commit/2ff21d88b3967650aec9a5d5425142340bb43886). For the full details, see the [commit history](https://github.com/jasjudge/ish/commits/master).

## Unreleased: ARM64

- Programs are 64-bit ARM instead of 32-bit x86. Filesystems from before this don't work, because the programs in them are x86, and get deleted. The default filesystem is Alpine 3.25.0 for aarch64.
- The engine is from [OpenMinis/ish-arm64](https://github.com/OpenMinis/ish-arm64), see [CREDITS.md](CREDITS.md). The x86 engine and its precompiled code are gone.
- Fixed in that engine's version of the kernel: each thread has its own alternate signal stack, futex timeouts use the right clock, futex bitsets work, futexes work in memory that's shared between processes, and programs can send files to each other over sockets.
- Fixed in that engine: about 300 of 2,079 forms of data processing instructions and 36 of 1,349 forms of memory instructions were missing or gave the wrong result. They now do the same as an Apple silicon Mac. Most of them use the processor's own version of the instruction, see `tools/gen-native-simd.py`. The tests are in `tests/insn`.
- Floating point rounding modes and exceptions work.
- Common programs use precompiled ARM64 code that's built into the app, made with `tools/precompile/precompile.py`.
- x86 filesystems from older versions are deleted and replaced with a new one when the app starts.
- Programs with several threads, like Node.js, exit right away instead of waiting for at least 50 ms. Freeing memory is faster, and `madvise(MADV_DONTNEED)` doesn't allocate the memory it clears. On a Mac, starting Node.js takes about half the time it did.
- `madvise(MADV_DONTNEED)` doesn't clear shared memory anymore.
- Added the `la` command, which is short for `ls -a`. It's in `/usr/local/bin`.

## 2026-12-07: Alpine 3.25

- The default filesystem is the official Alpine 3.25.0 mini root filesystem, which is now part of this repository (`deps/rootfs`). Existing filesystems can be upgraded in Settings.
- Packages come from Alpine's own servers instead of apk.ish.app, which doesn't have Alpine 3.25.
- All of SSE and SSE2 works except for `maskmovdqu`, and so does the rest of MMX. Alpine 3.25 is compiled to use SSE2.
- Fixed wrong results from `shufps`, shifts by large amounts, and packing a register with itself.
- The SSE rounding mode works.
- `lock cmpxchg8b` works on addresses that aren't a multiple of 8. Python 3.14 needs this to start.
- Signal handlers don't change the floating point, vector, carry and overflow flag state of what they interrupted anymore.
- Each thread has its own alternate signal stack, and it's only used for handlers that ask for it.
- Changing the protection of memory after a fork doesn't make it shared with the other process anymore.
- `madvise(MADV_DONTNEED)` clears memory.
- Added `clock_nanosleep`, more clocks, futex bitsets, futexes in memory shared between processes, `SOCK_SEQPACKET` socket pairs, and `/dev/shm`.
- Node.js, npm, and Go work. `mmap` doesn't overwrite existing memory anymore when the suggested address is already used, `%gs` works together with the operand size prefix, and programs can change code that's already been run.
- `ssh-agent` starts by default if it's installed, and all windows use the same one. Delete `/etc/profile.d/ssh-agent.sh` to turn this off. `ssh` adds keys to it when they're used, which is set in `/etc/ssh/ssh_config.d/ish.conf`.
- The SSH server from Alpine 3.25 works. It needs seccomp filters, `no_new_privs`, and `PR_SET_DUMPABLE`.
- There's more precompiled code, for Python, pip, Node.js, npm, nano, and SSH.
- The app icon and all the alternate icons are new, to avoid confusion with the original iSH. They were generated with AI. The default one has a light and a dark version.

## 2026-12-07

### Added

- Programs can use the hardware video encoder through `/dev/video-encoder`. The `hwencode` command uses it to convert a video to H.264 or HEVC with ffmpeg.

### Changed

- Programs run faster. On a Mac, encoding H.264 video with ffmpeg takes about a third of the time it used to. Common instructions use combined gadgets on ARM and don't set flags that aren't used, common vector instructions don't call a C function, compiled code stays cached between interrupts, and threads wait for each other less.
- Common programs run faster using precompiled code that's built into the app. This includes the shell, Python, Perl, Git, GCC, Rust, and ffmpeg from Alpine 3.25. On an iPhone Duo, ffmpeg takes about half the time it does without this. Other programs and versions work like before. The code is generated on a Mac with `tools/precompile.py`.
- The app asks iOS for a higher memory limit. On an iPhone Duo, this raises it from about 3.3 GB to 6.1 GB, shared by all windows.
- Looking up files is faster, which helps commands like `find`.
- Copying and filling large blocks of memory is faster.

### Fixed

- ffmpeg crashed with "Illegal instruction", because `cvtsd2si` and `cvtss2si` weren't implemented.
- Wrong results from `cmpps`, `movhlps`, `movlhps`, and some conversions between floating point numbers and integers.
- The x87 `log2` instruction returned the wrong result for 0, and never finished for infinity.
- The key bar sometimes covered the end of the terminal.
- Repeated 16-bit string instructions didn't work with their prefixes in a different order.
- Programs that generate code could run an old version of it after making it executable with `mprotect`.

## 2026-12-06

### Added

- iPhone Duo support: the terminal, keyboard spacing, and key bar adjust when the phone is opened, closed, or folded, without restarting the shell.
- Laptop mode: when iPhone Duo is partially folded, the key bar sits in the fold like a Touch Bar, with keys that fill the whole width.
- The terminal uses the space next to the status bar in laptop mode. This can be turned off with "Full Height in Laptop Mode" in the Appearance settings, which is only shown on iPhone Duo.

### Changed

- The terminal stays clear of the rounded corners of the screen. When the keyboard is hidden, it stays above the bottom safe area.
- The keyboard, key bar, status bar, and settings follow the Color Scheme setting instead of always following the system.

### Fixed

- Terminal text was sometimes blurry until the app was relaunched.
- The bottom of the terminal could be covered by the keyboard after folding or unfolding iPhone Duo.
- Switching between light and dark mode on iPhone Duo didn't take effect until the app was relaunched.

## Modified files

- `app/AboutAppearanceViewController.m`
- `app/AltIconViewController.m`
- `app/App.xcconfig`
- `app/AppDelegate.m`
- `app/ArrowBarButton.m`
- `app/Assets.xcassets/AppIcon.appiconset/App Store.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Contents.json`
- `app/Assets.xcassets/AppIcon.appiconset/Dark.png`
- `app/Assets.xcassets/AppIcon.appiconset/Icon20x20@1x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon20x20@2x-1.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon20x20@2x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon20x20@3x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon29x29@1x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon29x29@2x-1.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon29x29@2x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon29x29@3x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon40x40@1x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon40x40@2x-1.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon40x40@2x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon40x40@3x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon60x60@2x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon60x60@3x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon76x76@1x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon76x76@2x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Icon83.5x83.5@2x.png` (deleted)
- `app/Assets.xcassets/AppIcon.appiconset/Light.png`
- `app/Assets.xcassets/AppIcon.appiconset/Tinted.png`
- `app/Assets.xcassets/DefaultIcon.imageset/Contents.json`
- `app/Assets.xcassets/DefaultIcon.imageset/Dark.png`
- `app/Assets.xcassets/DefaultIcon.imageset/Light.png`
- `app/Base.lproj/About.storyboard`
- `app/Base.lproj/Terminal.storyboard`
- `app/CurrentRoot.h`
- `app/CurrentRoot.m`
- `app/gen_apk_repositories.py`
- `app/gen_root.py`
- `app/Icons/3d.png` (deleted)
- `app/Icons/braces.png`
- `app/Icons/circular.png` (deleted)
- `app/Icons/colontildehash.png` (deleted)
- `app/Icons/dollarblock1.png` (deleted)
- `app/Icons/dollarblock2.png` (deleted)
- `app/Icons/fold.png`
- `app/Icons/freeiosterminal.png` (deleted)
- `app/Icons/icon.png` (deleted)
- `app/Icons/icon1337.png` (deleted)
- `app/Icons/Icons.plist`
- `app/Icons/idollarhash.png` (deleted)
- `app/Icons/ihash1.png` (deleted)
- `app/Icons/iinhash.png` (deleted)
- `app/Icons/is.png` (deleted)
- `app/Icons/ishcolontildehash.png` (deleted)
- `app/Icons/keycap.png`
- `app/Icons/metal.png` (deleted)
- `app/Icons/midnight.png`
- `app/Icons/nautilus.png`
- `app/Icons/notsurewhatthisis.png` (deleted)
- `app/Icons/paper.png`
- `app/Icons/phosphor.png`
- `app/Icons/pixel.png`
- `app/Icons/pydann1.png` (deleted)
- `app/Icons/pydann2.png` (deleted)
- `app/Icons/reworked.png` (deleted)
- `app/Icons/rgb.png` (deleted)
- `app/Icons/sprite64.png` (deleted)
- `app/Icons/uninspired.png` (deleted)
- `app/iSH.entitlements`
- `app/iSH.xcconfig`
- `app/Terminal.m`
- `app/TerminalView.m`
- `app/TerminalViewController.m`
- `app/UserPreferences.h`
- `app/UserPreferences.m`
- `asbestos/asbestos.c`
- `asbestos/asbestos.h`
- `asbestos/frame.h`
- `asbestos/gadgets-aarch64/control.S`
- `asbestos/gadgets-aarch64/entry.S`
- `asbestos/gadgets-aarch64/fused.S`
- `asbestos/gadgets-aarch64/gadgets.h`
- `asbestos/gadgets-aarch64/math.h`
- `asbestos/gadgets-aarch64/math.S`
- `asbestos/gadgets-aarch64/misc.S`
- `asbestos/gadgets-aarch64/precompiled.S`
- `asbestos/gadgets-aarch64/string.S`
- `asbestos/gadgets-aarch64/vec.S`
- `asbestos/gen.c`
- `asbestos/gen.h`
- `asbestos/helpers.c`
- `asbestos/jit.c`
- `asbestos/jit.h`
- `asbestos/offsets.c`
- `deps/rootfs/alpine-minirootfs-3.25.0-x86.tar.gz`
- `emu/cpu.h`
- `emu/cpuid.h`
- `emu/decode.h`
- `emu/float80.c`
- `emu/fpu.c`
- `emu/fpu.h`
- `emu/mmx.c`
- `emu/tlb.c`
- `emu/vec.c`
- `emu/vec.h`
- `fs/devices.h`
- `fs/fake-db.c`
- `fs/fake.c`
- `fs/sock.c`
- `fs/sock.h`
- `fs/videoenc.c`
- `fs/videoenc.h`
- `iSH.xcodeproj/project.pbxproj`
- `kernel/calls.c`
- `kernel/exec.c`
- `kernel/exit.c`
- `kernel/fork.c`
- `kernel/futex.c`
- `kernel/init.c`
- `kernel/memory.c`
- `kernel/misc.c`
- `kernel/mmap.c`
- `kernel/seccomp.c`
- `kernel/seccomp.h`
- `kernel/signal.c`
- `kernel/signal.h`
- `kernel/task.c`
- `kernel/task.h`
- `kernel/time.c`
- `kernel/time.h`
- `main.c`
- `meson.build`
- `README.md`
- `tools/precompile.py`
