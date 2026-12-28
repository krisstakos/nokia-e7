#!/usr/bin/env python3
"""HTTPS -> HTTP proxy for S60Maps on old Symbian phones (and EKA2L1).

The E7's TLS stack can't talk to modern servers, so S60Maps sends
    GET /proxy?url=<url-encoded https URL>
over plain HTTP and expects the upstream body back. This is the same protocol
as the author's public proxy, so it's selected in S60Maps by its
"HTTPS proxy URL" setting (or at build time: make s60maps S60MAPS_PROXY=...).

- Only hosts in ALLOWED_HOSTS are fetched (not an open proxy).
- Tile images are cached on disk (CACHE_DIR) to go easy on the tile servers;
  OSM's tile usage policy wants caching and an identifying User-Agent.
- POST /proxy?url=... forwards the request body, only to POST_HOSTS
  (beaconDB geolocation: the phone sends nearby Wi-Fi BSSIDs + cell ids).
- Stdlib only.
"""
import hashlib, os, sys, time, urllib.error, urllib.parse, urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(os.environ.get("PORT", "8088"))
CACHE_DIR = os.environ.get("CACHE_DIR", "/cache")
CACHE_TTL = int(os.environ.get("CACHE_TTL", str(7 * 24 * 3600)))  # tiles: 7 days
USER_AGENT = os.environ.get("USER_AGENT", "S60Maps-tileproxy/1.0 (personal Symbian proxy)")
ALLOWED_HOSTS = set(os.environ.get("ALLOWED_HOSTS", " ".join([
    # tile layers
    "tile.openstreetmap.org", "a.tile.openstreetmap.fr", "tile.opentopomap.org",
    "backup.opentopomap.org", "tile.thunderforest.com", "tileserver.memomaps.de",
    "server.arcgisonline.com", "clarity.maptiles.arcgis.com",
    # search, routing, update check
    "nominatim.openstreetmap.org", "api.heigit.org", "api.openrouteservice.org", "api.github.com",
    # public transport: live arrival times (GTFS-realtime, see tools/transit)
    "gtfs.sofiatraffic.bg",
    # network (Wi-Fi/cell) geolocation
    "api.beacondb.net",
])).split())
# hosts that may receive a POST body (never cached)
POST_HOSTS = set(os.environ.get("POST_HOSTS", "api.beacondb.net").split())
MAX_POST = 16 * 1024
CACHEABLE_TYPES = ("image/",)


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, file=sys.stderr, flush=True)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "tileproxy/1.0"

    def log_message(self, fmt, *args):  # quiet default access log; we log our own
        pass

    def send(self, code, body=b"", ctype="text/plain", extra=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def do_HEAD(self):
        self.do_GET()

    def do_POST(self):
        self.do_GET(post=True)

    def do_GET(self, post=False):
        u = urllib.parse.urlsplit(self.path)
        if u.path == "/health":
            return self.send(200, b"ok\n")
        if u.path != "/proxy":
            return self.send(404, b"use /proxy?url=https://...\n")
        target = urllib.parse.parse_qs(u.query).get("url", [""])[0]
        t = urllib.parse.urlsplit(target)
        if t.scheme not in ("http", "https") or t.hostname not in ALLOWED_HOSTS:
            log("DENY", target)
            return self.send(403, b"host not allowed\n")
        data = None
        if post:
            n = int(self.headers.get("Content-Length") or 0)
            if t.hostname not in POST_HOSTS or not 0 < n <= MAX_POST:
                log("DENY POST", target, n)
                return self.send(403, b"POST not allowed\n")
            data = self.rfile.read(n)

        key = hashlib.sha1(target.encode()).hexdigest()
        path = os.path.join(CACHE_DIR, key[:2], key)
        if not post and os.path.exists(path) and time.time() - os.path.getmtime(path) < CACHE_TTL:
            with open(path, "rb") as f:
                ctype, _, body = f.read().partition(b"\n")
            log("HIT ", target)
            return self.send(200, body, ctype.decode(), {"X-Cache": "HIT"})

        # forward the request, keeping only harmless client headers
        hdrs = {"User-Agent": USER_AGENT}
        for h in ("Accept", "Accept-Language", "Content-Type"):
            if self.headers.get(h):
                hdrs[h] = self.headers[h]
        try:
            with urllib.request.urlopen(urllib.request.Request(target, data=data, headers=hdrs), timeout=20) as r:
                body, code = r.read(), r.status
                ctype = r.headers.get("Content-Type", "application/octet-stream")
        except urllib.error.HTTPError as e:
            body, code = e.read(), e.code
            ctype = e.headers.get("Content-Type", "text/plain")
        except Exception as e:  # DNS, timeout, TLS...
            log("FAIL", target, repr(e))
            return self.send(502, f"upstream error: {e}\n".encode())

        log(f"{code} ", "POST" if post else "", target, f"{len(body)}B")
        if not post and code == 200 and ctype.startswith(CACHEABLE_TYPES):
            os.makedirs(os.path.dirname(path), exist_ok=True)
            tmp = path + ".tmp"
            with open(tmp, "wb") as f:
                f.write(ctype.encode() + b"\n" + body)
            os.replace(tmp, path)
        self.send(code, body, ctype, {"X-Cache": "MISS"})


if __name__ == "__main__":
    os.makedirs(CACHE_DIR, exist_ok=True)
    log(f"tileproxy on :{PORT}, cache {CACHE_DIR}, {len(ALLOWED_HOSTS)} allowed hosts")
    ThreadingHTTPServer(("", PORT), Handler).serve_forever()
