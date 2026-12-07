# Changelog

Changes made in this fork by [jasjudge](https://github.com/jasjudge), compared to the [original iSH](https://github.com/ish-app/ish). The fork is based on commit [`2ff21d88`](https://github.com/ish-app/ish/commit/2ff21d88b3967650aec9a5d5425142340bb43886). For the full details, see the [commit history](https://github.com/jasjudge/ish/commits/master).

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

### Modified files

- `README.md`
- `app/AboutAppearanceViewController.m`
- `app/ArrowBarButton.m`
- `app/Base.lproj/Terminal.storyboard`
- `app/Terminal.m`
- `app/TerminalView.m`
- `app/TerminalViewController.m`
- `app/UserPreferences.h`
- `app/UserPreferences.m`
