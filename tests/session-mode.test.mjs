import test from 'node:test';
import assert from 'node:assert/strict';

globalThis.window ??= { addEventListener() {}, removeEventListener() {} };
globalThis.document ??= {
  documentElement: { lang: 'en' },
  getElementById: () => null,
  addEventListener() {},
  removeEventListener() {},
};
globalThis.localStorage ??= { getItem: () => null, setItem() {}, removeItem() {} };
globalThis.sessionStorage ??= { getItem: () => null, setItem() {}, removeItem() {} };

const apiMod = await import('../web/api.js');
const sessionMod = await import('../web/session.js');
const overlayMod = await import('../web/overlay.js');
const { initOverlay } = overlayMod;
const isApprovalPending = () => overlayMod.isApprovalPending();
const showConnection = (...args) => overlayMod.showConnection(...args);
const { t: translate } = await import('../web/i18n.js');

const {
  APPROVAL_WAIT_HINT_MS,
  approvalErrorKey,
  approvalHintDelayMs,
  initSession,
  isApprovalError,
  normalizeSessionMode,
  resolveSessionMode,
} = sessionMod;
// Live bindings assigned by initSession(); read them through the namespace.
const connect = (...a) => sessionMod.connect(...a);
const stopSession = (...a) => sessionMod.stopSession(...a);
const applySessionMode = (...a) => sessionMod.applySessionMode(...a);
const requestMode = (...a) => sessionMod.requestMode(...a);
const current = () => sessionMod.current;

test('normalizeSessionMode accepts only explicit view/control', () => {
  assert.equal(normalizeSessionMode('view'), 'view');
  assert.equal(normalizeSessionMode('control'), 'control');
  assert.equal(normalizeSessionMode(' Control '), null);
  assert.equal(normalizeSessionMode(undefined), null);
  assert.equal(normalizeSessionMode(true), null);
});

test('resolveSessionMode lets the host answer win and keeps legacy offers in control', () => {
  assert.equal(resolveSessionMode('control', 'view'), 'view', 'host downgrade is honored');
  assert.equal(resolveSessionMode('view', 'control'), 'control', 'host grant is honored');
  assert.equal(resolveSessionMode('control', undefined), 'control', 'legacy host stays control');
  assert.equal(resolveSessionMode('view', undefined), 'view', 'explicit view request is gated locally');
  assert.equal(resolveSessionMode(undefined, undefined), 'control');
  assert.equal(resolveSessionMode('view', 'bogus'), 'view');
});

test('approval errors cover denied, timeout and busy with their own copy', () => {
  const expected = {
    approval_denied: 'conn.approvalDenied',
    approval_timeout: 'conn.approvalTimeout',
    approval_busy: 'conn.approvalBusy',
  };
  for (const [code, key] of Object.entries(expected)) {
    assert.equal(isApprovalError({ code }), true, code);
    assert.equal(approvalErrorKey({ code }), key, code);
  }
  assert.equal(isApprovalError({ code: 'reverse-control' }), false);
  assert.equal(isApprovalError({ status: 403 }), false);
  assert.equal(isApprovalError(null), false);
  assert.equal(approvalErrorKey({ code: 'other' }), null);
});

test('approval hint waits for a normal round trip unless the host advertises approval', () => {
  assert.equal(APPROVAL_WAIT_HINT_MS, 1500);
  assert.equal(approvalHintDelayMs({}), APPROVAL_WAIT_HINT_MS, 'legacy host: grace period');
  assert.equal(approvalHintDelayMs(null), APPROVAL_WAIT_HINT_MS);
  assert.equal(approvalHintDelayMs({ sessionApprovalRequired: true }), 0, 'host says approval is required');
  assert.equal(approvalHintDelayMs({ sessionApprovalRequired: false }), null, 'host says no approval: never hint');
});

