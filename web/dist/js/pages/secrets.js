// Broker metadata and grants. CLI subprocesses never receive raw credentials.
import { API } from '../api.js';
import { $, esc, notifyError } from '../util.js';

let secrets = [];
let agents = [];

// ── data ──────────────────────────────────────────────────────────────
async function loadAll() {
  $('vault-history').disabled = $('secrets-add').disabled = true;
  $('secrets-tbody').innerHTML = '<tr><td colspan="4" class="muted">Loading secrets…</td></tr>';
  const [s, a] = await Promise.all([
    API.get('/api/secrets'),
    API.get('/api/agents'),
  ]);
  if (!Array.isArray(s?.secrets) || !Array.isArray(a?.agents))
    throw new Error('Invalid broker response');
  secrets = s.secrets;
  agents = a.agents;
  renderSecrets();
  $('vault-history').disabled = $('secrets-add').disabled = false;
}

// ── presentation helpers ──────────────────────────────────────────────
const TYPE_BADGE = {
  api_key: '🔑 api key',
  login:   '👤 login',
  note:    '📝 note',
};

function metaLine(s) {
  if (s.type === 'login') {
    const parts = [];
    if (s.username) parts.push('user: ' + s.username);
    if (s.url) parts.push(s.url);
    return parts.length ? `<br><span class="muted" style="font-size:11px">${esc(parts.join(' — '))}</span>` : '';
  }
  if (s.source) return '<br><span class="muted">' + esc(s.source) + '</span>';
  return '';
}

// ── table ─────────────────────────────────────────────────────────────
function renderSecrets() {
  const tbody = $('secrets-tbody');
  if (!secrets.length) {
    tbody.innerHTML = '<tr><td colspan="4" class="muted">No secrets yet. Click “+ Add Secret” — values are stored encrypted and are never readable back.</td></tr>';
    return;
  }
  tbody.innerHTML = '';
  for (const s of [...secrets].sort((a, b) => a.name.localeCompare(b.name))) {
    const tr = document.createElement('tr');
    const grantedIds = new Set((s.agents || []).map(a => a.id));
    const chips = agents.map(a => {
      const on = grantedIds.has(a.id);
      return `<button class="skill-chip${on ? ' skill-chip-on' : ''}"
                data-act="toggle" data-secret="${esc(s.name)}" data-agent="${esc(a.id)}"
                title="${on ? 'Revoke from' : 'Grant to'} ${esc(a.name)}">${esc(a.name)}</button>`;
    }).join(' ');
    const badge = s.source
      ? ' <span class="badge" title="External vault reference — value fetched at use, never stored">↗ vault</span>'
      : ` <span class="badge">${TYPE_BADGE[s.type] || '🔑 api key'}</span>`;
    tr.innerHTML = `
      <td><strong>${esc(s.name)}</strong>${badge}${metaLine(s)}</td>
      <td class="muted">${esc(s.created_at || '—')}</td>
      <td>${chips || '<span class="muted">no agents</span>'}</td>
      <td class="row-actions">
        <button class="icon-btn icon-danger" data-act="del" data-secret="${esc(s.name)}"
                title="Delete secret (revokes from all agents)">🗑</button>
      </td>`;
    if (s.type === 'api_key') {
      const button = document.createElement('button');
      button.className = 'btn btn-small';
      button.textContent = s.policy ? 'Edit API access' : 'Configure API';
      button.addEventListener('click', () => editPolicy(s));
      tr.querySelector('.row-actions').prepend(button);
      const summary = document.createElement('div');
      summary.className = 'muted';
      summary.textContent = s.policy ? s.policy.host : 'API access disabled';
      tr.firstElementChild.appendChild(summary);
    }
    tbody.appendChild(tr);
  }
}

// ── modals ────────────────────────────────────────────────────────────
function openModal(id)  { $(id).classList.remove('hidden'); }
function closeModal(id) {
  $(id).classList.add('hidden');
  $('secret-form').reset();
}

