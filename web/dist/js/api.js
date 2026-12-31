// js/api.js — thin fetch wrappers for the HiveMind REST API.
import { notifyError } from './util.js';

const keyName = 'hivemind_api_key';
function unauthorized() {
  return Object.assign(new Error('Sign in with a valid HiveMind API key.'), { status: 401 });
}

export const API = {
  onUnauthorized: null,
  getKey() {
    return (localStorage.getItem(keyName) || '').trim();
  },
  async signIn(input) {
    const key = input.trim();
    if (!key || /[^!-~]/.test(key)) throw unauthorized();
    // An authenticated, read-only route available to all three scopes.
    const r = await fetch('/api/agents', {
      headers: { Authorization: 'Bearer ' + key }, cache: 'no-store', redirect: 'error',
    });
    if (r.status === 401) throw unauthorized();
    if (!r.ok || !Array.isArray((await r.json())?.agents))
      throw new Error('Could not verify the HiveMind API key.');
    localStorage.setItem(keyName, key);
  },
  async authFetch(path, opt = {}) {
    const key = this.getKey();
    if (!key || /[^!-~]/.test(key)) {
      this.onUnauthorized?.();
      throw unauthorized();
    }
    const r = await fetch(path, {
      ...opt, cache: 'no-store', redirect: 'error',
      headers: { ...opt.headers, Authorization: 'Bearer ' + key },
    });
    if (r.status === 401) {
      // A parallel request or another tab may have already replaced this key.
      if (this.getKey() === key) {
        localStorage.removeItem(keyName);
        this.onUnauthorized?.();
      }
      // Never replay a failed operation with a different identity.
      throw unauthorized();
    }
    return r;
  },
  async req(method, path, body) {
    // Dynamic API data must never come from a browser cache: explicit
    // Refresh actions must re-read the worker's current state.
    const opt = { method, headers: {}, cache: 'no-store' };
    if (body !== undefined) {
      opt.headers['Content-Type'] = 'application/json';
      opt.body = JSON.stringify(body);
    }
    const r = path.startsWith('/api/') && path !== '/api/health'
      ? await this.authFetch(path, opt) : await fetch(path, opt);
    const text = await r.text();
    let data = null;
    try { data = text ? JSON.parse(text) : null; } catch { data = { raw: text }; }
    if (!r.ok) {
      // Phase 19: prefer the server's structured error + request id.
      const msg = (data && data.error) ? data.error : text;
      const rid = (data && data.request_id) || r.headers.get('X-Request-Id') || '';
      notifyError(`${msg}`, rid);
      const err = new Error(`${method} ${path} → ${r.status} ${msg}`);
      err.requestId = rid;
      err.status = r.status;
      throw err;
    }
    return data;
  },
  get: (p) => API.req('GET', p),
  post: (p, b) => API.req('POST', p, b),
  put: (p, b) => API.req('PUT', p, b),
  del: (p) => API.req('DELETE', p),
};
