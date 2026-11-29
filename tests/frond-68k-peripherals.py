#!/usr/bin/env python3
"""frond-68k peripheral and workflow checks on private Pilot, IIIx, Palm III and CLIE T415 ROMs: piezo tones, backlight, sleep
and wake, beaming a memo both ways with a IIIx, serial HotSync with pilot-link over a PTY, TCP and a Unix socket, the unix: endpoints, the ARM card swap flags refused, and installing, launching, listing
and exporting databases. Each ROM boots to the launcher once; every check starts from that
session. --only ppp also dials out over serial PPP to slirp and fetches example.com, --only
directppp uses the built-in serial PPP server, --only
modem does the same through the snap-on modem (--serial modem) and --only irphone through the
infrared phone (--irda phone). --only modemsync HotSyncs over the modem both ways: Modem Sync to the
HotSync number through --modem-sync pty, then Network HotSync over PPP to pilot-xfer on net:.
--only irsync HotSyncs over infrared to the Sync Manager (--irda sync).

ROMs come from --rom, else the IIIx 3.1 ROM in the private firmware folder; with none the checks
are skipped. A ROM whose name has T400 runs as the CLIE T415 at 320x320 through palm_boot.HalfCore. The probe PRCs are built with tools/build-palm-probe.py when m68k-palmos-gcc and the
Palm OS 3.5 SDK are there (--sdk), else the checks that need them are skipped. For the Pilots,
pass --device and --rom. Their default checks cover serial HotSync, piezo, contrast, sleep, battery
readings and the low-battery alert, plus backlight on the PalmPilot Personal and Professional."""
import argparse
import os
import re
import signal
import socket
import stat
import struct
import array
import shutil
import subprocess
import sys
import tempfile
import time
import wave
import zipfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OBJ = Path(os.environ.get('FROND_OBJ') or ROOT / 'build/out')
sys.path.insert(0, str(ROOT / 'tools'))
import palm_boot  # noqa: E402
import boot_fixture  # noqa: E402
from wait_for import wait_until, WaitTimeout  # noqa: E402
from guest_process import run_guest  # noqa: E402

CHECKS = ['tones', 'backlight', 'contrast', 'sleep', 'beam', 'serial', 'usb', 'unix', 'card-flags', 'databases', 'ppp', 'directppp', 'modem', 'irphone',
          'modemsync', 'irprint', 'irsync', 'keyboard', 'pilot-sync', 'pilot-battery', 'pilot-warning', 'pilot-flash']
# Checks outside the default suite for the other Palm models.
OPT_IN = {'ppp', 'directppp', 'modem', 'irphone', 'modemsync', 'irprint', 'irsync', 'keyboard', 'pilot-sync', 'pilot-battery',
          'pilot-warning', 'pilot-flash'}
T415_ROM = 'Sony/CLIE-T400/Sony-Clie-T400.rom'
# The device under test; main() sets it from each ROM's name.
DEVICE = 'palm-iiix'
# Devices with the IIIx's 160x160 input layout and piezo.
PILOT_UPGRADES = ('pilot-2mb-upgrade', 'pilot-original-2mb-upgrade')
IIIX_LIKE = ('palm-iiix', 'palm-iii', *PILOT_UPGRADES)
PALMPILOTS = ('pilot-professional', 'pilot-personal')
PILOTS = ('pilot-1000', 'pilot-5000', *PALMPILOTS)
PILOT_CHECKS = ['tones', 'backlight', 'contrast', 'sleep', 'serial', 'pilot-battery', 'pilot-warning']
HELLO = Path.home() / 'Projects/palm/hello/Hello.prc'
FRONDBENCH = OBJ / 'frondbench/FrondBench.prc'
PROBES = {'tone68k': 'FrondTone68k', 'alarm68k': 'FrondAlarm68k', 'battery68k': 'FrondBattery68k',
          'flash68k': 'FrondFlash68k', 'ppp68k': 'FrondPPP68k',
          'irprint68k': 'FrondIRPrint68k', 'kbd68k': 'FrondKeyboard68k'}


class Skip(Exception):
    pass


def tones(path, gap_ms=20):
    """(start s, length s, frequency Hz) of each burst of rising edges in a mono WAV."""
    with wave.open(str(path)) as w:
        rate, data = w.getframerate(), array.array('h', w.readframes(w.getnframes()))
    bursts, edges = [], []
    for i in range(1, len(data)):
        if data[i] - data[i - 1] > 2000:
            if edges and i - edges[-1] > rate * gap_ms / 1000:
                bursts.append(edges)
                edges = []
            edges.append(i)
    if edges:
        bursts.append(edges)
    return [(e[0] / rate, (e[-1] - e[0]) / rate, (len(e) - 1) / ((e[-1] - e[0]) / rate))
            for e in bursts if len(e) > 2]


def is_tone(line, frequency):
    found = re.match(r'tone: ([\d.]+) Hz', line)
    return bool(found) and abs(float(found.group(1)) - frequency) <= frequency * 0.01


class Machine:
    """One frond-68k process on a session, with helpers for the checks."""

    def __init__(self, image, root, name, *args, device=None):
        self.root = root / name
        self.root.mkdir(parents=True, exist_ok=True)
        self.device = device or DEVICE
        self.core = palm_boot.Core([image, '--device', self.device], self.root / 'log.txt', *args)
        self.launcher = palm_boot.launcher_check(self.device)
        # 320x320 devices run the IIIx's coordinates and checks at half size.
        if palm_boot.rom_device(self.device)['setup'] == 'iiix-hires':
            self.core = palm_boot.HalfCore(self.core)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.core.close()

    def send(self, command, expect, timeout=30):
        return self.core.send(command, expect, timeout).strip()

    def frame(self, name):
        return self.core.frame(self.root / name)

    def install(self, prc):
        reply = self.send(f'install "{prc}"', 'install')
        if 'successful' not in reply:
            raise AssertionError(f'{prc.name}: {reply}')

    def wait_line(self, text, timeout, mark=0):
        try:
            return wait_until(lambda: next((line for line in self.core.lines[mark:] if text in line), None),
                              timeout, 0.1, f'"{text}" in the core output')
        except WaitTimeout:
            raise AssertionError(f'no "{text}" in {timeout} s')

    def wait_tone(self, frequency, timeout, mark=0):
        """Waits for a tone within 1% of frequency; each ROM rounds the piezo's divider its own way
        (OS 3.0 plays 1500 Hz as 1499.7, 3.1 as 1501)."""
        try:
            return wait_until(lambda: next((line for line in self.core.lines[mark:] if is_tone(line, frequency)), None),
                              timeout, 0.1, f'a {frequency} Hz tone in the core output')
        except WaitTimeout:
            raise AssertionError(f'no {frequency} Hz tone in {timeout} s')

    def settle(self, name, check, deadline=10):
        """Frames of name until check(rows) holds or the deadline passes; returns the last rows. The caller
        asserts on them as before."""
        rows = self.frame(name)
        end = time.monotonic() + deadline
        while not check(rows) and time.monotonic() < end:
            time.sleep(0.2)
            rows = self.frame(name)
        return rows

    def stable_frame(self, name, deadline=10, gap=0.2):
        """A frame that two reads in a row agree on, so the panel has finished redrawing."""
        before = self.frame(name)
        end = time.monotonic() + deadline
        while time.monotonic() < end:
            time.sleep(gap)
            rows = self.frame(name)
            if rows == before:
                return rows
            before = rows
        return before


def check_tones(rom, session, root, probes):
    """The tone probe's 440, 1000 and 2500 Hz, 300 ms each, and the Info sound, in the WAV and
    the tone log."""
    wav = root / 'tones' / 'tones.wav'
    with Machine(session, root, 'tones', '--audio-output', wav, '--tone-log') as m:
        pilot = m.device in PILOTS
        m.install(probes['tone68k'])
        mark = len(m.core.lines)
        m.core.launch('Frond tones')
        if pilot:
            m.wait_tone(2500, 30, mark)
            tone_end = next(i for i, line in enumerate(m.core.lines[mark:], mark) if is_tone(line, 2500))
            m.wait_line('tone: -1.0', 5, tone_end + 1)
        else:
            m.wait_tone(500, 30)
            m.wait_line('tone: -1.0', 5, len(m.core.lines) - 1)
        state = m.send('sound-state', 'sound:')
    if 'off, no device, tones' not in state:
        raise AssertionError(state)
    found = tones(wav)
    expected = [(440, .3), (1000, .3), (2500, .3)]
    if pilot:
        start = next((i for i, (_, _, hz) in enumerate(found) if abs(hz - 440) < 9), len(found))
        measured = found[start:start + 3]
        if len(measured) != 3:
            raise AssertionError(f'tones {found}')
    else:
        if len(found) < 4:
            raise AssertionError(f'tones {found}')
        measured = found[-4:-1]
        # The Info sound: 500 Hz, short.
        if abs(found[-1][2] - 500) > 10 or found[-1][1] > 0.2:
            raise AssertionError(f'info sound {found[-1]}')
    # The guest ends a tone on its own timer, which on OS 3.1 steps about 16 ms, so a tone runs 300 to 336 ms
    # depending on where the start falls in a step.
    for (frequency, length), (_, got_length, got) in zip(expected, measured):
        if abs(got - frequency) > frequency * 0.02 or abs(got_length - length) > 0.04:
            raise AssertionError(f'{frequency} Hz for {length} s, got {got:.1f} Hz for {got_length:.3f} s')
    gaps = [second[0] - first[0] - first[1] for first, second in zip(measured, measured[1:])]
    if any(abs(g - 0.3) > 0.05 for g in gaps):
        raise AssertionError(f'gaps {gaps}')
    return 'tones ' + ', '.join(f'{f:.1f} Hz {l * 1000:.0f} ms' for _, l, f in (measured if pilot else found[-4:]))