test('api session header helpers attach X-TailRemote-Session only with a live session id', async () => {
  const mod = await import('../web/api.js?case=header');
  assert.equal(mod.currentSessionId(), null, 'no provider registered');
  assert.deepEqual(mod.sessionHeaders({ 'Content-Type': 'application/json' }), { 'Content-Type': 'application/json' });
  const params = mod.sessionQueryParams(new URLSearchParams({ token: 'abc' }));
  assert.equal(params.toString(), 'token=abc', 'no sessionID without a session');

  mod.setApiSessionProvider(() => 'sess-1');
  assert.equal(mod.currentSessionId(), 'sess-1');
  assert.deepEqual(mod.sessionHeaders({}, 'sess-2'), { [mod.SESSION_HEADER]: 'sess-2' }, 'explicit id wins');
  assert.deepEqual(mod.sessionHeaders(), { [mod.SESSION_HEADER]: 'sess-1' });
  assert.equal(mod.sessionQueryParams(new URLSearchParams({ token: 'abc' })).toString(), 'token=abc&sessionID=sess-1');

  mod.setApiSessionProvider(() => '');
  assert.equal(mod.currentSessionId(), null, 'empty id is treated as no session');
  mod.setApiSessionProvider(null);
  assert.equal(mod.currentSessionId(), null);
});

test('api() stamps mutations with the session header, leaves GET alone, and forwards abort signals', async () => {
  const mod = await import('../web/api.js?case=fetch');
  const calls = [];
  globalThis.fetch = async (url, init = {}) => {
    calls.push({ url, init });
    return { ok: true, status: 200, text: async () => '{"ok":true}' };
  };
  const prevFetch = globalThis.fetch;
  const controller = new AbortController();
  try {
    mod.setApiSessionProvider(() => 'sess-9');
    await mod.api('/api/session-mode', 'POST', { sessionID: 'sess-9', mode: 'view' }, { signal: controller.signal });
    await mod.api('/api/status');
    await mod.api('/api/sessions/sess-9', 'DELETE');
    assert.equal(calls[0].init.headers[mod.SESSION_HEADER], 'sess-9');
    assert.equal(calls[0].init.headers['Content-Type'], 'application/json');
    assert.equal(calls[0].init.signal, controller.signal);
    assert.equal(calls[1].init.headers[mod.SESSION_HEADER], undefined, 'GET /api/status carries no session header');
    assert.equal(calls[2].init.headers[mod.SESSION_HEADER], 'sess-9', 'DELETE is a mutation');
  } finally {
    globalThis.fetch = prevFetch;
    mod.setApiSessionProvider(null);
  }
});

// ---- connect() flow against a fake host ----------------------------------------------------

function makeEl() {
  const classes = new Set();
  return {
    hidden: false,
    disabled: false,
    open: false,
    paused: false,
    muted: true,
    srcObject: null,
    videoWidth: 1920,
    readyState: 4,
    textContent: '',
    value: '',
    title: '',
    style: { setProperty() {} },
    classList: {
      add: (...c) => c.forEach((x) => classes.add(x)),
      remove: (...c) => c.forEach((x) => classes.delete(x)),
      toggle: (c, on) => (on ? classes.add(c) : classes.delete(c)),
      contains: (c) => classes.has(c),
    },
    setAttribute(name, value) { this[name] = value; },
    getAttribute(name) { return this[name] ?? null; },
    focus() {},
    play: () => Promise.resolve(),
    pause() {},
    querySelector: () => null,
    addEventListener() {},
    removeEventListener() {},
  };
}

