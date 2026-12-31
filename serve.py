#!/usr/bin/env python3
"""Root exploit & PKG transfer server for PS4-Jailbreak (#Get Smackd).

Usage: python3 serve.py [port]   (default 8080)

Never exposes directory listings. Serves:
  GET /                 Exploit page (auto-starts GoldHEN)
  GET /goldhen.bin      GoldHEN payload
  GET /rpc_worker.js    Exploit worker
  GET /pkgs             Download page for .pkg files in ./pkgs/
  GET /pkgs/<file.pkg>  Direct .pkg download for PS4 / USB transfer
  GET /logs             Live exploit log viewer
  GET /logs/data        JSON snapshot for /logs
  POST /result          Beacon sink
  POST /clear           Clears results.log
"""
import datetime
import html
import http.server
import json
import os
import pathlib
import re
import socketserver
import sys
import threading
import urllib.parse

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8080
HERE = pathlib.Path(__file__).resolve().parent
os.chdir(HERE)
RESULTS = HERE / "results.log"
PKGS_DIR = HERE / "pkgs"
LOCK = threading.Lock()


def stamp():
    return datetime.datetime.now().isoformat(timespec="seconds")


def append(text):
    with LOCK:
        try:
            with open(RESULTS, "a", encoding="utf-8") as f:
                f.write(text)
                f.flush()
        except Exception:
            pass


def read_tail(limit):
    try:
        size = os.path.getsize(RESULTS)
        with open(RESULTS, "rb") as f:
            if size > limit:
                f.seek(size - limit)
            return f.read().decode("utf-8", "replace")
    except OSError:
        return ""


def plain_event(body):
    lines = [l.strip() for l in body.splitlines() if l.strip()]
    if not lines or not lines[0].startswith("KEX14 "):
        return None
    line = lines[0]
    if line.startswith("KEX14 DONE"):
        return ("ok", "SUCCESS. GoldHEN is loaded.")
    if line.startswith("KEX14 STOP"):
        return ("problem", "A try stopped before it finished. Detail: " + line[6:140])
    if line.startswith("KEX14 JS-ERR"):
        return ("problem", "Page error: " + line[12:220].strip())
    if line.startswith("KEX14 RETRY"):
        return ("info", "A try stopped at the last step.")
    if line.startswith("KEX14 PAGEHIDE"):
        return ("info", "Page closed or reloaded.")
    return None


def simple_messages(limit=60):
    txt = read_tail(400000)
    out = []
    for b in re.split(r"\n===== ", "\n" + txt):
        m = re.match(r"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d)\s+RESULT\s+.*?=====\s*\n(.*)", b, re.S)
        if not m:
            continue
        ev = plain_event(m.group(2))
        if ev:
            out.append({"time": m.group(1), "level": ev[0], "text": ev[1]})
    return out[-limit:]


