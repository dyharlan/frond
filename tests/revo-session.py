#!/usr/bin/env python3
"""Psion Revo saved state on the real ROM, through revo-boot-probe.

A Jotter note is typed on C: and the state saved; a fresh process loads it, closes Jotter and opens it again.
The loaded run must end on the same digest and screen as the run that went on without saving, and the note
must be there (a hard reset's empty Jotter looks different). A state cut short is refused (other ROMs' states
are refused in tests/windermere-machine.cpp).
REVO_ROM is the 1.06 (390) image; without it the test is skipped (exit 77). Evidence goes in REVO_EVIDENCE,
a new folder, or a temporary one under build/.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PROBE = Path(os.environ.get('FROND_OBJ') or ROOT / 'build/out') / 'revo-boot-probe'

# Jotter from the icon bar, a note typed, then Ctrl+E to close it and the icon again to open it.
TYPING = [a for n, c in enumerate('h e l l o space f r o n d'.split()) for a in ('--key', f'{36 + 0.4 * n:.1f},{c}')]
OPEN = ['--tap', '31,380,195']
CLOSE = ['--key', '43,ctrl,600', '--key', '43.2,e']
REOPEN = [*CLOSE, '--tap', '47,380,195']


def probe(*args):
    result = subprocess.run([str(PROBE), '--rom', os.environ['REVO_ROM'], '--every', '0', *args],
                            capture_output=True, text=True, timeout=900)
    return result.returncode, result.stdout + result.stderr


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
    code, saving = probe(*OPEN, *TYPING, '--seconds', '42', '--save', str(state))
    (evidence / 'save.log').write_text(saving)
    assert code == 0 and 'state saved' in saving, saving
    code, loaded = probe('--load', str(state), *REOPEN, '--seconds', '52', '--digest', '--screenshot', str(evidence / 'loaded.png'))
    (evidence / 'load.log').write_text(loaded)
    assert code == 0 and 'state loaded' in loaded, loaded
    assert digest(loaded) == digest(straight), (digest(loaded), digest(straight))
    assert (evidence / 'loaded.png').read_bytes() == (evidence / 'straight.png').read_bytes()

    # The same reopen after a hard reset finds Jotter empty.
    code, wiped = probe('--load', str(state), *CLOSE, '--reset', '46,hard', '--tap', '80,380,195',
                        '--seconds', '86', '--screenshot', str(evidence / 'wiped.png'))
    (evidence / 'wiped.log').write_text(wiped)
    assert code == 0, wiped
    assert (evidence / 'wiped.png').read_bytes() != (evidence / 'loaded.png').read_bytes()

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
