#!/usr/bin/env python3
"""Local mock TailRemote host for manual browser checks of the web viewer.

Serves web/ unminified and answers the /api routes the viewer uses, with switches
for the session-mode and host-approval flows. No WebRTC media is involved; add
--fake-stream to paint a synthetic desktop so the viewer reaches its connected UI.

    python3 tests/web_mock_server.py --approval-required --offer-delay 30   # waiting state
    python3 tests/web_mock_server.py --offer-error approval_denied           # denied state
    python3 tests/web_mock_server.py --offer-error approval_timeout
    python3 tests/web_mock_server.py --offer-error approval_busy
    python3 tests/web_mock_server.py --fake-stream                           # connected UI

Then open http://127.0.0.1:8765/ (or /display/disp-1) in a browser. The toolbar
"Control" button toggles view-only; the Display panel, Stream panel, drag-drop and
touch docks should reflect the mode.

One running server can flip between states without a restart:

    curl -s 127.0.0.1:8765/__mock/config                       # current switches
    curl -s 127.0.0.1:8765/__mock/config -d '{"offerError":"approval_busy"}'
    curl -s 127.0.0.1:8765/__mock/config -d '{"offerDelay":0,"offerError":"","approvalRequired":true}'
    curl -s 127.0.0.1:8765/__mock/state                        # offers, mode requests, session headers
    curl -s -X POST 127.0.0.1:8765/__mock/reset

Config keys: offerMode ("echo" | "control" | "view" | "omit"), approvalRequired (bool, also
exposed as /api/status.sessionApprovalRequired), offerDelay (seconds the offer is
held), offerError ("" | "approval_denied" | "approval_timeout" | "approval_busy"),
modeError ("" | same codes | "not_found"), modeResult ("echo" | "control" | "view" | "omit").

The mock never evaluates tokens or sessions; it is a UI fixture, not a reference host.
"""

from __future__ import annotations

import argparse
import json
import threading
import time
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
WEB_DIR = REPO_ROOT / "web"

APPROVAL_STATUS = {
    "approval_denied": 403,
    "approval_timeout": 408,
    "approval_busy": 409,
}
APPROVAL_MESSAGES = {
    "approval_denied": "The host declined the connection.",
    "approval_timeout": "The host did not respond to the connection request.",
    "approval_busy": "Another connection request is already waiting on the host.",
}

DISPLAYS = [
    {
        "id": "disp-1",
        "name": "Built-in Display",
        "width": 1440,
        "height": 900,
        "pixelWidth": 2880,
        "pixelHeight": 1800,
        "refreshRate": 60,
        "primary": True,
        "isVirtual": False,
        "canRestore": False,
    },
    {
        "id": "disp-2",
        "name": "External Display",
        "width": 1920,
        "height": 1080,
        "pixelWidth": 1920,
        "pixelHeight": 1080,
        "refreshRate": 60,
        "primary": False,
        "isVirtual": False,
        "canRestore": False,
    },
]

