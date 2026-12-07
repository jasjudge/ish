# Changelog

Changes made in this fork by [jasjudge](https://github.com/jasjudge), compared to the [original iSH](https://github.com/ish-app/ish). The fork is based on commit [`2ff21d88`](https://github.com/ish-app/ish/commit/2ff21d88b3967650aec9a5d5425142340bb43886). For the full details, see the [commit history](https://github.com/jasjudge/ish/commits/master).

## 2026-12-07

### Changed

- Programs run faster. On a Mac, encoding H.264 video with ffmpeg takes about a third of the time it used to. Common instructions use combined gadgets on ARM and don't set flags that aren't used, common vector instructions don't call a C function, compiled code stays cached between interrupts, and threads wait for each other less.
- The app asks iOS for a higher memory limit. On an iPhone Duo, this raises it from about 3.3 GB to 6.1 GB, shared by all windows.

### Fixed

- ffmpeg crashed with "Illegal instruction", because `cvtsd2si` and `cvtss2si` weren't implemented.
- Wrong results from `cmpps`, `movhlps`, `movlhps`, and some conversions between floating point numbers and integers.
- The x87 `log2` instruction returned the wrong result for 0, and never finished for infinity.
- The key bar sometimes covered the end of the terminal.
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
- `app/ArrowBarButton.m`
- `app/Base.lproj/Terminal.storyboard`
- `app/iSH.entitlements`
- `app/Terminal.m`
- `app/TerminalView.m`
- `app/TerminalViewController.m`
- `app/UserPreferences.h`
- `app/UserPreferences.m`
- `asbestos/asbestos.c`
- `asbestos/asbestos.h`
- `asbestos/frame.h`
- `asbestos/gadgets-aarch64/fused.S`
- `asbestos/gadgets-aarch64/gadgets.h`
- `asbestos/gadgets-aarch64/math.h`
- `asbestos/gadgets-aarch64/math.S`
- `asbestos/gadgets-aarch64/vec.S`
- `asbestos/gen.c`
- `asbestos/gen.h`
- `asbestos/offsets.c`
- `emu/decode.h`
- `emu/float80.c`
- `emu/vec.c`
- `emu/vec.h`
- `kernel/memory.c`
- `meson.build`
- `README.md`
