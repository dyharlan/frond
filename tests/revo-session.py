#!/usr/bin/env python3
"""Psion Revo saved state on the real ROM, through revo-boot-probe.

A Jotter note is typed on C: and the state saved; a fresh process loads it, closes Jotter and opens it again.
The loaded run must end on the same digest and screen as the run that went on without saving, and so must
that run with the poll skip off. With the same input around a reset, the note's line in Jotter's entry list
is still there after a soft reset, and after a hard one the list matches Jotter's empty one from before the
note was typed. A state cut short is refused (other ROMs' states are refused in tests/windermere-machine.cpp).
REVO_ROM is the 1.06 (390) image, without it the test is skipped (exit 77); REVO_ENGINE is exact (the
default) or fast. Evidence goes in REVO_EVIDENCE, a new folder, or a temporary one under build/.
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
PROBE = Path(os.environ.get('FROND_OBJ') or ROOT / 'build/out') / 'revo-boot-probe'

# Jotter from the icon bar, a note typed, then Ctrl+E to close it and the icon again to open it.
TYPING = [a for n, c in enumerate('h e l l o space f r o n d'.split()) for a in ('--key', f'{36 + 0.4 * n:.1f},{c}')]
OPEN = ['--tap', '31,380,195']
CLOSE = ['--key', '43,ctrl,600', '--key', '43.2,e']
REOPEN = [*CLOSE, '--tap', '47,380,195']


def probe(*args):
    engine = os.environ.get('REVO_ENGINE', 'exact')
    result = subprocess.run([str(PROBE), '--rom', os.environ['REVO_ROM'], '--engine', engine, '--every', '0', *args],
                            capture_output=True, text=True, timeout=900)
    return result.returncode, result.stdout + result.stderr


# Jotter's entry list, top line: the note's title ("hello frond") or nothing.
ENTRY = (278, 2, 424, 20)


def grey_png(path):
    """Width, height and rows of the probe's 8-bit grey PNGs (filter 0 on every row)."""
    data = Path(path).read_bytes()
    at, packed, width, height = 8, b'', 0, 0
    while at < len(data):
        size, kind = struct.unpack('>I4s', data[at:at + 8])
        body = data[at + 8:at + 8 + size]
        if kind == b'IHDR':
            width, height = struct.unpack('>II', body[:8])
        elif kind == b'IDAT':
            packed += body
        at += 12 + size
    raw = zlib.decompress(packed)
    return [raw[y * (width + 1) + 1:(y + 1) * (width + 1)] for y in range(height)]


def crop(path, box):
    left, top, right, bottom = box
    return [row[left:right] for row in grey_png(path)[top:bottom]]


def digest(output):
    return next(line for line in output.splitlines() if line.startswith('digest:'))


def main():
    rom = os.environ.get('REVO_ROM')
    if not rom or not Path(rom).is_file() or not PROBE.is_file():
        print('revo-session: skipped, set REVO_ROM and build revo-boot-probe')
        return 77
    evidence = Path(os.environ['REVO_EVIDENCE']) if os.environ.get('REVO_EVIDENCE') else \
        Path(tempfile.mkdtemp(prefix='revo-session-', dir=ROOT / 'build'))
    evidence.mkdir(parents=True, exist_ok=True)
    evidence.chmod(0o700)
    state = evidence / 'jotter-42.state'

    code, straight = probe(*OPEN, *TYPING, *REOPEN, '--seconds', '52', '--digest', '--screenshot', str(evidence / 'straight.png'))
    (evidence / 'straight.log').write_text(straight)
    assert code == 0, straight
    # The poll skip (WindermereMachine::pollSkip) passes EPOC's register waits at once with the same result.
    assert 'poll skips 0,' not in straight, straight
    code, unskipped = probe(*OPEN, *TYPING, *REOPEN, '--seconds', '52', '--digest', '--no-skip')
    (evidence / 'no-skip.log').write_text(unskipped)
    assert code == 0 and digest(unskipped) == digest(straight), (digest(unskipped), digest(straight))
    code, saving = probe(*OPEN, *TYPING, '--seconds', '42', '--save', str(state))
    (evidence / 'save.log').write_text(saving)
    assert code == 0 and 'state saved' in saving, saving
    code, loaded = probe('--load', str(state), *REOPEN, '--seconds', '52', '--digest', '--screenshot', str(evidence / 'loaded.png'))
    (evidence / 'load.log').write_text(loaded)
    assert code == 0 and 'state loaded' in loaded, loaded
    assert digest(loaded) == digest(straight), (digest(loaded), digest(straight))
    assert (evidence / 'loaded.png').read_bytes() == (evidence / 'straight.png').read_bytes()

    # The note's line in the entry list, as the loaded run shows it.
    note = crop(evidence / 'loaded.png', ENTRY)
    assert any(any(p != note[0][0] for p in row) for row in note), 'no note line in loaded.png'
    # Jotter's list with no entries, before the note is typed.
    code, output = probe(*OPEN, '--seconds', '35', '--screenshot', str(evidence / 'empty.png'))
    (evidence / 'empty.log').write_text(output)
    assert code == 0, output
    empty = crop(evidence / 'empty.png', ENTRY)
    assert empty != note, 'empty.png shows the note line'
    # The same reopen after a soft reset (C: kept) shows that line, after a hard reset (C: cleared) the empty list.
    for kind, want in (('soft', note), ('hard', empty)):
        code, output = probe('--load', str(state), *CLOSE, '--reset', f'46,{kind}', '--tap', '80,380,195',
                             '--seconds', '86', '--screenshot', str(evidence / f'{kind}.png'))
        (evidence / f'{kind}.log').write_text(output)
        assert code == 0 and f'{kind} reset' in output, output
        assert crop(evidence / f'{kind}.png', ENTRY) == want, f'{kind} reset: entry line is not {"the note" if want is note else "empty"}'

    # A state cut short is refused.
    data = state.read_bytes()
    short = evidence / 'short.state'
    short.write_bytes(data[:-7])
    code, output = probe('--load', str(short), '--seconds', '43')
    assert code == 1 and 'not loaded' in output, output
    print(f'revo-session: ok ({digest(loaded)}), evidence in {evidence}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
