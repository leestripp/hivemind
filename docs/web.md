# Web administrative console

The hub serves `web/dist`. Use this console for administration. For chat,
Send, Steer and voice, use [desktop](client.md) or [Android](android.md).

## Configure a CLI teammate

On **Agents**, choose the worker and execution environment, then the
engine. These are independent choices. Configure the engine model, effort
and integrations in the roster editor. Check readiness after provisioning
the account inside the actual runtime. A blank model uses the CLI default.
See [profile settings](cli-agents.md#roster-and-context) and
[migration](api.md#cli-profile-and-migration).

**Secrets** shows the HiveMind broker and its grants. Each agent can list
granted names when the Hive secrets integration is enabled. CLI subprocesses
cannot read raw values. A credential needs a supported integration to be
useful. Installing a skill does not import credentials from another vault.
For a new website, add its API key once and select **Configure API**.
Enter the trusted hostname and authentication scheme, then add only the
paths and methods the site needs. Save, assign the grant and give the
agent a skill describing the calls. Verify a read in **Request history**.
**Edit API access** changes permissions without replacing the key.
Disable API access to pause all callers or revoke one agent's grant.
See the [policy example](api.md#vault-grants).

Sign in to the CLI on the worker. **Skills** installs curated starters
fleet-wide. The agent profile selects the skill provider.

## Pages and capabilities

Current navigation is **Agents, Tasks, Files, Skills, Secrets,
Workers, System, Keys, Settings**:

- create/edit/migrate agents, inspect activity and execution state, and
  start/stop an agent's noVNC screen;
- create/run/enable/delete routines and clean up routine history;
- browse/download worker files and inspect shared workspaces;
- install or remove curated skill starters;
- manage secret metadata, grants, and revocation without reading values back;
- change CLI models and permissions and answer one-time approval prompts
- inspect or remove workers and copy the hub-side enrollment command;
- inspect system resource/history/agent status;
- mint/revoke/reactivate/delete API keys; and
- manage connectors, message-window configuration, theme/timezone, health,
  and hub settings.

## Stack and authentication

`web/dist/js/api.js` wraps `fetch` with JSON/error handling and request-id
display. Pages are plain JavaScript modules with shared CSS; there is no
browser build step. The hub registers API routes before its static
catch-all, so `web/dist` must remain the last route.

Sign in with a HiveMind API key. The dashboard checks it with a read-only
request before saving it in `localStorage`. **Change key** switches accounts.
When the server rejects the saved key (401), polling stops and the sign-in
form opens. Signing in returns to the same page without retrying writes.
If Secrets reports insufficient permissions (403), the key is still valid.
Choose **Change key** and use an admin key to open the broker.

Protect the origin from XSS and untrusted static/dependency changes. Use
the narrowest scope that supports your work. The web UI never joins the worker channel and
never runs agents, models, containers, or MCP servers itself.

## Changing the console

Keep modules small, use the shared API/error helpers, and update any cache
buster referencing an edited module. Run `node --check` on changed
JavaScript files and exercise write flows against the real hub routes;
static inspection alone does not prove route payload compatibility.
