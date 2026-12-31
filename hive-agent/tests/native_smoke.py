#!/usr/bin/env python3
"""Model-free integration with installed CLIs. Only loopback in a fresh Linux namespace."""

import argparse
import fcntl
import json
import os
import re
import shutil
import signal
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

if "--isolated" not in sys.argv:
    os.execvp(
        "unshare",
        [
            "unshare",
            "-Urn",
            sys.executable,
            __file__,
            "--isolated",
            *sys.argv[1:],
        ],
    )
if os.getuid() != 0 or socket.if_nameindex() != [(1, "lo")]:
    raise SystemExit("Run in an isolated user and network namespace")
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as control:
    fcntl.ioctl(control, 0x8914, struct.pack("16sH14x", b"lo", 0x1 | 0x8 | 0x40))

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--isolated", action="store_true", help=argparse.SUPPRESS)
parser.add_argument("--build", type=Path, default=Path("build"))
parser.add_argument("engines", nargs="*")
args = parser.parse_args()
engines = args.engines or ["codex", "kimi", "icarus"]
if not set(engines) <= {"codex", "kimi", "icarus"}:
    parser.error("Invalid engine name")
build = args.build.resolve()

calls = []


class Local(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        self.send_response(404)
        self.end_headers()

    def do_POST(self):
        try:
            self.reply()
        except (ConnectionResetError, BrokenPipeError):
            pass  # Kimi interrupts the first stream on steer.

    def reply(self):
        b = self.rfile.read(int(self.headers["Content-Length"]))
        j = json.loads(b)
        answer = "Hello local" if b"adjusted" in b else "initial draft"
        if b"queue example" in b:
            answer = "queued answer"
        if b"resume example" in b:
            answer = "resumed answer"
        if b"reconnect example" in b:
            answer = "recovered answer"
        if b"Please answer" in b:
            calls.append(
                (
                    b"External Content and Secrets" in b,
                    b"message_agent" in b,
                    b"adjusted" in b,
                    b"discover_skills" in b and b"load_skill" in b,
                    b"editorial-fixture" in b,
                    b"vault_request" in b,
                )
            )
            time.sleep(0.7)
        self.send_response(200)
        self.send_header(
            "Content-Type",
            "text/event-stream" if j.get("stream") else "application/json",
        )
        self.end_headers()

        def send(x):
            if j.get("stream"):
                data = (
                    ("event: " + x["type"] + "\n" if "type" in x else "")
                    + "data: "
                    + json.dumps(x)
                    + "\n\n"
                )
            else:
                data = json.dumps(x)
            self.wfile.write(data.encode())

        if self.path.endswith("responses"):
            m = {
                "type": "message",
                "role": "assistant",
                "id": "msg_1",
                "status": "completed",
                "content": [{"type": "output_text", "text": answer, "annotations": []}],
                "phase": "final_answer",
            }
            r = {
                "id": "resp_1",
                "object": "response",
                "model": "local",
                "status": "completed",
                "output": [m],
                "usage": {"input_tokens": 10, "output_tokens": 2, "total_tokens": 12},
            }
            send(
                {
                    "type": "response.created",
                    "response": {**r, "status": "in_progress", "output": []},
                }
            )
            send(
                {
                    "type": "response.output_item.added",
                    "output_index": 0,
                    "item": {**m, "status": "in_progress", "content": []},
                }
            )
            send(
                {
                    "type": "response.output_text.delta",
                    "output_index": 0,
                    "item_id": "msg_1",
                    "content_index": 0,
                    "delta": answer,
                }
            )
            send({"type": "response.output_item.done", "output_index": 0, "item": m})
            send({"type": "response.completed", "response": r})
        else:
            r = {
                "id": "chatcmpl-123",
                "object": "chat.completion.chunk",
                "created": int(time.time()),
                "model": "local",
            }
            msg = {"role": "assistant", "content": answer}
            if j.get("stream"):
                send(
                    {
                        **r,
                        "choices": [{"index": 0, "delta": msg, "finish_reason": None}],
                    }
                )
                send(
                    {
                        **r,
                        "choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}],
                        "usage": {"prompt_tokens": 10, "completion_tokens": 2, "total_tokens": 12},
                    }
                )
                self.wfile.write(b"data: [DONE]\n\n")
            else:
                send(
                    {
                        **r,
                        "choices": [
                            {"index": 0, "message": msg, "finish_reason": "stop"}
                        ],
                    }
                )


s = ThreadingHTTPServer(("127.0.0.1", 18776), Local)
threading.Thread(target=s.serve_forever, daemon=True).start()

server = build / "hive-server/hive-server"
worker = build / "hive-worker/hive-worker"
agent = build / "hive-agent/hive-agent"


def until(fn):
    for _ in range(250):
        x = fn()
        if x:
            return x
        time.sleep(0.1)
    raise AssertionError("timeout waiting for " + str(fn))


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    env = dict(
        HOME=directory,
        PATH=directory + ":/usr/bin:/bin",
        HIVE_WORKER_DIR=directory + "/worker",
        TEST_AGENT=str(agent),
        XDG_DATA_HOME=directory + "/.local/share",
        XDG_CONFIG_HOME=directory + "/.config",
    )
    podman = root / "podman"
    podman.write_text(
        """#!/usr/bin/python3
import json
import os
import shutil
import sys
from pathlib import Path

args = sys.argv
if args[1] == "inspect":
    sys.exit(1)
if args[1] == "exec" and "--env-file" in args:
    path = Path(args[args.index("--env-file") + 1])
    config = dict(line.split("=", 1) for line in path.read_text().splitlines() if "=" in line)
    base = Path(os.environ["HIVE_WORKER_DIR"])
    home = base / ("home-" + config["HIVEMIND_AGENT_ID"])
    config.update(PATH="/usr/bin:/bin", HOME=str(home))
    engine = json.loads(config["HIVEMIND_CLI"])["engine"]
    if not (home / ".local/bin").exists():
        shutil.copytree(Path(os.environ["HOME"]) / engine, home, dirs_exist_ok=True, symlinks=True)
    os.execve(os.environ["TEST_AGENT"], ["hive-agent", str(base / "workspace")], config)
"""
    )
    podman.chmod(0o755)
    for engine in engines:
        home = root / engine
        ws = root
        (home / ".local/bin").mkdir(parents=True)
        binary = shutil.which(engine)
        if not binary:
            raise SystemExit("Missing " + engine)
        with Path(binary).open("rb") as executable:
            standalone = executable.read(4) == b"\x7fELF"
        if engine == "codex" and not standalone:
            binary = next(
                Path(binary)
                .resolve()
                .parents[1]
                .glob("node_modules/@openai/*/vendor/*/bin/codex")
            )
        (home / ".local/bin" / engine).symlink_to(binary)
        profile = {"engine": engine, "model": "", "effort": "", "features": {}}
        config_env = dict(
            PATH="/usr/bin:/bin",
            HOME=str(home),
            HIVEMIND_AGENT_NAME="Alice",
            HIVEMIND_AGENT_ID="abc",
            HIVEMIND_CLI=json.dumps(profile),
        )
        if engine == "codex":
            (home / ".codex").mkdir()
            (home / ".codex/config.toml").write_text("""model_provider="local"
    model="local"
    [model_providers.local]
    name="Local"
    base_url="http://127.0.0.1:18776/v1"
    wire_api="responses"
    """)
        if engine == "icarus":
            subprocess.run(
                [binary, "app-server"],
                env=config_env,
                cwd=ws,
                input=b'{"id":1,"method":"initialize","params":{}}\n{"id":2,"method":"model/list","params":{}}\n',
                capture_output=True,
            )
            db = sqlite3.connect(home / ".local/share/daedalus/daedalus.db")
            db.execute(
                "insert into providers (name,host,api_key) values ('local','http://127.0.0.1:18776','test')"
            )
            db.execute(
                "insert into models(name,provider,model_id,max_context_size) values ('local','local','local',65536)"
            )
            db.commit()
            db.close()
            profile["model"] = "local"
            config_env["HIVEMIND_CLI"] = json.dumps(profile)
        if engine == "kimi":
            (home / ".kimi-code").mkdir()
            (home / ".kimi-code/config.toml").write_text("""default_model="local"
    [providers.mock]
    type="openai"
    base_url="http://127.0.0.1:18776/v1"
    api_key="local"
    [models.local]
    provider="mock"
    protocol="openai"
    model="local"
    max_context_size=65536
    """)

    key = re.search(
        r"hmwk_\S+",
        subprocess.check_output(
            [server, "enroll-worker", "rig"], cwd=root, env=env, text=True
        ),
    ).group()
    procs = []

    def start(args, log):
        with open(root / log, "a") as out:
            p = subprocess.Popen(
                args, env=env, cwd=root, start_new_session=True, stdout=out, stderr=out
            )
        procs.append(p)
        return p

    def api(path, body=None, method=None, expect=None):
        url = "http://127.0.0.1:8421/api/" + path
        req = urllib.request.Request(
            url,
            json.dumps(body).encode() if body is not None else None,
            headers={
                "Content-Type": "application/json",
                "Authorization": "Bearer " + token,
            },
            method=method,
        )
        try:
            return json.load(urllib.request.urlopen(req, timeout=10))
        except urllib.error.HTTPError as e:
            if expect == e.code:
                return
            raise RuntimeError((path, e.code, e.read()[:140]))

    try:
        hub = start([server], "hub")
        token = until(
            lambda: re.search(r"\bhm_\S+", (root / "hub").read_text())
        ).group()
        rig = start(
            [worker, "--key", key, "--name", "rig", "--server", "ws://127.0.0.1:8423"],
            "rig",
        )
        until(lambda: any(w.get("online") for w in api("workers")["workers"]))
        skill = root / "worker/workspace/.agents/skills/editorial-fixture/SKILL.md"
        skill.parent.mkdir(parents=True, exist_ok=True)
        skill.write_text("---\nname: editorial-fixture\ndescription: News desk\n---\nCheck dates.\n")
        for engine in engines:
            calls.clear()
            cli = {"engine": engine}
            if engine == "icarus":
                cli["model"] = "local"
            a = api("agents", dict(worker="rig", name="Test" + engine, cli=cli))
            aid = a["id"]
            get = lambda: api("agents/" + aid).get("cli_status", {})
            until(lambda: get().get("profile"))
            t = "threads/" + api("threads", dict(agent_ids=[aid], reuse_dm=True))["id"]
            api(t + "/messages", {"body": "Please answer Hello local."})
            act = lambda: api(t + "/activity")
            task = until(
                lambda: next(
                    (
                        turn["task_id"]
                        for turn in act()["turns"]
                        if turn.get("can_steer")
                    ),
                    None,
                )
            )
            until(lambda: len(calls) > 0)
            api(t + "/steer", {"body": "adjusted", "task_id": task})
            api(t + "/messages", {"body": "queue example"})
            other = (
                "threads/"
                + api("threads", dict(agent_ids=[aid], title="Other", reuse_dm=False))[
                    "id"
                ]
            )
            assert other != t
            assert not api(other + "/messages")["messages"]
            until(
                lambda: (
                    len(
                        [
                            m
                            for m in api(t + "/messages")["messages"]
                            if m["sender_kind"] == "agent"
                        ]
                    )
                    >= 2
                )
            )
            until(lambda: not act()["busy"])
            assert not api(other + "/messages")["messages"]
            assert all(c[0] and c[1] for c in calls) and any(c[2] for c in calls), calls
            # Check what a fresh model actually receives before any tool use.
            assert calls[0][3] and calls[0][5], calls
            if engine == "codex":
                assert calls[0][4], calls
            api(t + "/steer", {"body": "late", "task_id": task}, expect=409)
            msgs = api(t + "/messages")["messages"]
            print(
                engine, [(m["sender_kind"], m["body"][:28]) for m in msgs], flush=True
            )
            assert [m["body"] for m in msgs if m["sender_kind"] == "agent"] == [
                "Hello local",
                "queued answer",
            ]
            assert [m["body"] for m in msgs if m["sender_kind"] == "user"] == [
                "Please answer Hello local.",
                "adjusted",
                "queue example",
            ]
            usage = get()["usage"]
            assert usage["response_tokens"] == 12 and usage["model"] == "local", usage
            assert usage["allowances"] == [], usage
            assert all("allowances" not in m.get("stats", {}) for m in msgs)
            print(engine, "local usage OK", flush=True)
            assert not any(x["id"] == "user" for x in api("threads")["threads"])
            meta = (
                root
                / "worker"
                / ("home-" + aid)
                / ".local/state/hivemind"
                / aid
                / (engine + ".json")
            )
            session = json.loads(meta.read_text())["id"]
            # Exercise the same partial PATCH sent by the phone. Verify
            # a fresh supervisor acknowledges the changed engine policy.
            selected = dict(get()["profile"])
            selected["approval"] = {"codex":"on-request", "icarus":"ask", "kimi":"manual"}[engine]
            if engine == "codex":
                selected["sandbox"] = "read-only"
            updated = api("agents/" + aid, {"cli":selected}, method="PATCH")
            assert updated["cli"] == selected and updated["name"] == a["name"]
            until(lambda: get().get("profile") == selected)
            print(engine, "profile applied", flush=True)
            api("agents/" + aid + "/stop", {})
            until(lambda: not get().get("profile"))
            time.sleep(0.4)
            api("agents/" + aid + "/start", {})
            until(lambda: get().get("profile") == selected)
            api(t + "/messages", {"body": "resume example"})
            until(
                lambda: api(t + "/messages")["messages"][-1]["body"] == "resumed answer"
            )
            assert session == json.loads(meta.read_text())["id"]
            print(engine, "resumed", flush=True)
            if engine == engines[0]:
                # Lose the hub between CLI acceptance and completion. The
                # worker must keep the result without rerunning the prompt.
                calls.clear()
                api(t + "/messages", {"body": "reconnect example"})
                until(lambda: len(calls) > 0)
                hub.kill()
                hub.wait(5)
                time.sleep(1.2)
                hub = start([server], "hub")

                def online():
                    try:
                        return any(w.get("online") for w in api("workers")["workers"])
                    except urllib.error.URLError:
                        return False

                until(lambda: rig.poll() is None and online())
                until(
                    lambda: (
                        api(t + "/messages")["messages"][-1]["body"]
                        == "recovered answer"
                    )
                )
                assert len(calls) == 1, calls
                print(engine, "recovered exactly once", flush=True)
        # systemd KillMode=mixed sends SIGTERM to the worker alone. The
        # worker must reap the execs before systemd kills the process group.
        env_files = list((root / "worker/env").glob("*.env"))
        assert len(env_files) == len(engines)
        rig.terminate()
        assert rig.wait(9) == 0, "worker failed to drain on SIGTERM"
        assert not any(path.exists() for path in env_files)
        until(lambda: not any(w.get("online") for w in api("workers")["workers"]))
        print("worker shut down cleanly", flush=True)
    finally:
        for p in reversed(procs):
            if p.poll() is None:
                os.killpg(p.pid, signal.SIGTERM)
        for p in procs:
            try:
                p.wait(8)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
