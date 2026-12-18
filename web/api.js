import { localizeError, localizeUnexpectedResponse } from './i18n.js';

export const SESSION_HEADER = 'X-TailRemote-Session';

// Registered by app.js once the session module owns `current`; keeps api.js free of
// a circular import with session.js. Returns the exact live session.id or null.
let sessionProvider = null;

export function setApiSessionProvider(provider) {
  sessionProvider = typeof provider === 'function' ? provider : null;
}

export function currentSessionId(sessionId = sessionProvider?.()) {
  return typeof sessionId === 'string' && sessionId ? sessionId : null;
}

// Header object for raw fetch/XHR call sites (file transfer, clipboard, session
// retirement). Mutations and file routes carry the live session id so the host can
// scope them to the granted mode; a missing header keeps legacy behavior.
export function sessionHeaders(extra = {}, sessionId) {
  const id = currentSessionId(sessionId);
  if (!id) return extra;
  return { ...extra, [SESSION_HEADER]: id };
}

export function sessionQueryParams(params, sessionId) {
  const id = currentSessionId(sessionId);
  if (id) params.set('sessionID', id);
  return params;
}

export async function api(path, method = 'GET', body, { signal } = {}) {
  if (method === 'GET' && path === '/api/status' && body === undefined && window.__trInitialStatus) {
    const initial = window.__trInitialStatus;
    window.__trInitialStatus = null;
    return initial;
  }
  let response;
  if (method === 'GET' && path === '/api/status' && body === undefined && window.__trStatusFetch) {
    const prefetched = window.__trStatusFetch;
    window.__trStatusFetch = null;
    response = await prefetched;
  } else {
    const headers = body === undefined ? {} : { 'Content-Type': 'application/json' };
    if (method !== 'GET') Object.assign(headers, sessionHeaders());
    response = await fetch(path, {
      method,
      cache: 'no-store',
      headers,
      body: body === undefined ? undefined : JSON.stringify(body),
      signal,
    });
  }
  const text = await response.text();
  let data;
  try {
    data = text ? JSON.parse(text) : {};
  } catch {
    throw new Error(localizeUnexpectedResponse(response.status));
  }
  if (!response.ok) {
    const error = new Error(localizeError(data.error, data.code, response.status));
    error.status = response.status;
    error.code = data.code;
    error.authRequired = Boolean(data.authRequired);
    throw error;
  }
  return data;
}