function createHarness(t, { prefs = {}, host = {}, offer, onSessionMode, cancelApproval } = {}) {
  const elements = new Map();
  const getEl = (id) => {
    if (!elements.has(id)) elements.set(id, makeEl());
    return elements.get(id);
  };
  const docListeners = new Map();
  const prev = {
    document: globalThis.document,
    window: globalThis.window,
    fetch: globalThis.fetch,
    MediaStream: globalThis.MediaStream,
    RTCPeerConnection: globalThis.RTCPeerConnection,
    RTCRtpReceiver: globalThis.RTCRtpReceiver,
    screen: globalThis.screen,
    BroadcastChannel: globalThis.BroadcastChannel,
  };
  const sent = [];
  const fetchCalls = [];
  const deleted = [];
  let releaseAllCalls = 0;
  let offerSignal = null;
  const state = { prefs: { fps: 60, audio: false, codec: 'H264', dataSaver: false, ...prefs }, host: { name: 'TestHost', codecs: ['H264'], ...host } };
  const modeChanges = [];
  let cancelled = 0;

  class FakeRTCPeerConnection {
    constructor() {
      this.connectionState = 'new';
      this.iceConnectionState = 'new';
      this.localDescription = null;
    }
    createDataChannel() {
      return { readyState: 'open', bufferedAmount: 0, send: (msg) => sent.push(msg), addEventListener() {}, close() {} };
    }
    addTransceiver() { return { setCodecPreferences() {} }; }
    async createOffer() { return { type: 'offer', sdp: 'v=0\r\n' }; }
    async setLocalDescription(desc) { this.localDescription = desc; }
    async setRemoteDescription() {}
    async getStats() { return new Map(); }
    close() { this.connectionState = 'closed'; }
  }

  globalThis.document = {
    documentElement: { lang: 'en' },
    visibilityState: 'visible',
    getElementById: getEl,
    addEventListener(type, fn) { docListeners.set(type, fn); },
    removeEventListener(type) { docListeners.delete(type); },
  };
  globalThis.window = { RTCPeerConnection: FakeRTCPeerConnection, addEventListener() {}, removeEventListener() {} };
  globalThis.RTCPeerConnection = FakeRTCPeerConnection;
  globalThis.MediaStream = class { addTrack() {} getVideoTracks() { return []; } };
  globalThis.RTCRtpReceiver = { getCapabilities: () => ({ codecs: [] }) };
  globalThis.screen = { width: 1920, height: 1080 };
  globalThis.BroadcastChannel = undefined;
  globalThis.fetch = async (url, init = {}) => {
    const path = String(url);
    if (init.method === 'DELETE') {
      deleted.push({ path, headers: init.headers || {} });
      return { ok: true, status: 200, text: async () => '{"ok":true}' };
    }
    fetchCalls.push({ path, body: init.body ? JSON.parse(init.body) : undefined, signal: init.signal || null, headers: init.headers || {} });
    if (path === '/api/offer') {
      offerSignal = init.signal || null;
      if (offer instanceof Error) throw offer;
      return offer(init);
    }
    if (path === '/api/session-mode' && onSessionMode) return onSessionMode(init);
    return { ok: true, status: 200, text: async () => '{"ok":true}' };
  };
  t.mock.timers.enable({ apis: ['setTimeout', 'setInterval'] });

  initOverlay({
    getHost: () => state.host,
    getPrefs: () => state.prefs,
    getPanels: () => ({ refreshUpdate() {}, closePanel() {} }),
    getTransfer: () => ({ resetSession() {}, showToast() {}, hideToast() {}, hasActionToast: () => false }),
    getCurrent: () => sessionMod.current,
    getConnStates: () => ({ ice: 'new', conn: 'new' }),
    getRtcStats: () => null,
    refreshRtcStats: async () => null,
    recordRtcStats: () => {},
    clearConnectOverlay: () => {},
    reveal: () => {},
    load: async () => {},
    cancelApproval: () => {
      cancelled++;
      if (cancelApproval) cancelApproval();
    },
  });
  apiMod.setApiSessionProvider(() => sessionMod.current?.id ?? null);
  initSession({
    touchViewer: false,
    getHost: () => state.host,
    getDisplay: () => ({ id: 'disp-1', pixelWidth: 1920, pixelHeight: 1080 }),
    getPrefs: () => state.prefs,
    refreshSound: () => {},
    scheduleHide: () => {},
    onFirstFrame: () => {},
    onDisplayChange: () => async () => {},
    onModeChange: (mode) => modeChanges.push(mode),
    getInput: () => ({ releaseAll() { releaseAllCalls++; } }),
    getTransfer: () => ({ resetSession() {}, showToast() {}, hasActionToast: () => false }),
  });

  const json = (status, body) => async () => ({
    ok: status < 400,
    status,
    text: async () => JSON.stringify(body),
  });

  return {
    getEl, sent, fetchCalls, deleted, state, modeChanges, json,
    get releaseAllCalls() { return releaseAllCalls; },
    get offerSignal() { return offerSignal; },
    get cancelled() { return cancelled; },
    flush: () => new Promise((r) => setImmediate(r)),
    restore() {
      stopSession?.();
      apiMod.setApiSessionProvider(null);
      t.mock.timers.reset();
      Object.assign(globalThis, {
        document: prev.document, window: prev.window, fetch: prev.fetch, MediaStream: prev.MediaStream,
        RTCPeerConnection: prev.RTCPeerConnection, RTCRtpReceiver: prev.RTCRtpReceiver, screen: prev.screen,
        BroadcastChannel: prev.BroadcastChannel,
      });
    },
  };
}

