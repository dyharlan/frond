#!/usr/bin/env python3
"""Psion Revo runner commands on the control socket, on the real ROM.

serial-mode keeps what held the dock port when the new attachment won't start. The Psion jobs over Frond's
PLP link: files on C:, a .sis install (PLP_JOBS's --write-sis), launch, backup and restore, and a failed job
loading its checkpoint. REVO_ROM is the 1.06 (390) image; without it the test is skipped (exit 77).
REVO_ENGINE is exact (the default) or fast.
"""
import importlib.util
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
# The desktop app doesn't list the Revo yet; its runner takes the control socket for tests.
os.environ['FROND_TEST_DESKTOP_ANY'] = '1'
CORE = Path(os.environ.get('FROND_CORE') or ROOT / 'out/frond')

spec = importlib.util.spec_from_file_location('core_control', ROOT / 'tests/core-control.py')
core_control = importlib.util.module_from_spec(spec)
sys.path.insert(0, str(ROOT / 'tests'))
spec.loader.exec_module(core_control)
# The test runs under heavy build already: the core starts without heavy emulator.
_which = core_control.shutil.which
core_control.shutil.which = lambda name, *rest: None if name == 'heavy' else _which(name, *rest)


def check_serial_restore(c):
    assert c.ok('serial-mode', 'printer', code='serial').startswith('printer')
    # A TCP port already taken: the listener won't open and the printer stays on.
    busy = socket.socket()
    busy.bind(('127.0.0.1', 0))
    busy.listen(1)
    port = busy.getsockname()[1]
    try:
        text = c.fails('serial-mode', f'tcp:{port}', code='serial')
        assert text.endswith('The serial port is as it was.'), text
        assert c.ok('serial-state').startswith('printer'), c.ok('serial-state')
        assert c.ok('serialprinter', 'status') == 'printer idle'
        # The same from a TCP endpoint to another one taken.
        free = socket.socket()
        free.bind(('127.0.0.1', 0))
        other = free.getsockname()[1]
        free.close()
        assert c.ok('serial-mode', f'tcp:{other}', code='serial').startswith('tcp ')
        c.fails('serial-mode', f'tcp:{port}', code='serial')
        assert c.ok('serial-state').startswith(f'tcp 127.0.0.1:{other}'), c.ok('serial-state')
    finally:
        busy.close()
    assert c.ok('serial-mode', 'off', code='serial') == 'off'


def names(listing):
    """psion-files' text as {name: (kind, size)}."""
    lines = listing.splitlines()
    assert lines[0].startswith('space\t'), listing
    out = {}
    for line in lines[1:]:
        kind, size, name = line.split('\t')
        out[bytes.fromhex(name).decode()] = (kind, int(size))
    return out


def two(a, b):
    return a.encode().hex() + '\n' + b.encode().hex()


def check_psion_jobs(c, root):
    sis = root / 'FrondTest.sis'
    subprocess.run([os.environ['PLP_JOBS'], '--write-sis', str(sis)], check=True)
    top = names(c.ok('psion-files', '/', code='files'))
    assert top.get('System', ('',))[0] == 'd' and top.get('Documents', ('',))[0] == 'd', top
    text = c.ok('install', str(sis), code='done')
    assert text.startswith('Frond test installed'), text
    docs = names(c.ok('psion-files', '/Documents', code='files'))
    assert docs.get('Frond test.txt', ('',))[0] == 'f' and 'Frond inner.txt' in docs, docs
    got = root / 'got.txt'
    c.ok('psion-get', two(str(got), '/Documents/Frond test.txt'), code='exported')
    assert got.stat().st_size == docs['Frond test.txt'][1]
    put = root / 'put.txt'
    put.write_bytes('Caf\u00e9 from the host\r\n'.encode())
    c.ok('psion-put', two(str(put), '/Documents/Caf\u00e9.txt'), code='changed')
    c.ok('psion-rename', two('/Documents/Caf\u00e9.txt', 'Menu.txt'), code='changed')
    c.ok('psion-mkdir', '/Documents/Folder', code='changed')
    docs = names(c.ok('psion-files', '/Documents', code='files'))
    assert docs.get('Menu.txt') == ('f', put.stat().st_size) and docs.get('Folder', ('',))[0] == 'd', docs
    c.ok('psion-delete', '/Documents/Folder', code='changed')
    back = root / 'back.txt'
    c.ok('psion-get', two(str(back), '/Documents/Menu.txt'), code='exported')
    assert back.read_bytes() == put.read_bytes()
    c.fails('psion-get', two(str(back), '/Documents/Missing'), code='psion')
    c.fails('psion-files', '/Documents/a*b', code='argument')
    assert c.ok('launch-app', 'Calc', code='done') == 'Calc started.'
    backup = root / 'backup'
    text = c.ok('psion-backup', str(backup), code='done')
    assert text.startswith('Backed up '), text
    assert (backup / 'C' / 'Documents' / 'Menu.txt').read_bytes() == put.read_bytes()
    c.ok('psion-delete', '/Documents/Menu.txt', code='changed')
    text = c.ok('psion-restore', str(backup), code='done')
    assert text.startswith('Restored '), text
    assert 'Menu.txt' in names(c.ok('psion-files', '/Documents', code='files'))
    # A failed job loads the checkpoint from before it.
    bad = root / 'bad.sis'
    bad.write_bytes(b'not a sis')
    text = c.fails('install', str(bad), code='psion')
    assert text.endswith('The Psion is as it was before.'), text
    # Not while something else holds the dock port.
    c.ok('serial-mode', 'printer', code='serial')
    assert 'dock port is in use' in c.fails('psion-files', '/', code='busy')
    c.ok('serial-mode', 'off', code='serial')


def main():
    rom = os.environ.get('REVO_ROM')
    if not rom or not Path(rom).is_file():
        print('revo-control: skipped, no REVO_ROM')
        return 77
    engine = os.environ.get('REVO_ENGINE', 'exact')
    (ROOT / 'build').mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='revo-control-', dir=ROOT / 'build') as work:
        root = Path(work)
        c = core_control.Client(CORE, [rom, '--engine', engine, '--speed', 'uncapped'], root, 'revo')
        try:
            check_serial_restore(c)
            check_psion_jobs(c, root)
            c.quit()
        except AssertionError as error:
            print(f'revo-control: FAIL, {error}')
            print((root / 'revo.log').read_text(errors='replace')[-2000:])
            return 1
    print('revo-control: ok')
    return 0


if __name__ == '__main__':
    sys.exit(main())
