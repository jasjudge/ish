# Alternatives to gadgets

What an app is allowed to do on a real iPhone Duo (iPhone19,4), tested on 2026-12-07 with `HardwareTest.m`. The app was signed for development and launched without a debugger.

| Test | Result |
|---|---|
| `mmap` with `MAP_JIT` | Operation not permitted |
| Make memory executable after writing code to it | Allowed, but the app is killed (signal 9) when it runs the code |
| Hardware H.264 encoder, 640x360 | 979 fps |
| Hardware H.264 encoder, 1920x1080 | 266 fps |
| Hardware HEVC encoder, 1920x1080 | 217 fps |

For comparison, ffmpeg with libx264 (veryfast) in iSH encoded 640x360 at 11 fps on the same phone, before the last round of gadget optimizations. The test patterns and settings aren't the same, so this is only a rough comparison.

## Conclusions

- A JIT isn't possible in an app that's launched normally, but it is with help from a debugger. See below.
- For video, letting Linux programs use the hardware encoder would be much faster than anything that can be done in the emulator.

`HardwareTest.m` isn't part of the build. To use it, include it in the app and call `hardware_test()` from a background thread.

## JIT with help from a debugger

Tested on the same iPhone Duo on 2026-12-07, with `JitTest.m` and `jit-helper.py`, which uses the LLDB that comes with Xcode 27.2. It's based on how other apps do this on iOS 26, in particular [StikJIT](https://github.com/StikDebug/StikJIT/blob/main/INTEGRATION.md) and [Play!](https://github.com/jpd002/Play--CodeGen/pull/34).

1. The app waits for a debugger, then asks it for memory with a `brk` instruction.
2. The debugger allocates executable memory, and writes to every 16 KB page of it.
3. The app maps the same memory a second time with `vm_remap`, and makes that mapping writable.
4. The app writes code to the second mapping, and runs it from the first one.

| Test | Result |
|---|---|
| Run generated code | Works |
| Change the code and run it again | Works |
| 20,000 random functions all over a 64 MB region | All correct |
| Run old and new code after the debugger detached | Works, for at least 20 seconds |

Preparing 64 MB took 147 seconds, because the helper makes two round trips to the phone for every page. That can be made faster.

Not tested: how much faster a JIT would make iSH, whether memory is still usable after the app was in the background, and getting more memory after the debugger detached.

The app needs to be signed for development, and this has to be done every time it starts, so it can't work in the App Store or TestFlight.

## JIT prototype

`asbestos/jit.c` compiles runs of common instructions into a single gadget, and leaves the rest to the regular ones. It's off by default. On a Mac, set `ISH_JIT=1` when running the command line tool. On a device, launch the app with the environment variable `ISH_JIT=64` (the size in MB), then run `jit-helper.py` with the device's UDID and the app's pid.

On an iPhone Duo, 2026-12-07, one run each:

| | Gadgets | JIT | |
|---|---|---|---|
| ffmpeg, 10 s of 640x360 H.264 | 12.06 s | 5.86 s | 2.1x |
| ffmpeg, 1 thread | 4.97 s | 2.45 s | 2.0x |
| ffmpeg, AAC | 2.40 s | 1.90 s | 1.3x |
| Shell loop, 60,000 steps | 2.60 s | 0.80 s | 3.3x |
| sha256sum | 1.55 s | 0.87 s | 1.8x |
| gzip | 3.01 s | 2.18 s | 1.4x |

Preparing 64 MB takes 27 seconds now that the helper uses bigger writes.

Known problems:

- Memory is never reused. The test above used 49 of the 64 MB. When it's full, new code just uses gadgets.
- Everything gets compiled, even if it only runs once. On a Mac, starting lots of small programs is about 20% slower.
- Vector, floating point, multiply, call, and return instructions aren't compiled.

## Precompiled code

The JIT can also run ahead of time on a Mac, for programs that are used a lot. The result is built into the app, so it's signed like everything else, and doesn't need a debugger. `asbestos/jit.c` looks for each run of instructions in a table, and uses a regular gadget if it isn't there. This doesn't depend on which program the instructions are from, but in practice only the exact same version of a program matches.

To generate it, run programs with the command line tool with `ISH_JIT=1 ISH_RECORD=<file>`, then run `tools/precompile.py`.

On the same iPhone Duo, with 8 MB of code, one run each. The programs were trained with different input than this.

| | Gadgets | Precompiled | JIT |
|---|---|---|---|
| ffmpeg, 10 s of 640x360 H.264 | 12.06 s | 6.30 s | 5.86 s |
| ffmpeg, 1 thread | 4.97 s | 2.49 s | 2.45 s |
| ffmpeg, AAC | 2.40 s | 1.91 s | 1.90 s |
| Shell loop, 60,000 steps | 2.60 s | 0.83 s | 0.80 s |
| gzip | 3.01 s | 2.16 s | 2.18 s |
| sha256sum (not trained) | 1.55 s | 1.49 s | 0.87 s |
