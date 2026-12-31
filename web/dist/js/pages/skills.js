// js/pages/skills.js — curated starter-skill installation.
// Installed starters are copied into every worker's writable workspace-global
// skill directory and are available to every agent there. The hub deliberately
// does not inventory agents' private or self-created workspace skills.
import { API } from '../api.js';
import { $, esc } from '../util.js';

export function initSkills() {}

// The installed flag describes the hub cache. Only the response to this
// operation tells us which workers actually confirmed delivery.
export function installNotice(result) {
  const workers = result.workers || [];
  const offline = result.offline_workers || [];
  const ready = workers.filter(w => w.ok).map(w => w.worker);
  const failed = workers.filter(w => !w.ok);
  const lines = [ready.length ? 'Installed on ' + ready.join(', ') + '.'
    : 'Saved on the server.'];
  if (offline.length)
    lines.push('Waiting for ' + offline.join(', ') + ' to reconnect.');
  for (const w of failed) {
    const reason = (w.error || 'no confirmation received').replace(/\.+$/, '');
    lines.push('Delivery to ' + w.worker + ' failed (' + reason + ').');
  }
  if (failed.length) lines.push('Check the worker. The server retries when it reconnects.');
  if (!workers.length && !offline.length)
    lines.push('No worker confirmed installation. Check the Workers page.');
  return { state: failed.length ? 'error' : offline.length || !ready.length ? 'warning' : 'success',
           text: lines.join(' ') };
}

const notices = new Map();
const pending = new Set();
let revision = 0;

async function loadRegistry() {
  const current = ++revision;
  const host = $('skills-registry');
  try {
    const reg = await API.get('/api/skills/registry');
    if (current !== revision) return;
    const entries = reg.entries || [];
    if (!entries.length) {
      host.innerHTML = '<p class="muted">No starter skills are available.</p>';
      return;
    }
    host.innerHTML = '';
    for (const entry of entries) {
      const card = document.createElement('div');
      card.className = 'agent-card';
      const tags = (entry.tags || [])
        .map(tag => `<span class="badge">${esc(tag)}</span>`).join(' ');
      card.innerHTML = `
        <div class="agent-top">
          <div class="agent-id-block">
            <div class="agent-name">${esc(entry.name)}</div>
            <div class="agent-role">${esc(entry.description || '')}</div>
          </div>
        </div>
        <div class="agent-meta"><div><span>Source</span>${esc(entry.source || entry.git_url)}</div>
        <div><span>Tags</span>${tags || '—'}</div></div>
        <div class="agent-actions">
          <button class="btn btn-sm ${entry.installed ? '' : 'suggested-action'}"
                  data-install="${esc(entry.name)}" ${entry.installed ? 'disabled' : ''}>
            ${entry.installed ? '✓ Installed on server' : '⬇ Install for all agents'}
          </button>
          ${entry.installed ? `<button class="btn btn-sm" data-uninstall="${esc(entry.name)}">Uninstall</button>` : ''}
        </div>
        <p class="skill-result" role="status"></p>`;
      const notice = notices.get(entry.name);
      if (notice) {
        const status = card.querySelector('.skill-result');
        status.dataset.state = notice.state;
        status.textContent = notice.text;
      }
      if (pending.has(entry.name))
        card.querySelectorAll('button').forEach(b => { b.disabled = true; });
      host.appendChild(card);
    }
  } catch (error) {
    if (current !== revision) return;
    host.innerHTML = `<p class="muted">Starter skills failed to load: ${esc(error.message)}</p>`;
  }
}

export function enterSkills() {
  const host = $('skills-registry');
  host.onclick = async event => {
    const install = event.target.closest('[data-install]');
    const uninstall = event.target.closest('[data-uninstall]');
    const button = install || uninstall;
    if (!button || button.disabled) return;
    const name = install ? install.dataset.install : uninstall.dataset.uninstall;
    if (uninstall && !confirm(
        `Uninstall starter skill "${name}" for every agent?\n\n` +
        'This removes its shared workspace copies. Private skills are not affected. ' +
        'All agent workers must be online.')) return;
    if (pending.has(name)) return;
    pending.add(name);
    const card = button.closest('.agent-card');
    const status = card.querySelector('.skill-result');
    card.querySelectorAll('button').forEach(b => { b.disabled = true; });
    button.textContent = install ? 'Installing…' : 'Uninstalling…';
    status.textContent = '';
    notices.delete(name);
    try {
      if (install) {
        const result = await API.post('/api/skills/install', { name });
        notices.set(name, installNotice(result));
      } else {
        await API.del('/api/skills/' + encodeURIComponent(name));
        notices.set(name, { state: 'success', text: 'Uninstalled. Private skills were kept.' });
      }
    } catch (error) {
      // A connection hiccup can hide a completed install; reload the actual
      // installed state instead of assuming the operation failed.
      const action = install ? 'Installation' : 'Removal';
      notices.set(name, { state: 'error', text: error.status
        ? action + ' failed. ' + error.message.replace(/^(POST|DELETE) \S+ → \d+ /, '')
        : action + ' could not be confirmed. Check the server and worker before retrying.' });
    } finally {
      pending.delete(name);
    }
    const notice = notices.get(name);
    status.dataset.state = notice.state;
    status.textContent = notice.text;
    await loadRegistry();
  };
  notices.clear();
  return loadRegistry();
}
