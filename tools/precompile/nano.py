# Types into nano, for train.sh
import os, pty, select, sys, time

def run(args, keys):
    pid, fd = pty.fork()
    if pid == 0:
        os.environ['TERM'] = 'xterm-256color'
        os.execvp(args[0], args)
    time.sleep(1)
    for key in keys:
        os.write(fd, key)
        end = time.time() + .4
        while time.time() < end:
            if select.select([fd], [], [], .1)[0]:
                try:
                    os.read(fd, 65536)
                except OSError:
                    break
    os.close(fd)
    os.waitpid(pid, 0)

down, up, right, page_down, page_up = b'\x1b[B', b'\x1b[A', b'\x1b[C', b'\x1b[6~', b'\x1b[5~'
run(['nano', '/tmp/e.c'], [b'int added(int x) { return x; }\r', page_down * 3, page_up + down * 2 + right * 4,
    b'\x17stdio\r', b'\x0b\x0b\x15\x15', b'\x7f\x7f\x7fabc def', b'\x1bu\x1be', b'\x0f', b'\r', b'\x18'])
run(['nano', '-l', '/tmp/e.c'], [page_down, b'second edit\r', up, b'more text, with (some) "symbols"', b'\x0f', b'\r', b'\x18'])
