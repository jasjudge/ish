#!/bin/sh
# Builds shellix-test into DESTDIR (for the shellix-test package, see README.md). Run from the Shellix source tree
# inside Alpine on aarch64, with gcc and musl-dev:
#
#   sh tests/device/build.sh <destdir> <version>
set -eu
dest=$1 version=${2:-dev}
cd "$(dirname "$0")/../.."
lib=$dest/usr/libexec/shellix-test
mkdir -p "$lib" "$dest/usr/bin"
for t in misc ipc linux5; do
    gcc -O1 -w -o "$lib/$t" tests/syscalls/$t.c -lpthread -lrt
done
for t in syscall poll_spurious poll_semantics netlink_stub open_unlink_race subms_wait leaked_thread_exit; do
    gcc -O1 -w -o "$lib/regress_$t" tests/regress/regress_$t.c -lpthread
done
for t in cp path_cache proc_exit_race; do
    install -m644 tests/regress/regress_$t.sh "$lib/"
done
sed "s/@VERSION@/$version/" tests/device/shellix-test > "$dest/usr/bin/shellix-test"
chmod 755 "$dest/usr/bin/shellix-test"
