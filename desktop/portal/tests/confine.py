# SPDX-License-Identifier: GPL-3.0-or-later
"""Constrained pointer, sibling surfaces and focus changes, all on disposable sockets."""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def wait(test):
    for _ in range(250):
        if test():
            return
        assert server.poll() is None
        assert not client or client.poll() is None
        time.sleep(.01)
    raise AssertionError(log.read_text())


def lock():
    for _ in range(8):
        try:
            msg, addr = host.recvfrom(128)
        except socket.timeout:
            continue
        if msg == f'LOCK {server.pid} 2'.encode():
            host.sendto(b'ACTIVE 2', addr)
            return addr
    raise AssertionError('no request from the confined surface')


with tempfile.TemporaryDirectory(prefix='portal-confine-') as tmp, \
        socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as host:
    base = Path(tmp)
    log = base / 'client.log'
    env = dict(PATH=os.environ['PATH'], HOME=tmp, XDG_RUNTIME_DIR=tmp,
               APFELKERN_SHM_ONLY='1', TUX_SESSION_DIR=tmp, __GL_SHADER_DISK_CACHE='0',
               QT_QPA_PLATFORM='offscreen')
    host.bind(tmp + '/capture.sock')
    host.settimeout(.3)
    server = subprocess.Popen([sys.argv[1], tmp], env=env)
    client = None
    try:
        wait(lambda: (base / 'apfelkern-0').is_socket())
        with log.open('wb') as output:
            client = subprocess.Popen([sys.argv[2], 'confine'], env=env, stdout=output)
        wait(lambda: (base / 'win-3.json').is_file())
        assert json.loads((base / 'win-3.json').read_bytes())['parent'] == 2
        with (base / 'input/events').open('wb', buffering=0) as pipe:
            pipe.write(b'2 focus 1\n2 move 20 30\n')
            addr = lock()
            wait(lambda: 'confined' in log.read_text().splitlines())
            # Cross the boundary and keep sliding along it, then reach the opposite corner.
            for delta in (b'100 2', b'1 5', b'-150 -80'):
                host.sendto(b'REL 2 ' + delta, addr)
            wait(lambda: log.read_text().count('delta ') == 3)
            # AppKit hit-tests subviews while the virtual cursor is confined to
            # the parent. Other top-levels must never feed that capture.
            pipe.write(b'1 scroll 1 0 5 5\n1 button 273 1 5 5\n1 button 273 0 5 5\n')
            pipe.write(b'3 scroll 0 1 5 5\n3 button 272 1 5 5\n3 button 272 0 5 5\n3 button 274 1 5 5\n')
            pipe.write(b'1 focus 1\n')
            wait(lambda: 'unconfined' in log.read_text().splitlines())
            host.sendto(b'REL 2 9 9', addr)
            pipe.write(b'2 focus 1\n2 move 20 30\n')
            lock()
            wait(lambda: log.read_text().splitlines().count('confined') == 2)
            pipe.write(b'2 scroll 0 -1 20 30\n2 focus 0\n2 close\n')
        assert client.wait(timeout=3) == 0
        lines = log.read_text().splitlines()
        print('\n'.join(lines))
        assert [s for s in lines if s.startswith('focus ')] == ['focus 2', 'focus 1', 'focus 2']
        assert [s for s in lines if s.startswith('axis ')] == ['axis 0 -10.000', 'axis 0 10.000']
        assert [s for s in lines if s.startswith('button ')] == ['button 272 1', 'button 272 0', 'button 274 1', 'button 274 0']
        assert [s for s in lines if s.startswith('move ')][1:4] == [
            'move 49.00 32.00', 'move 49.00 37.00', 'move 10.00 20.00']
        assert lines.count('unconfined') == 2
        assert sum(s.startswith('delta ') for s in lines) == 3
        print('PASS confinement edges, captured child clicks and scroll, isolated focus and reactivation')
    finally:
        for p in (client, server):
            if p and p.poll() is None:
                p.terminate()
                p.wait(timeout=2)
