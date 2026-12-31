import test, { beforeEach } from 'node:test';
import assert from 'node:assert/strict';
import { API } from '../dist/js/api.js';

const storage = new Map();
const name = 'hivemind_api_key';
let prompts;
globalThis.localStorage = {
  getItem: key => storage.get(key) ?? null,
  setItem: (key, value) => storage.set(key, value),
  removeItem: key => storage.delete(key),
};
beforeEach(() => {
  storage.clear();
  prompts = 0;
  API.onUnauthorized = () => { prompts++; };
});

test('only a verified key replaces a saved key', async () => {
  storage.set(name, 'previous');
  globalThis.fetch = async () => new Response(null, { status: 401 });
  await assert.rejects(API.signIn('bad'), { status: 401 });
  assert.equal(prompts, 0);
  assert.equal(API.getKey(), 'previous');
  globalThis.fetch = async () => Response.json({ unrelated: true });
  await assert.rejects(API.signIn('bad'));
  assert.equal(API.getKey(), 'previous');
  globalThis.fetch = async (path, options) => {
    assert.equal(path, '/api/agents');
    assert.equal(options.method ?? 'GET', 'GET');
    assert.equal(options.redirect, 'error');
    assert.equal(options.headers.Authorization, 'Bearer verified');
    return Response.json({ agents: [] });
  };
  await API.signIn(' verified ');
  assert.equal(API.getKey(), 'verified');
});

test('parallel 401s request sign-in once and never replay the write', async () => {
  storage.set(name, 'old');
  const calls = [];
  globalThis.fetch = async (path, { method }) => {
    calls.push([method, path]);
    return new Response(null, { status: 401 });
  };
  await Promise.all([
    assert.rejects(API.post('/api/secrets', {}), { status: 401 }),
    assert.rejects(API.get('/api/agents'), { status: 401 }),
  ]);
  assert.deepEqual(calls, [['POST', '/api/secrets'], ['GET', '/api/agents']]);
  assert.equal(prompts, 1);
  assert.equal(storage.has(name), false);
});

test('a late 401 cannot remove a key replaced by another tab', async () => {
  storage.set(name, 'old');
  globalThis.fetch = async () => {
    storage.set(name, 'new');
    return new Response(null, { status: 401 });
  };
  await assert.rejects(API.get('/api/secrets'), { status: 401 });
  assert.equal(API.getKey(), 'new');
  assert.equal(prompts, 0);
});

test('forbidden is distinct from rejected and preserves the current key', async () => {
  storage.set(name, 'reader');
  globalThis.fetch = async () => new Response(null, { status: 403 });
  assert.equal((await API.authFetch('/api/secrets')).status, 403);
  assert.equal(API.getKey(), 'reader');
  assert.equal(prompts, 0);
});

test('no key stops protected requests but the health check stays public', async () => {
  globalThis.fetch = async (path, { headers }) => {
    assert.equal(path, '/api/health');
    assert.equal(headers.Authorization, undefined);
    return Response.json({ service: 'hivemind' });
  };
  await assert.rejects(API.get('/api/agents'), { status: 401 });
  assert.equal(prompts, 1);
  assert.equal((await API.get('/api/health')).service, 'hivemind');
});