function syncSecretFormRows() {
  const ext = $('secret-kind').value === 'external';
  const type = $('secret-type').value;
  $('secret-type-row').classList.toggle('hidden', ext);
  $('secret-value-row').classList.toggle('hidden', ext || type !== 'api_key');
  $('secret-username-row').classList.toggle('hidden', ext || type !== 'login');
  $('secret-password-row').classList.toggle('hidden', ext || type !== 'login');
  $('secret-url-row').classList.toggle('hidden', ext || type !== 'login');
  $('secret-text-row').classList.toggle('hidden', ext || type !== 'note');
  $('secret-source-row').classList.toggle('hidden', !ext);
  const f = $('secret-form');
  f.value.required = !ext && type === 'api_key';
  f.password.required = !ext && type === 'login';
  f.text.required = !ext && type === 'note';
  f.source.required = ext;
}

// ── events ────────────────────────────────────────────────────────────
function renderGrantChips() {
  const host = $('secret-grant-chips');
  host.innerHTML = agents.length
    ? ''
    : '<span class="muted">no agents yet — grant later from the table</span>';
  for (const a of agents) {
    const b = document.createElement('button');
    b.type = 'button';
    b.className = 'skill-chip';
    b.textContent = a.name;
    b.dataset.agent = a.id;
    b.title = 'Click to grant';
    b.onclick = () => b.classList.toggle('skill-chip-on');
    host.appendChild(b);
  }
}

export function initSecrets() {
  initVault();
  $('secrets-add').addEventListener('click', () => {
    $('secret-form').reset();
    syncSecretFormRows();
    renderGrantChips();
    openModal('secret-modal');
  });

  $('secret-kind').addEventListener('change', syncSecretFormRows);
  $('secret-type').addEventListener('change', syncSecretFormRows);

  $('secret-form').addEventListener('submit', async (e) => {
    e.preventDefault();
    const f = e.target;
    try {
      const body = { name: f.name.value.trim() };
      if ($('secret-kind').value === 'external') {
        body.source = f.source.value.trim();
      } else {
        body.type = $('secret-type').value;
        if (body.type === 'login') {
          body.username = f.username.value.trim();
          body.password = f.password.value;
          body.url = f.url.value.trim();
        } else if (body.type === 'note') {
          body.text = f.text.value;
        } else {
          body.value = f.value.value;
        }
      }
      await API.post('/api/secrets', body);
      // Grant to agents selected in the modal (one call per agent).
      for (const b of document.querySelectorAll('#secret-grant-chips .skill-chip-on')) {
        await API.post('/api/agents/' + b.dataset.agent + '/secrets',
          { name: body.name, granted: true });
      }
      closeModal('secret-modal');
      await enterSecrets();
    } catch (err) { if (!err.status) notifyError('Could not save the secret. Check the broker before trying again.'); }
  });

  document.querySelectorAll('#secret-modal [data-close]').forEach(b =>
    b.addEventListener('click', () => closeModal('secret-modal')));

  $('secrets-tbody').addEventListener('click', async (e) => {
    const b = e.target.closest('button[data-act]');
    if (!b) return;
    try {
      if (b.dataset.act === 'del') {
        if (!confirm(`Delete secret "${b.dataset.secret}"?\n\nIt is revoked from every agent and cannot be recovered.`)) return;
        await API.del('/api/secrets/' + encodeURIComponent(b.dataset.secret));
      } else if (b.dataset.act === 'toggle') {
        const on = b.classList.contains('skill-chip-on');
        await API.post('/api/agents/' + b.dataset.agent + '/secrets',
          { name: b.dataset.secret, granted: !on });
      }
      await enterSecrets();
    } catch (err) { if (!err.status) notifyError('Could not update the broker. Reload Secrets to check the result.'); }
  });
}