def pilot_panel(rows):
    """The launcher background is inside its border, below the battery row text."""
    return tuple(rows[155][16:19])


def panel(rows):
    """The panel colour at the left edge of the later launchers."""
    return tuple(rows[100][0:3])


def backlight_is(m, state, deadline=10):
    """Waits for backlight-state to report state; the caller still asserts on the reply."""
    end = time.monotonic() + deadline
    while state not in m.send('backlight-state', 'backlight:') and time.monotonic() < end:
        time.sleep(0.2)


def check_backlight(rom, session, root, probes):
    """Holding power for 2.5 s turns the backlight on and the panel green; again turns it off.
    The lit state survives a save and reload."""
    if (DEVICE in PILOTS and DEVICE not in PALMPILOTS) or DEVICE == 'pilot-original-2mb-upgrade':
        raise Skip(f'{DEVICE} has no backlight')
    read_panel = pilot_panel if DEVICE in PALMPILOTS else panel
    with Machine(session, root, 'backlight') as m:
        r = m.root
        if 'off' not in m.send('backlight-state', 'backlight:'):
            raise AssertionError('backlight on at start')
        unlit = read_panel(m.frame('unlit.png'))
        m.core.key(r, 'power', 2500)
        backlight_is(m, 'on')
        lit = read_panel(m.settle('lit.png', lambda rows: read_panel(rows) != unlit))
        # The IIIx's backlight is green; the T415's is a lighter blue-green, so it only has to change the panel.
        if m.device in IIIX_LIKE + PALMPILOTS:
            if not (lit[1] > lit[0] + 40 and lit[1] > lit[2] + 40) or lit == unlit:
                raise AssertionError(f'lit panel {lit} not green (unlit {unlit})')
        elif not (lit[1] > lit[0] + 30 and lit[2] > lit[0] + 30):
            raise AssertionError(f'lit panel {lit} not blue-green (unlit {unlit})')
        m.send(f'save-session "{r / "lit.frond"}"', 'wrote session')
        m.core.key(r, 'power', 2500)
        backlight_is(m, 'off')
        if 'off' not in m.send('backlight-state', 'backlight:') or read_panel(m.settle('off.png', lambda rows: read_panel(rows) == unlit)) != unlit:
            raise AssertionError('backlight not off after holding power again')
    with Machine(r / 'lit.frond', root, 'backlight-reload') as m:
        backlight_is(m, 'on')
        if 'on' not in m.send('backlight-state', 'backlight:') or read_panel(m.settle('reloaded.png', lambda rows: read_panel(rows) == lit)) != lit:
            raise AssertionError('backlight not on after reload')
    return f'panel {unlit} lit {lit}'


def check_contrast(rom, session, root, probes):
    """The Contrast setting (display contrast=) changes the panel, is kept in a saved session and
    comes back after a reload."""
    # The Pilot launcher clock can change on reload. Sample its background and border.
    def colours(rows):
        return (pilot_panel(rows), tuple(rows[100][0:3])) if DEVICE in PILOTS else tuple(map(bytes, rows))

    with Machine(session, root, 'contrast') as m:
        r = m.root
        frames = {}
        for value in (0, 50, 100):
            if f'contrast {value}' not in m.send(f'display contrast={value}', 'display:'):
                raise AssertionError(f'contrast {value} not taken')
            frames[value] = colours(m.stable_frame(f'contrast-{value}.png'))
        if len(set(frames.values())) != 3:
            raise AssertionError('contrast 0, 50 and 100 do not all look different')
        m.send(f'save-session "{r / "contrast.frond"}"', 'wrote session')
    with Machine(r / 'contrast.frond', root, 'contrast-reload') as m:
        match = lambda rows: rows is not None and colours(rows) == frames[100]
        if not match(m.settle('reloaded.png', match)):
            raise AssertionError('contrast 100 not back after reload')
    return 'contrast 0, 50 and 100 differ, 100 kept through save and reload'


def check_sleep(rom, session, root, probes):
    """Power sleeps and wakes; the alarm probe sets auto-off to 5 s and an alarm 20 s ahead. The
    machine turns itself off, is saved asleep and quit; a fresh process loads it asleep and the
    alarm wakes it at its time, with the probe's tones and its alarm text on the LCD. A machine
    saved asleep also wakes from the power button after a reload."""
    def wake(m):
        m.core.key(m.root, 'power', 150)

        def ready(rows):
            return rows is not None and (m.launcher(rows) or (
                m.device in PILOTS and m.device not in PALMPILOTS and
                palm_boot.pilot_form(rows) and palm_boot.iii_prefs(rows)))

        rows = m.settle('awake.png', ready)
        if not ready(rows):
            raise AssertionError('power did not wake the machine')
        if not m.launcher(rows):
            # The Palm OS 1.0 launcher is a popup, dismissed when the Pilot sleeps.
            m.core.tap(m.root, 13, 178)
            m.core.wait_frame(m.root / 'awake-launcher.png', m.launcher, 10)

    with Machine(session, root, 'sleep-power') as m:
        r = m.root
        m.settle('start.png', lambda rows: rows is not None and m.launcher(rows))
        m.core.key(r, 'power', 150)
        if m.settle('asleep.png', lambda rows: rows is None) is not None:
            raise AssertionError('LCD on after power')
        m.send(f'save-session "{r / "asleep.frond"}"', 'wrote session')
        wake(m)
    with Machine(r / 'asleep.frond', root, 'sleep-power-reload') as m:
        if m.settle('asleep.png', lambda rows: rows is None) is not None:
            raise AssertionError('reloaded asleep session has the LCD on')
        wake(m)

    if DEVICE in PILOTS and 'alarm68k' not in probes:
        return 'power sleeps and wakes after reload, alarm skipped without alarm68k probe'

    with Machine(session, root, 'sleep-alarm', '--tone-log') as m:
        r = m.root
        m.install(probes['alarm68k'])
        mark = len(m.core.lines)
        m.core.launch('Frond alarm')
        launched = time.monotonic() - 3
        # Auto-off is 5 s after the probe starts.
        m.settle('auto-off.png', lambda rows: rows is None, 20)
        if m.frame('auto-off.png') is not None:
            raise AssertionError('auto-off did not turn the LCD off')
        m.send(f'save-session "{r / "auto-off.frond"}"', 'wrote session')
        if any(is_tone(line, 1500) for line in m.core.lines[mark:]):
            raise AssertionError('alarm went off early')
    with Machine(r / 'auto-off.frond', root, 'sleep-alarm-reload', '--tone-log') as m:
        if m.settle('asleep.png', lambda rows: rows is None) is not None:
            raise AssertionError('reloaded auto-off session has the LCD on')
        m.wait_tone(1500, max(5, launched + 30 - time.monotonic()))
        woke = time.monotonic() - launched
        m.wait_tone(1800, 5)
        rows = m.frame('alarm.png')
        if rows is None:
            raise AssertionError('alarm did not turn the LCD on')
    return f'alarm woke the reloaded machine {woke:.1f} s after launch'


DIGITS = {'1': (61, 80), '2': (80, 80), '3': (100, 80), '4': (61, 96), '5': (80, 96), '6': (100, 96),
          '7': (61, 112), '8': (80, 112), '9': (100, 112), '0': (80, 128)}
# Beam Memo in Memo Pad's Record menu, in IIIx (160x160) coordinates: IIIx, T415.
BEAM_MEMO = dict.fromkeys(IIIX_LIKE, (30, 42)) | {'sony-clie-t415': (30, 47)}
# The receiving side's Yes button.
ACCEPT = (28, 146)
# The IIIx session a T415 beams with, set by main(); the IIIx uses its own.
PEER = {}


def make_memo(m, digits):
    """A new memo with digits typed on the 123 keyboard, then Done in the keyboard."""
    m.core.launch('Memo Pad')
    for x, y in [(20, 150), (128 if m.device in IIIX_LIKE else 131, 213 if m.device in IIIX_LIKE else 218)] + \
            [DIGITS[d] for d in digits] + [(22, 146)]:
        m.core.tap(m.root, x, y)
        time.sleep(0.7)


def memo_text(m, name):
    """The MemoDB as exported from the running machine."""
    path = m.root / name
    path.unlink(missing_ok=True)
    try:
        reply = m.core.send(f'db-export-db MemoDB "{path.absolute()}"', 'export', 20).strip()
    except AssertionError:
        # A dialog waiting for a tap holds the host call back.
        return b''
    return path.read_bytes() if 'written' in reply and path.is_file() else b''


