"""Atrapa Google OAuth + Drive do testów (python3 tests/mock_google.py PORT)."""
import json
import os
import re
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 18999
files = {}      # id -> {meta, content, created}
sessions = {}
token_polls = [0]
lock = threading.Lock()
counter = [0]


def nid(prefix):
    counter[0] += 1
    return f"{prefix}{counter[0]:04d}"


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, obj=None, headers=None, raw=None):
        body = raw if raw is not None else (json.dumps(obj).encode() if obj is not None else b"")
        self.send_response(code)
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n else b""

    def authed(self):
        return self.headers.get("Authorization") == "Bearer ACCESS"

    def do_POST(self):
        u = urllib.parse.urlparse(self.path)
        b = self.body()
        if u.path == "/oauth/device/code":
            return self.send(200, {"device_code": "DC1", "user_code": "ABCD-EFGH",
                                   "verification_url": "https://www.google.com/device", "interval": 1, "expires_in": 60})
        if u.path == "/oauth/token":
            f = dict(urllib.parse.parse_qsl(b.decode()))
            if f.get("grant_type", "").endswith("device_code"):
                token_polls[0] += 1
                if token_polls[0] < 2:
                    return self.send(428, {"error": "authorization_pending"})
                return self.send(200, {"access_token": "ACCESS", "refresh_token": "REFRESH", "expires_in": 3600})
            if f.get("grant_type") == "refresh_token" and f.get("refresh_token") == "REFRESH":
                return self.send(200, {"access_token": "ACCESS", "expires_in": 3600})
            return self.send(400, {"error": "invalid_grant"})
        if u.path == "/test/dup":                     # test: zdublowanie pliku (jak po starych ponowieniach)
            src = dict(urllib.parse.parse_qsl(u.query)).get("id")
            with lock:
                f = files.get(src)
                if f:
                    files[nid("F")] = {"meta": dict(f["meta"]), "content": f["content"], "created": f["created"] - 1}
            return self.send(200 if f else 404, {})
        if not self.authed():
            return self.send(401, {"error": "unauthorized"})
        if u.path == "/drive/v3/files":
            meta = json.loads(b)
            fid = nid("F")
            with lock:
                files[fid] = {"meta": meta, "content": b"", "created": time.time()}
            return self.send(200, {"id": fid})
        if u.path == "/upload/drive/v3/files":
            sid = nid("S")
            sessions[sid] = {"meta": json.loads(b), "data": b"",
                             "size": int(self.headers.get("X-Upload-Content-Length") or 0)}
            return self.send(200, {}, {"Location": f"http://127.0.0.1:{PORT}/upload/session/{sid}"})
        self.send(404, {})

    def do_PUT(self):
        """Wysyłanie kawałkami (Content-Range), 308 + Range, zapytanie o stan "bytes */N".
        MOCK_DROP=1 - pierwszy kawałek każdej sesji "zrywa" połączenie po połowie."""
        m = re.match(r"/upload/session/(\w+)", self.path)
        if not m or not self.authed() or m.group(1) not in sessions:
            return self.send(404, {})
        sess = sessions[m.group(1)]
        data = self.body()
        cr = self.headers.get("Content-Range", "")
        if cr.startswith("bytes */"):
            got = len(sess["data"])
            if sess.get("done"):
                return self.send(200, {"id": sess["done"]})
            return self.send(308, None, {"Range": f"bytes=0-{got - 1}"} if got else {})
        mm = re.match(r"bytes (\d+)-(\d+)/(\d+)", cr)
        start = int(mm.group(1)) if mm else 0
        if start != len(sess["data"]):
            return self.send(400, {"error": {"message": "bad offset"}})
        if os.environ.get("MOCK_DROP") and not sess.get("dropped") and len(data) > 1024:
            sess["dropped"] = True
            sess["data"] += data[: (len(data) // 2) & ~0xFFF]
            self.close_connection = True
            return                                         # brak odpowiedzi = zerwane połączenie
        sess["data"] += data
        if len(sess["data"]) < sess["size"]:
            return self.send(308, None, {"Range": f"bytes=0-{len(sess['data']) - 1}"})
        fid = nid("F")
        time.sleep(0.01)
        with lock:
            files[fid] = {"meta": sess["meta"], "content": sess["data"], "created": time.time()}
        sess["done"] = fid
        self.send(200, {"id": fid})

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        qs = dict(urllib.parse.parse_qsl(u.query))
        if u.path.startswith("/steamstore/api/appdetails"):
            a = qs.get("appids", "")
            if a == "1245620":
                return self.send(200, {a: {"success": True, "data": {"name": "ELDEN RING"}}})
            return self.send(200, {a: {"success": False}})
        if not self.authed():
            return self.send(401, {})
        if u.path == "/drive/v3/about":
            return self.send(200, {"storageQuota": {"limit": "16106127360", "usage": "5368709120"}})
        m = re.match(r"/drive/v3/files/(\w+)$", u.path)
        if m:
            f = files.get(m.group(1))
            if not f:
                return self.send(404, {})
            if qs.get("alt") == "media":
                return self.send(200, raw=f["content"])
            return self.send(200, {"id": m.group(1), "trashed": False})
        if u.path == "/drive/v3/files":
            q = qs.get("q", "")
            out = []
            with lock:
                items = sorted(files.items(), key=lambda kv: -kv[1]["created"])
            for fid, f in items:
                meta = f["meta"]
                nm = re.search(r"name='([^']*)'", q)
                if nm and "mimeType" in q:
                    if meta.get("name") == nm.group(1) and meta.get("mimeType", "").endswith("folder"):
                        out.append({"id": fid})
                    continue
                if meta.get("mimeType", "").endswith("folder"):
                    continue
                item = {"id": fid, "name": meta["name"], "size": str(len(f["content"])),
                        "createdTime": time.strftime("%Y-%m-%dT%H:%M:%S.000Z", time.gmtime(f["created"])),
                        "description": meta.get("description", ""), "appProperties": meta.get("appProperties") or {}}
                idm = re.search(r"key='id' and value='([^']*)'", q)
                if idm:
                    if (meta.get("appProperties") or {}).get("id") == idm.group(1):
                        out.append(item)
                elif "in parents" in q:
                    out.append(item)
            return self.send(200, {"files": out})
        self.send(404, {})

    def do_DELETE(self):
        m = re.match(r"/drive/v3/files/(\w+)$", self.path)
        if m and self.authed() and files.pop(m.group(1), None):
            return self.send(204)
        self.send(404, {})


ThreadingHTTPServer(("127.0.0.1", PORT), H).serve_forever()
