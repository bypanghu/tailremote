#!/usr/bin/env python3
"""Raw TCP contract suite for the Linux host security stack.

Drives the real host HTTP + security code (tests/host_security_test_host.c) without
Wayland or Tailscale: session-mode approval flow (approve / deny / timeout), the
view-only mutation guard with X-TailRemote-Session / ?sessionID, local-only decisions,
fixed-key Direct Network exemption, credential freeze during approval, and the 5s
lock-after-control grace window.
"""

import json
import os
from pathlib import Path
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import threading
import time
import unittest

HOST_BIN = Path('/tmp/tailremote-build/host_security_test_host')
if '--host' in sys.argv:
    idx = sys.argv.index('--host')
    HOST_BIN = Path(sys.argv[idx + 1])
    del sys.argv[idx:idx + 2]

TAILNET_AUTHORITY = 'testhost.tail9a2f.ts.net:7443'
TAILNET_ORIGIN = f'https://{TAILNET_AUTHORITY}'
PEER = '100.64.0.12'
PEER2 = '100.64.0.13'
LOCKER = '100.64.0.99'
FIXED_KEY = 'FixedKey123'
APPROVAL_WAIT_MS = 1200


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
        raw = data.encode('latin-1') if isinstance(data, str) else data
        self.sock.sendall(raw)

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
        status_line = self.read_line()
        status = int(status_line.split(b' ', 2)[1])
        headers = {}
        while True:
            line = self.read_line()
            if not line:
                break
            k, v = line.split(b':', 1)
            headers.setdefault(k.decode('latin-1').lower(), []).append(v.strip().decode('latin-1'))
        body = b''
        if status not in (204, 304):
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
            timeout=10.0, raw_body=None):
    hdrs = {'Host': host or f'127.0.0.1:{port}'}
    if origin:
        hdrs['Origin'] = origin
    if headers:
        hdrs.update(headers)
    payload = raw_body if raw_body is not None else (
        json.dumps(body).encode('utf-8') if body is not None else b'')
    if payload or method in ('POST', 'DELETE'):
        hdrs.setdefault('Content-Type', 'application/json')
    hdrs['Content-Length'] = str(len(payload))
    hdrs['Connection'] = 'close'
    lines = [f'{method} {path} HTTP/1.1'] + [f'{k}: {v}' for k, v in hdrs.items()]
    with RawWire(port, timeout=timeout) as w:
        w.send(('\r\n'.join(lines) + '\r\n\r\n').encode('latin-1'))
        if payload:
            w.send(payload)
        status, rh, rbody = w.read_response()
    parsed = None
    if rbody:
        try:
            parsed = json.loads(rbody.decode('utf-8'))
        except ValueError:
            parsed = None
    return status, rh, parsed, rbody


class HostSecurityContractTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HOST_BIN.exists():
            raise RuntimeError(f'host_security_test_host binary not found: {HOST_BIN}')
        cls.tmp = tempfile.TemporaryDirectory(prefix='tailremote-host-security-')
        cls.root = Path(cls.tmp.name)
        cls.web = cls.root / 'web'
        cls.web.mkdir()
        (cls.web / 'index.html').write_bytes(b'<!doctype html><title>tailremote</title>')
        cls.settings = cls.root / 'settings.json'
        cls.lock_log = cls.root / 'locks.log'
        cls.bin = cls.root / 'bin'
        cls.bin.mkdir()
        locker = cls.bin / 'hyprlock'
        locker.write_text('#!/bin/sh\necho lock >> "$TAILREMOTE_TEST_LOCK_MARKER"\n', encoding='utf-8')
        locker.chmod(locker.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

        cls.port = free_port()
        env = os.environ.copy()
        env.pop('WAYLAND_DISPLAY', None)
        env['PATH'] = f'{cls.bin}:{env.get("PATH", "")}'
        env['TAILREMOTE_SETTINGS_PATH'] = str(cls.settings)
        env['TAILREMOTE_APPROVAL_WAIT_MS'] = str(APPROVAL_WAIT_MS)
        env['TAILREMOTE_TEST_LOCK_MARKER'] = str(cls.lock_log)
        env['TAILREMOTE_NO_SESSIONS_OVERLAY'] = '1'
        cls.log_file = open(cls.root / 'host.log', 'w', encoding='utf-8')
        cls.proc = subprocess.Popen(
            [str(HOST_BIN), str(cls.web), str(cls.port)],
            env=env,
            stdout=subprocess.PIPE,
            stderr=cls.log_file,
            text=True,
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

    def setUp(self):
        # Fresh host state for every test: no sessions, approvals, grace window or settings.
        self.control('/control/reset')

    # -- request helpers ---------------------------------------------------

    def local(self, method, path, body=None, headers=None, **kw):
        return request(self.port, method, path, origin=f'http://127.0.0.1:{self.port}',
                       body=body, headers=headers, **kw)

    def remote(self, method, path, body=None, ip=PEER, headers=None, **kw):
        h = {'X-Forwarded-For': ip}
        if headers:
            h.update(headers)
        return request(self.port, method, path, host=TAILNET_AUTHORITY, origin=TAILNET_ORIGIN,
                       body=body, headers=h, **kw)

    def control(self, path, **kw):
        status, _, data, _ = request(self.control_port, path=path, **kw)
        self.assertEqual(status, 200, data)
        return data

    def inject(self, sid, owner, mode='view', connected=True, direct=False):
        self.control(f'/control/inject?id={sid}&owner={owner}&mode={mode}'
                     f'&connected={1 if connected else 0}&direct={1 if direct else 0}')

    def state(self):
        return self.control('/control/state')

    def status(self, remote=False, ip=PEER):
        st, _, data, _ = (self.remote('GET', '/api/status', ip=ip) if remote
                          else self.local('GET', '/api/status'))
        self.assertEqual(st, 200, data)
        return data

    def wait_pending(self, count=1, timeout=3.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            s = self.state()
            if s['pendingApprovals'] == count:
                return s
            time.sleep(0.02)
        self.fail(f'approval did not reach pending={count}: {self.state()}')

    def wait_lock_log(self, count, timeout=5.0):
        """Wait for `count` lock markers.

        The host spawns the locker detached (double fork + execvp); /control/tick
        returns as soon as the locker has been exec'd, not after it has run, so the
        fake locker's marker line can land a moment after the tick (notably on a
        slow CI runner). Reading locks.log synchronously races the child process.
        """
        deadline = time.monotonic() + timeout
        lines = []
        while True:
            if self.lock_log.exists():
                lines = self.lock_log.read_text(encoding='utf-8').splitlines()
            if len(lines) >= count or time.monotonic() >= deadline:
                break
            time.sleep(0.02)
        self.assertEqual(lines, ['lock'] * count)

    def offer_body(self, mode=None, display='NOPE'):
        body = {'displayID': display, 'sdp': 'v=0\r\no=- 0 0 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n'}
        if mode:
            body['mode'] = mode
        return body

    def start_offer(self, mode=None, ip=PEER, direct=None):
        """POST /api/offer in the background (it blocks while approval is pending)."""
        box = {}

        def run():
            try:
                if direct is not None:
                    box['res'] = direct('POST', '/api/offer', self.offer_body(mode))
                else:
                    box['res'] = self.remote('POST', '/api/offer', self.offer_body(mode), ip=ip)
            except Exception as exc:  # pragma: no cover - surfaced by the test
                box['error'] = exc

        t = threading.Thread(target=run, daemon=True)
        t.start()
        return t, box

    def approve_pending(self):
        s = self.wait_pending()
        pending = self.status()['pendingApprovals']
        self.assertEqual(len(pending), 1)
        return pending[0]

    # -- tests ---------------------------------------------------------------

    def test_01_security_settings_local_only(self):
        data = self.status()
        self.assertEqual(data['security'], {'requireApproval': False, 'lockAfterControl': False})
        self.assertFalse(data['sessionApprovalRequired'])
        self.assertEqual(data['pendingApprovals'], [])

        remote_status = self.status(remote=True)
        self.assertNotIn('security', remote_status)
        self.assertNotIn('pendingApprovals', remote_status)
        self.assertFalse(remote_status['sessionApprovalRequired'])

        # Decisions and settings are loopback-only; remote peers get 403.
        st, _, data, _ = self.remote('POST', '/api/security', {'requireApproval': True})
        self.assertEqual(st, 403)
        st, _, _, _ = self.remote('POST', '/api/approvals/1/approve', {})
        self.assertEqual(st, 403)
        # Same-origin guard applies to local callers too.
        st, _, _, _ = self.local('POST', '/api/security', {'requireApproval': True},
                                 headers={'Origin': 'https://evil.example'})
        self.assertEqual(st, 403)
        # Local GET needs the exact Host header (no spoofable X-Forwarded-For).
        st, _, data, _ = request(self.port, 'GET', '/api/status', origin=None,
                                 headers={'X-Forwarded-For': PEER})
        self.assertIn(st, (403, 200))
        if st == 200:
            self.assertNotIn('security', data)

        st, _, data, _ = self.local('POST', '/api/security', {'requireApproval': True})
        self.assertEqual(st, 200, data)
        self.assertEqual(data, {'requireApproval': True, 'lockAfterControl': False})
        doc = json.loads(self.settings.read_text(encoding='utf-8'))
        self.assertEqual(doc['security'], {'requireApproval': True, 'lockAfterControl': False})
        self.assertTrue(self.status()['sessionApprovalRequired'])
        self.assertTrue(self.status(remote=True)['sessionApprovalRequired'])

        st, _, _, _ = self.local('POST', '/api/security', {'requireApproval': 'yes'})
        self.assertEqual(st, 400)
        st, _, _, _ = self.local('POST', '/api/security', None, raw_body=b'not json')
        self.assertEqual(st, 400)
        self.assertTrue(self.status()['security']['requireApproval'])

    def test_02_offer_approval_flow(self):
        self.local('POST', '/api/security', {'requireApproval': True, 'lockAfterControl': False})
        self.inject('S1', PEER, mode='view')
        data = self.status()
        sess = [s for s in data['sessions'] if s['id'] == 'S1']
        self.assertEqual(len(sess), 1)
        self.assertEqual(sess[0]['mode'], 'view')
        self.assertEqual(sess[0]['clientIp'], PEER)
        self.assertEqual(sess[0]['connectedAt'], 1700000000000)
        self.assertGreaterEqual(sess[0]['durationMs'], 65000)

        # Session-mode validation. Switching never prompts: the connection was approved
        # (or exempt) when its offer was accepted.
        st, _, data, _ = self.remote('POST', '/api/session-mode', {'sessionID': 'S1', 'mode': 'view'})
        self.assertEqual((st, data), (200, {'mode': 'view'}))
        st, _, data, _ = self.remote('POST', '/api/session-mode', {'sessionID': 'S1', 'mode': 'control'})
        self.assertEqual((st, data), (200, {'mode': 'control'}))
        self.assertEqual(self.state()['pendingApprovals'], 0)
        st, _, _, _ = self.remote('POST', '/api/session-mode', {'sessionID': 'nope', 'mode': 'control'})
        self.assertEqual(st, 404)
        st, _, _, _ = self.remote('POST', '/api/session-mode', {'sessionID': 'S1', 'mode': 'root'})
        self.assertEqual(st, 400)
        st, _, _, _ = self.remote('POST', '/api/session-mode', {'mode': 'control'})
        self.assertEqual(st, 400)
        # Only the owning peer may change a session's mode.
        st, _, _, _ = self.remote('POST', '/api/session-mode', {'sessionID': 'S1', 'mode': 'view'}, ip=PEER2)
        self.assertEqual(st, 404)
        self.assertEqual(self.state()['pendingApprovals'], 0)

        # Approve path: a view request from a non-fixed-key caller is held until the local
        # user decides, then proceeds (no display in this harness -> expected 404).
        t, box = self.start_offer('view')
        pending = self.approve_pending()
        self.assertEqual(pending['clientIp'], PEER)
        self.assertEqual(pending['mode'], 'view')
        self.assertGreater(pending['remainingMs'], 0)
        self.assertLessEqual(pending['remainingMs'], APPROVAL_WAIT_MS)
        self.assertTrue(self.state()['pause'])  # remote input paused while the prompt is up
        self.assertTrue(t.is_alive())            # still blocked on the local decision
        st, _, data, _ = self.local('POST', '/api/approvals/{id}/approve'.format(id=pending['id']), {})
        self.assertEqual((st, data), (200, {'ok': True}))
        t.join(2.0)
        self.assertFalse(t.is_alive())
        st, _, data, _ = box['res']
        self.assertEqual((st, data['error']), (404, 'Display unavailable'))
        self.assertEqual(self.state()['pendingApprovals'], 0)
        self.assertFalse(self.state()['pause'])
        # Deciding twice is rejected.
        st, _, _, _ = self.local('POST', '/api/approvals/{id}/deny'.format(id=pending['id']), {})
        self.assertEqual(st, 404)

        # Deny path (a control request is labelled as such).
        t, box = self.start_offer()
        pending = self.approve_pending()
        self.assertEqual(pending['mode'], 'control')
        st, _, data, _ = self.local('POST', '/api/approvals/{id}/deny'.format(id=pending['id']), {})
        self.assertEqual((st, data), (200, {'ok': True}))
        t.join(2.0)
        self.assertFalse(t.is_alive())
        st, _, data, _ = box['res']
        self.assertEqual(st, 403)
        self.assertEqual(data['code'], 'approval_denied')
        self.assertFalse(self.state()['pause'])

        # Timeout path: nobody answers within the (shortened) window.
        t0 = time.monotonic()
        t, box = self.start_offer('view')
        self.approve_pending()
        t.join(5.0)
        self.assertFalse(t.is_alive())
        elapsed_ms = (time.monotonic() - t0) * 1000.0
        st, _, data, _ = box['res']
        self.assertEqual(st, 403)
        self.assertEqual(data['code'], 'approval_timeout')
        self.assertGreaterEqual(elapsed_ms, APPROVAL_WAIT_MS - 150)
        self.assertEqual(self.state()['pendingApprovals'], 0)
        self.assertFalse(self.state()['pause'])

        # Turning the setting off releases anything still waiting as approved.
        t, box = self.start_offer()
        self.approve_pending()
        st, _, _, _ = self.local('POST', '/api/security', {'requireApproval': False})
        self.assertEqual(st, 200)
        t.join(2.0)
        st, _, data, _ = box['res']
        self.assertEqual((st, data['error']), (404, 'Display unavailable'))
        self.assertEqual(self.state()['pendingApprovals'], 0)
        # With approval off the offer is not held at all.
        st, _, data, _ = self.remote('POST', '/api/offer', self.offer_body())
        self.assertEqual((st, data['error']), (404, 'Display unavailable'))
        self.assertEqual(self.state()['pendingApprovals'], 0)

    def test_03_view_only_mutation_guard(self):
        self.local('POST', '/api/security', {'requireApproval': True, 'lockAfterControl': False})
        self.inject('S1', PEER, mode='view')
        clip = {'text': 'hello'}
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip)
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip, headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('POST', '/api/clipboard?sessionID=S1', clip)
        self.assertEqual((st, data['code']), (403, 'view_only'))
        # Unknown header falls back to the legacy rule (peer address): the caller
        # holds a view session, so it is told the session is view-only.
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip, headers={'X-TailRemote-Session': 'bogus'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        # A session owned by someone else never matches: no session -> approval required.
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip, ip=PEER2, headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual((st, data['code']), (403, 'approval_required'))

        # Uploads and display mutations are guarded; display mode queries stay readable.
        st, _, data, _ = self.remote('POST', '/api/files/upload?sessionID=S1', None, raw_body=b'x',
                                     headers={'X-Filename': 'a.txt'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('POST', '/api/displays', {'width': 640, 'height': 480},
                                     headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual(st, 403)
        st, _, data, _ = self.remote('DELETE', '/api/displays/virtual', headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual(st, 403)
        st, _, data, _ = self.remote('POST', '/api/displays/virtual/mode', {'width': 640, 'height': 480},
                                     headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual(st, 403)
        # Scale-only display mutations sit behind the same guard.
        st, _, data, _ = self.remote('POST', '/api/displays/virtual/mode', {'scalePercent': 150},
                                     headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('GET', '/api/displays/eDP-1/modes', headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual(st, 200)

        # Reading the clipboard and probing the drop target expose host state and are
        # control-only as well (GET and POST alike).
        st, _, data, _ = self.remote('GET', '/api/clipboard', headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('GET', '/api/clipboard?sessionID=S1')
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('GET', '/api/drop-target?x=0.5&y=0.5', headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('POST', '/api/drop-target', {'x': 0.5, 'y': 0.5},
                                     headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        # A caller without any session still needs an approved control session.
        st, _, data, _ = self.remote('GET', '/api/clipboard', ip=PEER2)
        self.assertEqual((st, data['code']), (403, 'approval_required'))

        # Local requests are trusted by the guard (the clipboard then fails on the
        # missing Wayland; the drop probe falls back to the Downloads folder).
        st, _, data, _ = self.local('POST', '/api/clipboard', clip)
        self.assertEqual(st, 400)
        self.assertIn('Clipboard', data['error'])
        st, _, data, _ = self.local('GET', '/api/drop-target?x=0.5&y=0.5')
        self.assertEqual((st, data['kind']), (200, 'downloads'))

        # The connection was approved at offer time: switching to control never prompts
        # and the guard then lets the requests through.
        st, _, data, _ = self.remote('POST', '/api/session-mode', {'sessionID': 'S1', 'mode': 'control'})
        self.assertEqual((st, data), (200, {'mode': 'control'}))
        self.assertEqual(self.state()['pendingApprovals'], 0)
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip)
        self.assertEqual(st, 400)
        self.assertIn('Clipboard', data['error'])
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip, headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual(st, 400)
        st, _, data, _ = self.remote('GET', '/api/clipboard', headers={'X-TailRemote-Session': 'S1'})
        self.assertEqual((st, data), (200, {'text': ''}))
        st, _, data, _ = self.remote('GET', '/api/drop-target?x=0.5&y=0.5&sessionID=S1')
        self.assertEqual((st, data['kind']), (200, 'downloads'))
        st, _, data, _ = self.remote('POST', '/api/drop-target', {'x': 0.5, 'y': 0.5})
        self.assertEqual((st, data['kind']), (200, 'downloads'))
        st, _, data, _ = self.remote('POST', '/api/displays', {'width': 640, 'height': 480},
                                     headers={'X-TailRemote-Session': 'S1'})
        self.assertNotEqual(st, 403)

        # A second viewer without an approved control session cannot mutate.
        self.inject('S2', PEER2, mode='view')
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip, ip=PEER2)
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip, ip=PEER2, headers={'X-TailRemote-Session': 'S2'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('GET', '/api/clipboard', ip=PEER2, headers={'X-TailRemote-Session': 'S2'})
        self.assertEqual((st, data['code']), (403, 'view_only'))

        # Legacy rule with approval off: headerless is fine only when the caller has no view session.
        self.local('POST', '/api/security', {'requireApproval': False})
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip, ip=PEER2)
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip, ip=PEER2, headers={'X-TailRemote-Session': 'S2'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = self.remote('GET', '/api/clipboard', ip=PEER2)
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, _, _ = self.remote('DELETE', '/api/sessions/S2', ip=PEER2)
        self.assertEqual(st, 200)
        st, _, data, _ = self.remote('POST', '/api/clipboard', clip, ip=PEER2)
        self.assertEqual(st, 400)   # legacy caller without any session: allowed
        st, _, data, _ = self.remote('GET', '/api/clipboard', ip=PEER2)
        self.assertEqual((st, data), (200, {'text': ''}))
        # Approval off: same immediate switch.
        self.remote('POST', '/api/session-mode', {'sessionID': 'S1', 'mode': 'view'})
        st, _, data, _ = self.remote('POST', '/api/session-mode', {'sessionID': 'S1', 'mode': 'control'})
        self.assertEqual((st, data), (200, {'mode': 'control'}))
        self.assertEqual(self.state()['pendingApprovals'], 0)

    def test_04_direct_fixed_key_exempt(self):
        self.local('POST', '/api/security', {'requireApproval': True, 'lockAfterControl': False})
        info = self.control('/control/direct?fixed=1')
        dport = info['port']
        self.assertTrue(dport)
        dhost = f'127.0.0.1:{dport}'
        dorigin = f'http://{dhost}'

        def direct_login():
            st, hdrs, data, _ = request(dport, 'POST', '/api/auth', body={'token': FIXED_KEY},
                                        host=dhost, origin=dorigin)
            self.assertEqual(st, 200, data)
            return hdrs['set-cookie'][0].split(';', 1)[0]

        def make_direct(cookie):
            def direct(method, path, body=None, headers=None, **kw):
                h = {'Cookie': cookie}
                if headers:
                    h.update(headers)
                return request(dport, method, path, host=dhost, origin=dorigin, body=body, headers=h, **kw)
            return direct

        direct = make_direct(direct_login())
        st, _, data, _ = direct('GET', '/api/status')
        self.assertEqual(st, 200)
        self.assertFalse(data['sessionApprovalRequired'])   # fixed key: exempt
        self.assertNotIn('security', data)                 # still not a local caller

        # Fixed key: the offer is never held for approval (straight to the display check).
        st, _, data, _ = direct('POST', '/api/offer', self.offer_body())
        self.assertEqual((st, data['error']), (404, 'Display unavailable'))
        self.assertEqual(self.state()['pendingApprovals'], 0)

        # Direct callers are identified by the raw peer address (no X-Forwarded-For).
        self.inject('S3', '127.0.0.1', mode='view', direct=True)
        st, _, data, _ = direct('POST', '/api/session-mode', {'sessionID': 'S3', 'mode': 'control'})
        self.assertEqual((st, data), (200, {'mode': 'control'}))
        self.assertEqual(self.state()['pendingApprovals'], 0)
        st, _, data, _ = direct('POST', '/api/clipboard', {'text': 'x'})
        self.assertEqual(st, 400)   # past the guard; clipboard needs Wayland

        # Switching to a rotating (non-fixed) code: approval applies to Direct Network
        # too, for view requests as well as control. (A credential change closes the
        # Direct Network sessions in the real host; emulate that with a fresh one.)
        st, _, _, _ = direct('DELETE', '/api/sessions/S3')
        self.assertEqual(st, 200)
        self.control('/control/direct?fixed=0')
        direct = make_direct(direct_login())
        st, _, data, _ = direct('GET', '/api/status')
        self.assertTrue(data['sessionApprovalRequired'])
        t, box = self.start_offer('view', direct=direct)
        pending = self.approve_pending()
        self.assertEqual((pending['clientIp'], pending['mode']), ('127.0.0.1', 'view'))
        st, _, _, _ = self.local('POST', '/api/approvals/{id}/deny'.format(id=pending['id']), {})
        self.assertEqual(st, 200)
        t.join(2.0)
        self.assertFalse(t.is_alive())
        st, _, data, _ = box['res']
        self.assertEqual((st, data['code']), (403, 'approval_denied'))

        # Non-fixed direct caller holding only a view session: header -> view-only,
        # headerless -> view-only too (it holds that session); with no session it needs
        # an approved control session.
        self.inject('S3', '127.0.0.1', mode='view', direct=True)
        st, _, data, _ = direct('POST', '/api/clipboard', {'text': 'x'}, headers={'X-TailRemote-Session': 'S3'})
        self.assertEqual((st, data['code']), (403, 'view_only'))
        st, _, data, _ = direct('POST', '/api/clipboard', {'text': 'x'})
        self.assertEqual((st, data['code']), (403, 'view_only'))   # caller holds view session S3
        st, _, _, _ = direct('DELETE', '/api/sessions/S3')
        self.assertEqual(st, 200)
        st, _, data, _ = direct('POST', '/api/clipboard', {'text': 'x'})
        self.assertEqual((st, data['code']), (403, 'approval_required'))   # no control session

        # Back to the fixed key: no approval needed even with the setting on.
        self.control('/control/direct?fixed=1')
        direct = make_direct(direct_login())
        self.assertFalse(direct('GET', '/api/status')[2]['sessionApprovalRequired'])
        self.inject('S5', '127.0.0.1', mode='view', direct=True)
        st, _, data, _ = direct('POST', '/api/session-mode', {'sessionID': 'S5', 'mode': 'control'})
        self.assertEqual((st, data), (200, {'mode': 'control'}))
        self.assertEqual(self.state()['pendingApprovals'], 0)

    def test_05_credential_frozen_during_approval(self):
        self.local('POST', '/api/security', {'requireApproval': True, 'lockAfterControl': False})
        t, box = self.start_offer()
        pending = self.approve_pending()
        st, _, data, _ = self.local('POST', '/api/direct', {'rotate': True})
        self.assertEqual(st, 409)
        st, _, data, _ = self.local('POST', '/api/direct', {'fixedKey': 'AnotherKey9'})
        self.assertEqual(st, 409)
        self.assertEqual(self.state()['pendingApprovals'], 1)   # still waiting, unaffected
        self.local('POST', '/api/approvals/{id}/approve'.format(id=pending['id']), {})
        t.join(2.0)
        st, _, data, _ = box['res']
        self.assertEqual((st, data['error']), (404, 'Display unavailable'))   # approved -> proceeded
        st, _, data, _ = self.local('POST', '/api/direct', {'rotate': True})
        self.assertEqual(st, 200, data)
        self.assertFalse(data['fixedKey'])

    def test_06_lock_after_control_grace(self):
        self.assertFalse(self.lock_log.exists())
        self.local('POST', '/api/security', {'requireApproval': False, 'lockAfterControl': True})
        self.assertTrue(self.status()['security']['lockAfterControl'])

        # A controller connects and leaves: a 5s grace window starts...
        self.inject('L1', LOCKER, mode='control')
        self.assertTrue(self.state()['controlEver'])
        st, _, _, _ = self.remote('DELETE', '/api/sessions/L1', ip=LOCKER)
        self.assertEqual(st, 200)
        s = self.state()
        self.assertGreater(s['graceRemaining'], 4200)
        self.assertLessEqual(s['graceRemaining'], 5000)
        # ...and a viewer reconnecting within the grace cancels the lock.
        self.inject('L2', LOCKER, mode='view')
        self.assertLessEqual(self.state()['graceRemaining'], 0)
        time.sleep(5.3)
        self.control('/control/tick')
        self.assertFalse(self.lock_log.exists())

        # When that viewer leaves, the lock fires ~5s later (control happened earlier).
        st, _, _, _ = self.remote('DELETE', '/api/sessions/L2', ip=LOCKER)
        self.assertEqual(st, 200)
        self.assertGreater(self.state()['graceRemaining'], 4000)
        time.sleep(0.4)
        self.control('/control/tick')
        self.assertFalse(self.lock_log.exists())
        time.sleep(5.2)
        self.control('/control/tick')
        self.wait_lock_log(1)
        s = self.state()
        self.assertFalse(s['controlEver'])
        self.assertLessEqual(s['graceRemaining'], 0)

        # View-only sessions never trigger a lock.
        self.inject('L3', LOCKER, mode='view')
        st, _, _, _ = self.remote('DELETE', '/api/sessions/L3', ip=LOCKER)
        self.assertEqual(st, 200)
        self.assertLessEqual(self.state()['graceRemaining'], 0)
        time.sleep(5.4)
        self.control('/control/tick')
        self.assertEqual(len(self.lock_log.read_text(encoding='utf-8').splitlines()), 1)

        # Turning the setting off cancels a pending lock.
        self.inject('L4', LOCKER, mode='control')
        st, _, _, _ = self.remote('DELETE', '/api/sessions/L4', ip=LOCKER)
        self.assertEqual(st, 200)
        self.assertGreater(self.state()['graceRemaining'], 4000)
        st, _, _, _ = self.local('POST', '/api/security', {'lockAfterControl': False})
        self.assertEqual(st, 200)
        self.assertLessEqual(self.state()['graceRemaining'], 0)
        time.sleep(5.4)
        self.control('/control/tick')
        self.assertEqual(len(self.lock_log.read_text(encoding='utf-8').splitlines()), 1)

        # ICE disconnect (session stays, connected=false) also counts as the viewer leaving.
        self.local('POST', '/api/security', {'lockAfterControl': True})
        self.inject('L5', LOCKER, mode='control')
        self.control('/control/connected?id=L5&connected=0')
        self.assertGreater(self.state()['graceRemaining'], 4000)
        self.control('/control/connected?id=L5&connected=1')   # recovers in time
        self.assertLessEqual(self.state()['graceRemaining'], 0)
        self.control('/control/connected?id=L5&connected=0')
        time.sleep(5.3)
        self.control('/control/tick')
        self.wait_lock_log(2)


if __name__ == '__main__':
    unittest.main(verbosity=2)