# Replaces RTCPeerConnection inside the page so the viewer can play a synthetic
# desktop without a host. Canvas -> captureStream() gives a real video track, so
# first-frame detection, the HUD and reconnect watchdogs all see live frames.
FAKE_STREAM_SCRIPT = """<script>
(function () {
  const canvas = document.createElement('canvas');
  canvas.width = 1920; canvas.height = 1200;
  const ctx = canvas.getContext('2d');
  let frame = 0;
  setInterval(() => {
    frame++;
    const g = ctx.createLinearGradient(0, 0, 1920, 1200);
    g.addColorStop(0, '#1e293b'); g.addColorStop(1, '#0f172a');
    ctx.fillStyle = g; ctx.fillRect(0, 0, 1920, 1200);
    ctx.fillStyle = '#f8fafc'; ctx.font = '600 64px -apple-system, Inter, sans-serif';
    ctx.fillText('TailRemote mock desktop', 160, 560);
    ctx.font = '400 36px -apple-system, Inter, sans-serif'; ctx.fillStyle = '#cbd5e1';
    ctx.fillText('frame ' + frame + ' · ' + new Date().toLocaleTimeString(), 160, 640);
    ctx.beginPath();
    ctx.arc(400 + Math.sin(frame / 10) * 300, 800 + Math.cos(frame / 7) * 120, 24, 0, Math.PI * 2);
    ctx.fillStyle = '#60a5fa'; ctx.fill();
  }, 33);
  const stream = canvas.captureStream(30);
  class FakeChannel {
    constructor(label) { this.label = label; this.readyState = 'open'; this.bufferedAmount = 0; }
    send() {}
    close() { this.readyState = 'closed'; this.onclose?.(); }
  }
  class FakePC {
    constructor() { this.connectionState = 'new'; this.iceConnectionState = 'new'; this.localDescription = null; }
    createDataChannel(label) { return new FakeChannel(label); }
    addTransceiver() { return { setCodecPreferences() {}, receiver: {} }; }
    async createOffer() { return { type: 'offer', sdp: 'v=0\\r\\no=- 0 0 IN IP4 127.0.0.1\\r\\ns=-\\r\\nt=0 0\\r\\n' }; }
    async setLocalDescription(desc) { this.localDescription = desc; }
    async setRemoteDescription() {
      setTimeout(() => {
        this.connectionState = 'connected'; this.iceConnectionState = 'connected';
        this.onconnectionstatechange?.();
        this.ontrack?.({ track: stream.getVideoTracks()[0], receiver: {} });
        this.oniceconnectionstatechange?.();
      }, 60);
    }
    async getStats() {
      const now = performance.now();
      return new Map([['in-v', {
        type: 'inbound-rtp', kind: 'video', codecId: 'c1', timestamp: now,
        bytesReceived: Math.floor(now * 4000), packetsReceived: Math.floor(now / 33), packetsLost: 0,
        framesReceived: Math.floor(now / 33), framesDecoded: Math.floor(now / 33), framesDropped: 0,
        framesPerSecond: 30,
      }], ['c1', { type: 'codec', mimeType: 'video/H264' }]]);
    }
    close() { this.connectionState = 'closed'; this.iceConnectionState = 'closed'; }
  }
  window.RTCPeerConnection = FakePC;
})();
</script>"""


class MockState:
    def __init__(self, args: argparse.Namespace) -> None:
        self.lock = threading.Lock()
        self.config: dict[str, Any] = {
            "offerMode": args.offer_mode,
            "approvalRequired": bool(args.approval_required),
            "offerDelay": float(args.offer_delay),
            "offerError": args.offer_error or "",
            "modeError": args.mode_error or "",
            "modeResult": args.mode_result,
        }
        self.requests: list[dict[str, Any]] = []
        self.displays = [dict(d) for d in DISPLAYS]
        self.sessions: dict[str, dict[str, Any]] = {}

    def update(self, patch: dict[str, Any]) -> None:
        with self.lock:
            for key, value in patch.items():
                if key in self.config:
                    self.config[key] = value


