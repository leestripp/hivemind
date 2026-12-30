# Computer use

The **Computer** view opens the agent's own desktop on the worker. Use it
for visual inspection or to complete a login in the browser the agent uses.
The stream can expose sensitive content. Only share it with trusted viewers.

For a container, `screen_ctl start` selects the screen image, checks the
loopback mapping to port 6080 and starts `hive-screen.sh`. Image or port
drift may require container recreation. Let active work drain before
changing images. The stack includes Xvfb, openbox, x11vnc, websockify,
noVNC and Chromium. A viewerless screen parks after
`HIVEMIND_SCREEN_IDLE_MIN` (default 15). Opening `/screen/<id>/` can
request startup again. [Host agents](host-agents.md) use host helpers.

The [CLI profile](cli-agents.md#roster-and-context) controls HiveMind
browser tools separately from the human screen session and vault grants.
A browser login is independent of the CLI's model account.

- The browser profile persists per agent (on its home volume), so
  sessions survive restarts.
- The client shows the live screen (Computer button) and can take over:
  the same browser session is shared, so the human logs in and hands
  control back to the agent.
- The hub only routes the stream/control messages; the pixels never
  leave the worker except as the viewer stream to the client.

## User control (Phase 51)

The desktop is a real (minimal) openbox session, not just a browser
framebuffer. **Right-click the desktop** in the noVNC view for the menu:

- **Chrome (shared session)** — relaunches the browser after you close
  it, via `hive-chrome.sh`. If an instance is alive it opens a NEW
  WINDOW in the same session instead, so user and agent always share
  one browser (the login-handoff contract). The wrapper owns the launch
  flags (CDP :9222, `--no-sandbox`, stale-singleton cleanup,
  crash-restore-bubble suppression); `hive-screen.sh` uses the same
  wrapper at stack bring-up.
- **Terminal / Terminal (xterm) / htop** — a shell inside the agent
  container (as the `hive` user, cwd `/workspace`) for hands-on
  inspection and debugging.

scrot is installed in the image for desktop screenshots
(`DISPLAY=:99 scrot /tmp/desktop.png`) — handy for verifying the
desktop state from automation.

## Screen image pinning (operational)

`screen_ctl start` writes a marker file `screen-<agent-uuid>` in the
worker's data dir (`~/.local/share/hive-worker/`); `stop` removes it.
`ensure_container` honours the marker so the fleet drift-check never
"corrects" a screen container back onto `:latest` mid-session, and a
stopped screen container comes back on the desktop image after a worker
restart.

The base image already includes browser support. The `:browser` alias and
`:gpu` variant both derive from `:latest`. If the view fails, check the
screen status and listener, the image pin and whether the installed image
includes the selected CLI. Use `POST /api/agents/:id/screen/start` to
request startup. Verify the result before retrying.
