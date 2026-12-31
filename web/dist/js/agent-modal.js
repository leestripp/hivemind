// Full Add/Edit Agent dialog. Worker moves deliberately use migration-modal.js.
import { API } from './api.js';
import { $, esc } from './util.js';
import { AVATARS, avatarSrc } from './avatars.js';

// The active engine supplies the IDs. Never add a typed or stale level to a live catalog.
export function thinkingLevels(catalog, model, saved, errorCode) {
  if (!model) return [];
  if (!catalog.length && model === saved.model && saved.effort && errorCode !== 'effort_unavailable')
    return [saved.effort];
  const levels = catalog.find(item => item.id === model)?.levels || [];
  return [...new Set(levels.filter(level => typeof level === 'string' && level.trim()))];
}

let editor = null;
let generation = 0;

function closeEditor() {
  generation++;
  editor?.classList.add('hidden');
}

function ensureEditor() {
  if (editor) return editor;
  editor = document.createElement('div');
  editor.id = 'agent-editor-modal';
  editor.className = 'modal-overlay hidden';
  const avatarChoices = AVATARS.map((name) => {
    const label = name.split('-').map(word => word[0].toUpperCase() + word.slice(1)).join(' ');
    return `<label class="avatar-option" title="${esc(label)}">
      <input type="radio" name="agent-avatar" value="${esc(name)}" aria-label="${esc(label)}">
      <img src="${avatarSrc({ name: '', avatar: name })}" width="42" height="42" alt="">
    </label>`;
  }).join('');
  editor.innerHTML = `
    <section class="modal-panel agent-editor-panel" role="dialog" aria-modal="true" aria-labelledby="am-title">
      <header class="modal-head">
        <div><h2 id="am-title">New agent</h2><p class="muted" id="am-subtitle"></p></div>
        <button type="button" class="icon-btn" id="am-close" aria-label="Close">✕</button>
      </header>
      <form id="am-form">
        <div class="agent-editor-sections">
          <fieldset class="agent-form-section">
            <legend>Identity</legend>
            <div class="agent-form-grid">
              <div class="form-field agent-wide" id="am-template-field">
                <label for="am-template">Template</label>
                <select id="am-template"><option value="">Blank agent</option></select>
              </div>
              <div class="form-field">
                <label for="am-name">Name</label>
                <input id="am-name" required autocomplete="off" placeholder="e.g. Nova">
              </div>
              <div class="form-field">
                <label for="am-role">Role</label>
                <input id="am-role" autocomplete="off" placeholder="e.g. Research assistant">
              </div>
            </div>
            <fieldset class="avatar-fieldset">
              <legend>Avatar</legend>
              <div class="avatar-grid">
                <label class="avatar-auto">
                  <input type="radio" name="agent-avatar" value="" checked>
                  <span>Auto — choose from the agent’s name</span>
                </label>
                ${avatarChoices}
              </div>
            </fieldset>
          </fieldset>

          <fieldset class="agent-form-section">
            <legend>Runtime &amp; resources</legend>
            <div class="agent-form-grid">
              <div class="form-field">
                <label for="am-worker">Worker</label>
                <select id="am-worker" required></select>
                <small class="field-hint" id="am-worker-note">Where this agent runs.</small>
              </div>
              <div class="form-field">
                <label for="am-type">Runtime type</label>
                <select id="am-type"></select>
              </div>
              <div class="form-field container-cap">
                <label for="am-memory">Memory cap</label>
                <input id="am-memory" autocomplete="off" placeholder="Worker default — e.g. 32g, 1536m">
              </div>
              <div class="form-field container-cap">
                <label for="am-cpus">CPU cap</label>
                <input id="am-cpus" type="number" min="0" step="0.5" placeholder="Worker default">
              </div>
              <div class="form-field container-cap agent-wide">
                <label for="am-host-ports">Host TCP ports</label>
                <input id="am-host-ports" autocomplete="off" placeholder="Blank = none · e.g. 8090, 8188, 8765">
                <small class="field-hint">Outbound TCP services on this worker’s host loopback only. Changing the list recreates the container; other published services and mounts are preserved. No public inbound ports, UDP, DNS, API keys, or custom network options.</small>
              </div>
            </div>
            <button type="button" class="btn agent-wide hidden" id="am-migrate">⇄ Migrate to another worker…</button>
            <div id="am-host-warn" class="danger-callout hidden" role="warning">
              <strong>⚠ Bare-metal host agent</strong>
              <p>This runs directly on the worker as a real user with passwordless sudo — no container and no sandbox. It can modify or destroy the machine.</p>
            </div>
          </fieldset>

          <fieldset class="agent-form-section agent-wide">
            <legend>Intelligence</legend>
            <div class="form-field">
              <label for="am-engine">Engine</label>
              <select id="am-engine">
                <option value="codex">Codex</option>
                <option value="icarus">Icarus</option>
                <option value="kimi">Kimi Code</option>
              </select>
            </div>
            <div id="am-cli">
              <p class="field-hint" id="am-runtime"></p>
              <div class="agent-form-grid">
                <div class="form-field"><label for="am-native-model">CLI model ID</label>
                  <input id="am-native-model" placeholder="CLI default" spellcheck="false"></div>
                <div class="form-field"><label for="am-effort">Reasoning effort</label>
                  <select id="am-effort"></select></div>
              </div>
              <div class="agent-form-grid">
                <label>Native command approvals<select id="am-approval"></select></label>
                <label id="am-access">CLI access<select id="am-sandbox">
                  <option value="read-only">Read only</option>
                  <option value="workspace-write">Workspace write</option>
                  <option value="danger-full-access">Full access</option>
                </select></label>
              </div>
              <details><summary>Tool and memory providers</summary>
                <small class="field-hint">Auto uses HiveMind. Off removes the HiveMind integration. The runtime retains its own file and shell permissions.</small>
                <div id="am-features" class="agent-form-grid agent-three-columns"></div>
              </details>
            </div>
          </fieldset>
        </div>
        <p class="form-error hidden" id="am-error" role="alert"></p>
        <footer class="modal-actions">
          <button type="button" class="btn" id="am-cancel">Cancel</button>
          <button type="submit" class="btn btn-primary" id="am-save">Create agent</button>
        </footer>
      </form>
    </section>`;
  document.body.appendChild(editor);
  $('am-close').addEventListener('click', closeEditor);
  $('am-cancel').addEventListener('click', closeEditor);
  return editor;
}

