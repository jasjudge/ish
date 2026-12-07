#!/usr/bin/env python3
"""Compiles app/precompiled.tar.xz into a static library, which has to be linked with -force_load.

usage: build.py <archive> <output> <compiler> [arguments]
"""
import concurrent.futures
import os
import subprocess
import sys
import tarfile
import tempfile

archive, output, compiler = sys.argv[1], os.path.abspath(sys.argv[2]), sys.argv[3:]

with tempfile.TemporaryDirectory() as tmp:
    with tarfile.open(archive) as tar:
        for member in tar:
            with open(os.path.join(tmp, os.path.basename(member.name)), 'wb') as f:
                f.write(tar.extractfile(member).read())
    sources = sorted(f for f in os.listdir(tmp) if f.endswith('.S'))
    def compile(source):
        subprocess.run([*compiler, '-c', source, '-o', source + '.o'], cwd=tmp, check=True)
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        list(pool.map(compile, sources))
    if os.path.exists(output):
        os.remove(output)
    subprocess.run(['ar', 'rcs', output, *[s + '.o' for s in sources]], cwd=tmp, check=True)
