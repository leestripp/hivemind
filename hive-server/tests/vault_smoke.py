#!/usr/bin/env python3
"""Loopback-only TLS fixture, real hub and a protocol-v2 worker double. Requires websockets."""
import base64
import fcntl
import json
import os
from pathlib import Path
import secrets
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from websockets.sync.client import connect

if "--isolated" not in sys.argv:
    os.execvp("unshare", ["unshare", "-Urmn", sys.executable, __file__, *sys.argv[1:], "--isolated"])
assert socket.if_nameindex() == [(1, "lo")] and os.getuid() == 0
hub = Path(sys.argv[1]).resolve()
# The isolated namespace has no external network. Assign a globally routable
# test address to lo so the real public-address guard remains enabled.
ip = "11.12.13.14"
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as control:
    fcntl.ioctl(control, 0x8914, struct.pack("16sH14x", b"lo", 0x1 | 0x8 | 0x40))
    fcntl.ioctl(control, 0x8916, struct.pack("16sH2x4s8x", b"lo:1", socket.AF_INET, socket.inet_aton(ip)))

site_key = secrets.token_hex(20)
posts = []
hits = []

class Site(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self):
        hits.append(self.path)
        assert self.headers.get("X-API-Key") == site_key
        assert self.headers.get("Host") == "news.example.test"
        data = self.rfile.read(int(self.headers.get("Content-Length",0)))
        if self.path == "/posts/redirect":
            self.send_response(302)
            self.send_header("Location","https://news.example.test/posts/other")
            self.end_headers()
            return
        if self.path == "/posts/media":
            assert b"multipart/form-data" in self.headers["Content-Type"].encode()
            assert b"fixture-video" in data
        elif self.command == "POST":
            posts.append(json.loads(data))
        elif self.command in ("PATCH", "PUT"):
            posts[0] = json.loads(data)
        elif self.command == "DELETE":
            posts.clear()
        body = json.dumps(posts).encode()
        if self.path == "/posts/download":
            body = b"binary" * 75000
        if self.path == "/posts/echo":
            body = site_key.encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    do_GET = do_POST = do_PUT = do_PATCH = do_DELETE = reply

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    hosts = root / "hosts"
    hosts.write_text(f"127.0.0.1 localhost\n{ip} news.example.test wrong.example.test\n")
    subprocess.run(["mount","--bind",hosts,"/etc/hosts"],check=True)
    cert = root / "cert.pem"
    priv = root / "cert.key"
    subprocess.run(["openssl","req","-x509","-newkey","rsa:2048","-nodes","-days","1",
                    "-subj","/CN=news.example.test","-addext","subjectAltName=DNS:news.example.test",
                    "-keyout",priv,"-out",cert],check=True,stderr=subprocess.DEVNULL)
    site = ThreadingHTTPServer((ip,443),Site)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert,priv)
    site.socket = ctx.wrap_socket(site.socket,server_side=True)
    threading.Thread(target=site.serve_forever,daemon=True).start()
    env = dict(HOME=tmp, PATH="/usr/bin:/bin", SSL_CERT_FILE=str(cert))
    master = "hm_" + secrets.token_hex(12).upper()
    subprocess.run([hub,"import-master-key"],env=env,input=master,text=True,check=True)
    key = subprocess.check_output([hub,"enroll-worker","rig"],env=env,text=True).splitlines()[1]
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def api(path,body=None,method=None,token=master):
        req = urllib.request.Request("http://127.0.0.1:8421/api/"+path,
              None if body is None else json.dumps(body).encode(),
              {"Authorization":"Bearer "+token,"Content-Type":"application/json"},method=method)
        with opener.open(req,timeout=6) as resp:
            result = resp.read()
            assert site_key.encode() not in result
            return json.loads(result)

    proc = subprocess.Popen([hub],env=env,cwd=root,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    try:
        for _ in range(100):
            try:
                if api("health"): break
            except OSError: time.sleep(.05)
        with connect("ws://127.0.0.1:8423/api/workers/channel",proxy=None) as ws:
            def send(**obj):
                ws.send(json.dumps(obj))

            def read(op):
                for _ in range(100):
                    raw=ws.recv(timeout=10)
                    assert site_key not in raw
                    f=json.loads(raw)
                    if f["op"] == op: return f
                raise AssertionError(op)

            send(op="hello",worker="rig",key=key,proto=2,versions=[2],caps={"cli_engines":["codex"]})
            read("welcome")
            aid=api("agents",dict(worker="rig",name="Editor",cli={"engine":"codex"}))["id"]
            read("agent_spawn")
            api("secrets",dict(name="blog",value=site_key))
            grant="agents/"+aid+"/secrets"
            nonadmin=api("keys",dict(name="reader",scopes="agent"))["key"]
            for path in ("secrets/audit",grant):
                try:
                    api(path,{"name":"blog"} if path==grant else None,token=nonadmin)
                    raise AssertionError("admin required")
                except urllib.error.HTTPError as e: assert e.code==403
            api(grant,{"name":"blog","granted":True})
            spawn=read("agent_spawn")
            assert site_key not in json.dumps(spawn)
            assert "HIVEMIND_VAULT_NAMES=blog" in spawn["secret_env"]
            send(op="agent_status",agent=aid,state="ready",capabilities={"profile":spawn["cli"]})
            policy={"host":"news.example.test","auth":"x-api-key",
                    "rules":[{"path":p,"methods":["GET","POST","PUT","PATCH","DELETE"]} for p in ("/posts","/posts/*")]}
            def save():
                api("secrets/blog/policy",{"policy":policy},"PUT")
            save()
            thread=api("threads",dict(agent_ids=[aid],reuse_dm=True))["id"]
            api("threads/"+thread+"/messages",{"body":"fixture"})
            task=read("task")["id"]
            def call(method="GET",path="/posts",action="request",identity=task,**kwargs):
                send(op="secret_req",agent=aid,id=secrets.token_hex(12),action=action,
                     thread_id=thread,task=identity,**({"args":dict(secret="blog",method=method,path=path,**kwargs)}
                     if action=="request" else kwargs))
                result=read("secret_resp")
                return result.get("result",result)
            assert not call(identity="cli-expired")["ok"]
            assert call(path="/other")["status"]=="denied"
            assert not hits
            created=call("POST",body={"title":"First"})
            assert created.get("http_status")==200,created.get("status")
            assert call()["body"][0]["title"]=="First"
            for method in ("PUT","PATCH"):
                assert call(method,"/posts/1",body={"title":method})["body"][0]["title"]==method
            assert call("DELETE","/posts/1")["body"]==[]
            assert call(path="/posts/redirect")["status"]=="redirect_blocked"
            assert "/posts/other" not in hits
            assert call(path="/posts/echo")["status"]=="response_blocked"
            assert call(action="upload",offset=0,data=base64.b64encode(b"fixture-video").decode())["ok"]
            assert call("POST","/posts/media",filename="a.mp4")["status"]=="ok"
            res=call(path="/posts/download",download=True)
            data=b""
            while len(data)<res["size"]:
                data+=base64.b64decode(call(action="download",offset=len(data))["data"])
            assert data==b"binary"*75000
            policy["host"]="wrong.example.test"
            save()
            before=len(hits)
            assert call()["status"]=="outcome_unknown" and len(hits)==before
            api(grant,{"name":"blog","granted":False})
            assert call()["status"]=="denied"
            assert len(api("secrets/audit")["entries"])>=10
            # A slow tool can still be running after Stop. Its grant is
            # immediately invalid, but the worker cannot take a new job yet.
            api("threads/"+thread+"/cancel",{})
            assert read("cancel")["task"]==task
            assert not call().get("ok",False)
            try:
                api("threads/"+thread+"/steer",dict(body="do not enqueue",task_id=task))
                raise AssertionError("Steer on a stopping task was accepted")
            except urllib.error.HTTPError as e:
                assert e.code==409
            mids=[api("threads/"+thread+"/messages",dict(body=value))["message_id"]
                  for value in ["first follow-up","second follow-up"]]
            assert len(api("deliveries?agent="+aid+"&state=queued")["deliveries"])==2
            send(op="task_result",task=task,agent=aid,thread_id=thread,body="suppressed",error="cancelled")
            # Revoking the grant above also deferred an agent refresh. A
            # subsequent wake must wait until the fresh supervisor is ready.
            assert read("result_ack")["task"]==task
            updated=read("agent_spawn")
            assert "HIVEMIND_VAULT_NAMES=blog" not in updated["secret_env"]
            assert len(api("deliveries?agent="+aid+"&state=queued")["deliveries"])==2
            send(op="agent_status",agent=aid,state="ready",capabilities={"profile":updated["cli"]})
            follow=read("task")
            assert "first follow-up" in follow["text"] and "second follow-up" in follow["text"]
            assert "do not enqueue" not in follow["text"]
            send(op="task_result",task=follow["id"],agent=aid,thread_id=thread,
                 body="",error=site_key,error_code="outcome_unknown")
            assert read("result_ack")["task"]==follow["id"]
            last=api("threads/"+thread+"/activity")["turns"][-1]
            assert last["done"] and last["source_message_ids"]==mids
            assert "Check what was completed" in last["notice"]
            messages=api("threads/"+thread+"/messages")["messages"]
            assert messages[-1]["sender_kind"]=="system" and last["notice"] in messages[-1]["body"]
            assert not any(m["body"]=="suppressed" for m in messages)
            print("Stop, rejected Steer, two queued Sends, suppressed late result and safe failure notice OK")
            print("TLS, hostname rejection, broker grants, metadata-only spawn, live task, CRUD, redirects, echo blocking, upload, chunked download and revocation OK")
    finally:
        proc.terminate()
        proc.wait(timeout=15)
        site.shutdown()
