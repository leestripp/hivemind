#!/usr/bin/env bash
# Site-specific, read-only checks. No credentials, configuration dumps or restarts.
set -euo pipefail
ssh_opts=(-o BatchMode=yes -o ConnectTimeout=10 -o StrictHostKeyChecking=yes -o UpdateHostKeys=no)
case "${1:-all}" in all|hub|worker) ;; *) echo "usage: $0 [all|hub|worker]" >&2; exit 2;; esac
if [[ ${1:-all} != worker ]]; then
ssh "${ssh_opts[@]}" root@leestrippai.com 'bash -se' <<'HUB'
set -uo pipefail
echo '== DigitalOcean / existing services =='
id -un
uname -m
df -h /
bad=0
for unit in haproxy monkey-games monkey-downloads monkey-stats certbot.timer; do
    printf '%s: ' "$unit"
    systemctl is-active "$unit" || bad=1
done
if ! haproxy -c -f /etc/haproxy/haproxy.cfg >/dev/null 2>&1; then
    echo 'HAProxy validation failed. Inspect errors privately.'
    bad=1
fi
# Keep live config and credentials on the server.
awk '/^[[:space:]]*(frontend|backend|default_backend|use_backend|bind) / {print $1, $2}' /etc/haproxy/haproxy.cfg
for endpoint in leestrippai.com:443 monkeybytegames.com:443 leestrippai.com:8443; do
    expected=200
    if [[ $endpoint == *:8443 ]]; then expected=401; fi
    code=$(curl -sS --max-time 8 --resolve "$endpoint:127.0.0.1" -o /dev/null -w '%{http_code}' "https://$endpoint/") || bad=1
    echo "$endpoint returned $code (baseline $expected)"
    if [[ $code != "$expected" ]]; then bad=1; fi
done
echo 'Existing listeners (address and port only)'
ss -H -lnt | awk '{print $4}' | sort -u
for unit in hive-server hive-worker; do
    printf '%s: ' "$unit"
    systemctl is-active "$unit" || true
done
if systemctl is-active --quiet hive-worker; then
    echo 'Unexpected droplet worker. Investigate before proceeding.'
    bad=1
fi
exit "$bad"
HUB
fi
if [[ ${1:-all} != hub ]]; then
ssh "${ssh_opts[@]}" lee@localhost 'bash -se' <<'WORKER'
set -uo pipefail
echo '== AerynOS / rootless Podman =='
[[ $(id -un) == lee ]]
uname -n
id
podman --version
podman info --format 'runtime={{.Host.OCIRuntime.Name}} rootless={{.Host.Security.Rootless}}'
[[ $(podman info --format '{{.Host.Security.Rootless}}') == true ]]
podman ps -a --format '{{.Names}} {{.Status}}'
loginctl show-user lee -p Linger -p State
[[ $(loginctl show-user lee -p Linger --value) == yes ]]
findmnt -M /workspace -no TARGET,FSTYPE
[[ -r /workspace && -w /workspace && -x /workspace && -d /workspace/projects ]]
for device in /dev/dri/renderD* /dev/kfd; do
    printf 'GPU %s\n' "$device"
    [[ -c $device && -r $device && -w $device ]]
done
runtime=/run/user/$(id -u)
display=$(systemctl --user show-environment | sed -n 's/^WAYLAND_DISPLAY=//p')
for socket in "$runtime/${display:-wayland-0}" "$runtime/pipewire-0" "$runtime/pulse/native"; do
    if [[ -S $socket ]]; then echo "Session socket present: $socket"
    else echo "Session socket absent: $socket (desktop/audio verification pending)"; fi
done
echo 'Worker and client integration'
for unit in hive-worker adb-server; do
    printf '%s: ' "$unit"
    systemctl --user is-active "$unit" || true
done
if podman container exists cpp-dev-init; then echo 'Desktop container cpp-dev-init exists'; fi
if [[ -x "$HOME/.local/bin/hive-client-container" ]]; then
    echo 'Host desktop launcher present. Verify its target before installation.'
fi
if getent ahosts leestrippai.com >/dev/null; then echo 'Hub hostname resolves on host'
else echo 'Host DNS lookup failed'; exit 1; fi
echo 'Preflight only. Check actual container access and reconnect separately.'
WORKER
fi
