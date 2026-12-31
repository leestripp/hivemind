#!/usr/bin/python3
"""Model-free NDJSON contract test. Run the real supervisor and MCP relay."""

import base64
import http.server
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path


def send(value):
    print(json.dumps(value), flush=True)


def check_tools(sock, call=False):
    def rpc(method, params):
        request = {"jsonrpc": "2.0", "id": 3, "method": method, "params": params}
        result = subprocess.run(
            [os.readlink(f"/proc/{os.getppid()}/exe"), "--desktop-mcp", sock],
            input=json.dumps(request) + "\n",
            text=True,
            capture_output=True,
            timeout=5,
        )
        assert result.returncode == 0
        return json.loads(result.stdout)["result"]

    if not call:
        names = {x["name"] for x in rpc("tools/list", {})["tools"]}
        assert not names.intersection({"message_user", "read_user_inbox", "tell_user", "compress_context"})
        if Path.home().name == "other":
            assert not names.intersection({"execute_bash", "mcp_add", "mcp_enable"})
        # Each real relay must match the engine's native-tool configuration.
        disabled = (Path.home() / "features-off").exists()
        engine = Path(sys.argv[0]).name
        use_hive = not disabled and (engine == "icarus" or Path.home().name == "other")
        assert "web_search" not in names  # No legacy fallback in any mode.
        assert ("searxng_search" in names) == use_hive
        assert "web_fetch" in names
        if engine == "codex":
            assert ('web_search="disabled"' in sys.argv) == (disabled or use_hive)
        if engine == "kimi":
            agent = Path(os.environ["KIMI_CODE_HOME"]) / "agents/hivemind.md"
            assert ("disallowedTools: [WebSearch]" in agent.read_text()) == (disabled or use_hive)
            assert ("discover_skills" in agent.read_text()) == ("discover_skills" in names)
        if disabled:
            assert {"message_agent", "attach_file"} <= names
            assert not names.intersection(
                {
                    "brain",
                    "remember",
                    "memories",
                    "secrets_list",
                    "vault_request",
                    "browser_fill_secret",
                    "discover_skills",
                }
            )
            return
        assert {
            "message_agent",
            "brain",
            "discover_skills",
            "load_skill",
            "search_skills",
            "attach_file",
            "remember",
            "schedule_task",
            "vault_request",
        } <= names
        assert "secrets_get" not in names and "secrets_create" not in names
        assert rpc("tools/call", {"name": "list_agents"})["isError"]
        return

    def tool(name, args):
        data = rpc("tools/call", {"name": name, "arguments": args})
        assert not data["isError"], data
        return data["content"][0]["text"]

    assert "Peer" in tool("list_agents", {})
    grants = tool("secrets_list", {})
    assert "TEST" in grants and "demo_site" in grants
    assert "session-ok" in tool("vault_request", {"secret":"demo_site","method":"GET","path":"/posts"})
    if Path.home().name == "other":
        assert rpc("tools/call", {"name": "execute_bash", "arguments": {"command":"pwd"}})["isError"]

    if Path.home().name == "other":
        assert "local sample memory" not in tool(
            "memories", {"category": "preferences"}
        )
        assert "Shared test" in tool("brain", {"action": "list"})
        return
    if (Path.home() / "resumed").exists():
        assert "local sample memory" in tool("memories", {"category": "preferences"})
    tool("remember", {"category": "preferences", "content": "local sample memory"})
    assert "local sample memory" in tool("memories", {"category": "preferences"})
    tool(
        "brain",
        {"action": "capture", "title": "Shared test", "body": "An example note"},
    )
    assert "Shared test" in tool("brain", {"action": "list"})
    # A shared skill can arrive after startup. Search must work before discovery.
    skill = Path(".agents/skills/editorial-fixture/SKILL.md")
    skill.parent.mkdir(parents=True, exist_ok=True)
    skill.write_text("---\nname: editorial-fixture\ndescription: News desk\n---\nCheck dates.\n")
    matches = json.loads(tool("search_skills", {"query": "news desk"}))["results"]
    assert any(row["name"] == "editorial-fixture" for row in matches)
    assert "editorial-fixture" in tool("discover_skills", {})
    assert "Check dates." in tool("load_skill", {"skill_name": "editorial-fixture"})
    skill.unlink()
    assert "editorial-fixture" not in tool("search_skills", {"query": "news desk"})
    assert "delivery-1" in tool("message_agent", {"target": "Peer", "text": "test"})
    icon = Path(__file__).resolve().parents[2] / "resources/icon_192x192.jpg"
    Path("fixture.jpg").write_bytes(icon.read_bytes())
    reply = rpc("tools/call", {"name": "read_image", "arguments": {"path": "fixture.jpg"}})
    assert not reply["isError"]
    metadata, image = reply["content"]
    assert metadata["type"] == "text" and "data_uri" not in json.loads(metadata["text"])
    assert image["type"] == "image" and image["mimeType"] == "image/jpeg"
    assert base64.b64decode(image["data"], validate=True).startswith(bytes.fromhex("ffd8"))
    for unsafe in ("sandbox:/mnt/data/fixture.jpg", "sandbox:/workspace/../fixture.jpg"):
        assert rpc("tools/call", {"name": "attach_file", "arguments": {"path": unsafe}})["isError"]
    path = "sandbox:/workspace/fixture.jpg" if (Path.home() / "resumed").exists() else "fixture.jpg"
    result = json.loads(tool("attach_file", {"path": path}))
    copy = Path("attachments/tid/outgoing") / result["attached"]
    assert copy.read_bytes() == icon.read_bytes()