test('offer requests control by default and a host-granted view-only session never reaches the input channel', async (t) => {
  const h = createHarness(t, { offer: ({ body }) => ({ ok: true, status: 200, text: async () => JSON.stringify({ sessionID: 's-1', sdp: 'v=0', mode: 'view' }) }) });
  try {
    assert.equal(requestMode(), 'control');
    await connect();
    assert.equal(h.fetchCalls[0].path, '/api/offer');
    assert.equal(h.fetchCalls[0].body.mode, 'control');
    assert.equal(current().id, 's-1');
    assert.equal(current().mode, 'view', 'host answer is authoritative');
    assert.deepEqual(h.modeChanges, ['view']);
    assert.equal(current().sendInput({ type: 'pointer', action: 'down', x: 0.5, y: 0.5, button: 0, buttons: 1, modifiers: 0 }), false);
    assert.equal(h.sent.length, 0, 'view-only input is dropped before the data channel');
    assert.equal(h.releaseAllCalls, 1, 'held keys/buttons are released before going read-only');

    assert.equal(applySessionMode(current(), 'control'), true);
    assert.equal(current().mode, 'control');
    assert.equal(current().sendInput({ type: 'pointer', action: 'down', x: 0.5, y: 0.5, button: 0, buttons: 1, modifiers: 0 }), true);
    assert.equal(h.sent.length, 1, 'control input reaches the data channel');
    assert.equal(applySessionMode(current(), 'control'), false, 'no-op when the mode is unchanged');
  } finally {
    h.restore();
  }
});

test('an explicit view-only preference is enforced locally against legacy hosts and never asks to switch direction', async (t) => {
  const h = createHarness(t, {
    prefs: { mode: 'view' },
    offer: () => ({ ok: true, status: 200, text: async () => JSON.stringify({ sessionID: 's-2', sdp: 'v=0' }) }),
  });
  try {
    assert.equal(requestMode(), 'view');
    await connect(true);
    assert.equal(h.fetchCalls[0].body.mode, 'view');
    assert.equal(h.fetchCalls[0].body.switchDirection, undefined, 'reverse control is control-only');
    assert.equal(current().mode, 'view', 'legacy answer without mode keeps the viewer read-only');
    assert.equal(current().sendInput({ type: 'key', action: 'down', code: 'KeyA', modifiers: 0 }), false);
    assert.equal(h.sent.length, 0);
  } finally {
    h.restore();
  }
});

test('approval denials, timeouts and busy hosts land on a failed overlay with a way to retry', async (t) => {
  for (const [code, expected] of [
    ['approval_denied', 'TestHost declined the connection.'],
    ['approval_timeout', 'TestHost didn’t respond.'],
    ['approval_busy', 'TestHost is already waiting on another connection request.'],
  ]) {
    const h = createHarness(t, { offer: () => ({ ok: false, status: 409, text: async () => JSON.stringify({ error: 'no', code }) }) });
    try {
      await connect();
      assert.equal(current(), null, code);
      const connection = h.getEl('connection');
      assert.equal(connection.hidden, false, code);
      assert.equal(connection.classList.contains('failed'), true, code);
      assert.equal(connection.classList.contains('approval-pending'), false, code);
      assert.equal(h.getEl('connectionTitle').textContent, expected, code);
      assert.equal(h.getEl('reconnect').hidden, false, code);
      assert.equal(h.getEl('cancelApprovalButton').hidden, true, code);
      assert.equal(h.getEl('copyForAI').hidden, false, code);
    } finally {
      h.restore();
    }
  }
});