LOGS_PAGE = r"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Smackd PS4 Exploit - Logs</title>
<style>
body{margin:0;background:#000;color:#eee;font:16px/1.5 "Segoe UI",Arial,sans-serif;padding:24px 14px}
.wrap{max-width:680px;margin:0 auto}h1{font-size:20px;margin:0 0 12px}h1 span{color:#3ea6ff}
.row{padding:10px 2px;border-bottom:1px solid #1c1c1c}.t{color:#777;font-size:12px;margin-right:8px}
.ok{color:#7fe0a8}.problem{color:#ff8a9b}.info{color:#ccc}
button{margin:14px 0;padding:10px 16px;background:#1b1b1b;color:#fff;border:1px solid #333;border-radius:6px;font:inherit}
.empty{color:#888}
</style></head><body><div class="wrap">
<h1>Smackd <span>PS4 Exploit</span> - Logs</h1>
<div id="list" class="empty">Loading...</div>
<button id="copy" type="button">Copy last problem</button>
<script>
var lastProblem="";
function esc(s){return String(s).replace(/[&<>]/g,function(c){return {"&":"&amp;","<":"&lt;",">":"&gt;"}[c];});}
function load(){fetch("/logs/data?t="+Date.now()).then(function(r){return r.json();}).then(function(d){
 var m=d.messages||[];var el=document.getElementById("list");
 if(!m.length){el.innerHTML='<div class="empty">No messages yet. Load the exploit page on the PS4 and it will show here.</div>';return;}
 var h="";for(var i=0;i<m.length;i++){var x=m[i];if(x.level==="problem")lastProblem=x.text;h+='<div class="row '+esc(x.level)+'"><span class="t">'+esc((x.time||"").slice(11,19))+'</span>'+esc(x.text)+'</div>';}
 el.innerHTML=h;}).catch(function(){document.getElementById("list").textContent="Can not reach the host.";});}
document.getElementById("copy").onclick=function(){var t=lastProblem||"No problem message yet.";try{navigator.clipboard.writeText(t);}catch(e){}this.textContent="Copied: "+t.slice(0,60);};
load();setInterval(load,2000);
</script></div></body></html>"""


def render_pkgs_page():
    files = sorted(PKGS_DIR.glob("*.pkg")) if PKGS_DIR.is_dir() else []
    rows = []
    for f in files:
        size_mb = f.stat().st_size / (1024 * 1024)
        name = html.escape(f.name)
        rows.append(f'<li><a href="/pkgs/{urllib.parse.quote(f.name)}">{name}</a> <span>({size_mb:.1f} MB)</span></li>')
    body = "\n".join(rows) if rows else '<li class="empty">No .pkg files in pkgs/ yet. Build ALLPS4GAMES and PkgCenter first.</li>'
    return f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>#Get Smackd — PS4 PKGs</title>
<style>
body{{margin:0;background:#000;color:#fff;font:16px/1.5 "Segoe UI",system-ui,Arial,sans-serif;padding:36px 16px}}
.wrap{{max-width:680px;margin:0 auto}}
h1{{margin:0 0 8px;font-size:24px}} h1 span{{color:#3ea6ff}}
p{{color:#9aaec7;margin:0 0 20px}}
ul{{list-style:none;padding:0;margin:0;border-top:1px solid #1b3150}}
li{{padding:14px 4px;border-bottom:1px solid #1b3150;display:flex;justify-content:space-between;align-items:center}}
a{{color:#3ea6ff;text-decoration:none;font-weight:700}} a:hover{{text-decoration:underline}}
span{{color:#9aaec7;font-size:13px}} .empty{{color:#9aaec7}}
</style></head><body><div class="wrap">
<h1>#Get <span>Smackd</span> — PKGs</h1>
<p>Copy these .pkg files to a FAT32/exFAT USB drive or install via GoldHEN Package Installer.</p>
<ul>{body}</ul></div></body></html>"""


class Handler(http.server.BaseHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate")
        self.send_header("Pragma", "no-cache")
        self.send_header("Expires", "0")
        super().end_headers()

    def send_bytes(self, code, data, ctype):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        try:
            self.wfile.write(data)
        except Exception:
            pass

    def send_file(self, path: pathlib.Path, ctype):
        if not path.is_file():
            self.send_error(404, "Not found")
            return
        self.send_bytes(200, path.read_bytes(), ctype)

    def do_POST(self):
        try:
            n = int(self.headers.get("Content-Length", 0) or 0)
        except ValueError:
            n = 0
        body = self.rfile.read(n).decode("utf-8", "replace") if n else ""
        path = urllib.parse.urlparse(self.path).path
        if path.startswith("/clear"):
            with LOCK:
                RESULTS.write_text("", encoding="utf-8")
            self.send_bytes(200, b'{"ok": true}', "application/json; charset=utf-8")
            return
        if path.startswith("/result"):
            append(f"\n===== {stamp()}  RESULT  from {self.client_address[0]}  path={path} =====\n{body}\n")
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()

    def do_GET(self):
        path = urllib.parse.urlparse(self.path).path
        if path in ("/", "/index.html", "/PS4%20Jailbreak", "/PS4%20Jailbreak/", "/PS4%20Jailbreak/index.html"):
            self.send_file(HERE / "index.html", "text/html; charset=utf-8")
            return
        if path in ("/goldhen.bin", "/PS4%20Jailbreak/goldhen.bin"):
            self.send_file(HERE / "goldhen.bin", "application/octet-stream")
            return
        if path in ("/rpc_worker.js", "/PS4%20Jailbreak/rpc_worker.js"):
            self.send_file(HERE / "rpc_worker.js", "text/javascript; charset=utf-8")
            return
        if path in ("/f.ttf", "/PS4%20Jailbreak/f.ttf"):
            self.send_file(HERE / "f.ttf", "font/ttf")
            return
        if path in ("/pkgs", "/pkgs/"):
            self.send_bytes(200, render_pkgs_page().encode("utf-8"), "text/html; charset=utf-8")
            return
        if path.startswith("/pkgs/"):
            name = os.path.basename(urllib.parse.unquote(path))
            target = (PKGS_DIR / name).resolve()
            if PKGS_DIR.is_dir() and target.parent == PKGS_DIR.resolve() and target.is_file():
                self.send_file(target, "application/octet-stream")
                return
            self.send_error(404, "PKG not found")
            return
        if path.startswith("/logs/data"):
            data = {"time": stamp(), "messages": simple_messages(60), "results": read_tail(60000)}
            self.send_bytes(200, json.dumps(data).encode("utf-8"), "application/json; charset=utf-8")
            return
        if path in ("/logs", "/logs/"):
            ps_serve = (HERE / "PS4 Jailbreak" / "serve.py")
            if ps_serve.is_file():
                # Reuse LOGS_PAGE if present.
                ns = {}
                src = ps_serve.read_text(encoding="utf-8")
                m = re.search(r'LOGS_PAGE = r"""(.*?)"""', src, re.S)
                if m:
                    self.send_bytes(200, m.group(1).encode("utf-8"), "text/html; charset=utf-8")
                    return
            self.send_bytes(200, LOGS_PAGE.encode("utf-8"), "text/html; charset=utf-8")
            return
        self.send_error(404, "Not found")

    def log_message(self, fmt, *args):
        line = f"{stamp()} {self.client_address[0]} {fmt % args}\n"
        append(line)
        sys.stdout.write(line)
        sys.stdout.flush()


class ReusableTCPServer(socketserver.ThreadingMixIn, socketserver.TCPServer):
    allow_reuse_address = True


if __name__ == "__main__":
    with ReusableTCPServer(("0.0.0.0", PORT), Handler) as httpd:
        print(f"Serving PS4 Exploit directly on http://0.0.0.0:{PORT}/")
        sys.stdout.flush()
        httpd.serve_forever()
