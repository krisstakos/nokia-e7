#!/usr/bin/env python3
"""Minimal BitTorrent tracker for tests: HTTP (BEP 3/23) and UDP (BEP 15) on port 6969."""
import socket, struct, threading, time, random, sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit, unquote_to_bytes

peers = {}  # info_hash -> {(ip, port): last_seen}
lock = threading.Lock()

def bencode(v):
    if isinstance(v, int): return b"i%de" % v
    if isinstance(v, bytes): return b"%d:%s" % (len(v), v)
    if isinstance(v, str): return bencode(v.encode())
    if isinstance(v, list): return b"l" + b"".join(bencode(x) for x in v) + b"e"
    if isinstance(v, dict):
        return b"d" + b"".join(bencode(k) + bencode(v[k]) for k in sorted(v, key=lambda k: k.encode() if isinstance(k, str) else k)) + b"e"
    raise TypeError(v)

def announce(ih, ip, port, event):
    with lock:
        swarm = peers.setdefault(ih, {})
        if event == "stopped": swarm.pop((ip, port), None)
        else: swarm[(ip, port)] = time.time()
        others = [p for p in swarm if p != (ip, port)]
    log(f"announce {ih.hex()[:8]} from {ip}:{port} event={event or '-'} -> {len(others)} peers")
    return b"".join(socket.inet_aton(i) + struct.pack(">H", p) for i, p in others)

def log(m): print(m, flush=True)

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        u = urlsplit(self.path)
        q = {}
        for kv in u.query.split("&"):
            if "=" in kv:
                k, v = kv.split("=", 1)
                q[k] = unquote_to_bytes(v)
        ih = q.get("info_hash", b"")
        if u.path != "/announce" or len(ih) != 20:
            body = bencode({"failure reason": "bad request"})
        else:
            compact = announce(ih, self.client_address[0], int(q.get("port", b"0")), q.get("event", b"").decode())
            body = bencode({"interval": 30, "complete": 1, "incomplete": 1, "peers": compact})
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

def udp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("0.0.0.0", 6969))
    conns = set()
    while True:
        d, a = s.recvfrom(2048)
        if len(d) >= 16 and struct.unpack(">QI", d[:12]) == (0x41727101980, 0):
            cid = random.getrandbits(64); conns.add(cid)
            s.sendto(struct.pack(">IIQ", 0, struct.unpack(">I", d[12:16])[0], cid), a)
            log(f"udp connect from {a[0]}")
        elif len(d) >= 98 and struct.unpack(">I", d[8:12])[0] == 1:
            cid, _, tid = struct.unpack(">QII", d[:16])
            if cid not in conns: continue
            ih = d[16:36]; ev = struct.unpack(">I", d[80:84])[0]; port = struct.unpack(">H", d[96:98])[0]
            compact = announce(ih, a[0], port, {0: "", 1: "completed", 2: "started", 3: "stopped"}.get(ev, ""))
            s.sendto(struct.pack(">IIIII", 1, tid, 30, 1, 1) + compact, a)

threading.Thread(target=udp, daemon=True).start()
log("tracker on :6969 (http + udp)")
ThreadingHTTPServer(("0.0.0.0", 6969), H).serve_forever()
