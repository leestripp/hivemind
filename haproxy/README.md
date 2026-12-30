# HAProxy edge backup

This sanitized example records an edge layout from 2026-11-18. Check
the active host configuration independently. `haproxy.cfg` sends the worker
path `/api/workers/channel` to loopback port 8423 and other accepted HTTPS
requests to 8421. It also has a separate authenticated SearXNG listener
on 8443. For the [approved hostname split](../docs/aerynos-deployment.md#live-haproxy-routes),
serve HiveMind on `leestrippai.com` and keep games and downloads on
`monkeybytegames.com`. Preserve search on 8443. The historical sample
omits the games routes and must never replace the live configuration.

Files:

- `haproxy.cfg` — HAProxy listeners/backends for HiveMind web, worker
  WebSocket, and authenticated SearXNG.
- `leestrippai.com.conf` — certbot renewal configuration.
- `50-haproxy-leestrippai` — deploy hook that rebuilds the HAProxy PEM and
  reloads HAProxy after renewal.

Secrets are intentionally absent:

- The real SearXNG userlist hash is replaced with `<sha512-crypt-hash>`.
- The Let's Encrypt account id is replaced with `<letsencrypt-account-id>`.
- The PEM under `/etc/haproxy/certs/` is **not** backed up here because it
  contains the private key.

For a refresh, sanitize a separate copy before bringing it into this tree.
Keep live hashes, account IDs, keys and PEM files outside version control.
Validate the merged configuration with `haproxy -c -f <config-file>` on
the target system before any planned reload. The placeholder files alone
are insufficient to run a TLS listener.
