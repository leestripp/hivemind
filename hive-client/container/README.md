# Desktop client in Podman

[The launcher](hive-client-container.sh) runs the GTK desktop and embedded
voice page in an existing persistent development container. Worker-managed
agent containers run separately. This launcher does not install a worker,
build an image or start a native agent CLI.

## Launcher requirements

- Rootless Podman must already have a container named `cpp-dev-init`, or set
  `HIVEMIND_CLIENT_CONTAINER` to its name.
- Install the [desktop client](../../docs/client.md) inside that container.
  The launcher checks `/home/daedalus/.local/bin/hive-client` by default.
  Set `HIVEMIND_CLIENT_BINARY` to override the executable.
- The wrapper sets HOME and cwd to `/home/daedalus`, `XDG_RUNTIME_DIR=/tmp`,
  Wayland display from the environment (default `wayland-0`) and the session
  bus at `/tmp/bus`. The container must already have the required Wayland,
  audio, GPU and D-Bus integration. Verify the configured hub and ChimpFlow
  addresses from inside the container.

From the repository root run

```sh
hive-client/container/hive-client-container.sh
```

The script starts the existing container if stopped, checks the binary,
then runs `podman exec`. Closing HiveMind leaves the container running.
For desktop integration, adapt the absolute `Exec` path in
[the desktop entry](org.hivemind.Client.desktop) to the installed wrapper.

## Standalone image recipe

The separate [Containerfile](Containerfile) uses a generated `rootfs/`
with the client, resources and settings schema staged under `usr/local/`.
Its image requires its own launch configuration. The wrapper above only
executes inside an existing container.
