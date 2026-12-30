#!/usr/bin/env python3
"""Real loopback hub/worker, no model, enrollment or data outside a temporary home."""
import http.client
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import time


def port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def exercise(home, hub, worker, player=None, movie=None):
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("HIVE_", "HIVEMIND_", "XDG_DATA_", "XDG_CONFIG_"))}
    env.update(HOME=str(home), XDG_STATE_HOME=str(home / ".local/state"))
    http_port, ws = port(), port()
    while ws == http_port:
        ws = port()
    config = home / ".local/share/hivemind/server.json"
    config.parent.mkdir(parents=True)
    config.write_text(json.dumps({"worker_ws_port": ws}))
    token = "hm_" + secrets.token_hex(12).upper()
    subprocess.run([hub, "import-master-key"], input=token, text=True, env=env, check=True)
    key = subprocess.check_output([hub, "enroll-worker", "test"], text=True, env=env).splitlines()[1]
    (home / "key").write_text(key)
    path = "attachments/one/clip.mp4"
    file = home / ".local/share/hive-worker/workspace" / path
    file.parent.mkdir(parents=True)
    if movie:
        shutil.copyfile(movie, file)
    else:
        file.write_bytes(bytes(range(256)) * 5001)
    size = file.stat().st_size
    base = f"http://127.0.0.1:{http_port}"
    net = http.client.HTTPConnection("127.0.0.1", http_port, timeout=18)
    auth = {"Authorization": "Bearer " + token}

    def get(target, headers):
        net.request("GET", target, headers=headers)
        resp = net.getresponse()
        return resp.status, resp.read(), resp.headers

    procs = []
    def launch(*cmd):
        procs.append(subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))

    try:
        launch(hub, "--port", str(http_port))
        for _ in range(100):
            try:
                if get("/api/health", {})[0] == 200:
                    break
            except OSError:
                net.close()
            time.sleep(.05)
        else:
            raise RuntimeError("hub did not start")
        endpoint = "/api/files/video?worker=test&path=" + path
        assert get(endpoint, {})[0] == 401
        assert get(endpoint, auth)[0] == 400
        assert get(endpoint, dict(auth, Range="bytes=0-9"))[0] == 503
        launch(worker, "--server", f"ws://127.0.0.1:{ws}", "--key-file", str(home / "key"),
               "--name", "test")
        for _ in range(100):
            response = get(endpoint, dict(auth, Range="bytes=0-524287"))
            if response[0] != 503:
                break
            time.sleep(.05)
        code, data, headers = response
        assert code == 206, (code, len(data))
        assert headers["Content-Range"] == f"bytes 0-524287/{size}"
        with file.open("rb") as stream:
            assert data == stream.read(524288)
            stream.seek(-50, 2)
            tail = stream.read()
        expected = dict(auth, **{"If-Match": headers["ETag"]})
        assert get(endpoint, dict(expected, Range=f"bytes={size-50}-{size+10}"))[1] == tail
        assert get(endpoint, dict(auth, Range="bytes=0-524288"))[0] == 400
        assert get(endpoint, dict(auth, Range=f"bytes={size}-{size}"))[0] == 416
        assert get(endpoint, auth)[0] == 400
        assert get(endpoint.replace("one/clip", "one/no-such"), dict(auth, Range="bytes=0-1"))[0] == 404
        assert get(endpoint.replace("one/clip", "../clip"), dict(auth, Range="bytes=0-1"))[0] == 400
        print("HTTP relay passed", size, flush=True)
        if player:
            cfg = home / "test.json"
            cfg.write_text(json.dumps({"server": base, "api_key": token, "attachment": {
                "path": "/workspace/" + path, "worker": "test", "size": size}}))
            subprocess.run([player, file, cfg], check=True, timeout=45)
        with file.open("ab") as stream:
            stream.write(b"x")
        assert get(endpoint, dict(expected, Range="bytes=0-1"))[0] == 412
    finally:
        net.close()
        for proc in reversed(procs):
            proc.terminate()
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        exercise(Path(tmp), *sys.argv[1:])