export async function enterSecrets() {
  try {
    await loadAll();
  } catch (err) {
    const tbody = $('secrets-tbody');
    tbody.innerHTML = '<tr><td colspan="4" role="status"></td></tr>';
    const cell = tbody.querySelector('td');
    if (err.status === 401) {
      cell.textContent = 'Sign in to view secrets.';
      return;
    }
    const admin = err.status === 403;
    cell.textContent = admin
      ? 'You’re signed in, but only an admin key can open Secrets. '
      : 'Could not load secrets. Check the connection and try again. ';
    const action = document.createElement('button');
    action.className = 'btn btn-small';
    action.textContent = admin ? 'Change key' : 'Retry';
    action.onclick = admin ? () => $('change-key').click() : enterSecrets;
    cell.appendChild(action);
  }
}

let editing;
function addRule(rule = { path: '', methods: ['GET'] }) {
  const row = document.createElement('div');
  row.className = 'vault-rule';
  row.innerHTML = '<input type="text" aria-label="Allowed path" placeholder="/api/posts" required maxlength="1024">' +
    '<div class="vault-methods"></div><button type="button" class="btn btn-small">Remove</button>';
  row.firstChild.value = rule.path;
  for (const method of ['GET', 'POST', 'PUT', 'PATCH', 'DELETE']) {
    const label = document.createElement('label');
    const check = document.createElement('input');
    check.type = 'checkbox';
    check.value = method;
    check.checked = rule.methods.includes(method);
    label.append(check, method);
    row.querySelector('.vault-methods').append(label);
  }
  row.lastChild.onclick = () => row.remove();
  $('vault-rules').append(row);
}

function editPolicy(secret) {
  editing = secret;
  $('vault-heading').textContent = 'API access · ' + secret.name;
  $('vault-host').value = secret.policy?.host || '';
  $('vault-auth').value = secret.policy?.auth || 'x-api-key';
  $('vault-disable').hidden = !secret.policy;
  $('vault-error').textContent = '';
  $('vault-rules').replaceChildren();
  if (secret.policy) secret.policy.rules.forEach(addRule);
  else addRule();
  $('vault-policy').showModal();
}

async function savePolicy(policy) {
  const dialog = $('vault-policy');
  const secret = editing;
  $('vault-disable').disabled = $('vault-save').disabled = true;
  try {
    await API.put('/api/secrets/' + encodeURIComponent(secret.name) + '/policy', { policy });
    if (editing === secret) dialog.close();
    await enterSecrets();
  } catch (err) {
    if (err.status === 401) dialog.close();
    else $('vault-error').textContent = 'Could not save. Check the host, paths and allowed methods.';
  } finally {
    $('vault-disable').disabled = $('vault-save').disabled = false;
  }
}

function initVault() {
  $('vault-add').onclick = () => addRule();
  $('vault-cancel').onclick = () => $('vault-policy').close();
  $('vault-disable').onclick = () => savePolicy(null);
  $('vault-form').onsubmit = event => {
    event.preventDefault();
    const rules = [...$('vault-rules').children].map(row => ({
      path: row.firstChild.value.trim(),
      methods: [...row.querySelectorAll('input:checked')].map(el => el.value),
    }));
    if (!rules.length || rules.some(r => !r.methods.length)) {
      $('vault-error').textContent = 'Add a path and choose at least one method per path.';
      return;
    }
    savePolicy({ host: $('vault-host').value.trim().toLowerCase(), auth: $('vault-auth').value, rules });
  };
  $('vault-close').onclick = () => $('vault-log').close();
  $('vault-history').onclick = async () => {
    const events = $('vault-events');
    events.textContent = 'Loading…';
    $('vault-log').showModal();
    try {
      const { entries } = await API.get('/api/secrets/audit');
      events.textContent = entries.length ? '' : 'No requests yet.';
      for (const item of entries) {
        const row = document.createElement('p');
        const who = agents.find(a => a.id === item.agent)?.name || item.agent;
        row.textContent = [item.time, who, item.secret || 'No grant', item.method,
          item.http_status || '', item.outcome].filter(Boolean).join(' · ');
        events.appendChild(row);
      }
    } catch (err) {
      if (err.status === 401) $('vault-log').close();
      events.textContent = 'Could not load request history.';
    }
  };
}
