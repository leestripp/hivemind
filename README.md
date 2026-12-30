# HiveMind

![HiveMind](resources/banner.png)

HiveMind is a self-hosted team of persistent AI teammates. Chat from the
Linux desktop or Android, assign work across machines, and return to the
same thread for the answer and files. Use the web console to manage the fleet.

[Documentation](docs/README.md) · [CLI setup](docs/cli-agents.md) · [HTTP API](docs/api.md) · [License](LICENSE)

## How it works

![Clients, HiveMind hub, worker, CLI supervisor and local tools](docs/hivemind-cli.svg)

- **`hive-server`** stores conversations, unread marks, queued deliveries,
  routines, roster settings, vault grants and worker registrations.
- **`hive-worker`** connects out to the hub over one authenticated WebSocket.
  It manages rootless Podman containers, a shared workspace and per-agent homes.
- **`hive-agent`** supervises a local Codex, Icarus or Kimi Code process in
  the workspace. The CLI runs the model and tool loop and owns native history.
  HiveMind supplies communication, attachments, shared knowledge, skills and
  other tools through a local MCP bridge.
- **`hive-client`** combines GTK chat, media, remote screens and ChimpFlow voice.
  **[Android](hive-android/README.md)** offers voice and text. **Send** queues a
  message. **Steer** adds guidance to a specific running turn when supported.
  **Stop** requests cancellation. Leaving a thread never redirects a reply.

Choose Codex, Icarus or Kimi Code for each agent. Sign in on its worker.
The desktop, Android and web editors manage [model, thinking and permissions](docs/cli-agents.md#agent-settings).
Older agents without a CLI profile stay inactive until configured.

## Build on Linux

Example packages for Ubuntu 26.04 with CMake 3.28+, C++23 and Ninja

```sh
sudo apt install -y git cmake ninja-build g++ pkg-config nlohmann-json3-dev \
    sqlite3 libsqlite3-dev libssl-dev libcurl4-openssl-dev libpng-dev \
    libjpeg-dev libpoppler-cpp-dev libgtkmm-4.0-dev libgstreamer1.0-dev \
    gstreamer1.0-gtk4 gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-libav \
    libepoxy-dev libpipewire-0.3-dev podman

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DOMNINET_AUTO_UPDATE=OFF
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

CMake checks for CURL at configure time. HiveMind uses OmniNet for HTTP
and WebSockets. Set `-DOMNINET_LOCAL=/path/to/omninet` to use an existing
checkout. Install `libwebkitgtk-6.0-dev` for embedded noVNC. Use
`-DHIVEMIND_BUILD_CLIENT=OFF` for a headless build. The single `hive-agent`
binary supports all three engines. Build Android separately with [Gradle](docs/android.md).

## Start one teammate locally

1. Build the agent image with the chosen CLI inside it. Follow the
   [image and profile instructions](docs/cli-agents.md#operator-setup).
   The worker and Podman commands should run as the same non-root user.
2. Enroll a worker once and start the hub from the repository root.

   ```sh
   ./build/hive-server/hive-server enroll-worker local
   ./build/hive-server/hive-server
   ```

   Save the worker key from enrollment and the separate first-run master
   key securely. The default hub endpoints listen on loopback.
3. In another terminal, save the enrollment key alone in
   `~/.config/hivemind/worker.key` with mode 0600.

   ```sh
   ./build/hive-worker/hive-worker --server ws://127.0.0.1:8423 \
       --key-file ~/.config/hivemind/worker.key --name local
   ```

4. Open [the console](http://127.0.0.1:8421/) with the hub key. Create a
   teammate on `local`, select an engine, provision the CLI login inside
   its runtime account and check readiness. Start `./build/hive-client/hive-client`,
   connect to the hub HTTP endpoint, and open a thread with the teammate.

For a remote hub, use [the deployment guide](docs/deploy.md). Keep the
worker channel behind TLS. The worker appends `/api/workers/channel` to
its server URL. A local CLI process can still call an external model.
[Local verification](docs/cli-agents.md#local-verification) uses simulated
providers for the native smoke test.

## Trust and data

Teammates execute tools autonomously. Containers share files on their worker
and have sudo inside the container. Only enable [host agents](docs/host-agents.md)
on a trusted rig where full host privileges are acceptable. Treat CLI homes,
workspace state, messages, vault grants and hub backups as sensitive. A
feature switch changes tool availability and leaves stored data in place.

See [the contributor rules](AGENTS.md) and [refactor record](plan.md) before
changing the worker protocol or CLI adapters.
