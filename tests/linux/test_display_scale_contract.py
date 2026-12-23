#!/usr/bin/env python3
"""Virtual display scaling contract for the Linux host over raw TCP.

Drives the real host HTTP stack (tests/host_security_test_host.c) with a fake Hyprland
(`hyprctl` first in PATH, state kept in $TAILREMOTE_TEST_HYPR_STATE). The fake applies the
same scale rule as Hyprland >= 0.47 (a scale is honoured only when pixel / scale is integral
on both axes, otherwise it is auto-adjusted to the nearest 1/120 step), so the test proves
that the host advertises and accepts only scales the compositor really applies:

  - /api/status display objects carry `scalePercent` (current scale) on every display and a
    `scales` array only on virtual displays, limited to what fits the current pixel size;
  - POST /api/displays/{id}/mode {scalePercent} keeps the pixel size and changes the scale;
  - {width, height, scalePercent} uses logical dimensions and must map to whole even pixels;
  - the legacy {width, height, hiDPI} form and GET .../modes ([] for Hyprland) are unchanged;
  - display mutations stay behind the view-only / approval guard.
"""

import json
import os
from pathlib import Path
import socket
import stat
import subprocess
import sys
import tempfile
import unittest

HOST_BIN = Path('/tmp/tailremote-build/host_security_test_host')
if '--host' in sys.argv:
    idx = sys.argv.index('--host')
    HOST_BIN = Path(sys.argv[idx + 1])
    del sys.argv[idx:idx + 2]

TAILNET_AUTHORITY = 'testhost.tail9a2f.ts.net:7443'
TAILNET_ORIGIN = f'https://{TAILNET_AUTHORITY}'
PEER = '100.64.0.12'

VIRTUAL_SCALES_1080P = [100, 125, 150, 200, 250, 300]

# Fake Hyprland: enough of `hyprctl` for the host's capture/display code. State is a JSON
# document so every invocation (and the test itself) sees the same compositor.
FAKE_HYPRCTL = r'''#!/usr/bin/env python3
import json, math, os, re, sys

STATE = os.environ.get('TAILREMOTE_TEST_HYPR_STATE')
RULE_RE = re.compile(r'^([^,]+),(\d+)x(\d+)@(\d+(?:\.\d+)?),([^,]+),(\d+(?:\.\d+)?)$')
LUA_RE = re.compile(r'output\s*=\s*"([^"]+)".*mode\s*=\s*"(\d+)x(\d+)@(\d+)".*scale\s*=\s*(\d+(?:\.\d+)?)')

def load():
    with open(STATE, 'r', encoding='utf-8') as f:
        return json.load(f)

def save(st):
    tmp = STATE + '.tmp'
    with open(tmp, 'w', encoding='utf-8') as f:
        json.dump(st, f)
    os.replace(tmp, STATE)

def integral(x):
    return x == math.floor(x)

def clean_scale(w, h, s):
    # Hyprland Monitor::cleanScale: requested scale when the logical size is integral,
    # else the 1/120-snapped scale when that is integral, else None (auto-adjust).
    if integral(w / s) and integral(h / s):
        return s
    snapped = round(s * 120.0) / 120.0
    if integral(w / snapped) and integral(h / snapped):
        return snapped
    return None

def hypr_scale(w, h, s):
    r = clean_scale(w, h, s)
    if r is not None:
        return r
    base = round(s * 120.0)
    for i in range(1, 90):
        for cand in ((base + i) / 120.0, (base - i) / 120.0):
            if integral(w / cand) and integral(h / cand):
                return cand
    return 1.0

def find(st, name):
    for m in st['monitors']:
        if m['name'] == name:
            return m
    return None

def apply_rule(st, name, w, h, refresh, scale):
    force = st.get('forceScale')
    if force:
        scale = float(force)
    scale = hypr_scale(w, h, scale)
    mon = find(st, name)
    if mon is None:
        mon = {'name': name, 'description': name, 'x': 0, 'y': 0, 'width': w, 'height': h,
               'refreshRate': float(refresh), 'scale': scale, 'focused': False,
               'disabled': False, 'dpmsStatus': True, 'headless': True}
        st['monitors'].append(mon)
    mon.update({'width': w, 'height': h, 'refreshRate': float(refresh), 'scale': scale})

def main(argv):
    if STATE is None:
        print('no state', file=sys.stderr)
        return 1
    st = load()
    out = 'ok'
    rc = 0
    try:
        if argv[:1] == ['-j'] and argv[1:2] == ['monitors']:
            out = json.dumps(st['monitors'])
        elif argv[:1] == ['monitors']:
            out = json.dumps(st['monitors'])
        elif argv[:2] == ['output', 'create']:
            name = argv[3] if len(argv) > 3 else 'HEADLESS-1'
            if find(st, name) is None:
                st['monitors'].append({'name': name, 'description': name, 'x': 0, 'y': 0,
                                       'width': 1920, 'height': 1080, 'refreshRate': 60.0,
                                       'scale': 1.0, 'focused': False, 'disabled': False,
                                       'dpmsStatus': True, 'headless': True})
            out = name
        elif argv[:2] == ['output', 'remove']:
            name = argv[2] if len(argv) > 2 else None
            mon = find(st, name) if name else None
            if mon is None or not mon.get('headless'):
                out = 'no such output'
                rc = 1
            else:
                st['monitors'].remove(mon)
        elif argv[:2] == ['keyword', 'monitor']:
            if st.get('keywordFails'):
                out = 'unknown request'
                rc = 1
            else:
                m = RULE_RE.match(argv[2])
                if not m:
                    out = 'invalid rule'
                    rc = 1
                else:
                    apply_rule(st, m.group(1), int(m.group(2)), int(m.group(3)),
                               int(float(m.group(4))), float(m.group(6)))
        elif argv[:1] == ['eval']:
            m = LUA_RE.search(argv[1])
            if not m:
                out = 'invalid'
                rc = 1
            else:
                apply_rule(st, m.group(1), int(m.group(2)), int(m.group(3)),
                           int(m.group(4)), float(m.group(5)))
        else:
            out = 'unknown request'
            rc = 1
    finally:
        save(st)
    print(out)
    return rc

if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
'''


