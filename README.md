<p align="center">
<picture>
<source media="(prefers-color-scheme: dark)" srcset="app/Icons/midnight.png">
<img src="app/Icons/paper.png" width="128" alt="Shellix icon">
</picture>
</p>

# Shellix

A Linux terminal that runs on your iPhone or iPad. There's no server and no remote connection: programs run on the device, in a real [Alpine Linux](https://alpinelinux.org) system with its package manager.

It isn't on the App Store yet. For now, the way to get it is to [build it yourself](#building-the-app).

> [!NOTE]
> **TestFlight beta coming soon.** A closed beta on TestFlight is waiting for Apple's review. How to join will be explained here once it's approved.

## What it can do

- **Runs 64-bit ARM Linux programs.** The default system is Alpine 3.25. Python, Node.js, Go, GCC, Git, PostgreSQL, ffmpeg, and OpenSSH all work, and many more can be installed with `apk add`.
- **Uses the hardware.** Programs can use all of the device's cores, and the app asks iOS for a higher memory limit.
- **Speeds up common programs** with code that's compiled ahead of time, and commands like `sort`, `grep`, and `gzip` that are built into the app.
- **Encodes video in hardware** with the `hwencode` command.
- **Supports iPhone Duo.** The layout adapts when it's folded, unfolded, or propped up like a laptop, with the extra keys in the fold.
- **Remembers SSH keys** until the app is closed, if OpenSSH is installed.

iOS doesn't let apps run code that they create themselves, so programs are slower than on a computer with the same processor. Programs that generate code while they're running, like Node.js, are affected the most.

## Getting started

Packages are installed with `apk`:

```
apk update
apk add python3 git
```

To use other repositories, edit `/etc/apk/repositories`. If one of them stops working, **Settings → Reset Repositories** goes back to the default, and keeps your version in `/etc/apk/repositories.old`.

**Settings → Filesystems** has two shortcuts:

- **Install Recommended Programs** installs or updates ffmpeg, Python, pip, nano, and OpenSSH.
- **Reset Filesystem** deletes *everything* in all filesystems and starts over with a new one.

Some commands are specific to Shellix:

| Command | What it does |
|---|---|
| `la` | Short for `ls -a` |
| `keepalive 2h` | Keeps Shellix running in the background for 2 hours, for example for a server. iOS shows the time that's left and can still stop it early. Needs iOS 26 or later. `keepalive stop` stops it. |
| `hwencode input.mp4 output.mp4` | Converts a video with the hardware encoder. Needs ffmpeg. Run it without arguments to see the options. |

Web pages can link to a command with `shellix://type?command=` followed by the command, URL-encoded. Shellix asks before typing it, and it only runs when you press Return.

To move the cursor, hold the space bar and drag in any direction. You can get to your files from the Files app.

## How it's different from iSH

| | iSH | Shellix |
|---|---|---|
| Programs | 32-bit x86 | 64-bit ARM |
| Running programs | Interpreter | Interpreter, plus precompiled code for common programs |
| Default system | Alpine for x86, with packages from iSH's servers | Alpine 3.25 for ARM64, with packages from Alpine's servers |