def fake_rpc(engine):
    assert os.getcwd() == str(Path.home().parent / "ws")
    assert "HIVE_SECRET_TEST" not in os.environ
    print("synthetic-credential", file=sys.stderr)
    thread = "workspace" if engine == "icarus" else "native-id"
    turn = 0
    for line in sys.stdin:
        req = json.loads(line)
        method, p = req["method"], req["params"]
        if "id" not in req:
            continue

        def reply(data):
            send({"id": req["id"], "result": data})

        def event(method, **extra):
            send(
                {
                    "method": method,
                    "params": {"threadId": thread, "turnId": str(turn), **extra},
                }
            )

        if method == "initialize":
            if (Path.home() / "malformed").exists():
                print("invalid synthetic-credential", flush=True)
                continue
            reply({"protocolVersion": 1, "userAgent": engine})
        elif method == "account/read":
            reply(
                {"requiresOpenaiAuth": (Path.home() / "auth").exists(), "account": None}
            )
        elif method == "account/rateLimits/read":
            assert engine == "codex"
            reply({"rateLimits": {"primary": {"windowDurationMins": 300, "usedPercent": 25,
                   "resetsAt": 2200000000}, "secret": "synthetic-credential"}})
        elif method == "model/list":
            reply({"data": [{"id": "local"}]})
        elif method == "thread/read":
            reply({"thread": {"id": thread, "cwd": os.getcwd()}})
        elif method in ("thread/start", "thread/resume"):
            assert p["cwd"] == os.getcwd()
            instructions = p.get("systemPrompt", p.get("developerInstructions"))
            assert "External Content and Secrets" in instructions
            assert ("discover_skills" in instructions) == (not (Path.home() / "features-off").exists())
            assert "attach_file" in instructions and "sandbox:" in instructions
            if engine == "icarus":
                assert Path(".daedalus/daedalus-" + p["branch"]).is_dir()
                sock = p["desktopMcpSocket"]
                event("icarus/catalog", tools=[])
            else:
                sock = sys.argv[3].split('"')[-2]
                if Path.home().joinpath("resumed").exists():
                    assert method == "thread/resume"
            if Path.home().name == "other":
                if engine == "codex":
                    assert p["approvalPolicy"] == "on-request" and p["sandbox"] == "read-only"
                else:
                    assert p["autoApprove"] is False
            check_tools(sock)
            reply(
                {
                    "cwd": os.getcwd(),
                    "thread": {"id": thread},
                    "sandbox": {"type": "readOnly" if p.get("sandbox") == "read-only" else "workspaceWrite"},
                }
            )
        elif method == "turn/start":
            turn += 1
            text = p["input"][0]["text"]
            reply({"turn": {"id": str(turn)}})
            if text.startswith("hang"):
                continue
            if text.startswith("die"):
                sys.exit(1)
            if Path.home().name == "other":
                for target, expected in [("stale", "decline"), (str(turn), "accept"), (str(turn), "decline")]:
                    send({"method": "item/commandExecution/requestApproval", "id": 321,
                          "params": {"threadId":thread,"turnId":target,"command":"pwd"}})
                    result = json.loads(sys.stdin.readline())
                    assert result["id"] == 321 and result["result"]["decision"] == expected
            check_tools(sock, True)
            if engine == "codex":
                send({"method": "account/rateLimits/updated", "params": {"rateLimits": {
                    "primary": {"windowDurationMins": 10080, "usedPercent": 100},
                    "secondary": {"windowDurationMins": 10, "usedPercent": -1}}}})
                event("thread/tokenUsage/updated", tokenUsage={"last": {
                    "totalTokens": 321, "cachedInputTokens": 21, "outputTokens": 20,
                    "inputTokens": 301}, "modelContextWindow": 4096})
                event("thread/tokenUsage/updated", tokenUsage={"last": {"totalTokens": -3}})
            else:
                event("icarus/stats", total_tokens=555, max_context_size=2048,
                      response_tokens=321, cache_read=21, iteration=2)
            event("item/agentMessage/delta", delta="wrong", turnId="0")
            event("item/agentMessage/delta", itemId="a", delta="Hello")
            event(
                "item/completed",
                item={"type": "agentMessage", "id": "a", "text": "Hello world"},
            )
            event("turn/completed", turn={"id": str(turn), "status": "completed"})
        elif method == "turn/steer":
            assert (
                p["expectedTurnId"] == str(turn) and p["input"][0]["text"] == "adjust"
            )
            reply({"turnId": str(turn)})
        elif method == "turn/interrupt":
            assert p["turnId"] == str(turn)
            reply({})
            event("turn/completed", turn={"id": str(turn), "status": "interrupted"})
        else:
            raise AssertionError(method)