class RawWire:
    def __init__(self, port: int, timeout: float = 10.0):
        self.sock = socket.create_connection(('127.0.0.1', port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.buf = b''

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass

    def send(self, data):
        self.sock.sendall(data)

    def read_line(self) -> bytes:
        while b'\r\n' not in self.buf:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError('connection closed')
            self.buf += chunk
        line, self.buf = self.buf.split(b'\r\n', 1)
        return line

    def read_exact(self, n: int) -> bytes:
        while len(self.buf) < n:
            chunk = self.sock.recv(max(65536, n - len(self.buf)))
            if not chunk:
                raise EOFError('connection closed')
            self.buf += chunk
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def read_response(self):
        status = int(self.read_line().split(b' ', 2)[1])
        headers = {}
        while True:
            line = self.read_line()
            if not line:
                break
            k, v = line.split(b':', 1)
            headers.setdefault(k.decode('latin-1').lower(), []).append(v.strip().decode('latin-1'))
        body = b''
        cl = int(headers.get('content-length', ['0'])[0])
        if cl > 0:
            body = self.read_exact(cl)
        return status, headers, body


def free_port() -> int:
    s = socket.socket()
    s.bind(('127.0.0.1', 0))
    port = s.getsockname()[1]
    s.close()
    return port


def request(port, method='GET', path='/', host=None, origin=None, body=None, headers=None,
            timeout=15.0):
    hdrs = {'Host': host or f'127.0.0.1:{port}'}
    if origin:
        hdrs['Origin'] = origin
    if headers:
        hdrs.update(headers)
    payload = json.dumps(body).encode('utf-8') if body is not None else b''
    if payload or method in ('POST', 'DELETE'):
        hdrs.setdefault('Content-Type', 'application/json')
    hdrs['Content-Length'] = str(len(payload))
    hdrs['Connection'] = 'close'
    lines = [f'{method} {path} HTTP/1.1'] + [f'{k}: {v}' for k, v in hdrs.items()]
    with RawWire(port, timeout=timeout) as w:
        w.send(('\r\n'.join(lines) + '\r\n\r\n').encode('latin-1') + payload)
        status, _, rbody = w.read_response()
    try:
        parsed = json.loads(rbody.decode('utf-8')) if rbody else None
    except ValueError:
        parsed = None
    return status, parsed


def initial_monitors():
    return [{
        'name': 'DP-1', 'description': 'Dell U2720DE', 'x': 0, 'y': 0, 'width': 2560,
        'height': 1440, 'refreshRate': 59.95, 'scale': 1.0, 'focused': True, 'disabled': False,
        'dpmsStatus': True, 'headless': False,
    }]


class DisplayScaleContractTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HOST_BIN.exists():
            raise RuntimeError(f'host_security_test_host binary not found: {HOST_BIN}')
        cls.tmp = tempfile.TemporaryDirectory(prefix='tailremote-display-scale-')
        cls.root = Path(cls.tmp.name)
        cls.web = cls.root / 'web'
        cls.web.mkdir()
        (cls.web / 'index.html').write_bytes(b'<!doctype html><title>tailremote</title>')
        cls.settings = cls.root / 'settings.json'
        cls.hypr_state = cls.root / 'hypr.json'
        cls.bin = cls.root / 'bin'
        cls.bin.mkdir()
        hyprctl = cls.bin / 'hyprctl'
        hyprctl.write_text(FAKE_HYPRCTL, encoding='utf-8')
        hyprctl.chmod(hyprctl.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        cls.write_hypr({'monitors': initial_monitors()})

        cls.port = free_port()
        env = os.environ.copy()
        env.pop('WAYLAND_DISPLAY', None)
        env['PATH'] = f'{cls.bin}:{env.get("PATH", "")}'
        env['TAILREMOTE_SETTINGS_PATH'] = str(cls.settings)
        env['TAILREMOTE_TEST_HYPR_STATE'] = str(cls.hypr_state)
        env['TAILREMOTE_NO_SESSIONS_OVERLAY'] = '1'
        cls.log_file = open(cls.root / 'host.log', 'w', encoding='utf-8')
        cls.proc = subprocess.Popen(
            [str(HOST_BIN), str(cls.web), str(cls.port)],
            env=env, stdout=subprocess.PIPE, stderr=cls.log_file, text=True,
        )
        line = cls.proc.stdout.readline().strip()
        if not line:
            raise RuntimeError('test host exited before reporting ports')
        cls.port, cls.control_port = (int(x) for x in line.split()[:2])

    @classmethod
    def tearDownClass(cls):
        try:
            request(cls.control_port, path='/control/stop', timeout=3.0)
            cls.proc.wait(timeout=10)
        except Exception:
            cls.proc.kill()
            cls.proc.wait()
        finally:
            for h in (cls.proc.stdout, cls.log_file):
                try:
                    if h:
                        h.close()
                except OSError:
                    pass
            cls.tmp.cleanup()
        if cls.proc.returncode != 0:
            raise AssertionError(f'test host exited with {cls.proc.returncode}')

    # -- helpers -------------------------------------------------------------

    @classmethod
    def write_hypr(cls, state):
        tmp = cls.hypr_state.with_suffix('.tmp')
        tmp.write_text(json.dumps(state), encoding='utf-8')
        os.replace(tmp, cls.hypr_state)

    @classmethod
    def read_hypr(cls):
        return json.loads(cls.hypr_state.read_text(encoding='utf-8'))

    def setUp(self):
        self.write_hypr({'monitors': initial_monitors()})
        request(self.control_port, path='/control/reset')

    def local(self, method, path, body=None, headers=None, **kw):
        return request(self.port, method, path, origin=f'http://127.0.0.1:{self.port}',
                       body=body, headers=headers, **kw)

    def remote(self, method, path, body=None, ip=PEER, headers=None, **kw):
        h = {'X-Forwarded-For': ip}
        if headers:
            h.update(headers)
        return request(self.port, method, path, host=TAILNET_AUTHORITY, origin=TAILNET_ORIGIN,
                       body=body, headers=h, **kw)

    def control(self, path):
        status, data = request(self.control_port, path=path)
        self.assertEqual(status, 200, data)
        return data

    def inject(self, sid, owner, mode='view', connected=True):
        self.control(f'/control/inject?id={sid}&owner={owner}&mode={mode}'
                     f'&connected={1 if connected else 0}&direct=0')

    def status(self):
        st, data = self.local('GET', '/api/status')
        self.assertEqual(st, 200, data)
        return data

    def display(self, display_id):
        for d in self.status()['displays']:
            if d['id'] == display_id:
                return d
        return None

    def create_virtual(self, body):
        st, data = self.local('POST', '/api/displays', body)
        self.assertEqual(st, 200, data)
        return data

    def mode(self, display_id, body, **kw):
        return self.local('POST', f'/api/displays/{display_id}/mode', body, **kw)

    # -- tests ---------------------------------------------------------------

    def test_01_status_advertises_scales_only_for_virtual(self):
        self.assertIsNone(self.display('TAILREMOTE'))
        physical = self.display('DP-1')
        self.assertEqual(physical['scalePercent'], 100)
        self.assertNotIn('scales', physical)
        self.assertEqual(physical['modes'], [])
        self.assertTrue(self.status()['virtualDisplays'])

        d = self.create_virtual({'width': 1920, 'height': 1080})
        self.assertEqual(d['id'], 'TAILREMOTE')
        self.assertTrue(d['isVirtual'])
        self.assertEqual((d['width'], d['height']), (1920, 1080))
        self.assertEqual((d['pixelWidth'], d['pixelHeight']), (1920, 1080))
        self.assertEqual(d['scalePercent'], 100)
        self.assertEqual(d['scales'], VIRTUAL_SCALES_1080P)
        listed = self.display('TAILREMOTE')
        self.assertEqual(listed, d)
        self.assertNotIn('scales', self.display('DP-1'))

        # Hyprland exposes no mode list; both arrays stay as before.
        self.assertEqual(self.local('GET', '/api/displays/DP-1/modes')[1], [])
        self.assertEqual(self.local('GET', '/api/displays/TAILREMOTE/modes')[1], [])

        # Bare {scalePercent} on creation sizes a default 1920x1080 logical output.
        self.write_hypr({'monitors': initial_monitors()})
        d = self.create_virtual({'scalePercent': 150})
        self.assertEqual((d['width'], d['height']), (1920, 1080))
        self.assertEqual((d['pixelWidth'], d['pixelHeight']), (2880, 1620))
        self.assertEqual(d['scalePercent'], 150)

    def test_02_standalone_scale_keeps_pixel_size(self):
        d = self.create_virtual({'width': 1920, 'height': 1080})
        self.assertEqual(d['scales'], VIRTUAL_SCALES_1080P)

        st, d = self.mode('TAILREMOTE', {'scalePercent': 150})
        self.assertEqual((st, d['scalePercent']), (200, 150))
        self.assertEqual((d['pixelWidth'], d['pixelHeight']), (1920, 1080))
        self.assertEqual((d['width'], d['height']), (1280, 720))
        self.assertEqual(d['isVirtual'], True)
        self.assertEqual(self.display('TAILREMOTE'), d)

        # "virtual" alias and the display's name both address the same output.
        st, d = self.mode('virtual', {'scalePercent': 250})
        self.assertEqual((st, d['scalePercent']), (200, 250))
        self.assertEqual((d['pixelWidth'], d['pixelHeight']), (1920, 1080))
        self.assertEqual((d['width'], d['height']), (768, 432))

        # Back to 100%: the scale advertised for the pixel size is unchanged.
        st, d = self.mode('TAILREMOTE', {'scalePercent': 100})
        self.assertEqual((st, d['scalePercent'], d['width'], d['height']), (200, 100, 1920, 1080))

        # 175% is not representable on 1920x1080: rejected before touching the compositor,
        # with the scales that would work; the display is untouched.
        st, err = self.mode('TAILREMOTE', {'scalePercent': 175})
        self.assertEqual(st, 422)
        self.assertIn('175% is not supported at 1920x1080', err['error'])
        self.assertIn('Supported: 100, 125, 150, 200, 250, 300', err['error'])
        self.assertEqual(self.display('TAILREMOTE')['scalePercent'], 100)
        mon = self.read_hypr()
        tail = [m for m in mon['monitors'] if m['name'] == 'TAILREMOTE'][0]
        self.assertEqual((tail['scale'], tail['width'], tail['height']), (1.0, 1920, 1080))

        # Physical outputs never get a scales list: 1366x768 only supports 100/200.
        self.write_hypr({'monitors': initial_monitors() + [dict(
            name='TAILREMOTE', description='TAILREMOTE', x=0, y=0, width=1366, height=768,
            refreshRate=60.0, scale=1.0, focused=False, disabled=False, dpmsStatus=True,
            headless=True)]})
        self.assertEqual(self.display('TAILREMOTE')['scales'], [100, 200])
        st, d = self.mode('TAILREMOTE', {'scalePercent': 200})
        self.assertEqual((st, d['scalePercent'], d['width'], d['height'], d['pixelWidth']),
                         (200, 200, 683, 384, 1366))
        st, err = self.mode('TAILREMOTE', {'scalePercent': 150})
        self.assertEqual(st, 422)
        self.assertIn('Supported: 100, 200', err['error'])

    def test_03_standalone_scale_needs_existing_display(self):
        for target in ('TAILREMOTE', 'virtual'):
            st, err = self.mode(target, {'scalePercent': 150})
            self.assertEqual((st, err['error']), (422, 'Virtual display not found.'))
        self.assertIsNone(self.display('TAILREMOTE'))

    def test_04_combined_logical_size_with_fractional_scale(self):
        # 1920x1080 logical at 175% -> 3360x1890 pixels; now 175% is a valid standalone scale.
        d = self.create_virtual({'width': 1920, 'height': 1080, 'scalePercent': 175})
        self.assertEqual((d['width'], d['height']), (1920, 1080))
        self.assertEqual((d['pixelWidth'], d['pixelHeight']), (3360, 1890))
        self.assertEqual(d['scalePercent'], 175)
        self.assertIn(175, d['scales'])
        self.assertNotIn(225, d['scales'])
        st, d = self.mode('TAILREMOTE', {'scalePercent': 175})
        self.assertEqual(st, 200)
        self.assertEqual((d['pixelWidth'], d['scalePercent']), (3360, 175))

        # Logical sizes must map to whole even pixels: 1366x768 @150% is not representable.
        st, err = self.mode('TAILREMOTE', {'width': 1366, 'height': 768, 'scalePercent': 150})
        self.assertEqual(st, 400)
        self.assertEqual(err['error'], 'Width and height must be multiples of 4 at 150% scale.')
        self.assertEqual(self.display('TAILREMOTE')['scalePercent'], 175)
        st, d = self.mode('TAILREMOTE', {'width': 1368, 'height': 768, 'scalePercent': 150})
        self.assertEqual(st, 200, d)
        self.assertEqual((d['pixelWidth'], d['pixelHeight']), (2052, 1152))
        self.assertEqual((d['width'], d['height'], d['scalePercent']), (1368, 768, 150))
        st, err = self.mode('TAILREMOTE', {'width': 1117, 'height': 1117, 'scalePercent': 125})
        self.assertEqual(st, 400)
        self.assertEqual(err['error'], 'Width and height must be multiples of 8 at 125% scale.')

        # Pixel budget is enforced instead of silently clamping a distorted size.
        st, err = self.mode('TAILREMOTE', {'width': 3840, 'height': 2160, 'scalePercent': 250})
        self.assertEqual(st, 400)
        self.assertEqual(err['error'],
                         'Display dimensions exceed the 7680x4320 pixel limit at 250% scale.')
        st, err = self.mode('TAILREMOTE', {'width': 100, 'height': 100, 'scalePercent': 150})
        self.assertEqual((st, err['error']), (400, 'Invalid display dimensions'))

        # scalePercent wins over hiDPI when both are sent.
        st, d = self.mode('TAILREMOTE', {'width': 1920, 'height': 1080, 'hiDPI': True,
                                         'scalePercent': 150})
        self.assertEqual(st, 200, d)
        self.assertEqual((d['pixelWidth'], d['pixelHeight'], d['scalePercent']), (2880, 1620, 150))

    def test_05_legacy_hidpi_behaviour_unchanged(self):
        d = self.create_virtual({'width': 1920, 'height': 1080, 'hiDPI': True})
        self.assertEqual((d['width'], d['height']), (1920, 1080))
        self.assertEqual((d['pixelWidth'], d['pixelHeight']), (3840, 2160))
        self.assertEqual(d['scalePercent'], 200)
        self.assertEqual(d['scales'], VIRTUAL_SCALES_1080P)
        # Odd logical sizes keep the legacy floor-to-even behaviour.
        st, d = self.mode('TAILREMOTE', {'width': 1365, 'height': 767, 'hiDPI': False})
        self.assertEqual(st, 200, d)
        self.assertEqual((d['pixelWidth'], d['pixelHeight']), (1364, 766))
        self.assertEqual((d['width'], d['height'], d['scalePercent']), (1364, 766, 100))
        # Defaults and clamps are unchanged: no body fields -> 1920x1080 at 1x; oversized
        # logical sizes are rejected while pixel clamping still applies after the 2x step.
        st, d = self.mode('TAILREMOTE', {})
        self.assertEqual((st, d['pixelWidth'], d['pixelHeight'], d['scalePercent']),
                         (200, 1920, 1080, 100))
        st, err = self.mode('TAILREMOTE', {'width': 9000, 'height': 2000, 'hiDPI': True})
        self.assertEqual((st, err['error']), (400, 'Invalid display dimensions'))
        st, d = self.mode('TAILREMOTE', {'width': 5000, 'height': 2000, 'hiDPI': True})
        self.assertEqual((st, d['pixelWidth'], d['pixelHeight']), (200, 7680, 4000))

    def test_06_request_validation(self):
        self.create_virtual({'width': 1920, 'height': 1080})
        before = self.display('TAILREMOTE')
        for bad in (1.5, 150.0, '150', True, None, [], {}):
            st, err = self.mode('TAILREMOTE', {'scalePercent': bad})
            self.assertEqual(st, 400, (bad, err))
            self.assertEqual(err['error'], 'scalePercent must be an integer percentage.')
        for bad in (0, -100, 99, 110, 301, 400, 4294967396, 2**53):
            st, err = self.mode('TAILREMOTE', {'scalePercent': bad})
            self.assertEqual(st, 400, (bad, err))
            self.assertTrue(err['error'].startswith('Unsupported scalePercent.'), err)
        # Widths are range-checked before narrowing: 2**32 + 1920 is not 1920.
        st, err = self.mode('TAILREMOTE', {'width': 4294968576, 'height': 1080})
        self.assertEqual((st, err['error']), (400, 'Invalid display dimensions'))
        st, err = self.mode('TAILREMOTE', {'width': 1e30, 'height': 1080})
        self.assertEqual((st, err['error']), (400, 'Invalid display dimensions'))
        self.assertEqual(self.display('TAILREMOTE'), before)

    def test_07_physical_displays_stay_read_only(self):
        st, err = self.mode('DP-1', {'scalePercent': 150})
        self.assertEqual(st, 422)
        self.assertEqual(err['error'], 'Display mode changes are only supported on virtual displays.')
        st, err = self.mode('DP-1', {'width': 640, 'height': 480})
        self.assertEqual(st, 422)
        self.assertIsNone(self.display('TAILREMOTE'))
        st, _ = self.local('DELETE', '/api/displays/DP-1')
        self.assertEqual(st, 404)

    def test_08_scale_requests_respect_session_guard(self):
        self.local('POST', '/api/security', {'requireApproval': True, 'lockAfterControl': False})
        self.inject('S1', PEER, mode='view')
        self.create_virtual({'width': 1920, 'height': 1080})
        for path, body in (
                ('/api/displays', {'width': 1920, 'height': 1080, 'scalePercent': 150}),
                ('/api/displays/TAILREMOTE/mode', {'scalePercent': 150}),
                ('/api/displays/TAILREMOTE/mode', {'width': 1920, 'height': 1080, 'scalePercent': 150})):
            st, data = self.remote('POST', path, body, headers={'X-TailRemote-Session': 'S1'})
            self.assertEqual((st, data['code']), (403, 'view_only'), (path, data))
        st, data = self.remote('POST', '/api/displays/TAILREMOTE/mode?sessionID=S1', {'scalePercent': 150})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        # A stranger with no session needs approval; reads stay open.
        st, data = self.remote('POST', '/api/displays/TAILREMOTE/mode', {'scalePercent': 150},
                               ip='100.64.0.13')
        self.assertEqual((st, data['code']), (403, 'approval_required'))
        st, data = self.remote('GET', '/api/displays/TAILREMOTE/modes', headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual((st, data), (200, []))
        # Wrong Origin is refused for every display mutation, scale included.
        st, _ = request(self.port, 'POST', '/api/displays/TAILREMOTE/mode',
                        origin='https://evil.example', body={'scalePercent': 150})
        self.assertEqual(st, 403)
        self.assertEqual(self.display('TAILREMOTE')['scalePercent'], 100)

        # An approved control session may change the scale.
        self.remote('POST', '/api/session-mode', {'sessionID': 'S1', 'mode': 'control'})
        st, d = self.remote('POST', '/api/displays/TAILREMOTE/mode', {'scalePercent': 150},
                            headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual((st, d['scalePercent'], d['pixelWidth']), (200, 150, 1920))

    def test_09_lua_fallback_and_compositor_auto_adjust(self):
        # Hyprland 0.5x rejects `keyword monitor`; the host falls back to hyprctl eval.
        state = self.read_hypr()
        state['keywordFails'] = True
        self.write_hypr(state)
        d = self.create_virtual({'width': 1920, 'height': 1080, 'scalePercent': 125})
        self.assertEqual((d['scalePercent'], d['pixelWidth'], d['pixelHeight'], d['width']),
                         (125, 2400, 1350, 1920))
        state = self.read_hypr()
        state['keywordFails'] = False
        self.write_hypr(state)

        # If the compositor does not end up at the requested scale the request fails
        # instead of reporting a scale that was never applied.
        state = self.read_hypr()
        state['forceScale'] = 1.0
        self.write_hypr(state)
        st, err = self.mode('TAILREMOTE', {'scalePercent': 150})
        self.assertEqual(st, 422)
        self.assertEqual(err['error'], 'Could not apply display scale.')
        st, err = self.mode('TAILREMOTE', {'width': 1920, 'height': 1080, 'scalePercent': 150})
        self.assertEqual(st, 422)
        self.assertEqual(err['error'], 'Could not apply display mode.')
        state = self.read_hypr()
        state['forceScale'] = None
        self.write_hypr(state)
        # Status keeps reporting what the compositor actually applied (1.0 here), never the
        # requested scale.
        self.assertEqual(self.display('TAILREMOTE')['scalePercent'], 100)

    def test_10_delete_virtual_display(self):
        self.create_virtual({'width': 1920, 'height': 1080, 'scalePercent': 150})
        st, data = self.local('DELETE', '/api/displays/TAILREMOTE')
        self.assertEqual((st, data), (200, {}))
        self.assertIsNone(self.display('TAILREMOTE'))
        st, err = self.mode('virtual', {'scalePercent': 150})
        self.assertEqual(st, 422)


if __name__ == '__main__':
    unittest.main(verbosity=2)
