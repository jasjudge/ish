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