def fake_kimi():
    home = Path(os.environ["KIMI_CODE_HOME"])
    instructions = (home / "agents/hivemind.md").read_text()
    assert "External Content and Secrets" in instructions
    assert "attach_file" in instructions and "sandbox:" in instructions
    sock = json.loads((home / "mcp.json").read_text())["mcpServers"]["hivemind"][
        "args"
    ][-1]
    check_tools(sock)
    state = {"id": "kimi-session", "activity": "idle", "cwd": os.getcwd()}
    turns = []

    class Handler(http.server.BaseHTTPRequestHandler):
        def handle_request(self):
            assert self.headers["Authorization"] == "Bearer synthetic-credential"
            path = self.path.split("?")[0].removeprefix("/api/v1")
            data = json.loads(
                self.rfile.read(int(self.headers.get("Content-Length", 0))) or "{}"
            )
            result = {}
            if path == "/meta":
                result = {"capabilities": {"prompt_submit_ack": True}}
            elif path == "/oauth/usage":
                result = {"kind": "ok", "quota": {"usages": {
                    "limit5h": {"usedRatio": 0.25, "resetAt": "2040-01-01T01:00:00.123+01:00"},
                    "limit7d": {"usedRatio": 0.5},
                    "monthCode": {"usedRatio": 0.75},
                    "monthTotal": {"usedRatio": 1.0},
                    "primary": {"usedRatio": "malformed"}, "token": "synthetic-credential"}}}
            elif path == "/models":
                result = {"items": [{"model": "local"}]}
            elif path == "/sessions":
                assert data["agent_config"]["profile"] == "hivemind"
                if Path.home().name == "other":
                    assert data["agent_config"]["permission_mode"] == "manual"
                result = state
            elif path == "/sessions/kimi-session":
                result = state
            elif path.endswith("/turns"):
                result = {"turns": turns}
            elif "/prompts/" in path:
                assert self.command == "PUT"
                state.update(activity="turn")
                result = {"submitted": True}
                if not data["content"][0]["text"].startswith("hang"):
                    check_tools(sock, True)
                    turns.append(
                        {
                            "ordinal": len(turns),
                            "status": "ended",
                            "usage": {"total_tokens": 3000},
                            "steps": [{"usage": {"input_other": 278, "input_cache_read": 21,
                                       "input_cache_creation": 2, "output": 20}}],
                            "items": [
                                {
                                    "item_id": "a",
                                    "type": "assistant_message",
                                    "text": "Hello world",
                                }
                            ],
                        }
                    )
                    state.update(activity="idle", last_turn_outcome="completed")
            elif path.endswith("/steer"):
                assert (
                    data["content"][0]["text"] == "adjust"
                    and data["prompt_id"] == "live"
                )
                result = {"submitted": True}
            elif path.endswith(":cancel"):
                state.update(activity="idle", last_turn_outcome="interrupted")
            elif path.endswith(":wait"):
                pending = []
                if Path.home().name == "other":
                    pending = [{"session_id":"kimi-session","interaction_id":"req-"+str(i),
                                "kind":"approval","request":{"tool_name":"shell","action":"pwd"}}
                               for i in range(2)]
                result = {"session": state, "pending_interactions": pending}
            elif "/interactions/" in path:
                assert data == {"kind":"approval","decision":"approved" if path.endswith("0") else "rejected"}
            body = json.dumps({"code": 0, "data": result}).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        do_GET = do_POST = do_PUT = handle_request

    server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
    send(
        {
            "origin": "http://127.0.0.1:" + str(server.server_port),
            "token": "synthetic-credential",
            "kimi_agent_protocol_version": "1.0.0",
        }
    )
    server.serve_forever()


