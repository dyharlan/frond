#!/usr/bin/env python3
"""Psion Revo runner commands on the control socket, on the real ROM.

serial-mode keeps what held the dock port when the new attachment won't start. REVO_ROM is the 1.06 (390)
image; without it the test is skipped (exit 77). REVO_ENGINE is exact (the default) or fast.
"""
import importlib.util
import os
from pathlib import Path
import socket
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
            c.quit()
        except AssertionError as error:
            print(f'revo-control: FAIL, {error}')
            print((root / 'revo.log').read_text(errors='replace')[-2000:])
            return 1
    print('revo-control: ok')
    return 0


if __name__ == '__main__':
    sys.exit(main())
