#!/usr/bin/env python3
"""Compares the commands in kernel/builtin.c with the ones in busybox.

Run this inside Shellix: compare.py [number of tests] [seed]
"""
import os
import random
import shutil
import subprocess
import sys
import tempfile

count = int(sys.argv[1]) if len(sys.argv) > 1 else 1000
random.seed(int(sys.argv[2]) if len(sys.argv) > 2 else 1)

dir = tempfile.mkdtemp()
os.mkdir(dir + '/bin')
for name in 'base64 cut egrep fgrep grep gunzip gzip md5sum sha1sum sha256sum sha512sum sort wc zcat'.split():
    os.symlink('/bin/busybox', f'{dir}/bin/{name}')

WORDS = [b'a', b'b', b'ab', b'foo', b'bar', b'Foo', b'10', b'9', b'-3', b'1e2', b'0.5', b' 7', b'+4', b'0x1f', b'.', b'',
         b'x\xc3\xa9y', b'\xff', b'\x01', b'a\rb', b'\x0b', b'\x7f']

def text():
    kind = random.random()
    if kind < 0.05:
        return b''
    if kind < 0.1:
        return os.urandom(random.randrange(3000))
    words = random.sample(WORDS, random.randint(2, len(WORDS)))
    if random.random() < 0.15:
        words.append(b'\0')
    if random.random() < 0.6:
        words = [w for w in words if w.isascii() and b'\0' not in w]
    words = words or [b'foo']
    sep = random.choice([b' ', b'\t', b':', b',', b''])
    lines = [sep.join(random.choices(words, k=random.randrange(7))) for _ in range(random.choice([1, 5, 40, 400]))]
    if random.random() < 0.05:
        lines.append(b'foo ' * 600000)
    return b'\n'.join(lines) + random.choice([b'\n', b'\n', b''])

def flags(letters, most=3):
    chosen = random.sample(letters, random.randint(0, min(most, len(letters))))
    if not chosen:
        return []
    return ['-' + ''.join(chosen)] if random.random() < 0.5 else ['-' + c for c in chosen]

def command():
    name = random.choice(['sort', 'sort', 'grep', 'grep', 'wc', 'cut', 'cut', 'gzip', 'sum', 'base64'])
    if name == 'sort':
        return ['sort'] + flags('nrus')
    if name == 'grep':
        name = random.choice(['grep', 'grep', 'egrep', 'fgrep'])
        return [name] + flags('cnvqlHhFE') + [random.choice(['foo', 'a', 'ab', 'o b', '10', 'nothing', 'F', '-3', 'a.b', '.', 'é', ':', ''])]
    if name == 'wc':
        return ['wc'] + flags('lwcmL')
    if name == 'cut':
        fields = random.choice(['1', '2', '1,3', '2-', '2-3', '1-2,4', '3,1', '-2', '1,2-', '9', '0', '2-2', '1-1,2-3,5-', '1,1'])
        options = [['-f', fields], ['-f' + fields]][random.randrange(2)]
        if random.random() < 0.8:
            options += random.choice([['-d', ' '], ['-d:'], ['-d,'], ['-d', 'a']])
        return ['cut'] + options + flags('s')
    if name == 'sum':
        return [random.choice(['md5sum', 'sha1sum', 'sha256sum', 'sha512sum'])]
    if name == 'base64':
        return ['base64'] + random.choice([[], [], ['-w', '20']])
    return None

def run(args, cwd, builtin, stdin):
    env = {'PATH': dir + '/bin:/bin:/usr/bin', 'LANG': random_lang}
    if not builtin:
        env['SHELLIX_BUILTINS'] = '0'
    p = subprocess.run(args, cwd=cwd, env=env, input=stdin, capture_output=True)
    files = {}
    for name in sorted(os.listdir(cwd)):
        st = os.stat(f'{cwd}/{name}')
        files[name] = (open(f'{cwd}/{name}', 'rb').read(), oct(st.st_mode), int(st.st_mtime) < 2000000)
    return p.returncode, p.stdout, p.stderr, files