export function parseHostTcpPorts(text) {
  const trimmed = text.trim();
  if (!trimmed) return [];
  const entries = trimmed.split(',');
  if (entries.length > 64) throw new Error('At most 64 host TCP ports are allowed.');
  const ports = entries.map((entry) => {
    const token = entry.trim();
    if (!token || [...token].some((char) => char < '0' || char > '9')) {
      throw new Error('Host TCP ports must be comma-separated integers.');
    }
    const port = Number(token);
    if (!Number.isSafeInteger(port) || port < 1 || port > 65535) {
      throw new Error('Each host TCP port must be between 1 and 65535.');
    }
    return port;
  });
  return [...new Set(ports)].sort((a, b) => a - b);
}

function selectedAvatar() {
  return editor.querySelector('input[name="agent-avatar"]:checked')?.value ?? '';
}

function selectAvatar(value) {
  const choices = [...editor.querySelectorAll('input[name="agent-avatar"]')];
  const match = choices.find((input) => input.value === value) ?? choices[0];
  match.checked = true;
}

function setError(message = '') {
  $('am-error').textContent = message;
  $('am-error').classList.toggle('hidden', !message);
}

function workerHasCap(worker, cap) {
  return !!worker?.caps && typeof worker.caps === 'object' && cap in worker.caps;
}

function addOption(select, value, label) {
  const option = document.createElement('option');
  option.value = value;
  option.textContent = label;
  select.appendChild(option);
}

export function openAgentModal(existing = null, prefill = null,
                               { onSaved = () => {}, onMigrate = null } = {}) {
  ensureEditor();
  const ticket = ++generation;
  editor.classList.remove('hidden');
  editor.setAttribute('aria-busy', 'true');
  $('am-save').disabled = true;
  setError();
  prepareEditor(existing, prefill, { onSaved, onMigrate }, ticket).catch((error) => {
    if (ticket !== generation) return;
    setError(`Could not load agent settings — ${error.message}`);
    $('am-save').disabled = true;
  }).finally(() => {
    if (ticket === generation) editor.setAttribute('aria-busy', 'false');
  });
}

