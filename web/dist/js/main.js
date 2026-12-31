// js/main.js — boot + page router. Agents is the default landing page.
import { $ } from './util.js';
import { API } from './api.js';
import { enterAgents, leaveAgents, initAgents } from './pages/agents.js?v=20261230d';
import { enterSettings, initSettings } from './pages/settings.js?v=20261230c';
import { enterKeys, initKeys } from './pages/keys.js';
import { enterTasks, initTasks } from './pages/tasks.js';
import { enterSkills, initSkills } from './pages/skills.js?v=20261231d';
import { enterSecrets, initSecrets } from './pages/secrets.js?v=20261231c';
import { enterFiles, initFiles } from './pages/files.js?v=20261231b';
import { enterWorkers, leaveWorkers, initWorkers } from './pages/workers.js?v=20261230c';
import { enterSystem, leaveSystem, initSystem } from './pages/system.js';
import { getTheme } from './util.js';

document.documentElement.dataset.theme = getTheme();   // Phase 19

const PAGES = ['agents', 'tasks', 'files', 'skills', 'secrets', 'workers', 'system', 'keys', 'settings'];   // sidebar order

function showPage(name) {
  if (!PAGES.includes(name)) name = 'agents';
  for (const pg of PAGES)
    $('page-' + pg).classList.toggle('hidden', pg !== name);
  document.querySelectorAll('.ab-item').forEach(b =>
    b.classList.toggle('active', b.dataset.page === name));
  if (location.hash !== '#/' + name) history.replaceState(null, '', '#/' + name);
  if (name === 'agents')   enterAgents(); else leaveAgents();
  if (name === 'tasks')    enterTasks();
  if (name === 'skills')   enterSkills();
  if (name === 'files')    enterFiles();
  if (name === 'secrets')  enterSecrets();
  if (name === 'settings') enterSettings();
  if (name === 'keys')     enterKeys();
  if (name === 'workers')  enterWorkers(); else leaveWorkers();
  if (name === 'system')   enterSystem(); else leaveSystem();
}

document.querySelectorAll('.ab-item').forEach(b =>
  b.addEventListener('click', () => showPage(b.dataset.page)));

initAgents();
initKeys();
initWorkers();
initSystem();
initTasks();
initSkills();
initFiles();
initSecrets();
initSettings();

const signin = $('signin');
const keyInput = $('signin-key');
const cancel = $('signin-cancel');
const submit = $('signin-submit');
function requestKey(message, optional = false) {
  if (!optional) {
    leaveAgents();
    leaveWorkers();
    leaveSystem();
  }
  cancel.hidden = !optional;
  $('signin-info').textContent = message;
  $('signin-error').textContent = '';
  if (!signin.open) {
    keyInput.value = '';
    signin.showModal();
  }
  keyInput.focus();
}
API.onUnauthorized = () => requestKey(
  'HiveMind rejected the saved API key. It may be invalid or revoked. Enter a valid key to return to this page.');
$('change-key').onclick = () => requestKey('Use a different key to access this dashboard.', true);
cancel.onclick = () => signin.close();
signin.oncancel = event => {
  if (cancel.hidden || submit.disabled) event.preventDefault();
};
signin.onclose = () => { keyInput.value = ''; };
$('signin-form').onsubmit = async event => {
  event.preventDefault();
  if (submit.disabled) return;
  submit.disabled = cancel.disabled = keyInput.disabled = true;
  $('signin-error').textContent = '';
  try {
    await API.signIn(keyInput.value);
    keyInput.value = '';
    location.reload(); // Keep the page hash, discard data from the previous identity.
  } catch (err) {
    $('signin-error').textContent = err.status === 401
      ? 'HiveMind did not accept that key. Check the key or ask your administrator for a valid one.'
      : 'Could not verify or save the key. Check your connection and browser storage, then try again.';
    submit.disabled = cancel.disabled = keyInput.disabled = false;
    keyInput.focus();
    keyInput.select();
  }
};
if (API.getKey()) showPage((location.hash || '').replace('#/', '') || 'agents');
else requestKey('Enter your HiveMind API key to open the dashboard.');

// ── Responsive tables: copy each column's <th> text onto its <td> as
// data-label, so the ≤760px card layout can show "Label: value" rows.
// A MutationObserver covers every table forever — no per-renderer edits.
function labelTable(t) {
  const heads = [...t.querySelectorAll('thead th')].map(th => th.textContent.trim());
  if (!heads.length) return;
  t.querySelectorAll('tbody tr').forEach(tr =>
    [...tr.children].forEach((td, i) => {
      if (heads[i]) td.setAttribute('data-label', heads[i]);
    }));
}
const labelAll = () =>
  document.querySelectorAll('table.kv-table').forEach(labelTable);
new MutationObserver(labelAll)
  .observe(document.body, { childList: true, subtree: true });
labelAll();
