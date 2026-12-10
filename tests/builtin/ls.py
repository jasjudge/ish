#!/usr/bin/env python3
"""Compares ls in kernel/builtin.c with the one in busybox.

The columns are different on purpose. Everything else should be the same.

Run this inside Shellix: ls.py [number of tests] [seed]
"""
import fcntl
import os
import pty
import random
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import termios

count = int(sys.argv[1]) if len(sys.argv) > 1 else 300
random.seed(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
dir = tempfile.mkdtemp()
os.symlink('/bin/busybox', dir + '/ls')

def ls(args, columns, cwd, env):
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 24, columns, 0, 0))
    p = subprocess.Popen(['ls'] + args, executable=dir + '/ls', cwd=cwd, stdin=slave, stdout=slave, stderr=slave, env=env)
    os.close(slave)
    out = b''
    while True:
        try:
            data = os.read(master, 65536)
        except OSError:
            break
        if not data:
            break
        out += data
    os.close(master)
    return p.wait(), out.replace(b'\r\n', b'\n').decode(errors='replace')

ITEM = re.compile(r'(\x1b\[\d;\d+m)(.*?)\x1b\[m([/@|=*]?)( *)')

def parse(out):
    """Turns the columns back into lists, one for each directory."""
    sections, items = [], []
    for y, line in enumerate(out.split('\n')):
        if '\x1b' not in line:
            sections.append([i[2:] for i in sorted(items)])
            sections.append(line)
            items = []
            continue
        x = 0
        for color, name, suffix, spaces in ITEM.findall(line):
            items.append((x, y, color, name, suffix))
            x += len(name + suffix + spaces)
    return sections

def make(path, depth=0):
    style = random.random()
    for _ in range(random.choice([0, 1, 5, 30, 200])):
        length = random.randint(1, 4) if style < 0.3 else random.choice([2, 5, 8, 12, 30])
        name = path + '/' + random.choice(['', '', '', '.']) + ''.join(random.choices('abcdeXYZ019_- .' if style < 0.7 else 'abcxyz', k=length)).strip(' .-')
        if style > 0.9:
            name += random.choice(['é', '\x01', '日本'])
        if os.path.lexists(name) or name.endswith('/'):
            continue
        kind = random.random()
        if kind < 0.15:
            os.mkdir(name)
            if depth < 1:
                make(name, depth + 1)
        elif kind < 0.25:
            os.symlink(random.choice(['.', 'missing', '/bin/busybox']), name)
        elif kind < 0.3:
            os.mkfifo(name)
        elif kind < 0.33 and len(name) < 90:
            socket.socket(socket.AF_UNIX).bind(name)
        else:
            open(name, 'w').close()
            os.chmod(name, random.choice([0o644, 0o755, 0o600, 0o4755, 0]))

failed = better = 0
for i in range(count):
    cwd = tempfile.mkdtemp(dir=dir)
    make(cwd)
    options = [['-' + c for c in random.sample('aAFpr', random.randint(0, 2))], [], ['-a'], ['-l'], ['-1'], ['-t'], ['-d']][random.randrange(7)]
    names = os.listdir(cwd)
    paths = [] if random.random() < 0.5 else random.sample(names, min(len(names), random.choice([1, 2, 5, 30])))
    paths += random.choice([[]] * 10 + [['missing'], ['/dev/null'], ['.']])
    columns = random.choice([20, 40, 60, 80, 88, 200])
    env = {'PATH': '/bin', 'TERM': 'xterm-256color'}
    ours, theirs = ls(options + paths, columns, cwd, env), ls(options + paths, columns, cwd, {**env, 'SHELLIX_BUILTINS': '0'})
    problem = None
    if ours != theirs:
        plain = re.sub(r'\x1b\[[\d;]*m', '', ours[1])
        if ours[0] != theirs[0] or parse(ours[1]) != parse(theirs[1]):
            problem = 'different'
        elif ours[1].count('\n') > theirs[1].count('\n'):
            problem = 'more lines'
        elif any(len(line) >= columns and '  ' in line.strip() for line in plain.split('\n')):
            problem = 'too wide'
        better += 1
    if problem is not None:
        failed += 1
        print(problem, options, paths, columns, '\n  built in', repr(ours)[:600], '\n  busybox ', repr(theirs)[:600])
    shutil.rmtree(cwd)
shutil.rmtree(dir)
print(f'{failed} of {count} wrong, {better} with other columns')
sys.exit(failed != 0)
