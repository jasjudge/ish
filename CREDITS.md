# Credits

This is a fork of [iSH](https://github.com/ish-app/ish) by Theodore Dubois and contributors.

The ARM64 engine comes from [OpenMinis/ish-arm64](https://github.com/OpenMinis/ish-arm64), commit `c5c264da9`. It's also a fork of iSH, under the same license. This includes:

- `asbestos/guest-arm64`, `emu/arch/arm64`, `kernel/arch/arm64` and `vdso/arm64`
- `kernel/native_offload*`, `kernel/pidfd.c`, `fs/netlink.c`, `util/signpost.*`, `util/verbosetrace.*`, `tools/jit_aot` and `tests/regress`
- changes for 64-bit programs, and other fixes, in most of `asbestos`, `emu`, `fs`, `kernel` and `util`
- the memory limits in `app/AppDelegate.m`

Its tests for translated Python functions, its benchmarks, and the parts for its own app aren't included.

Everything is licensed under the GPLv3 with the additional terms in LICENSE.IOS, see [LICENSE.md](LICENSE.md).