def test(engine):
    with tempfile.TemporaryDirectory() as base:
        home, ws = Path(base) / "home", Path(base) / "ws"
        (home / ".local/bin").mkdir(parents=True)
        ws.mkdir()
        (home / ".local/bin" / engine).symlink_to(Path(__file__).resolve())
        profile = {"engine": engine, "model": "local", "effort": "", "features": {}}
        env = dict(
            PATH="/usr/bin:/bin",
            HOME=str(home),
            HIVEMIND_AGENT_NAME="Alice",
            HIVEMIND_AGENT_ID="abc",
            HIVEMIND_CLI=json.dumps(profile),
            HIVE_SECRET_TEST="synthetic-credential",
            HIVEMIND_VAULT_NAMES="demo_site",
        )
        for attempt in range(4):
            if attempt == 1:
                (home / "features-off").touch()
                profile["features"] = {
                    name: "off"
                    for name in [
                        "personal_memory",
                        "brain",
                        "skills",
                        "browser",
                        "web_search",
                        "secrets",
                    ]
                }
            if attempt == 2:
                (home / "features-off").unlink()
                profile["features"] = {"web_search": "auto"}
            if attempt == 3:
                profile["features"] = {"web_search": "hive"}
                profile["approval"] = {"codex":"on-request", "icarus":"ask", "kimi":"manual"}[engine]
                if engine == "codex":
                    profile["sandbox"] = "read-only"
                home = Path(base) / "other"
                (home / ".local/bin").mkdir(parents=True)
                (home / ".local/bin" / engine).symlink_to(Path(__file__).resolve())
                env.update(
                    HOME=str(home), HIVEMIND_AGENT_NAME="Bob", HIVEMIND_AGENT_ID="def"
                )
            env["HIVEMIND_CLI"] = json.dumps(profile)
            with subprocess.Popen(
                [sys.argv[1], str(ws)],
                env=env,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            ) as agent:

                def post(**kwargs):
                    agent.stdin.write(json.dumps(kwargs) + "\n")
                    agent.stdin.flush()

                def read():
                    line = agent.stdout.readline()
                    assert line, agent.stderr.read()
                    assert "synthetic-credential" not in line
                    return json.loads(line)

                try:
                    assert read()["ev"] == "background_state"
                    ready = read()
                    assert ready["ev"] == "ready" and ready["protocol"] == 2, ready
                    default = "hive" if engine == "icarus" else "native"
                    expected = [default, "off", default, "hive"][attempt]
                    assert ready["capabilities"]["features"]["web_search"] == expected
                    windows = ready["capabilities"]["usage"]["allowances"]
                    if engine == "icarus":
                        assert not windows
                    else:
                        assert windows[0]["label"] == "5h" and windows[0]["remaining"] == 75
                        if engine == "kimi":
                            assert windows[0]["reset_epoch"] == 2208988800, windows
                            assert [(w["label"], w["remaining"]) for w in windows] == [
                                ("5h", 75), ("Weekly", 50), ("Code/mo", 25), ("Monthly", 0)
                            ], windows
                    texts = (
                        ["test", "hang"]
                        + ([] if engine == "kimi" else ["die"])
                        + ["test"]
                    )
                    if attempt == 1:
                        texts = []
                    if attempt == 3:
                        texts = ["test"]
                    for i, text in enumerate(texts):
                        task = f"cli-{attempt}-{i}"
                        post(
                            op="task",
                            id=task,
                            cli=profile,
                            thread_id="tid",
                            text=text,
                            roster=[{"name": "Peer"}],
                        )
                        partial, attachments, stages = "", 0, []
                        usage = {}
                        requests = 0
                        while True:
                            f = read()
                            if f["ev"] == "approval" and f["detail"]:
                                assert f["task"] == task and "pwd" in f["detail"]
                                post(op="approval_reply", task="stale", id=f["id"], approved=True)
                                post(op="approval_reply", task=task, id=f["id"], approved=requests == 0)
                                requests += 1
                            if f["ev"] == "secret_req":
                                assert f["action"] == "request" and f["task"] == task and f["thread_id"] == "tid"
                                assert f["args"] == {"secret":"demo_site","method":"GET","path":"/posts"}
                                post(op="secret_resp", id=f["id"], ok=True, result={"status":"ok","body":"session-ok"})
                            if f["ev"] == "msg_send_req":
                                post(
                                    op="msg_send_resp",
                                    id=f["id"],
                                    ok=True,
                                    delivery_id="delivery-1",
                                )
                            if f["ev"] == "ack":
                                stages.append(f["stage"])
                                if f["stage"] == "started":
                                    post(op="cancel", task="stale")
                                    if text == "hang":
                                        post(
                                            op="steer",
                                            task="stale",
                                            id="expired",
                                            text="wrong",
                                        )
                                        post(
                                            op="steer",
                                            task=task,
                                            id="live",
                                            text="adjust",
                                        )
                            if f["ev"] == "steer_result":
                                assert f["accepted"] == (f["id"] == "live"), f
                                if f["accepted"]:
                                    post(op="cancel", task=task)
                            if f["ev"] == "delta":
                                partial += f["text"]
                            if f["ev"] == "attachment":
                                assert f["task"] == task and f["thread_id"] == "tid"
                                assert f["name"].endswith(".jpg")
                                attachments += 1
                            if f["ev"] == "usage":
                                assert f["task"] == task
                                usage = f["usage"]
                            if f["ev"] == "message":
                                break
                        assert f["task"] == task and f["thread_id"] == "tid", f
                        if text == "hang":
                            assert f["error_code"] == "cancelled", f
                        elif text == "die":
                            assert f["error_code"] == "outcome_unknown", f
                        else:
                            assert usage["response_tokens"] == 321 and usage["cached_tokens"] == 21, usage
                            assert "allowances" not in f["stats"]
                            if engine == "codex":
                                assert usage["allowances"] == [{"label": "Weekly", "remaining": 0, "reset_epoch": 0}]
                            if engine == "icarus":
                                assert usage["estimated"] and usage["total_tokens"] == 555
                            assert f[
                                "body"
                            ] == partial == "Hello world" and attachments == (
                                0 if attempt == 3 else 1
                            ), (f, partial)
                        assert requests == (2 if attempt == 3 else 0)
                        assert stages == ["received", "started"]
                    (home / "resumed").touch()
                    post(op="shutdown")
                    assert agent.wait(timeout=7) == 0
                    assert "synthetic-credential" not in agent.stderr.read()
                finally:
                    if agent.poll() is None:
                        agent.kill()
        if engine == "codex":
            for marker, code in (
                ("auth", "auth_required"),
                ("malformed", "protocol_error"),
            ):
                (home / marker).touch()
                result = subprocess.run(
                    [sys.argv[1], str(ws)],
                    env=env,
                    input="",
                    text=True,
                    capture_output=True,
                    timeout=10,
                )
                assert result.returncode == 2
                assert json.loads(result.stdout.splitlines()[-1])["code"] == code, (
                    result.stdout
                )
                assert "synthetic-credential" not in result.stdout + result.stderr
                (home / marker).unlink()


if __name__ == "__main__":
    name = Path(sys.argv[0]).name
    if name == "kimi":
        fake_kimi()
    elif name in ("codex", "icarus"):
        fake_rpc(name)
    else:
        test(sys.argv[2])