def make_handler(state: MockState, fake_stream: bool):
    class MockHandler(SimpleHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def __init__(self, *args: Any, **kwargs: Any) -> None:
            super().__init__(*args, directory=str(WEB_DIR), **kwargs)

        def handle(self) -> None:  # noqa: D401 - base class uses imperative name
            # A viewer that cancels a held offer or navigates away drops the socket;
            # that is expected and must not spam the console with tracebacks.
            try:
                super().handle()
            except (ConnectionResetError, BrokenPipeError):
                self.close_connection = True

        def log_message(self, format: str, *args: Any) -> None:  # noqa: A002 - signature from base
            if state.config.get("verbose"):
                super().log_message(format, *args)

        # ---- helpers -------------------------------------------------------
        def _send(self, payload: Any, status: int = 200, content_type: str = "application/json", body: bytes | None = None) -> None:
            data = body if body is not None else json.dumps(payload).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", content_type)
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(data)

        def _read_body(self) -> dict[str, Any]:
            length = int(self.headers.get("Content-Length") or 0)
            raw = self.rfile.read(length) if length > 0 else b""
            if not raw:
                return {}
            try:
                parsed = json.loads(raw.decode("utf-8"))
                return parsed if isinstance(parsed, dict) else {}
            except ValueError:
                return {}

        def _record(self, body: dict[str, Any]) -> None:
            with state.lock:
                state.requests.append(
                    {
                        "t": round(time.time(), 3),
                        "method": self.command,
                        "path": self.path,
                        "session": self.headers.get("X-TailRemote-Session"),
                        "body": body,
                    }
                )

        def _error(self, code: str) -> None:
            status = 404 if code == "not_found" else APPROVAL_STATUS.get(code, 400)
            message = "Not found." if code == "not_found" else APPROVAL_MESSAGES.get(code, "Request failed.")
            self._send({"error": message, "code": code}, status)

        # ---- GET -----------------------------------------------------------
        def do_GET(self) -> None:
            path = self.path.split("?", 1)[0]
            query = self.path.split("?", 1)[1] if "?" in self.path else ""
            if path == "/__mock/state":
                with state.lock:
                    snapshot = {"config": dict(state.config), "requests": list(state.requests)}
                self._send(snapshot)
                return
            if path == "/__mock/config":
                with state.lock:
                    self._send(dict(state.config))
                return
            if path == "/api/status":
                with state.lock:
                    cfg = dict(state.config)
                    self._send(
                        {
                            "name": "mock-host",
                            "platform": "macos",
                            "screenRecording": True,
                            "accessibility": True,
                            "virtualDisplays": True,
                            "sameDevice": False,
                            "displays": [dict(d) for d in state.displays],
                            "codecs": ["H264", "H265"],
                            "language": "en",
                            "update": None,
                            "sessionApprovalRequired": bool(cfg["approvalRequired"]),
                        }
                    )
                return
            if path == "/api/config":
                self._send({})
                return
            if path.startswith("/api/sessions/") and path.endswith("/stats"):
                self._send({"networkPath": "direct", "encoderImplementation": "mock"})
                return
            if path.startswith("/api/displays/") and path.endswith("/modes"):
                self._send([])
                return
            if path == "/api/clipboard":
                self._send({})
                return
            if path == "/api/drop-target":
                self._send({"kind": "desktop", "label": "Desktop", "path": "~/Desktop"})
                return
            if path == "/favicon.ico":
                self.send_response(204)
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            if path == "/" or path.startswith("/display/"):
                self._serve_index()
                return
            if path == "/index.html":
                self._serve_index()
                return
            super().do_GET()

        def _serve_index(self) -> None:
            html = (WEB_DIR / "index.html").read_text(encoding="utf-8")
            if fake_stream:
                html = html.replace('<script type="module" src="/app.js">', FAKE_STREAM_SCRIPT + '\n    <script type="module" src="/app.js">', 1)
            self._send(None, body=html.encode("utf-8"), content_type="text/html; charset=utf-8")

        # ---- POST ----------------------------------------------------------
        def do_POST(self) -> None:
            path = self.path.split("?", 1)[0]
            body = self._read_body()
            if path == "/__mock/config":
                state.update(body)
                with state.lock:
                    self._send(dict(state.config))
                return
            if path == "/__mock/reset":
                with state.lock:
                    state.requests.clear()
                    state.sessions.clear()
                self._send({"ok": True})
                return
            self._record(body)
            with state.lock:
                cfg = dict(state.config)
            if path == "/api/offer":
                if cfg["offerDelay"] > 0:
                    time.sleep(cfg["offerDelay"])
                if cfg["offerError"]:
                    self._error(cfg["offerError"])
                    return
                session_id = f"mock-{len(state.sessions) + 1}"
                state.sessions[session_id] = {"mode": body.get("mode", "control")}
                answer: dict[str, Any] = {"sessionID": session_id, "sdp": ""}
                granted = cfg["offerMode"]
                if granted == "echo":
                    granted = str(body.get("mode") or "control")
                if granted != "omit":
                    answer["mode"] = granted
                self._send(answer)
                return
            if path == "/api/session-mode":
                if cfg["modeError"]:
                    self._error(cfg["modeError"])
                    return
                result: dict[str, Any] = {}
                granted = cfg["modeResult"]
                if granted == "echo":
                    granted = str(body.get("mode") or "control")
                if granted != "omit":
                    result["mode"] = granted
                self._send(result)
                return
            if path == "/api/auth":
                self._send({"ok": True})
                return
            if path == "/api/displays":
                created = dict(DISPLAYS[1], id="disp-virtual", name="Virtual Display", isVirtual=True, primary=False)
                state.displays.append(created)
                self._send(created)
                return
            if path.startswith("/api/displays/") and path.endswith("/mode"):
                disp_id = path[len("/api/displays/"):-len("/mode")]
                for disp in state.displays:
                    if disp["id"] == disp_id:
                        self._send(dict(disp))
                        return
                self._send({"error": "Display not found.", "code": "not_found"}, 404)
                return
            if path.startswith("/api/sessions/") and path.endswith("/audio"):
                self._send({"sdp": ""})
                return
            if path == "/api/files/upload":
                self._send({"name": body.get("name", "file"), "path": "mock/" + str(body.get("name", "file"))})
                return
            self._send({"ok": True})

        # ---- DELETE --------------------------------------------------------
        def do_DELETE(self) -> None:
            path = self.path.split("?", 1)[0]
            self._record({})
            if path.startswith("/api/displays/"):
                state.displays = [d for d in state.displays if d["id"] != path[len("/api/displays/"):]]
            if path.startswith("/api/sessions/"):
                state.sessions.pop(path[len("/api/sessions/"):], None)
            self._send({"ok": True})

        def do_PUT(self) -> None:  # pragma: no cover - viewer does not PUT today
            self._record(self._read_body())
            self._send({"ok": True})

    return MockHandler


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--offer-mode", choices=["echo", "control", "view", "omit"], default="control", help="mode returned by /api/offer (echo = grant the request)")
    parser.add_argument("--approval-required", action="store_true", help="advertise sessionApprovalRequired on /api/status")
    parser.add_argument("--offer-delay", type=float, default=0.0, help="seconds /api/offer is held (approval wait)")
    parser.add_argument("--offer-error", choices=["", "approval_denied", "approval_timeout", "approval_busy"], default="")
    parser.add_argument("--mode-error", choices=["", "approval_denied", "approval_timeout", "approval_busy", "not_found"], default="")
    parser.add_argument("--mode-result", choices=["echo", "control", "view", "omit"], default="echo", help="mode returned by /api/session-mode (echo = grant the request)")
    parser.add_argument("--fake-stream", action="store_true", help="inject a synthetic desktop video track (no WebRTC host)")
    parser.add_argument("--verbose", action="store_true", help="log static requests too")
    args = parser.parse_args()

    state = MockState(args)
    if args.verbose:
        state.config["verbose"] = True
    handler = make_handler(state, args.fake_stream)
    server = ThreadingHTTPServer((args.bind, args.port), handler)
    print(f"Mock TailRemote host on http://{args.bind}:{server.server_address[1]}/  (web dir: {WEB_DIR})")
    print(f"  config: {json.dumps({k: v for k, v in state.config.items() if k != 'verbose'})}")
    if args.fake_stream:
        print("  fake-stream: on (synthetic desktop, no WebRTC host)")
    print("  open / or /display/disp-1; toggle states via /__mock/config; inspect via /__mock/state; Ctrl-C to stop")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