async function prepareEditor(existing, prefill, callbacks, ticket) {
  const editing = !!existing;
  const identity = existing || prefill;
  // Never show or submit the previously edited agent while async options load.
  // This function runs synchronously up to the first await, so identity is
  // correct from the user's first visible frame of the popup.
  $('am-form').onsubmit = (event) => event.preventDefault();
  $('am-migrate').onclick = null;
  $('am-name').value = identity?.name || '';
  $('am-role').value = identity?.role || '';
  $('am-memory').value = existing?.memory || '';
  $('am-cpus').value = existing?.cpus > 0 ? existing.cpus : '';
  $('am-host-ports').value = (existing?.host_tcp_ports || []).join(', ');
  selectAvatar(identity?.avatar || '');
  for (const id of ['am-template', 'am-worker', 'am-type']) {
    const select = $(id);
    select.replaceChildren();
    select.onchange = null;
  }
  $('am-host-warn').classList.add('hidden');
  editor.querySelectorAll('.container-cap').forEach((field) =>
    field.classList.remove('hidden'));
  $('am-title').textContent = editing ? `Edit ${existing.name}` : 'New agent';
  $('am-subtitle').textContent = editing
    ? 'Configuration changes apply to this agent. Migrate transfers personal notes to another worker.'
    : 'Create a teammate with its runtime, resources, model, and identity.';
  $('am-save').textContent = editing ? 'Save changes' : 'Create agent';
  $('am-template-field').classList.toggle('hidden', editing);
  $('am-migrate').classList.toggle('hidden', !editing || !callbacks.onMigrate);
  $('am-migrate').onclick = () => {
    closeEditor();
    callbacks.onMigrate?.(existing);
  };

  const [workersResult, templatesResult] = await Promise.allSettled([
    API.get('/api/workers'),
    editing ? Promise.resolve({ templates: [] }) : API.get('/api/templates'),
  ]);
  if (ticket !== generation) return;
  const workers = workersResult.status === 'fulfilled'
    ? workersResult.value.workers || [] : [];
  const templates = templatesResult.status === 'fulfilled'
    ? templatesResult.value.templates || [] : [];
  if (workersResult.status === 'rejected') {
    setError(`Workers unavailable — ${workersResult.reason.message}`);
  }

  const workerSelect = $('am-worker');
  workerSelect.replaceChildren();
  const currentWorker = existing?.worker || '';
  const eligible = workers.filter((worker) =>
    editing ? worker.name === currentWorker : worker.online);
  for (const worker of eligible) {
    addOption(workerSelect, worker.name,
      worker.online ? worker.name : `${worker.name} (offline)`);
  }
  workerSelect.disabled = editing || !eligible.length;
  $('am-worker-note').textContent = editing
    ? 'Placement is changed with Migrate so memory and state travel too.'
    : eligible.length ? 'Only online workers can start a new agent.'
      : 'No online worker — enroll or connect one before creating an agent.';

  const typeSelect = $('am-type');
  const currentType = existing?.host_agent ? 'host' : existing?.type || '';
  const refreshType = () => {
    const worker = workers.find((item) => item.name === workerSelect.value);
    const previous = typeSelect.value || currentType;
    typeSelect.replaceChildren();
    addOption(typeSelect, '', 'Standard container');
    if (workerHasCap(worker, 'gpu')) addOption(typeSelect, 'gpu', 'GPU container');
    if (workerHasCap(worker, 'host_agents') || currentType === 'host') {
      addOption(typeSelect, 'host', 'Bare-metal host ⚠ (sudo, no sandbox)');
    }
    typeSelect.value = [...typeSelect.options].some((option) => option.value === previous)
      ? previous : '';
    const host = typeSelect.value === 'host';
    $('am-host-warn').classList.toggle('hidden', !host);
    editor.querySelectorAll('.container-cap').forEach((field) =>
      field.classList.toggle('hidden', host));
  };
  workerSelect.onchange = refreshType;
  typeSelect.onchange = refreshType;
  refreshType();

  const engine = $('am-engine');
  let nativeModel = $('am-native-model');
  const effort = $('am-effort');
  const status = existing?.cli_status || {};
  const features = { personal_memory: 'Personal notes', brain: 'Shared brain',
    web_search: 'Web search', browser: 'Browser', skills: 'Skills', secrets: 'Vault' };
  engine.value = existing?.cli?.engine || 'codex';
  const refreshEngine = () => {
    const saved = existing?.cli?.engine === engine.value ? existing.cli : {};
    const policies = {
      codex: {never: 'Never ask (no escalation)', 'on-request': 'Ask on request'},
      icarus: {auto: 'Auto-approve', ask: 'Ask first'},
      kimi: {yolo: 'Ask when needed', manual: 'Always ask', auto: 'Never ask'},
    }[engine.value];
    $('am-approval').replaceChildren(...Object.entries(policies).map(([id,label]) => new Option(label,id)));
    if (saved.approval) $('am-approval').value = saved.approval;
    $('am-access').hidden = engine.value !== 'codex';
    $('am-sandbox').value = saved.sandbox || 'workspace-write';
    const catalog = status.profile?.engine === engine.value ? status.models || [] : [];
    const field = document.createElement(catalog.length ? 'select' : 'input');
    field.id = 'am-native-model';
    if (catalog.length) {
      field.add(new Option('CLI default', ''));
      for (const model of catalog) field.add(new Option(model.id, model.id));
    } else {
      field.placeholder = 'CLI default';
      field.spellcheck = false;
    }
    nativeModel.replaceWith(field);
    nativeModel = field;
    nativeModel.value = saved.model || '';
    if (catalog.length && nativeModel.selectedIndex < 0) nativeModel.selectedIndex = 0;
    $('am-runtime').textContent = (saved.engine && status.error_code) ||
      'Sign in on the worker as this agent. Changes apply after the current turn.';
    const refreshLevels = () => {
      const levels = thinkingLevels(catalog, nativeModel.value, saved, status.error_code);
      effort.replaceChildren(new Option('CLI default', ''), ...levels.map(level => new Option(level, level)));
      effort.disabled = !levels.length;
      if (nativeModel.value === saved.model && levels.includes(saved.effort)) effort.value = saved.effort;
    };
    nativeModel.oninput = refreshLevels;
    refreshLevels();
    $('am-features').replaceChildren();
    for (const [key, label] of Object.entries(features)) {
      const field = document.createElement('label');
      field.className = 'form-field';
      field.textContent = label;
      const select = document.createElement('select');
      select.id = 'am-feature-' + key;
      addOption(select, 'auto', 'Auto');
      addOption(select, 'hive', 'HiveMind');
      if (key === 'skills' || (key === 'personal_memory' && engine.value !== 'kimi') ||
          (key === 'web_search' && engine.value !== 'icarus')) addOption(select, 'native', 'Native');
      addOption(select, 'off', 'Off');
      select.value = saved.features?.[key] || 'auto';
      field.appendChild(select);
      $('am-features').appendChild(field);
    }
  };
  engine.onchange = refreshEngine;
  refreshEngine();

  const templateSelect = $('am-template');
  templateSelect.replaceChildren();
  addOption(templateSelect, '', 'Blank agent');
  for (const template of templates) {
    addOption(templateSelect, template.id, `${template.name} — template`);
  }
  const applyTemplate = (template) => {
    $('am-name').value = template?.name || '';
    $('am-role').value = template?.role || '';
    selectAvatar(template?.avatar || '');
  };
  applyTemplate(existing || prefill);
  $('am-memory').value = existing?.memory || '';
  $('am-cpus').value = existing?.cpus > 0 ? existing.cpus : '';
  $('am-host-ports').value = (existing?.host_tcp_ports || []).join(', ');
  templateSelect.onchange = () => {
    const template = templates.find((item) => item.id === templateSelect.value);
    if (template) applyTemplate(template);
  };

  $('am-form').onsubmit = async (event) => {
    event.preventDefault();
    setError();
    const name = $('am-name').value.trim();
    if (!name) return setError('Name is required.');
    if (!workerSelect.value) return setError('Select an online worker.');
    const cpusText = $('am-cpus').value.trim();
    const cpus = cpusText === '' ? null : Number(cpusText);
    if (cpus !== null && (!Number.isFinite(cpus) || cpus < 0)) {
      return setError('CPU cap must be a number of 0 or greater.');
    }
    const host = typeSelect.value === 'host';
    const wasHost = !!existing?.host_agent;
    let hostTcpPorts;
    try {
      // Selecting bare metal explicitly revokes old container-only grants.
      hostTcpPorts = host ? [] : parseHostTcpPorts($('am-host-ports').value);
    } catch (error) {
      return setError(error.message);
    }

    const body = {
      name,
      role: $('am-role').value.trim(),
      workspace_mode: 'shared',
      avatar: selectedAvatar(),
      host_tcp_ports: hostTcpPorts,
    };
    {
      const overrides = {};
      for (const key of Object.keys(features)) {
        const value = $('am-feature-' + key).value;
        if (value !== 'auto') overrides[key] = value;
      }
      body.cli = { engine: engine.value, model: nativeModel.value.trim(),
        effort: effort.value.trim(), features: overrides };
      if (body.cli.effort && !body.cli.model) return setError('Choose a CLI model before setting effort.');
      body.cli.approval = $('am-approval').value;
      if (engine.value === 'codex') body.cli.sandbox = $('am-sandbox').value;
    }
    if (!editing) body.worker = workerSelect.value;
    if (typeSelect.value === 'gpu') body.type = 'gpu';
    else if (existing?.type) body.type = 'default';
    const memory = $('am-memory').value.trim();
    if (host) {
      if (existing?.memory) body.memory = 'default';
      if (existing?.cpus > 0) body.cpus = 0;
    } else {
      if (memory) body.memory = memory;
      else if (existing?.memory) body.memory = 'default';
      if (cpus !== null) body.cpus = cpus;
      else if (existing?.cpus > 0) body.cpus = 0;
    }
    if (host) {
      body.host_agent = true;
    } else if (wasHost) {
      body.host_agent = false;
    }

    $('am-save').disabled = true;
    try {
      if (editing) await API.req('PATCH', `/api/agents/${existing.id}`, body);
      else await API.post('/api/agents', body);
      closeEditor();
      await callbacks.onSaved();
    } catch (error) {
      setError(`${editing ? 'Save' : 'Create'} failed — ${error.message}`);
      $('am-save').disabled = false;
    }
  };
  $('am-save').disabled = !eligible.length;
  $('am-name').focus();
}
