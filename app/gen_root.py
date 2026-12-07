#!/usr/bin/env python3
"""Generates root.tar.gz, the filesystem that gets installed when there isn't one yet.

This is the official Alpine mini root filesystem, plus the files in /ish that make
the app manage /etc/apk/repositories and offer upgrades (see CurrentRoot.m).

usage: gen_root.py <output>
"""
import hashlib
import io
import os
import re
import sys
import tarfile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
ROOTFS = os.path.join(ROOT, 'deps/rootfs/alpine-minirootfs-3.25.0-x86.tar.gz')
# From https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/x86/
SHA256 = '61ac1cc5ade20a8ffdfd7d021924448b9967498e00e1912eed1106ed8aeaa030'

MOTD = b"""Welcome to Alpine!

You can install packages with: apk add <package>

You may change this message by editing /etc/motd.

"""

def apk_version():
    with open(os.path.join(ROOT, 'app/CurrentRoot.h')) as f:
        return re.search(r'#define CURRENT_APK_VERSION (\d+)', f.read())[1]

def main():
    with open(ROOTFS, 'rb') as f:
        rootfs = f.read()
    if hashlib.sha256(rootfs).hexdigest() != SHA256:
        sys.exit(f'error: {ROOTFS} has the wrong checksum')

    with tarfile.open(fileobj=io.BytesIO(rootfs)) as src, tarfile.open(sys.argv[1], 'w:gz', format=tarfile.GNU_FORMAT) as dst:
        for member in src:
            data = src.extractfile(member) if member.isreg() else None
            if member.name == './etc/motd':
                member.size = len(MOTD)
                data = io.BytesIO(MOTD)
            dst.addfile(member, data)

        ish = tarfile.TarInfo('./ish')
        ish.type = tarfile.DIRTYPE
        ish.mode = 0o755
        dst.addfile(ish)
        for name, contents in [('version', ''), ('apk-version', apk_version() + '\n')]:
            file = tarfile.TarInfo(f'./ish/{name}')
            file.mode = 0o644
            file.size = len(contents)
            dst.addfile(file, io.BytesIO(contents.encode()))

main()
