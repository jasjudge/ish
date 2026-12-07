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

- A JIT isn't possible in an app that's launched normally. Gadgets are still the best way to run arbitrary x86 code.
- For video, letting Linux programs use the hardware encoder would be much faster than anything that can be done in the emulator.

`HardwareTest.m` isn't part of the build. To use it, include it in the app and call `hardware_test()` from a background thread.
