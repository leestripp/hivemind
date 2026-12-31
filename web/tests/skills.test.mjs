import test from 'node:test';
import assert from 'node:assert/strict';
import { installNotice } from '../dist/js/pages/skills.js';

test('a successful install identifies the worker that confirmed it', () => {
  assert.deepEqual(installNotice({workers: [{ok: true, worker: 'aerynos'}]}),
    {state: 'success', text: 'Installed on aerynos.'});
});

test('a cached starter alone does not confirm delivery', () => {
  const empty = installNotice({workers: []});
  assert.equal(empty.state, 'warning');
  assert.match(empty.text, /No worker confirmed/);
  const pending = installNotice({workers: [], offline_workers: ['rig']});
  assert.equal(pending.state, 'warning');
  assert.match(pending.text, /rig to reconnect/);
});

test('partial delivery names each worker and reports the failure', () => {
  const result = installNotice({
    workers: [{ok: true, worker: 'one'}, {ok: false, worker: 'two', error: 'disk full'}],
    offline_workers: ['three'],
  });
  assert.equal(result.state, 'error');
  assert.match(result.text, /Installed on one/);
  assert.match(result.text, /two failed.*disk full/);
  assert.match(result.text, /three to reconnect/);
});