The ARM64 engine is based on [OpenMinis/ish-arm64](https://github.com/OpenMinis/ish-arm64), which is also a fork of iSH. Many instructions and system calls have been fixed since then.

Filesystems from iSH, or from versions of this fork that ran x86 programs, don't work in Shellix. **If there's one in the app, it gets deleted when the app starts.** The last x86 version is in the [`x86`](https://github.com/jasjudge/shellix/tree/x86) branch.

## How it works

- **The interpreter** (`asbestos`) turns each block of a program's code into a list of pointers to small pieces of assembly called gadgets. Each gadget does its work and jumps to the next one. The idea, and the original x86 version, are from iSH.
- **Precompiled code** (`app/precompiled.tar.xz`) is made on a Mac by running common programs with a JIT compiler and saving the code for the parts that run the most. It becomes part of the app, so nothing has to be compiled on the device. Programs or versions that it doesn't cover use the interpreter.
- **The kernel** (`kernel` and `fs`) implements Linux system calls on top of iOS.
- **Built-in commands** (`kernel/builtin.c`) take over for the versions in busybox, but only when they can do the same thing. Run `export ISH_BUILTINS=0` to turn them off.

## Building the app

You need a Mac with Xcode, and:

- Python 3
- [Meson](https://mesonbuild.com) and Ninja (`brew install meson ninja`)
- Clang and LLD (`brew install llvm lld`)
- libarchive (`brew install libarchive`), for the command line tools

Use the iOS 27.1 SDK or later to get everything that's specific to iPhone Duo.

1. Clone the repository with its submodules:
   ```
   git clone --recurse-submodules https://github.com/jasjudge/shellix.git
   ```
2. In `app/iSH.xcconfig`, change `ROOT_BUNDLE_IDENTIFIER` to something unique, and set `DEVELOPMENT_TEAM` to your team ID.
3. Open `iSH.xcodeproj`, choose the iSH scheme and your device, and click Run.

Or build it from the command line:

```
xcodebuild -project iSH.xcodeproj -scheme iSH -configuration Release -destination 'generic/platform=iOS' -allowProvisioningUpdates build
```

To make Bash, GCC, and a few other programs faster, add `ISH_PRECOMPILED_GPL3=YES` to the end of that command. Don't use this for the App Store or TestFlight.

If Xcode complains about app groups, register `group.<your bundle identifier>` in your Apple developer account, and add it to the identifiers of both the app and its `FileProvider` extension.

## Building the command line version

This runs the same engine on a Mac, which is useful for testing. It has only been tested on Apple silicon.

```
meson setup build
ninja -C build
build/tools/fakefsify deps/rootfs/alpine-minirootfs-3.25.0-aarch64.tar.gz alpine
build/ish -f alpine /bin/sh
```

Use `meson setup build -Djit=true` for a version that compiles code while it's running. That's a lot faster, but it doesn't work on iOS.

### Tests

- [`tests/insn`](tests/insn/README.md) compares instructions with the Mac's processor.
- `tests/syscalls` tests system calls. Compile and run these inside Shellix.
- `tests/builtin` compares the built-in commands with the ones in busybox. Run these scripts inside Shellix.
- [`tests/regress`](tests/regress/README.md) has tests from the ARM64 engine.

### Updating the precompiled code

`tools/precompile/precompile.py` makes the precompiled code, and `tools/precompile/train.sh` has the programs it's made from. This has to be done again after some changes to the engine. The comments at the top of `precompile.py` explain how.

### Logging

To log what programs are doing, set `ISH_LOG` in `app/iSH.xcconfig`, or run `meson configure -Dlog="<channels>"` in the build directory. The channels are separated by spaces:

- `strace`: the parameters and results of almost every system call
- `instr`: every instruction, which is very slow
- `verbose`: everything else

## Security

Shellix isn't a security boundary between the programs in it. It relies on iOS to keep the app separate from everything else on the device, so don't use it to isolate programs that you don't trust from your files in Shellix. See [SECURITY.md](SECURITY.md).

## Reporting bugs

Please [open an issue](https://github.com/jasjudge/shellix/issues) with the command you ran, what happened, and the output of `uname -a`.

## Credits

Shellix is based on [iSH](https://github.com/ish-app/ish) by Theodore Dubois and contributors, and has been modified by [jasjudge](https://github.com/jasjudge) since December 2026. The ARM64 engine is based on [OpenMinis/ish-arm64](https://github.com/OpenMinis/ish-arm64). See [CREDITS.md](CREDITS.md) for details, and [CHANGELOG.md](CHANGELOG.md) for the changes.

## License

Shellix is licensed under the GPLv3, with the same additional terms for the App Store as iSH. See [LICENSE.md](LICENSE.md) and [LICENSE.IOS](LICENSE.IOS). Alpine Linux and the programs in it have their own licenses. All of them are in `app/Licenses`, and in the app's settings.

Shellix doesn't collect any data, see the [privacy policy](PRIVACY.md).