def fresh(files):
    cwd = tempfile.mkdtemp(dir=dir)
    for name, (contents, mode) in files.items():
        with open(f'{cwd}/{name}', 'wb') as f:
            f.write(contents)
        os.chmod(f'{cwd}/{name}', mode)
        os.utime(f'{cwd}/{name}', (1000000, 1000000))
    return cwd

def both(args, files, stdin=b''):
    results = []
    for builtin in (True, False):
        cwd = fresh(files)
        results.append(run(args, cwd, builtin, stdin))
        shutil.rmtree(cwd)
    return results

def short(x):
    return repr(x)[:300]

def report(args, files, stdin, ours, theirs):
    print('DIFFERENT:', args, 'stdin:' + short(stdin) if stdin else {k: short(v[0]) for k, v in files.items()})
    for what, x, y in zip(('status', 'output', 'errors', 'files'), ours, theirs):
        if x != y:
            print(f'  {what}: built in {short(x)}\n  {what}: busybox  {short(y)}')

def gzip_tests():
    """The compressed data is different, so check that each can read the other's."""
    data = text()
    level = random.choice([[], ['-1'], ['-9']])
    keep = random.choice([[], ['-k']])
    mode = random.choice([0o644, 0o600, 0o755])
    problems = []
    ours, theirs = both(['gzip'] + level + keep + ['f'], {'f': (data, mode)})
    strip = lambda r: (r[0], r[1], r[2], {k: v[1:] for k, v in r[3].items()})
    if strip(ours) != strip(theirs):
        problems.append(('gzip', strip(ours), strip(theirs)))
    ours_gz, theirs_gz = ours[3]['f.gz'][0], theirs[3]['f.gz'][0]
    if ours_gz[:8] != theirs_gz[:8] or ours_gz[9] != theirs_gz[9]:
        problems.append(('header', ours_gz[:10], theirs_gz[:10]))
    piped = both(['gzip', '-c'], {}, data)[0][1]
    for gz in (ours_gz, theirs_gz, piped, ours_gz + theirs_gz, ours_gz + b'garbage', ours_gz[:-3], ours_gz[:len(ours_gz) // 2],
               ours_gz[:-6] + b'xxxxxx', b'not gzip', b''):
        bad = gz not in (ours_gz, theirs_gz, piped, ours_gz + theirs_gz)
        for args, files, stdin in ((['gunzip'] + keep + ['f.gz'], {'f.gz': (gz, mode)}, b''), (['gunzip', '-c', 'f.gz'], {'f.gz': (gz, mode)}, b''),
                                   (['zcat'], {}, gz), (['gzip', '-d'], {}, gz)):
            ours, theirs = both(args, files, stdin)
            if bad:
                # Only whether it worked has to be the same
                ours = (ours[0], bool(ours[2]), sorted(ours[3]))
                theirs = (theirs[0], bool(theirs[2]), sorted(theirs[3]))
            elif not args[-1].startswith('f') and ours[1] != data * (2 if gz == ours_gz + theirs_gz else 1):
                problems.append((args, 'wrong contents', ''))
            if bad and args == ['zcat'] and ours[0] == 1:
                continue # busybox says this worked, but it didn't
            if ours != theirs:
                problems.append((args, (short(gz), ours), theirs))
    return problems

failed = 0
for i in range(count):
    random_lang = random.choice(['C.UTF-8', 'C'])
    args = command()
    if args is None:
        problems = gzip_tests()
        failed += bool(problems)
        for what, x, y in problems:
            print('DIFFERENT:', what, '\n  built in', short(x), '\n  busybox ', short(y))
        continue
    files, stdin = {}, b''
    if random.random() < 0.3:
        stdin = text()
    else:
        for name in random.sample(['f', 'g', 'h h'], 1 if args[0] == 'base64' else random.choice([1, 1, 2, 3])):
            files[name] = (text(), 0o644)
    args += list(files)
    if random.random() < 0.05:
        args.append(random.choice(['missing', '.', '-', '-r']))
    ours, theirs = both(args, files, stdin)
    if ours != theirs:
        failed += 1
        report(args, files, stdin, ours, theirs)
shutil.rmtree(dir)
print(f'{failed} of {count} different')
sys.exit(failed != 0)