test('a parked offer shows the approval wait after the hint delay, or at once when the host requires approval', async (t) => {
  for (const [host, ticks] of [[{}, 1500], [{ sessionApprovalRequired: true }, 0]]) {
    let release;
    const h = createHarness(t, { host, offer: () => new Promise((resolve) => { release = resolve; }) });
    try {
      const pending = connect();
      await h.flush();
      assert.equal(h.getEl('connectionTitle').textContent, 'Connecting to TestHost…');
      assert.equal(isApprovalPending(), false);
      if (ticks) {
        t.mock.timers.tick(ticks - 1);
        await h.flush();
        assert.equal(isApprovalPending(), false, 'not before the hint delay');
        t.mock.timers.tick(1);
      } else {
        t.mock.timers.tick(0);
      }
      await h.flush();
      assert.equal(isApprovalPending(), true);
      assert.equal(h.getEl('connectionTitle').textContent, 'Waiting for host approval…');
      assert.equal(h.getEl('connectionSub').textContent, 'Allow this connection on TestHost to continue.');
      assert.equal(h.getEl('connectionSub').hidden, false);
      assert.equal(h.getEl('connection').classList.contains('approval-pending'), true);
      assert.equal(h.getEl('cancelApprovalButton').hidden, false);
      // Slow-connect diagnostics must not overwrite the approval copy while parked.
      t.mock.timers.tick(4000);
      await h.flush();
      await h.flush();
      assert.equal(h.getEl('connectionSub').textContent, 'Allow this connection on TestHost to continue.');

      release({ ok: true, status: 200, text: async () => JSON.stringify({ sessionID: 's-3', sdp: 'v=0', mode: 'control' }) });
      await pending;
      assert.equal(isApprovalPending(), false);
      assert.equal(h.getEl('connectionTitle').textContent, 'Connecting to TestHost…');
      assert.equal(h.getEl('cancelApprovalButton').hidden, true);
      assert.equal(current().mode, 'control');
    } finally {
      h.restore();
    }
  }
});

test('a host that explicitly does not require approval never shows the approval wait', async (t) => {
  let release;
  const h = createHarness(t, { host: { sessionApprovalRequired: false }, offer: () => new Promise((resolve) => { release = resolve; }) });
  try {
    const pending = connect();
    await h.flush();
    t.mock.timers.tick(APPROVAL_WAIT_HINT_MS * 4);
    await h.flush();
    assert.equal(isApprovalPending(), false);
    assert.equal(h.getEl('connectionTitle').textContent, 'Connecting to TestHost…');
    assert.equal(h.getEl('cancelApprovalButton').hidden, true);
    release({ ok: true, status: 200, text: async () => JSON.stringify({ sessionID: 's-5', sdp: 'v=0', mode: 'control' }) });
    await pending;
    assert.equal(current().id, 's-5');
  } finally {
    h.restore();
  }
});

test('cancelling the approval wait withdraws the parked offer and retires the session with its header', async (t) => {
  let release;
  const h = createHarness(t, {
    host: { sessionApprovalRequired: true },
    offer: () => new Promise((resolve) => { release = resolve; }),
    cancelApproval: () => {
      // Mirrors app.js: drop the session, then land on a retryable "cancelled" card.
      stopSession();
      showConnection(translate('conn.approvalCancelled'), true);
    },
  });
  try {
    const pending = connect();
    await h.flush();
    t.mock.timers.tick(0);
    await h.flush();
    assert.equal(isApprovalPending(), true);
    assert.ok(h.offerSignal, 'offer fetch carries an abort signal');
    h.getEl('cancelApprovalButton').onclick();
    assert.equal(h.cancelled, 1, 'overlay delegates cancellation to the app');
    assert.equal(h.offerSignal.aborted, true, 'retire aborts the pending offer');
    release({ ok: true, status: 200, text: async () => JSON.stringify({ sessionID: 's-4', sdp: 'v=0' }) });
    await pending;
    assert.equal(current(), null);
    assert.equal(h.getEl('connection').hidden, false);
    assert.equal(h.getEl('connection').classList.contains('failed'), true, 'cancelled state is a terminal, retryable state');
    assert.equal(h.getEl('reconnect').hidden, false);
    assert.equal(h.deleted.length, 1, 'late answer retires its session');
    assert.equal(h.deleted[0].path, '/api/sessions/s-4');
    assert.equal(h.deleted[0].headers[apiMod.SESSION_HEADER], 's-4');
  } finally {
    h.restore();
  }
});
