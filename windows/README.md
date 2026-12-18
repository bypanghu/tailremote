# Windows host

Install via the single-file `TailRemote-windows-x64-setup.exe` installer (or extract the portable `.zip` and run `TailRemote.exe` in the signed-in desktop session). Install Tailscale, connect it to the tailnet and enable HTTPS (or switch to LAN / VPN mode). The native Win32 panel uses the Windows system libraries. The tray menu opens the panel or quits the host. Use the HTTPS address shown in the panel on another tailnet device.

A fresh install starts with LAN / Direct Network enabled and selected (a generated 6-character code is created on first start; `tailremote url` and `tailremote status` work without Tailscale). Existing installs keep their saved Direct Network choice. The sliders button in the panel header (or **Settings** in the tray menu) opens the native Settings dialog: **Language** (Follow System or any supported language, persisted in `settings.json`), and **Direct Network passcode** with a **Fixed key** switch. Off uses a generated 6-character code; on edits a fixed key, and switching on starts a draft that does not change the active mode until a valid key is saved. Switching off from a saved fixed key rotates to a fresh generated code (a failed rotation restores the switch, and closing the dialog discards an unsaved draft without changing the active mode). Fixed keys accept 6–32 printable ASCII characters excluding spaces (0x21–0x7E), case-sensitive; existing 12–64 letter/digit/`-`/`_` fixed keys from earlier versions are preserved on read during upgrade. With a fixed key the share link and QR code are the plain base URL and viewers type the key into the passcode prompt; the key is never included in links, `/api/status`, or CLI output, fixed-mode auth cookies use only a `k1.` + hex encoding instead of the raw key, and changing or rotating it invalidates previous codes, cookies and sessions.

The Settings dialog also has a **Security** section with two opt-in switches persisted in `settings.json`. **Confirm remote connections** (`confirmConnections`) parks every connection whose credential is not a fixed key the owner chose (generated Direct Network code, Tailscale identity) in `POST /api/offer` for up to 45 seconds while a topmost prompt in the panel asks the person at the PC to allow or deny it (fixed-key and loopback callers are exempt; nothing is established until allowed, timeouts and shutdown fail closed, the credential is re-verified after the wait, and every existing remote session's input is paused while the prompt is up). **Lock this PC when remote control ends** (`lockOnControlEnd`) locks the Windows session five seconds after the last connected remote session ends once at least one of them had control; a reconnect cancels it, and it never fires on establish. While sessions are active a small topmost overlay in the bottom-right corner lists who is connected (device name, address, view-only or control, since when). Remote sessions may be view-only (`mode` on the offer, `POST /api/session-mode`); view-only sessions cannot inject input, read or change the clipboard (clipboard change notices are only sent to control sessions), transfer files or change displays, and clipboard, file and display routes from remote callers must name a control session with the `X-TailRemote-Session` header (the header-less legacy path is only kept for callers holding no view-only session whose connections do not need approval). Closing the main panel window only hides it while remote sessions are active or a request is pending, so the overlay and the prompt stay available.

## Command-line build

Use PowerShell, CMake 3.24+, Visual Studio 2022 C++ Build Tools with the target architecture and a recent Windows 10/11 SDK. The IDE is optional. The build script verifies downloaded SDKs and headers and writes intermediate files under LocalAppData/TailRemoteBuild.

```powershell
.\windows\build.ps1 -Architecture x64
```

No MSYS2, MinGW, or FFmpeg toolchain is required - hardware encoding uses native Windows Media Foundation directly with zero third-party DLLs, and media transport uses the in-tree C TailRTC core.

The host advertises hardware H.265 (HEVC Main Level 5.2) alongside H.264 when a low-latency hardware HEVC encoder is verified at startup, and selects the requested or preferred codec at session startup. It samples encoders available on the capture adapter, tests other adapters when the local choices miss the frame deadline, and falls back to H.264 (with software Media Foundation as last resort) when hardware HEVC is unavailable. The browser can receive WASAPI loopback audio via TailOpus (in-tree RFC 6716 CELT encoder). Encoder availability depends on the GPU driver and installed media components. Windows N editions require the appropriate media components. Desktop Duplication provides the main capture path. The optional monitor/window capture fallback uses Windows Graphics Capture interop available from Windows 10 version 1903. In Display, choose a supported physical resolution or match the viewer's pixel dimensions. Windows keeps the current DPI scaling. Restore returns to the original mode, and closing the last viewer restores temporary changes after a three-second grace period. Virtual displays are supported via 1-click guided installation of the open-source Windows Virtual Display Driver (with Cloudflare R2 mirror and SHA-256 verification).

## Tests

Pass `-UnitTests` (or `-Tests`) when building to compile the Windows CTest unit test suite, then run `ctest` from the build directory:

```powershell
.\windows\build.ps1 -Architecture x64 -UnitTests
ctest --test-dir "$env:LOCALAPPDATA\TailRemoteBuild\build-x64" -C Release --output-on-failure
```

Pass `-HttpTests` to build `tailremote-http-test.exe` for the raw TCP HTTP contract suite in `tests/windows/test_http_contract.py`.

To run the native Win32 panel UI smoke test in an interactive Windows session, run `tests/gui/windows_ui_smoke.ps1`.