def beam_memo(root, name, sender, send_session, receiver, recv_session, digits):
    """One memo from sender to receiver: the receiver accepts it, MemoDB has it, and a fresh process
    loaded from the receiver's saved session still has it."""
    with Machine(send_session, root, f'{name}-send', '--irda', 'tcp:0', device=sender) as a, \
            Machine(recv_session, root, f'{name}-recv', '--irda', 'tcp:0', device=receiver) as b:
        # Each core waits for a free emulator slot first.
        for m in (a, b):
            m.wait_line('from session', 900)
        ports = [re.search(r':(\d+)', m.core.until('irda-state', 'infrared:', 'waiting', 90)).group(1) for m in (a, b)]
        link = subprocess.Popen([sys.executable, str(ROOT / 'tools/link-irda.py'), *ports],
                                stdout=(a.root / 'link.txt').open('w'), stderr=subprocess.STDOUT)
        try:
            make_memo(a, digits)
            a.core.tap(a.root, 8, 202)
            # The menu has to be open a moment before an item is tapped; nothing marks that.
            time.sleep(1.5)
            a.core.tap(a.root, *BEAM_MEMO[sender])
            # The beam takes about 5 s. Export waits for Palm OS to be free of dialogs, so Yes is
            # tapped once the receiver's screen shows the dialog, and again if the memo hasn't come.
            # Nothing may touch the receiver until the beam is through: a frame taken on it while the
            # sender is still looking for it makes the sender fail with "Could not find a receiving
            # handheld". The sender's discovery has no log line, so this stays a fixed wait.
            time.sleep(7)
            dialog = b.frame('dialog.png')
            for _ in range(2):
                b.core.tap(b.root, *ACCEPT)
                b.settle('accepted.png', lambda rows: rows != dialog, 8)
                if digits.encode() in memo_text(b, 'received.pdb'):
                    break
            if digits.encode() not in memo_text(b, 'received.pdb'):
                a.frame('sender.png')
                b.frame('receiver.png')
                raise AssertionError(f'{sender} to {receiver}: memo {digits} never arrived')
            b.frame('received.png')
            b.send(f'save-session "{b.root / "received.frond"}"', 'wrote session')
        finally:
            link.kill()
            link.wait()
    with Machine(b.root / 'received.frond', root, f'{name}-reload', device=receiver) as r:
        r.stable_frame('loaded.png', 5)
        if digits.encode() not in memo_text(r, 'reloaded.pdb'):
            raise AssertionError(f'{sender} to {receiver}: memo {digits} gone after reload')


def check_beam(rom, session, root, probes):
    """Beam a memo from the device under test to a IIIx and back through tools/link-irda.py (the
    guests' own IrLAP and OBEX), the receiver accepting and saving. Each direction is checked in the receiver's MemoDB and again
    after a save and reload."""
    # Two copies of one session share an IrLAP address, so a IIIx has nothing to beam with here.
    peer = PEER.get('palm-iiix') if DEVICE != 'palm-iiix' else None
    if peer is None:
        raise Skip('beams a T415 with a IIIx')
    beam_memo(root, 'beam-out', DEVICE, session, 'palm-iiix', peer, '3551')
    beam_memo(root, 'beam-in', 'palm-iiix', peer, DEVICE, session, '7424')
    return f'memo beamed {DEVICE} to a IIIx and back, each kept after save and reload'


def hotsync(m, port, *args, rate='57600'):
    """pilot-xfer on port, started before the cradle button is pressed; returns its output."""
    process = subprocess.Popen(['pilot-xfer', '-p', port, *map(str, args)], stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, cwd=m.root,
                               env={**os.environ, 'PILOTRATE': rate})
    time.sleep(1)
    m.send('hotsync', 'hotsync:')
    try:
        out, _ = process.communicate(timeout=120)
    except subprocess.TimeoutExpired:
        process.kill()
        raise AssertionError(f'pilot-xfer {args} timed out')
    if process.returncode != 0:
        raise AssertionError(f'pilot-xfer {args}: {out.strip()[-300:]}')
    # The HotSync app is ready for the next press once its screen stops changing.
    m.stable_frame('hotsync-done.png', 15, 0.5)
    return out


