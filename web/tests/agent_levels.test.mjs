import test from 'node:test';
import assert from 'node:assert/strict';
import { thinkingLevels } from '../dist/js/agent-modal.js';

test('thinking levels follow the selected model and exclude stale saved text', () => {
  const catalog = [{id: 'a', levels: ['low', 'high', 'high']}, {id: 'b', levels: ['max']}];
  const saved = {model: 'a', effort: 'high in'};
  assert.deepEqual(thinkingLevels(catalog, 'a', saved), ['low', 'high']);
  assert.deepEqual(thinkingLevels(catalog, 'b', saved), ['max']);
  assert.deepEqual(thinkingLevels(catalog, '', saved), []);
  assert.deepEqual(thinkingLevels([], 'a', saved, 'effort_unavailable'), []);
  assert.deepEqual(thinkingLevels([], 'a', {model: 'a', effort: 'high'}), ['high']);
});