class Endpoint:
    """The serial port as pilot-link sees it: the PTY itself, or a PTY from socat for TCP or a Unix socket."""

    def __init__(self, m, mode):
        self.socat = None
        state = m.send('serial-state', f'serial: {mode} ')
        address = state.split()[2]
        if mode == 'pty':
            self.port = address
            return
        self.port = str(m.root / f'{mode}-tty')
        target = f'unix-connect:{address}' if mode == 'unix' else f'tcp:{address}'
        self.socat = subprocess.Popen(['socat', f'pty,raw,echo=0,link={self.port}', target],
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        end = time.monotonic() + 10
        while not Path(self.port).exists() and time.monotonic() < end:
            time.sleep(0.1)

    def close(self):
        if self.socat:
            self.socat.kill()
            self.socat.wait()


def check_serial(rom, session, root, probes):
    """pilot-link over the cradle serial port: install Hello.prc, fetch MemoDB and back up over a
    PTY at 57600, then list over TCP at 115200 in a fresh process loaded from the synced session."""
    if not palm_boot.rom_device(DEVICE)['serial']:
        raise Skip(f'{DEVICE} has no serial port')
    if DEVICE in PILOTS:
        return check_pilot_serial(session, root)
    if not shutil.which('pilot-xfer') or not shutil.which('socat'):
        raise Skip('no pilot-xfer or socat')
    if not HELLO.is_file():
        raise Skip(f'no {HELLO}')
    with Machine(session, root, 'serial-pty', '--serial', 'pty') as m:
        link = Endpoint(m, 'pty')
        hotsync(m, link.port, '-i', HELLO)
        hotsync(m, link.port, '-f', 'MemoDB')
        if not (m.root / 'MemoDB.pdb').is_file():
            raise AssertionError('MemoDB not fetched')
        out = hotsync(m, link.port, '-b', m.root / 'backup')
        if not (m.root / 'backup/Hello.prc').is_file() or '0 files failed' not in out:
            raise AssertionError('backup without Hello.prc: ' + out.strip()[-200:])
        backed = len(list((m.root / 'backup').iterdir()))
        state = m.send('serial-state', 'serial:')
        m.send(f'save-session "{m.root / "synced.frond"}"', 'wrote session')
    with Machine(m.root / 'synced.frond', root, 'serial-tcp', '--serial', 'tcp:0') as t:
        link = Endpoint(t, 'tcp')
        try:
            out = hotsync(t, link.port, '-l', rate='115200')
        finally:
            link.close()
        if 'Hello' not in out:
            raise AssertionError('Hello not listed after reload')
        tcp = t.send('serial-state', 'serial:')
    folder = Path(tempfile.mkdtemp(prefix='fu-'))
    try:
        with Machine(m.root / 'synced.frond', root, 'serial-unix', '--serial', f'unix:{folder}/serial.sock') as u:
            link = Endpoint(u, 'unix')
            try:
                out = hotsync(u, link.port, '-l', rate='115200')
            finally:
                link.close()
            if 'Hello' not in out:
                raise AssertionError('Hello not listed over a Unix socket')
            unix = u.send('serial-state', 'serial:')
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    return (f'{backed} databases backed up; {state.split(", ", 1)[1]}; tcp {tcp.split(", ", 1)[1]}; '
            f'unix {unix.split(", ", 1)[1]}')


def check_pilot_serial(session, root):
    if not shutil.which('pilot-xfer'):
        raise Skip('no pilot-xfer')
    # At 9600 pilot-link sends the long PADP header, which early Palm OS ignores.
    rate = '57600'
    with Machine(session, root, 'serial-pty', '--serial', 'pty') as m:
        link = Endpoint(m, 'pty')
        out = hotsync(m, link.port, '-l', rate=rate)
        if 'MemoDB' not in out:
            raise AssertionError('MemoDB not listed over the serial cradle: ' + out.strip()[-200:])
        hotsync(m, link.port, '-f', 'MemoDB', rate=rate)
        memo = m.root / 'MemoDB.pdb'
        if not memo.is_file() or memo.read_bytes()[:32].split(b'\0', 1)[0] != b'MemoDB':
            raise AssertionError('MemoDB not fetched over the serial cradle')
    return f'cradle button listed and fetched MemoDB over the PTY at {rate}'


def check_pilot_sync(rom, session, root, probes):
    if DEVICE not in PILOTS:
        raise Skip('Pilot Sync Manager check')
    folder = root / 'pilot-sync' / 'profiles'
    with Machine(session, root, 'pilot-sync', '--serial', 'sync', '--sync-folder', folder,
                 '--sync-profile', 'Pilot test', '--sync-user', 'Pilot test') as m:
        m.send('hotsync', 'hotsync:')
        status = ''
        deadline = time.monotonic() + 90
        while time.monotonic() < deadline:
            status = m.send('serial-state', 'serial:')
            if 'done serial' in status or 'failed' in status:
                break
            time.sleep(1)
        m.frame('hot-sync.png')
    backed = re.search(r'(\d+) backed up', status)
    if 'done serial' not in status or not backed or int(backed.group(1)) == 0:
        raise AssertionError(status)
    return f'backed up {backed.group(1)} databases to Sync Manager'


def check_pilot_battery(rom, session, root, probes):
    if DEVICE not in PILOTS:
        raise Skip('Pilot battery ADC check')
    measured = []
    for level in (100, 50):
        with Machine(session, root, f'battery-{level}', '--battery', f'level {level} battery') as m:
            m.install(probes['battery68k'])
            m.core.launch('Frond battery')
            rows = m.settle('voltage.png', lambda frame: frame is not None and
                            sum(palm_boot.iiix_dark(frame, x, 30) for x in range(160)) >= 105)
            if rows is None:
                raise AssertionError('battery probe did not draw')
            measured.append(2 * (sum(palm_boot.iiix_dark(rows, x, 30) for x in range(160)) - 1))
    if not (296 <= measured[0] <= 302 and 226 <= measured[1] <= 232):
        raise AssertionError(f'guest voltages at 100% and 50%: {measured} cV')
    return f'guest measured {measured[0]} cV full, {measured[1]} cV half full'


def check_pilot_flash(rom, session, root, probes):
    if DEVICE not in PILOT_UPGRADES:
        raise Skip('Palm 2 MB Upgrade flash check')

    def check(m, frame, line):
        rows = m.settle(frame, lambda rows: rows is not None and
                        all(palm_boot.iiix_dark(rows, x, line) for x in range(3, 51)))
        if rows is None or not all(palm_boot.iiix_dark(rows, x, line) for x in range(3, 51)):
            raise AssertionError(f'flash probe failed at {frame}')

    def command_mode(snapshot):
        # A V9 session with no media has a 92-byte header before the compressed sections.
        data = snapshot.read_bytes()
        magic, version = struct.unpack_from('<II', data)
        metadata, nor, nand, memory, size, media = struct.unpack_from('<5QI', data, 48)
        if (magic, version, media) != (0x19800819, 9, 0):
            raise AssertionError('unexpected flash test session format')
        offset = metadata + nor + nand + memory
        state = zlib.decompress(data[92:])[offset:offset + size]
        count, = struct.unpack_from('<I', state)
        offset = 4 + count * 8
        for chunk_id, words in struct.iter_unpack('<II', state[4:offset]):
            if chunk_id == 0x250:
                return struct.unpack_from('<I', state, offset + 4)[0]
            offset += 4 * words
        raise AssertionError('flash command chunk missing')

    with Machine(session, root, 'flash-program') as m:
        m.install(probes['flash68k'])
        m.core.launch('Frond Flash')
        check(m, 'identify.png', 15)
        m.core.tap(m.root, 25, 133)
        unlock = m.root / 'flash-unlock.session'
        m.send(f'save-session "{unlock}"', 'wrote session')
        m.core.tap(m.root, 75, 133)
        idle = m.root / 'flash-array.session'
        m.send(f'save-session "{idle}"', 'wrote session')
        if (command_mode(unlock), command_mode(idle)) != (1, 0):
            raise AssertionError('consecutive saves must record unlock and then array mode')
        m.core.tap(m.root, 25, 60)
        check(m, 'program.png', 82)
        programmed = m.root / 'programmed.session'
        m.send(f'save-session "{programmed}"', 'wrote session')

    with Machine(programmed, root, 'flash-reopen') as m:
        m.core.key(m.root, 'hard4')
        m.core.launch('Frond Flash')
        check(m, 'reopen.png', 35)
        m.core.tap(m.root, 25, 100)
        check(m, 'erase.png', 122)

    return 'AMD ID, CFI, program, flash data and command mode across saves, sector erase and neighbouring data verified'


def check_pilot_warning(rom, session, root, probes):
    """The ROM polls and filters the battery level before showing its own low-battery alert."""
    if DEVICE not in PILOTS:
        raise Skip('Pilot low-battery alert check')
    low = 25 if DEVICE in PALMPILOTS else 0
    screens = {}
    for level in (50, low):
        folder = root / f'warning-{level}'
        folder.mkdir(exist_ok=True)
        early, late = folder / '40s.png', folder / '70s.png'
        early.unlink(missing_ok=True)
        late.unlink(missing_ok=True)
        replay = folder / 'warning.replay'
        # Memo Pad has no changing clock. Start it with the fourth app key.
        replay.write_text(f'0 key-down hard4\n50 key-up hard4\n40000 snapshot "{early}"\n70000 snapshot "{late}"\n')
        with (folder / 'log.txt').open('w') as log:
            result = run_guest(
                [palm_boot.core_for(DEVICE), session, '--device', DEVICE, '--battery', f'level {level} battery',
                 '--no-sound', '--run-for', '71', '--input-replay', replay],
                timeout=90, stdout=log, stderr=subprocess.STDOUT,
            )
        if result.returncode or not early.is_file() or not late.is_file():
            raise AssertionError(f'low-battery replay at {level}% did not capture both frames')
        screens[level] = (palm_boot.png_rows(early), palm_boot.png_rows(late))

    healthy, healthy_late = screens[50]
    before, warning = screens[low]
    if healthy != healthy_late or healthy != before:
        raise AssertionError(f'Memo Pad changed before the warning at {low}% or at a healthy level')
    # Dark title bar with white lettering and a light body inside the border.
    dark_pixels = [sum(palm_boot.iiix_dark(warning, x, y) for x in range(3, 157)) for y in (68, 73, 82)]
    if dark_pixels[0] < 150 or not 90 < dark_pixels[1] < 130 or dark_pixels[2] > 5:
        raise AssertionError(f'low-battery alert did not appear at {low}% by 70 guest seconds')
    return f'alert at {low}% between 40 and 70 guest seconds, Memo Pad unchanged at 50%'


def check_usb(rom, session, root, probes):
    """pilot-link over the USB cradle (PDIUSBD12) and a host PTY: install Hello.prc, fetch MemoDB
    and back up, each started by the cradle's HotSync button, then list in a fresh process loaded
    from the synced session (the cable comes out and goes back in on load)."""
    if not palm_boot.rom_device(DEVICE).get('usb'):
        raise Skip(f'{DEVICE} has no USB cradle')
    if not shutil.which('pilot-xfer'):
        raise Skip('no pilot-xfer')
    if not HELLO.is_file():
        raise Skip(f'no {HELLO}')
    with Machine(session, root, 'usb-pty', '--usb', 'pty') as m:
        port = m.send('usb-state', 'usb:').split()[2]
        hotsync(m, port, '-i', HELLO)
        hotsync(m, port, '-f', 'MemoDB')
        if not (m.root / 'MemoDB.pdb').is_file():
            raise AssertionError('MemoDB not fetched')
        out = hotsync(m, port, '-b', m.root / 'backup')
        if not (m.root / 'backup/Hello.prc').is_file() or '0 files failed' not in out:
            raise AssertionError('backup without Hello.prc: ' + out.strip()[-200:])
        backed = len(list((m.root / 'backup').iterdir()))
        enumerated = m.wait_line('usb: enumerated', 5).strip()
        m.send(f'save-session "{m.root / "synced.frond"}"', 'wrote session')
    with Machine(m.root / 'synced.frond', root, 'usb-reload', '--usb', 'pty') as r:
        port = r.send('usb-state', 'usb:').split()[2]
        out = hotsync(r, port, '-l')
        if 'Hello' not in out:
            raise AssertionError('Hello not listed after reload')
        r.send(f'load-session "{m.root / "synced.frond"}"', 'loaded')
        # The load takes the cable out and plugs it back in; the chip is only on the bus while
        # HotSync runs, so the next sync enumerates it again.
        mark = len(r.core.lines)
        out = hotsync(r, port, '-l')
        if 'Hello' not in out:
            raise AssertionError('Hello not listed after load-session')
        r.wait_line('usb: enumerated', 5, mark)
    # TCP and a Unix socket, each with tools/link-pty.py in front for pilot-link.
    folder = Path(tempfile.mkdtemp(prefix='fu-'))
    try:
        for mode in ('tcp', 'unix'):
            if mode == 'tcp':
                with socket.socket() as s:
                    s.bind(('127.0.0.1', 0))
                    endpoint = str(s.getsockname()[1])
                usb = f'tcp:{endpoint}'
            else:
                endpoint = f'unix:{folder}/usb.sock'
                usb = endpoint
            with Machine(m.root / 'synced.frond', root, f'usb-{mode}', '--usb', usb) as e:
                e.send('usb-state', 'usb:')
                tty = e.root / f'{mode}-tty'
                link = subprocess.Popen([sys.executable, ROOT / 'tools/link-pty.py', endpoint, '--link', tty],
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                try:
                    for line in link.stdout:
                        if line.startswith('Linked'):
                            break
                    else:
                        raise AssertionError(f'link-pty.py never linked {usb}')
                    out = hotsync(e, str(tty), '-l')
                finally:
                    link.kill()
                    link.wait()
                if 'Hello' not in out:
                    raise AssertionError(f'Hello not listed over {mode}')
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    return f'{backed} databases backed up; {enumerated}; list after reload, after load-session, over tcp and unix'


def unix_client(path):
    client = socket.socket(socket.AF_UNIX)
    client.settimeout(10)
    client.connect(path)
    return client


def check_unix(rom, session, root, probes):
    """The unix: endpoint for --serial and --irda and the live mode commands: waiting, connected,
    bytes from the host counted, one client, reconnect, off removes the socket file, and the
    refusals (folder mode, a file in the way, a path too long or relative)."""
    folder = Path(tempfile.mkdtemp(prefix='fu-'))
    try:
        serial_path, ir_path = f'{folder}/serial.sock', f'{folder}/ir.sock'
        serial = palm_boot.rom_device(DEVICE)['serial']
        ports = [('irda', ir_path, 'irda-state', 'infrared:', 'irda-mode')]
        if serial:
            ports.insert(0, ('serial', serial_path, 'serial-state', 'serial:', 'serial-mode'))
        with Machine(session, root, 'unix', *(['--serial', f'unix:{serial_path}'] if serial else []),
                     '--irda', f'unix:{ir_path}') as m:
            for name, path, state_command, prefix, mode_command in ports:
                def state():
                    return m.send(state_command, prefix)

                def wait(text):
                    end = time.monotonic() + 10
                    while time.monotonic() < end:
                        if text in state():
                            return
                        time.sleep(0.1)
                    raise AssertionError(f'{name}: no "{text}" in {state()}')

                if f'unix {path} waiting' not in state():
                    raise AssertionError(f'{name}: {state()}')
                if not stat.S_ISSOCK(os.lstat(path).st_mode):
                    raise AssertionError(f'{name}: no socket at {path}')
                client = unix_client(path)
                wait(f'unix {path} connected')
                client.sendall(b'hello')
                wait('rx 5')
                second = unix_client(path)
                if second.recv(1) != b'':
                    raise AssertionError(f'{name}: a second client was kept')
                second.close()
                if 'connected' not in state():
                    raise AssertionError(f'{name}: the first client lost the line')
                client.close()
                wait(f'unix {path} waiting')
                client = unix_client(path)
                wait(f'unix {path} connected')
                client.sendall(b'again')
                wait('rx 10')
                client.close()
                # Live changes: off removes the file, tcp and back to unix work, a new path moves it.
                m.send(f'{mode_command} off', prefix)
                if os.path.lexists(path) or state().split()[1:2] != ['off']:
                    raise AssertionError(f'{name}: off left {path} or state {state()}')
                if 'tcp 127.0.0.1:' not in m.send(f'{mode_command} tcp:0', prefix):
                    raise AssertionError(f'{name}: tcp:0 after off')
                moved = f'{folder}/{name}-moved.sock'
                if f'unix {moved} waiting' not in m.send(f'{mode_command} unix:{moved}', prefix):
                    raise AssertionError(f'{name}: unix: after tcp')
                if not stat.S_ISSOCK(os.lstat(moved).st_mode):
                    raise AssertionError(f'{name}: no socket at {moved}')
                # Refusals leave the link off and the path as it was.
                os.chmod(folder, 0o755)
                reply = m.send(f'{mode_command} unix:{path}', prefix)
                if 'error' not in reply or '0700' not in reply or os.path.lexists(path) or os.path.lexists(moved):
                    raise AssertionError(f'{name}: bad folder mode: {reply.strip()}')
                os.chmod(folder, 0o700)
                Path(path).write_text('keep')
                reply = m.send(f'{mode_command} unix:{path}', prefix)
                if 'error' not in reply or 'not a socket' not in reply or Path(path).read_text() != 'keep':
                    raise AssertionError(f'{name}: file in the way: {reply.strip()}')
                Path(path).unlink()
                reply = m.send(f'{mode_command} unix:{folder}/{"a" * 120}', prefix)
                if 'error' not in reply or 'too long' not in reply:
                    raise AssertionError(f'{name}: long path: {reply.strip()}')
                if 'error' not in m.send(f'{mode_command} unix:relative.sock', prefix):
                    raise AssertionError(f'{name}: relative path')
                if 'error' not in m.send(f'{mode_command} unix:{folder}/none/x.sock', prefix):
                    raise AssertionError(f'{name}: missing folder')
                if 'error' not in m.send(f'{mode_command} unix:', prefix):
                    raise AssertionError(f'{name}: empty path')
                if f'unix {path} waiting' not in m.send(f'{mode_command} unix:{path}', prefix):
                    raise AssertionError(f'{name}: a good path after the refusals')
            m.core.send('quit')
            m.core.process.wait(timeout=30)
            left = sorted(p.name for p in folder.iterdir())
            if left:
                raise AssertionError(f'files left after quit: {left}')
        return ('serial and infrared' if serial else 'infrared') + ': connect, one client, reconnect, live modes, refusals, files removed on quit'
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def check_card_flags(rom, session, root, probes):
    """The ARM core's card identity flags are refused with one line, as a IIIx has no card slot.
    --card-swap is taken: a linked card that isn't in its place loads with its slot empty."""
    for flags in (['--card-identity', '0' * 64], ['--card-protected']):
        result = subprocess.run([str(palm_boot.CORE_68K), str(session), *flags, '--run-for', '1'],
                                capture_output=True, text=True, timeout=60)
        lines = result.stderr.splitlines()
        if result.returncode != 2 or result.stdout or len(lines) != 1 or \
                f'{flags[0]} is not supported' not in lines[0]:
            raise AssertionError(f'{flags[0]}: exit {result.returncode}, {result.stdout!r} {result.stderr!r}')
    return '--card-identity and --card-protected refused'


# The numeric keyboard's digits in Phone Setup.
PHONE_DIGITS = {'1': (62, 75), '2': (80, 75), '3': (98, 75), '4': (62, 91), '5': (80, 91), '6': (98, 91),
                '7': (62, 107), '8': (80, 107), '9': (98, 107), '0': (80, 123)}


def phone_taps(number):
    """The silkscreen's numeric keyboard, the number, Done, then OK in Phone Setup."""
    return [(128, 213)] + [PHONE_DIGITS[d] for d in number] + [(16, 152), (12, 152)]


def palm_iii_os(rom, version):
    return DEVICE == 'palm-iii' and version in rom.name


def no_direct_serial(rom):
    """OS 3.1 and the Palm III's 3.0 have no Connection list, so no Direct Serial."""
    return '3.1' in rom.name or palm_iii_os(rom, '3.0')


def modem_network_taps(rom):
    """From Preferences: the Network panel with the Palm modem as its connection, then the Phone field.
    None where the taps aren't known. OS 3.0 has no Connection trigger; it dials the Modem panel's Standard modem."""
    if DEVICE == 'pilot-professional':
        # OS 2.0 puts the dial settings in the Network service, with no Connection list.
        return [(115, 6), (125, 61), (22, 35), (42, 122), (120, 89)]
    if '3.5' in rom.name or palm_iii_os(rom, '3.3'):
        return [(135, 5), (125, 62), (100, 87), (110, 91), (120, 103)]
    if palm_iii_os(rom, '4.1'):
        return [(135, 5), (125, 73), (100, 92), (110, 73), (120, 116)]
    if palm_iii_os(rom, '3.0'):
        return [(135, 5), (125, 62), (120, 88)]
    return None


def check_ppp(rom, session, root, probes):
    """PPP over the serial PTY to slirp (tools/palm-pppd.sh): set the Network panel's service to
    Direct Serial, then the PPP probe dials with the guest's own NetLib, looks up example.com and
    fetches it. slirp's counts show the DNS datagram and the TCP connection. OS 3.5 and later."""
    if not palm_boot.rom_device(DEVICE)['serial']:
        raise Skip(f'{DEVICE} has no serial port')
    if not shutil.which('slirp') or not shutil.which('cc'):
        raise Skip('no slirp or cc')
    if no_direct_serial(rom):
        raise Skip('no Direct Serial connection before OS 3.3')
    log = root / 'ppp' / 'slirp'
    shutil.rmtree(log, ignore_errors=True)
    log.mkdir(parents=True)
    with Machine(session, root, 'ppp', '--serial', 'pty') as m:
        pty = m.send('serial-state', 'serial:').split()[2]
        helper = subprocess.Popen(['sh', str(ROOT / 'tools/palm-pppd.sh'), '--log', str(log), pty],
                                  stdout=(log / 'helper.txt').open('w'), stderr=subprocess.STDOUT,
                                  start_new_session=True)
        try:
            m.install(probes['ppp68k'])
            select_direct_serial(m, rom)
            m.frame('network.png')
            m.core.launch('Frond PPP')
            end = time.monotonic() + 90
            while time.monotonic() < end and 'tx 0' in m.send('serial-state', 'serial:'):
                time.sleep(1)
            time.sleep(30)
            m.frame('probe.png')
            state = m.send('serial-state', 'serial:')
        finally:
            os.killpg(helper.pid, signal.SIGTERM)
            helper.wait()
    text = (log / 'slirp_debug').read_text(errors='replace')
    count = lambda pattern: int(found.group(1)) if (found := re.search(pattern, text)) else 0
    dns, connections = count(r'(\d+) datagrams received'), count(r'(\d+) connections established')
    received = count(r'(\d+) data packets \((\d+) bytes\)')
    if not dns or not connections or not received:
        raise AssertionError(f'slirp saw {dns} datagrams, {connections} connections, {received} data packets')
    return f'{dns} DNS datagram, {connections} TCP connection, {received} data packets back; {state.split(", ", 1)[1]}'


def select_direct_serial(machine, rom):
    machine.core.launch('Preferences')
    if DEVICE == 'pilot-professional':
        # The OS 2.0 Windows RAS service skips the modem when the phone number is 00.
        for x, y in modem_network_taps(rom) + phone_taps('00'):
            machine.core.tap(machine.root, x, y)
            time.sleep(0.5)
        return
    # Panel picker, Network, the Connection trigger, then Direct Serial on 3.5 and
    # Cradle/Cable on 4.1, whose panel list has Date & Time and a two-line user name.
    taps = ((135, 5), (125, 73), (100, 92), (110, 84)) if '4.1' in rom.name else \
        ((135, 5), (125, 62), (100, 87), (110, 121))
    for x, y in taps:
        machine.core.tap(machine.root, x, y)
        time.sleep(0.7)


def check_directppp(rom, session, root, probes):
    """The built-in PPP server accepts a Direct Serial connection and carries NetLib HTTP."""
    if not palm_boot.rom_device(DEVICE)['serial'] or no_direct_serial(rom):
        raise Skip('needs a serial port and a guest Direct Serial connection')
    with Machine(session, root, 'directppp', '--serial', 'ppp') as m:
        if m.send('serial-state', 'serial:') != 'serial: ppp idle':
            raise AssertionError('PPP is not idle at start')
        m.install(probes['ppp68k'])
        select_direct_serial(m, rom)
        m.core.launch('Frond PPP')
        log = m.root / 'log.pdb'
        end = time.monotonic() + 90
        while time.monotonic() < end:
            state = m.send('serial-state', 'serial:')
            if state == 'serial: ppp online' and 'written' in m.send(f'db-export-db FrondPPPLog "{log}"', 'export'):
                break
            time.sleep(1)
        m.frame('probe.png')
    if not log.exists():
        raise AssertionError(f'PPP probe did not finish, {state}')
    data = log.read_bytes()
    record = data[int.from_bytes(data[78:82], 'big'):].split(b'\0')[0]
    lines = record.decode(errors='replace').splitlines()
    if not any(line.startswith('HTTP/') and ' 200' in line for line in lines):
        raise AssertionError(' | '.join(lines))
    return f'{state}, ' + ' | '.join(lines)


def check_modem(rom, session, root, probes):
    """The snap-on modem (--serial modem): pick Palm Modem US/Canada in the Network panel, type a
    phone number on the numeric keyboard, then the PPP probe dials with the guest's own NetLib
    and Modem Manager, through the core's modem and PPP server to slirp, and fetches example.com.
    Passes on the probe's FrondPPPLog showing HTTP 200 and the modem having been online. OS 3.5."""
    network = modem_network_taps(rom)
    if network is None or not palm_boot.rom_device(DEVICE)['modem']:
        raise Skip('the Network panel taps are for the PalmPilot Professional, Palm III and OS 3.5')
    with Machine(session, root, 'modem', '--serial', 'modem') as m:
        if m.send('serial-state', 'serial:') != 'serial: modem idle':
            raise AssertionError('modem not idle at the start')
        m.install(probes['ppp68k'])
        m.core.launch('Preferences')
        # Panel picker, Network, the Connection trigger, Palm Modem US/Canada, the Phone field, 5551234.
        for x, y in network + phone_taps('5551234'):
            m.core.tap(m.root, x, y)
            time.sleep(0.7)
        m.frame('network.png')
        m.core.launch('Frond PPP')
        # The probe writes FrondPPPLog when it's done; it leaves the call up.
        states, reply = [], ''
        log = m.root / 'log.pdb'
        end = time.monotonic() + 150
        while time.monotonic() < end and 'written' not in reply:
            state = m.send('serial-state', 'serial:').split(': ', 1)[1]
            if not states or states[-1] != state:
                states.append(state)
            if 'online' in state:
                reply = m.send(f'db-export-db FrondPPPLog "{log}"', 'export')
            time.sleep(1)
        m.frame('probe.png')
    if 'written' not in reply:
        raise AssertionError(f'no FrondPPPLog: {reply}; modem went {" > ".join(states)}')
    data = log.read_bytes()
    record = data[int.from_bytes(data[78:82], 'big'):]
    lines = record.split(b'\0')[0].decode(errors='replace').splitlines()
    status = next((line for line in lines if line.startswith('HTTP/')), '')
    speed = 14400 if DEVICE in PILOTS else 33600
    if ' 200' not in status or f'modem online {speed}' not in states:
        raise AssertionError(f'probe: {" | ".join(lines)}; modem went {" > ".join(states)}')
    received = next((line.split()[-1] for line in lines if line.startswith('received')), '?')
    return f'{status}, {received} bytes; modem went {" > ".join(states)}'


def check_irphone(rom, session, root, probes):
    """The infrared phone (--irda phone): a new "IrCOMM to Modem" connection in the Connection panel,
    picked in the Network panel with a phone number, then the PPP probe dials with the guest's own
    NetLib, Modem Manager and IrCOMM, through the core's IrLAP peer, modem and PPP server to slirp,
    and fetches example.com. Passes on the probe's FrondPPPLog showing HTTP 200 and the phone having
    been online. OS 3.5."""
    if palm_iii_os(rom, '3.0'):
        raise Skip('no IrCOMM before OS 3.3')
    if not ('3.5' in rom.name or palm_iii_os(rom, '3.3') or palm_iii_os(rom, '4.1')):
        raise Skip('the Connection and Network panel taps are for OS 3.5 and the Palm III on 3.3 and 4.1')
    with Machine(session, root, 'irphone', '--irda', 'phone') as m:
        if m.send('irda-state', 'infrared:') != 'infrared: phone idle':
            raise AssertionError('phone not idle at the start')
        m.install(probes['ppp68k'])
        m.core.launch('Preferences')
        # Panel picker, Connection, New, the Connection Method trigger, IrCOMM to Modem, OK (the new
        # connection is called Custom); panel picker, Network, the Connection trigger, Custom, the
        # Phone field, the silkscreen's numeric keyboard, 5551234, Done, then OK in Phone Setup.
        # 4.1 has an IR to Phone connection already: Network, the Connection trigger, IR to Phone, the Phone field.
        if palm_iii_os(rom, '4.1'):
            taps = [(135, 5), (125, 73), (100, 92), (110, 117), (120, 116)]
        else:
            taps = [(135, 5), (125, 18), (16, 151), (110, 53), (100, 87), (20, 147),
                    (135, 5), (125, 62), (100, 89), (110, 141), (120, 103)]
        for x, y in taps + phone_taps('5551234'):
            m.core.tap(m.root, x, y)
            time.sleep(0.7)
        m.frame('network.png')
        m.core.launch('Frond PPP')
        # The probe writes FrondPPPLog when it's done; it leaves the call up.
        states, reply = [], ''
        log = m.root / 'log.pdb'
        end = time.monotonic() + 150
        while time.monotonic() < end and 'written' not in reply:
            state = m.send('irda-state', 'infrared:').split(': ', 1)[1]
            if not states or states[-1] != state:
                states.append(state)
            if 'online' in state:
                reply = m.send(f'db-export-db FrondPPPLog "{log}"', 'export')
            time.sleep(1)
        m.frame('probe.png')
    if 'written' not in reply:
        raise AssertionError(f'no FrondPPPLog: {reply}; phone went {" > ".join(states)}')
    data = log.read_bytes()
    record = data[int.from_bytes(data[78:82], 'big'):]
    lines = record.split(b'\0')[0].decode(errors='replace').splitlines()
    status = next((line for line in lines if line.startswith('HTTP/')), '')
    if ' 200' not in status or 'phone online 33600' not in states:
        raise AssertionError(f'probe: {" | ".join(lines)}; phone went {" > ".join(states)}')
    received = next((line.split()[-1] for line in lines if line.startswith('received')), '?')
    return f'{status}, {received} bytes; phone went {" > ".join(states)}'


def modem_states(m, process, limit):
    """serial-state's modem part each second until process ends and the modem is idle again."""
    states = []
    end = time.monotonic() + limit
    while time.monotonic() < end:
        state = m.send('serial-state', 'serial:').split(': ', 1)[1].split(';')[0]
        if not states or states[-1] != state:
            states.append(state)
        if process.poll() is not None and state == 'modem idle':
            break
        time.sleep(0.5)
    return states


def check_pilot_modem_sync(session, root):
    folder = root / 'modemsync' / 'profiles'
    with Machine(session, root, 'modemsync', '--serial', 'modem', '--modem-sync', 'sync',
                 '--sync-folder', folder) as m:
        m.core.launch('HotSync')
        if DEVICE in PALMPILOTS:
            setup = [(120, 125), (128, 213)]
            digits = PHONE_DIGITS
            done = [(16, 152), (12, 147)]
        else:
            # OS 1.0 has the phone field in Modem Setup, and its keyboard opens from Edit.
            setup = [(100, 152), (54, 68), (73, 112), (100, 27), (12, 205), (34, 79)]
            digits = {str(d): (60 + (d - 1) % 3 * 19, 81 + (d - 1) // 3 * 16) for d in range(1, 10)}
            done = [(26, 148), (12, 147), (12, 147)]
        for x, y in setup + [digits[d] for d in '4687962']:
            m.core.tap(m.root, x, y)
        m.frame('phone-number.png')
        for x, y in done:
            m.core.tap(m.root, x, y)
        m.frame('phone.png')
        m.core.tap(m.root, 118, 83)
        online = False
        status = ''
        deadline = time.monotonic() + 90
        while time.monotonic() < deadline:
            status = m.send('serial-state', 'serial:')
            online |= 'modem online 14400' in status
            if 'done modem' in status or 'failed' in status:
                break
            time.sleep(0.5)
        m.frame('modem-sync.png')
    backed = re.search(r'(\d+) backed up', status)
    if not online or 'done modem' not in status or not backed or int(backed.group(1)) == 0:
        raise AssertionError(status)
    return f'14,400 bps Modem HotSync backed up {backed.group(1)} databases'


def check_modemsync(rom, session, root, probes):
    """HotSync over the snap-on modem. Modem Sync: the HotSync app dials 4687962, the call is
    bridged to the --modem-sync PTY and pilot-install-netsync turns on Network HotSync with 10.0.2.2
    as the Primary PC. Network HotSync: with Modem Sync Prefs on Network the HotSync app dials the
    Network panel's service (Palm Modem US/Canada, 5551234), PPP comes up, the core answers the
    NetSync wakeup and pilot-xfer -l on net:127.0.0.1 answers through slirp. OS 3.5."""
    if DEVICE in PILOTS:
        return check_pilot_modem_sync(session, root)
    network = modem_network_taps(rom)
    if network is None:
        raise Skip('the HotSync and Network panel taps are for OS 3.5 and the Palm III')
    if not shutil.which('pilot-xfer') or not shutil.which('pilot-install-netsync'):
        raise Skip('no pilot-xfer or pilot-install-netsync')
    def taps(m, points):
        for x, y in points:
            m.core.tap(m.root, x, y)
            time.sleep(0.7)

    with Machine(session, root, 'modemsync', '--serial', 'modem', '--modem-sync', 'pty') as m:
        # The startup lines print serial before modem-sync, so ask until the PTY shows.
        state = m.core.until('serial-state', 'serial:', 'hotsync', 30).strip()
        if not state.startswith('serial: modem idle; hotsync pty /dev/pts/'):
            raise AssertionError(f'no HotSync PTY: {state}')
        port = state.split('hotsync ')[1].split()[1]
        # Network panel: Palm Modem US/Canada and 5551234, as in check_modem.
        m.core.launch('Preferences')
        taps(m, network + phone_taps('5551234'))
        # HotSync app: Modem, Enter phone #, 4687962. OS 3.0 has Local Sync and Modem Sync icons side by side,
        # with the phone number under Modem Sync.
        m.core.launch('HotSync')
        time.sleep(1)
        os30 = palm_iii_os(rom, '3.0')
        taps(m, ([(142, 111)] if os30 else [(98, 50), (80, 131)]) + phone_taps('4687962'))
        sync_button = (114, 72) if os30 else (80, 80)
        netsync = subprocess.Popen(['pilot-install-netsync', '-p', port, '-e', '-n', 'frond', '-a', '10.0.2.2'],
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, cwd=m.root)
        time.sleep(1)
        taps(m, [sync_button])
        direct = modem_states(m, netsync, 120)
        if netsync.poll() is None:
            netsync.kill()
        out = netsync.communicate()[0]
        m.frame('modem-sync.png')
        if 'LANSync....: Enabled' not in out or '10.0.2.2' not in out or 'modem online 33600' not in direct:
            raise AssertionError(f'Modem Sync: {out.strip()[-300:]!r}; modem went {" > ".join(direct)}')
        if os30:
            # OS 3.0's HotSync has no Network HotSync; its menu is kept as evidence.
            time.sleep(8)
            taps(m, [(13, 206)])
            m.frame('menu.png')
            return f'Modem Sync set LANSync, modem went {" > ".join(direct)}; no Network HotSync on OS 3.0'
        # Let the HotSync app finish, then Menu, Modem Sync Prefs, Network, OK, Select Service (the
        # Network panel opens on the service set above), Done and the HotSync button.
        time.sleep(8)
        # The Palm III's 3.3 has no menu on the title; the silkscreen Menu key opens it on every ROM.
        menu = (13, 206) if DEVICE == 'palm-iii' else (20, 5)
        taps(m, [menu, (40, 17), (40, 108), (12, 152), (80, 115), (14, 152)])
        m.frame('network-mode.png')
        net = subprocess.Popen(['pilot-xfer', '-p', 'net:127.0.0.1', '-l'], stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, cwd=m.root)
        time.sleep(1)
        taps(m, [(80, 80)])
        network = modem_states(m, net, 180)
        if net.poll() is None:
            net.kill()
        out = net.communicate()[0]
        m.frame('network-sync.png')
        listed = re.search(r'List complete\. (\d+) files found', out)
        if not listed or 'modem online 33600' not in network:
            raise AssertionError(f'Network HotSync: {out.strip()[-300:]!r}; modem went {" > ".join(network)}')
    return (f'Modem Sync set LANSync, modem went {" > ".join(direct)}; Network HotSync listed '
            f'{listed.group(1)} databases, modem went {" > ".join(network)}')


def check_irsync(rom, session, root, probes):
    """IR HotSync to the Sync Manager (--irda sync): the HotSync app's Local trigger set to IR to a
    PC/Handheld, then the HotSync button. The core's IrSync PC answers discovery, IAS and IrCOMM and
    the Sync Manager backs the Palm up into --sync-folder. OS 3.0 and 3.1 have no IrCOMM, so the core
    refuses irda-mode sync there."""
    if '3.1' in rom.name or palm_iii_os(rom, '3.0'):
        with Machine(session, root, 'irsync') as m:
            reply = m.send('irda-mode sync', 'infrared:')
        if 'Palm OS 3.3' not in reply:
            raise AssertionError(f'irda-mode sync on an OS without IrCOMM: {reply}')
        return f'refused before Palm OS 3.3: {reply}'
    if '3.5' not in rom.name and not palm_iii_os(rom, '3.3') and not palm_iii_os(rom, '4.1'):
        raise Skip('the HotSync taps are for OS 3.5 and the Palm III')
    folder = root / 'irsync' / 'sync'
    with Machine(session, root, 'irsync', '--irda', 'sync', '--sync-folder', folder) as m:
        state = m.send('irda-state', 'infrared:')
        if 'sync idle' not in state:
            raise AssertionError(f'irda-state before: {state}')
        m.core.launch('HotSync')
        time.sleep(2)
        # Local, the Cradle/Cable trigger, IR to a PC/Handheld, the HotSync button.
        for x, y in [(60, 115), (70, 124)]:
            m.core.tap(m.root, x, y)
            time.sleep(0.8)
        m.frame('ir-chosen.png')
        m.core.tap(m.root, 80, 80)
        seen = []
        end = time.monotonic() + 180
        while time.monotonic() < end:
            state = m.send('irda-state', 'infrared:').split(': ', 1)[1]
            link = state.split(';')[0]
            if not seen or seen[-1] != link:
                seen.append(link)
            if 'done infrared' in state or 'failed' in state:
                break
            time.sleep(1)
        time.sleep(5)
        m.frame('irsync-done.png')
    backed = re.search(r'(\d+) backed up', state)
    if 'done infrared' not in state or not backed or int(backed.group(1)) == 0 or 'sync open' not in seen:
        raise AssertionError(f'IR HotSync: {state}; link went {" > ".join(seen)}')
    return f'{state.split("; ", 1)[1]}; link went {" > ".join(seen)}'


def check_irprint(rom, session, root, probes):
    """IR printing (--irda printer): the print probe finds Frond Printer with the guest's own IrLib, asks
    IAS for IrLPT, connects to that LSAP over plain IrLMP and sends one line. irprinter save gives the
    same bytes."""
    if not palm_boot.rom_device(DEVICE)['infrared']:
        raise Skip(f'{DEVICE} has no infrared')
    with Machine(session, root, 'irprint', '--irda', 'printer') as m:
        m.install(probes['irprint68k'])
        m.core.launch('Frond IR print')
        log = m.root / 'log.pdb'
        status, reply = '', ''
        end = time.monotonic() + 90
        while time.monotonic() < end:
            status = m.send('irprinter status', 'irprinter')
            if 'written' in reply and ' receiving=0 ' in status and ' bytes=0 ' not in status:
                break
            if 'written' not in reply:
                reply = m.send(f'db-export-db FrondIRPrintLog "{log}"', 'export')
            time.sleep(1)
        m.frame('probe.png')
        job = (m.root / 'job.prn').absolute()
        saved = m.send(f'irprinter save {job}', 'irprinter')
    lines = []
    if log.exists():
        data = log.read_bytes()
        lines = data[int.from_bytes(data[78:82], 'big'):].split(b'\0')[0].decode(errors='replace').splitlines()
    if 'done' not in lines or not job.is_file() or job.read_bytes() != b'Frond IR print test\r\n':
        raise AssertionError(f'probe: {" | ".join(lines)}; {status}; {saved}')
    return ' | '.join(lines[1:]) + f'; {job.stat().st_size} bytes saved'


def check_keyboard(rom, session, root, probes):
    """The Palm Portable Keyboard (serial-mode keyboard) read by the keyboard probe through the guest's
    Serial Manager: the power-up HotSync pulse, FA FD when RTS rises, "Hi" typed as make and break codes
    with the last break twice, then with RTS low a held key's pulse, the ID with that key, and its
    release."""
    if not palm_boot.rom_device(DEVICE).get('serial_keyboard'):
        raise Skip(f'{DEVICE} takes no Palm Portable Keyboard')
    log = None

    def lines(m):
        reply = m.send(f'db-export-db FrondKeyboardLog "{log}"', 'export')
        if 'written' not in reply or not log.exists():
            return []
        data = log.read_bytes()
        return data[int.from_bytes(data[78:82], 'big'):].split(b'\0')[0].decode(errors='replace').splitlines()

    def wait(m, prefix, timeout=40):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            found = [line for line in lines(m) if line.split(' ')[0] == prefix or line == prefix]
            if found:
                return found[-1]
            time.sleep(0.5)
        raise AssertionError(f'no "{prefix}": {" | ".join(lines(m))}')

    with Machine(session, root, 'keyboard') as m:
        log = m.root / 'log.pdb'
        m.install(probes['kbd68k'])
        m.core.launch('Frond keyboard')
        wait(m, 'ready')
        attached = m.send('serial-mode keyboard', 'serial:')
        if 'keyboard' not in attached:
            raise AssertionError(f'serial-mode keyboard: {attached}')
        ident = wait(m, 'id')
        m.send('keyboard-type Hi', 'keyboard:')
        keys = wait(m, 'keys')
        wait(m, 'low')
        m.send('keyboard-down A', 'keyboard:')
        wake = wait(m, 'wake')
        m.send('keyboard-up A', 'keyboard:')
        up = wait(m, 'up')
        wait(m, 'done')
        state = m.send('serial-state', 'serial:')
        m.frame('probe.png')
    expected = {'id': 'id fa fd', 'keys': 'keys 58 16 96 d8 d8 3d bd bd', 'wake': 'wake fa fd 11', 'up': 'up 91 91'}
    got = {'id': ident, 'keys': keys, 'wake': wake, 'up': up}
    if got != expected:
        raise AssertionError(f'{got}; {state}')
    return f'{ident} | {keys} | {wake} | {up}; {state}'


def check_databases(rom, session, root, probes):
    """Install Hello.prc and FrondBench from the console, launch Hello, list the RAM databases,
    export Hello as a PRC and the RAM and all databases as zips, and FrondBench starting."""
    if not HELLO.is_file():
        raise Skip(f'no {HELLO}')
    with Machine(session, root, 'databases') as m:
        r = m.root
        m.install(HELLO)
        bench = FRONDBENCH.is_file()
        if bench:
            m.install(FRONDBENCH)
        m.core.launch('Hello')
        rows = m.frame('hello.png')
        if rows is None or m.launcher(rows):
            raise AssertionError('Hello did not start')
        mark = len(m.core.lines)
        m.send('db-list', 'db-list:')
        listed = [line for line in m.core.lines[mark:] if line.startswith('db: ')]
        if not any(line.split()[1:3] == ['appl', 'DhHl'] and line.rstrip().endswith(' Hello') for line in listed):
            raise AssertionError('db-list has no Hello')
        if bench and not any(line.rstrip().endswith(' FrondBench') for line in listed):
            raise AssertionError('db-list has no FrondBench')
        reply = m.send(f'db-export-db Hello "{r / "Hello.prc"}"', 'export')
        data = (r / 'Hello.prc').read_bytes() if (r / 'Hello.prc').is_file() else b''
        if 'written' not in reply or data[:5] != b'Hello' or data[60:68] != b'applDhHl':
            raise AssertionError(f'Hello export: {reply}')
        if 'export failed' not in m.send('db-export-db NoSuchDatabase "{}"'.format(r / 'none.pdb'), 'export'):
            raise AssertionError('export of a missing database did not fail')
        m.send(f'db-export "{r / "ram.zip"}"', 'export written')
        m.send(f'db-export-all "{r / "all.zip"}"', 'export written')
        ram, everything = (zipfile.ZipFile(r / name).namelist() for name in ('ram.zip', 'all.zip'))
        if 'Hello.prc' not in ram or len(everything) <= len(ram) or zipfile.ZipFile(r / 'ram.zip').read('Hello.prc') != data:
            raise AssertionError(f'zips: ram {len(ram)}, all {len(everything)}')
        started = ''
        if bench:
            m.core.launch('FrondBench')
            rows = m.frame('frondbench.png')
            if rows is None or m.launcher(rows):
                raise AssertionError('FrondBench did not start')
            started = ', FrondBench started'
    return f'{len(listed)} RAM databases, ram.zip {len(ram)}, all.zip {len(everything)}{started}'


def build_probes(sdk, required):
    out = {}
    for probe, name in PROBES.items():
        if probe not in required:
            continue
        prc = ROOT / f'build/{probe}-probe/{name}.prc'
        source = ROOT / f'tests/palm/{probe}-probe.c'
        stale = not prc.is_file() or source.stat().st_mtime_ns > prc.stat().st_mtime_ns
        if stale and shutil.which('m68k-palmos-gcc') and (sdk / 'include/PalmOS.h').is_file():
            subprocess.run([sys.executable, 'tools/build-palm-probe.py', '--probe', probe, '--sdk', str(sdk)],
                           cwd=ROOT, check=True, capture_output=True)
            stale = False
        if not stale and prc.is_file():
            out[probe] = prc
    return out


NEEDS = {'tones': ['tone68k'], 'sleep': ['alarm68k'], 'backlight': [], 'contrast': [], 'beam': [], 'serial': [], 'usb': [], 'unix': [], 'card-flags': [], 'databases': [],
         'ppp': ['ppp68k'], 'directppp': ['ppp68k'], 'modem': ['ppp68k'], 'irphone': ['ppp68k'], 'modemsync': [], 'irprint': ['irprint68k'],
         'irsync': [], 'keyboard': ['kbd68k'], 'pilot-sync': [], 'pilot-battery': ['battery68k'], 'pilot-warning': [],
         'pilot-flash': ['flash68k']}
RUN = {'tones': check_tones, 'backlight': check_backlight, 'contrast': check_contrast, 'sleep': check_sleep, 'beam': check_beam,
       'serial': check_serial, 'usb': check_usb,
       'unix': check_unix, 'card-flags': check_card_flags, 'databases': check_databases, 'ppp': check_ppp, 'directppp': check_directppp,
       'modem': check_modem, 'irphone': check_irphone, 'modemsync': check_modemsync, 'irprint': check_irprint,
       'irsync': check_irsync, 'keyboard': check_keyboard, 'pilot-sync': check_pilot_sync,
       'pilot-battery': check_pilot_battery, 'pilot-warning': check_pilot_warning, 'pilot-flash': check_pilot_flash}


def launcher_session(device, rom, root):
    """A copy of the device's boot-once launcher session (tests/boot_fixture.py) in root."""
    root.mkdir(parents=True, exist_ok=True)
    fixture = boot_fixture.launcher_fixture(device, rom)
    fixture.copy_logs(root)
    return fixture.copy_to(root / 'launcher.frond')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--rom', type=Path, action='append', default=[])
    parser.add_argument('--device', choices=['palm-iiix', 'palm-iii', 'sony-clie-t415', 'palm-m125', 'palm-m500',
                                            'palm-m505', 'palm-m515', 'ibm-workpad-c500', 'palm-m130', 'palm-m520',
                                            *PILOT_UPGRADES, *PILOTS],
                        help='device for the supplied ROM; default palm-iiix or sony-clie-t415 for a T400 ROM')
    parser.add_argument('--only', action='append', choices=CHECKS)
    parser.add_argument('--sdk', type=Path, default=Path.home() / 'Projects/palm/palm-os-sdk/sdk-3.5')
    parser.add_argument('--evidence', type=Path, help='keep logs and frames here')
    args = parser.parse_args()
    global DEVICE
    images = palm_boot.palm_images()
    default = images / (T415_ROM if args.device == 'sony-clie-t415' else 'Palm/IIIx/Palm-IIIx-3.1-en.rom')
    if args.device not in (None, 'palm-iiix', 'sony-clie-t415') and not args.rom:
        parser.error('--rom is required for this device')
    roms = args.rom or [p for p in [default] if p.is_file()]
    if not roms:
        print('frond-68k peripherals: skipped, no ROM')
        return 0
    requested = args.only or (PILOT_CHECKS if args.device in PILOTS else CHECKS)
    probes = build_probes(args.sdk.expanduser(), {p for check in requested for p in NEEDS[check]})
    failed = 0
    with tempfile.TemporaryDirectory(prefix='frond-68k-peripherals-') as work:
        base = args.evidence.resolve() if args.evidence else Path(work)
        for rom in roms:
            root = base / rom.stem
            root.mkdir(parents=True, exist_ok=True)
            DEVICE = 'sony-clie-t415' if 'T400' in rom.name else args.device or 'palm-iiix'
            session = launcher_session(DEVICE, rom, root)
            if DEVICE in PILOTS:
                checks = args.only or [c for c in PILOT_CHECKS if c != 'backlight' or DEVICE in PALMPILOTS]
            else:
                checks = args.only or [c for c in CHECKS if c not in OPT_IN and (DEVICE in IIIX_LIKE or c != 'tones')]
            iiix_rom = images / 'Palm/IIIx/Palm-IIIx-3.1-en.rom'
            if 'beam' in checks and DEVICE != 'palm-iiix' and iiix_rom.is_file():
                PEER['palm-iiix'] = launcher_session('palm-iiix', iiix_rom, root / 'peer-iiix')
            for check in checks:
                try:
                    missing = [p for p in NEEDS[check] if p not in probes]
                    if missing and (DEVICE not in PILOTS or check != 'sleep'):
                        raise Skip('no ' + ', '.join(missing) + ' probe')
                    print(f'{rom.name} {check}: ok, {RUN[check](rom, session, root, probes)}', flush=True)
                except Skip as skip:
                    print(f'{rom.name} {check}: skipped, {skip}', flush=True)
                except AssertionError as error:
                    failed += 1
                    print(f'{rom.name} {check}: FAIL, {error}', flush=True)
    print('frond-68k peripherals: ' + ('FAIL' if failed else 'ok'))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
