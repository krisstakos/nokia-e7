#!/usr/bin/env python3
"""
Build an S60Maps public transport file (.trn) from GTFS timetables and
OpenStreetMap stops, for offline use on the phone: stops on the map, their
lines and next departures, and journey planning (transit + walking).

    pip install osmium                     # only needed for --osm
    python3 extract_transit.py bulgaria    # preset: Sofia GTFS + OSM stops
    python3 extract_transit.py --gtfs feed.zip --rt https://.../vehicle-positions \\
        --osm germany -o germany.trn

Copy the .trn file(s) to the phone's transit folder (Settings, default
E:\\data\\S60Maps\\transit\\). Timetables change: re-run it about once a
month (the phone warns when the file runs out of dates).

The phone downloads nothing but live times: while a stop is open on screen
and when it plans a journey (GTFS-realtime, the --rt URL of the feed:
vehicle positions, ~70 KB for Sofia, or trip updates, ~1 MB).

Stops of cities without an open timetable come from OSM (--osm, a Geofabrik
region id or .osm.pbf): they show their line numbers but no departures.

File format (little endian). Strings are references: byte offset into the
string blob, where each string is u8 length + UTF-8 bytes (offset 0 = "").
    header   "TRN1" u16 version u16 header_size
             i32 min_lat i32 min_lon i32 max_lat i32 max_lon (1e-5 degrees)
             u32 base_day (days since 1970-01-01 of service day 0)
             u16 day_count u16 service_bytes
             then SECTIONS x (u32 offset, u32 count), in this order:
    strings  blob (count = bytes)
    feeds    str name, str realtime_url                                 8 B
    services day bitsets, service_bytes each (bit d: runs on base_day + d)
    routes   str short, str long, u8 kind, u8 r,g,b, u8 text r,g,b, u8 0 16 B
    stops    i32 lat, i32 lon, str name, str code, str gtfs_id,
             u16 group, u8 kinds, u8 feed (255: OSM only), u32 sp_start,
             u16 sp_count, u16 fp_count, u32 fp_start, str lines         40 B
             group: index of the stop drawn for this one (metro platforms
             share their station's); kinds: bit per KIND below
    patterns u16 route, u16 stop_count, str headsign, u32 ps_start,
             u32 trip_start, u16 trip_count, u16 0, u32 time_start       24 B
             trips of a pattern share the stop sequence; sorted by start
    pstops   u16 stop                                                     2 B
    trips    u16 service, u16 pattern, str gtfs_trip_id                   8 B
    times    u16 minutes after midnight of the service day (may be > 1440),
             trip t of the pattern at stop i: time_start + t*stop_count + i
    stoppat  u16 pattern, u16 index in the pattern (stops' sp_start/count)
    walks    u16 stop, u16 seconds (stops' fp_start/count; within WALK_MAX)
    tripidx  u32 trip, sorted by gtfs_trip_id (realtime lookups)
    version 2 adds (older readers ignore them):
    shapepts i32 lat, i32 lon: the lines' paths (GTFS shapes, simplified)  8 B
    psshape  u32 per pstops entry: the shapepts point at that stop; the path
             from stop i to i+1 of a pattern is psshape[i] .. psshape[i+1]
             (0xFFFFFFFF: no shape, a straight line)
"""

import argparse
import csv
import datetime as dt
import io
import json
import math
import os
import struct
import sys
import urllib.request
import zipfile

KINDS = ["bus", "trolleybus", "tram", "metro", "train", "other"]
K_BUS, K_TROLLEY, K_TRAM, K_METRO, K_TRAIN, K_OTHER = range(6)
GTFS_KIND = {0: K_TRAM, 1: K_METRO, 2: K_TRAIN, 3: K_BUS, 11: K_TROLLEY,
             100: K_TRAIN, 400: K_METRO, 700: K_BUS, 800: K_TROLLEY, 900: K_TRAM}
DEFAULT_COLOR = {K_BUS: "BE1E2D", K_TROLLEY: "27AAE1", K_TRAM: "F7941D",
                 K_METRO: "0072BC", K_TRAIN: "5C6670", K_OTHER: "5C6670"}

WALK_MAX = 400       # metres: transfers between stops up to this far
WALK_SPEED = 1.2     # m/s, with DETOUR for the straight line
DETOUR = 1.25
OSM_DEDUP = 60       # metres: OSM stops this close to a timetable stop are dropped
SHAPE_TOL = 3        # metres: shape simplification
SHAPE_SNAP = 150     # metres: a stop further from its line's shape: straight line
MAX_DAYS = 400

PRESETS = {
    "bulgaria": {
        "gtfs": [("Sofia", "https://gtfs.sofiatraffic.bg/api/v1/static",
                  "https://gtfs.sofiatraffic.bg/api/v1/vehicle-positions")],
        "osm": "bulgaria",
    },
}

UA = {"User-Agent": "S60Maps-transit-extract/1.0"}


# --- helpers ---------------------------------------------------------------

def download(url, cache, name=None, fresh=False):
    os.makedirs(cache, exist_ok=True)
    path = os.path.join(cache, name or url.rsplit("/", 1)[1])
    if fresh or not os.path.exists(path):
        print(f"downloading {url}")
        tmp = path + ".part"
        with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=300) as r, \
                open(tmp, "wb") as f:
            while True:
                chunk = r.read(1 << 20)
                if not chunk:
                    break
                f.write(chunk)
        os.replace(tmp, path)
    return path


def geofabrik_url(region):
    idx = json.load(urllib.request.urlopen(urllib.request.Request(
        "https://download.geofabrik.de/index-v1-nogeom.json", headers=UA), timeout=60))
    for feat in idx["features"]:
        p = feat["properties"]
        if p["id"] == region:
            return p["urls"]["pbf"]
    sys.exit(f"unknown Geofabrik region '{region}'")


def e5(x):
    return int(round(float(x) * 1e5))


def dist_m(a, b):  # a, b: (lat_e5, lon_e5)
    k = math.cos(math.radians(a[0] / 1e5))
    return math.hypot((a[0] - b[0]) * 1.11195, (a[1] - b[1]) * 1.11195 * k)


def nice_name(s):
    """'БУЛ. К. ВЕЛИЧКОВ' -> 'Бул. К. Величков' (feeds in capitals)."""
    s = s.strip()
    letters = [c for c in s if c.isalpha()]
    if not letters or any(c.islower() for c in letters):
        return s
    out, start = [], True
    for c in s:
        out.append(c.upper() if start else c.lower())
        start = not c.isalnum()
    return "".join(out)


def gtfs_minutes(t):
    h, m, s = (int(x) for x in t.strip().split(":"))
    return h * 60 + m + (1 if s >= 30 else 0)


def _xy(p, c):  # e5 point -> metres (local, c = cos(latitude))
    return (p[1] * 1.11319 * c, p[0] * 1.11319)


def _simplify(pts, xy, tol):  # Douglas-Peucker, keeps both ends
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        if b <= a + 1:
            continue
        ax, ay = xy[a]
        bx, by = xy[b]
        dx, dy = bx - ax, by - ay
        ll = dx * dx + dy * dy
        best, bi = -1, -1
        for i in range(a + 1, b):
            px, py = xy[i]
            if ll:
                t = max(0, min(1, ((px - ax) * dx + (py - ay) * dy) / ll))
                qx, qy = ax + t * dx - px, ay + t * dy - py
            else:
                qx, qy = ax - px, ay - py
            d = qx * qx + qy * qy
            if d > best:
                best, bi = d, i
        if best > tol * tol:
            keep[bi] = True
            stack += [(a, bi), (bi, b)]
    return [p for p, k in zip(pts, keep) if k]


def shape_pieces(stop_pts, shape):
    """The line's path between consecutive stops: a point list per stop pair
    (from the stop to the next one), straight where the shape doesn't fit."""
    if not shape or len(shape) < 2:
        return None
    pts = [(la, lo) for _, la, lo in shape]
    c = math.cos(math.radians(pts[0][0] / 1e5))
    xy = [_xy(p, c) for p in pts]
    seg = [math.hypot(xy[i + 1][0] - xy[i][0], xy[i + 1][1] - xy[i][1]) for i in range(len(pts) - 1)]
    pos = []  # (segment, distance) of each stop, in order along the shape
    prev = 0
    for k, sp in enumerate(stop_pts):
        sx, sy = _xy(sp, c)
        lim = 4000 if k == 0 else 1500 + 3 * dist_m(stop_pts[k - 1], sp)
        best, bi, along, i = 1e18, prev, 0.0, prev
        while i < len(seg):
            (ax, ay), (bx, by) = xy[i], xy[i + 1]
            dx, dy = bx - ax, by - ay
            ll = dx * dx + dy * dy
            t = max(0, min(1, ((sx - ax) * dx + (sy - ay) * dy) / ll)) if ll else 0
            d = math.hypot(ax + t * dx - sx, ay + t * dy - sy)
            if d < best:
                best, bi = d, i
            along += seg[i]
            if along > lim and best < SHAPE_SNAP:
                break
            i += 1
        pos.append((bi, best))
        prev = bi
    pieces = []
    for k in range(len(stop_pts) - 1):
        (ia, da), (ib, db) = pos[k], pos[k + 1]
        piece = [stop_pts[k]]
        if da <= SHAPE_SNAP and db <= SHAPE_SNAP and ib >= ia:
            piece += pts[ia + 1:ib + 1]
        piece.append(stop_pts[k + 1])
        if len(piece) > 2:
            piece = _simplify(piece, [_xy(p, c) for p in piece], SHAPE_TOL)
        pieces.append(piece)
    return pieces


class Strings:
    def __init__(self):
        self.blob = bytearray(b"\0")  # offset 0: empty string
        self.ids = {"": 0}

    def __call__(self, s):
        s = s or ""
        if s not in self.ids:
            b = s.encode("utf-8")[:255]
            while True:  # don't cut a character in half
                try:
                    b.decode("utf-8")
                    break
                except UnicodeDecodeError:
                    b = b[:-1]
            self.ids[s] = len(self.blob)
            self.blob += bytes([len(b)]) + b
        return self.ids[s]


# --- GTFS --------------------------------------------------------------------

class Feed:
    def __init__(self, name, path, rt):
        self.name, self.rt = name, rt
        z = zipfile.ZipFile(path)
        names = set(z.namelist())

        def rows(n):
            if n not in names:
                return []
            return csv.DictReader(io.TextIOWrapper(z.open(n), "utf-8-sig"))

        self.stops = {r["stop_id"]: r for r in rows("stops.txt")}
        self.routes = {r["route_id"]: r for r in rows("routes.txt")}
        self.trips = {r["trip_id"]: r for r in rows("trips.txt")}
        self.calendar = list(rows("calendar.txt"))
        self.calendar_dates = list(rows("calendar_dates.txt"))
        self.shapes = {}
        for r in rows("shapes.txt"):
            self.shapes.setdefault(r["shape_id"], []).append(
                (int(r["shape_pt_sequence"]), e5(r["shape_pt_lat"]), e5(r["shape_pt_lon"])))
        for pts in self.shapes.values():
            pts.sort()
        self.stop_times = {}
        n = 0
        for r in rows("stop_times.txt"):
            t = r["departure_time"] or r["arrival_time"]
            if not t:
                continue  # untimed stop (interpolated): skipped
            self.stop_times.setdefault(r["trip_id"], []).append(
                (int(r["stop_sequence"]), r["stop_id"], gtfs_minutes(t)))
            n += 1
        print(f"  {name}: {len(self.stops)} stops, {len(self.routes)} routes, "
              f"{len(self.trips)} trips, {n} stop times")

    def service_days(self):
        """service_id -> set of dates"""
        days = {}
        for c in self.calendar:
            d = dt.datetime.strptime(c["start_date"], "%Y%m%d").date()
            end = dt.datetime.strptime(c["end_date"], "%Y%m%d").date()
            wd = [c[k] == "1" for k in ("monday", "tuesday", "wednesday", "thursday",
                                       "friday", "saturday", "sunday")]
            s = days.setdefault(c["service_id"], set())
            while d <= end:
                if wd[d.weekday()]:
                    s.add(d)
                d += dt.timedelta(days=1)
        for c in self.calendar_dates:
            d = dt.datetime.strptime(c["date"], "%Y%m%d").date()
            s = days.setdefault(c["service_id"], set())
            if c["exception_type"] == "1":
                s.add(d)
            else:
                s.discard(d)
        return days


# --- OSM stops -----------------------------------------------------------------

def osm_stops(pbf):
    import osmium

    OSM_KIND = {"bus": K_BUS, "trolleybus": K_TROLLEY, "tram": K_TRAM,
                "subway": K_METRO, "light_rail": K_TRAM, "train": K_TRAIN}
    lines = {}   # node id -> {kind: set(refs)}

    class Rel(osmium.SimpleHandler):
        def relation(self, r):
            t = r.tags
            if t.get("type") != "route" or t.get("route") not in OSM_KIND:
                return
            kind = OSM_KIND[t.get("route")]
            ref = t.get("ref") or ""
            for m in r.members:
                if m.type == "n" and (m.role.startswith("platform") or m.role.startswith("stop") or m.role == ""):
                    lines.setdefault(m.ref, {}).setdefault(kind, set()).add(ref)

    Rel().apply_file(pbf)

    stops = []

    class Nodes(osmium.SimpleHandler):
        def node(self, n):
            t = n.tags
            kinds = set()
            if t.get("highway") == "bus_stop":
                kinds.add(K_BUS)
            if t.get("railway") == "tram_stop":
                kinds.add(K_TRAM)
            if t.get("railway") in ("station", "halt") and t.get("usage") != "industrial" \
                    and t.get("railway:preserved") != "yes" and t.get("station") != "funicular":
                kinds.add(K_METRO if t.get("station") == "subway" else K_TRAIN)
            if t.get("public_transport") == "platform":
                if t.get("bus") == "yes":
                    kinds.add(K_BUS)
                if t.get("trolleybus") == "yes":
                    kinds.add(K_TROLLEY)
                if t.get("tram") == "yes":
                    kinds.add(K_TRAM)
            ln = lines.get(n.id, {})
            kinds |= set(ln)
            if not kinds:
                return
            if t.get("disused") == "yes" or "disused:highway" in t:
                return
            name = t.get("name") or t.get("name:bg") or t.get("name:en") or ""
            text = "  ".join(
                f"{KINDS[k][0].upper()}{KINDS[k][1:]}: " + ", ".join(sorted((r for r in refs if r), key=lambda x: (len(x), x)))
                for k, refs in sorted(ln.items()) if any(refs))
            stops.append((e5(n.location.lat), e5(n.location.lon), name, kinds, text))

    Nodes().apply_file(pbf)
    print(f"  OSM: {len(stops)} stops")
    return stops


# --- build ------------------------------------------------------------------

def build(feeds, osm, out, days_ahead):
    S = Strings()
    today = dt.date.today()

    # services: one global table, day bitsets from today (yesterday for
    # trips after midnight)
    base = today - dt.timedelta(days=1)
    all_services, svc_index = [], {}
    feed_svc = []
    last_day = base
    for f in feeds:
        m = {}
        for sid, ds in f.service_days().items():
            ds = sorted(d for d in ds if base <= d < base + dt.timedelta(days=MAX_DAYS))
            if ds:
                last_day = max(last_day, ds[-1])
            bits = 0
            for d in ds:
                bits |= 1 << (d - base).days
            if bits not in svc_index:
                svc_index[bits] = len(all_services)
                all_services.append(bits)
            m[sid] = svc_index[bits]
        feed_svc.append(m)
    day_count = min(MAX_DAYS, max(1, (last_day - base).days + 1))
    if days_ahead:
        day_count = min(day_count, days_ahead + 1)
    sbytes = (day_count + 7) // 8
    if len(all_services) > 65535:
        sys.exit("too many services")

    stops, routes, patterns, trips = [], [], [], []
    feed_recs = []
    for fi, f in enumerate(feeds):
        feed_recs.append((S(f.name), S(f.rt or "")))
        # stops (platforms and plain stops; stations become groups)
        sidx = {}
        for sid, r in f.stops.items():
            if r.get("location_type", "0") not in ("", "0"):
                continue
            sidx[sid] = len(stops)
            stops.append(dict(lat=e5(r["stop_lat"]), lon=e5(r["stop_lon"]),
                              name=nice_name(r["stop_name"]), code=r.get("stop_code", ""),
                              gid=sid, parent=r.get("parent_station", ""), feed=fi,
                              kinds=0, pats=[], walks=[], lines=""))
        # metro platforms of one station: one marker
        first_of = {}
        for sid, i in sidx.items():
            p = stops[i]["parent"]
            if p:
                st = f.stops.get(p)
                if st:
                    first_of.setdefault(p, i)
        for sid, i in sidx.items():
            p = stops[i]["parent"]
            stops[i]["group"] = first_of.get(p, i) if p else i
            if p in first_of and f.stops.get(p):
                g = stops[first_of[p]]
                g["name"] = nice_name(f.stops[p]["stop_name"])
                if first_of[p] == i:
                    g["lat"], g["lon"] = e5(f.stops[p]["stop_lat"]), e5(f.stops[p]["stop_lon"])

        ridx = {}
        for rid, r in f.routes.items():
            kind = GTFS_KIND.get(int(r.get("route_type") or 3), K_OTHER)
            if 100 <= int(r.get("route_type") or 3) < 1700 and int(r["route_type"]) not in GTFS_KIND:
                kind = GTFS_KIND.get(int(r["route_type"]) // 100 * 100, K_OTHER)
            col = (r.get("route_color") or DEFAULT_COLOR[kind]).strip() or DEFAULT_COLOR[kind]
            tcol = (r.get("route_text_color") or "FFFFFF").strip() or "FFFFFF"
            ridx[rid] = len(routes)
            routes.append((S(r.get("route_short_name") or r.get("route_long_name", "")[:8]),
                           S(nice_name(r.get("route_long_name", ""))), kind,
                           bytes.fromhex(col[:6].rjust(6, "0")), bytes.fromhex(tcol[:6].rjust(6, "0"))))

        # patterns: same route, stop sequence and headsign
        pat_of = {}
        for tid, st in f.stop_times.items():
            t = f.trips.get(tid)
            if not t or t["route_id"] not in ridx or t["service_id"] not in feed_svc[fi]:
                continue
            st.sort()
            seq = tuple(sidx[s] for _, s, _ in st if s in sidx)
            if len(seq) < 2 or len(seq) != len(st):
                continue
            times = [m for _, _, m in st]
            for a, b in zip(times, times[1:]):
                if b < a:
                    break
            else:
                key = (ridx[t["route_id"]], seq, t.get("trip_headsign", ""))
                pat_of.setdefault(key, []).append((times, feed_svc[fi][t["service_id"]], tid))
        for (r, seq, head), tl in pat_of.items():
            tl.sort()
            # the shape most of its trips use
            sids = {}
            for _, _, tid in tl:
                sid = f.trips[tid].get("shape_id") or ""
                sids[sid] = sids.get(sid, 0) + 1
            sid = max(sids, key=sids.get)
            pieces = shape_pieces([(stops[s]["lat"], stops[s]["lon"]) for s in seq],
                                  f.shapes.get(sid)) if sid else None
            patterns.append(dict(route=r, stops=seq, head=nice_name(head) or "", trips=tl,
                                 pieces=pieces))
            kind = routes[r][2]
            for s in seq:
                stops[s]["kinds"] |= 1 << kind

    # stops without any trip (closed, or only in other feed versions): out
    keep = [i for i, s in enumerate(stops) if s["kinds"] or stops[s["group"]]["kinds"]]
    remap = {o: n for n, o in enumerate(keep)}
    for s in stops:
        if s["group"] not in remap:  # its station marker went: the platform is the marker
            s["group"] = -1
    stops = [stops[o] for o in keep]
    for n, s in enumerate(stops):
        s["group"] = remap[s["group"]] if s["group"] >= 0 and s["group"] in remap else n
    for p in patterns:
        p["stops"] = tuple(remap[s] for s in p["stops"])

    # OSM stops where there is no timetable stop nearby
    if osm:
        grid = {}
        for i, s in enumerate(stops):
            grid.setdefault((s["lat"] // 100, s["lon"] // 100), []).append(i)
        added = 0
        for lat, lon, name, kinds, text in osm:
            near = False
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    for j in grid.get((lat // 100 + dy, lon // 100 + dx), ()):
                        if dist_m((lat, lon), (stops[j]["lat"], stops[j]["lon"])) < OSM_DEDUP:
                            near = True
                            break
            if near:
                continue
            i = len(stops)
            stops.append(dict(lat=lat, lon=lon, name=name, code="", gid="", parent="",
                              feed=255, kinds=sum(1 << k for k in kinds), pats=[],
                              walks=[], lines=text, group=i))
            added += 1
        print(f"  OSM stops added: {added}")

    # sort stops by position (south-north then west-east cells): the phone
    # finds the visible ones quickly. Remap every index.
    order = sorted(range(len(stops)), key=lambda i: (stops[i]["lat"] // 500, stops[i]["lon"] // 500, i))
    if len(order) > 65535:
        sys.exit("too many stops for this file version (max 65535)")
    new = {o: n for n, o in enumerate(order)}
    stops = [stops[o] for o in order]
    for s in stops:
        s["group"] = new[s["group"]]
    for p in patterns:
        p["stops"] = tuple(new[s] for s in p["stops"])

    # sort patterns by route then headsign (stable departures lists)
    patterns.sort(key=lambda p: (p["route"], p["head"], p["stops"]))
    if len(patterns) > 65535:
        sys.exit("too many patterns")
    for pi, p in enumerate(patterns):
        for k, s in enumerate(p["stops"]):
            stops[s]["pats"].append((pi, k))

    # walking transfers between timetable stops
    grid = {}
    sched = [i for i, s in enumerate(stops) if s["pats"]]
    cell = 500  # E5 ~ 400-550 m
    for i in sched:
        grid.setdefault((stops[i]["lat"] // cell, stops[i]["lon"] // cell), []).append(i)
    for i in sched:
        a = stops[i]
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                for j in grid.get((a["lat"] // cell + dy, a["lon"] // cell + dx), ()):
                    if j == i:
                        continue
                    d = dist_m((a["lat"], a["lon"]), (stops[j]["lat"], stops[j]["lon"]))
                    if d <= WALK_MAX:
                        a["walks"].append((j, int(d * DETOUR / WALK_SPEED) + 30))
        a["walks"].sort(key=lambda w: w[1])

    # --- write -------------------------------------------------------------
    lat = [s["lat"] for s in stops] or [0]
    lon = [s["lon"] for s in stops] or [0]
    sec = {}
    sec["feeds"] = b"".join(struct.pack("<II", *f) for f in feed_recs)
    sec["services"] = b"".join(b.to_bytes(sbytes, "little") if b < (1 << (8 * sbytes))
                               else (b & ((1 << (8 * sbytes)) - 1)).to_bytes(sbytes, "little")
                               for b in all_services)
    sec["routes"] = b"".join(struct.pack("<IIB3s3sB", a, b, k, c, t, 0) for a, b, k, c, t in routes)

    pstops, trip_recs, times, trip_ids = [], [], [], []
    shapepts, psshape = [], []
    prec = []
    for pi, p in enumerate(patterns):
        n = len(p["stops"])
        if len(p["trips"]) > 65535:
            sys.exit("too many trips in a pattern")
        prec.append(struct.pack("<HHIIIHHI", p["route"], n, S(p["head"]), len(pstops),
                                len(trip_recs), len(p["trips"]), 0, len(times)))
        pstops.extend(p["stops"])
        if p.get("pieces"):
            for k, piece in enumerate(p["pieces"]):
                if k == 0:
                    shapepts.append(piece[0])
                    psshape.append(len(shapepts) - 1)
                shapepts.extend(piece[1:])
                psshape.append(len(shapepts) - 1)
        else:
            psshape.extend([0xFFFFFFFF] * n)
        for tm, svc, tid in p["trips"]:
            trip_ids.append((tid, len(trip_recs)))
            trip_recs.append(struct.pack("<HHI", svc, pi, S(tid)))
            times.extend(min(t, 65535) for t in tm)
    sec["patterns"] = b"".join(prec)
    sec["pstops"] = struct.pack(f"<{len(pstops)}H", *pstops)
    sec["trips"] = b"".join(trip_recs)
    sec["times"] = struct.pack(f"<{len(times)}H", *times)

    srec, stoppat, walks = [], [], []
    for s in stops:
        srec.append(struct.pack("<iiIIIHBBIHHII", s["lat"], s["lon"], S(s["name"]), S(s["code"]),
                                S(s["gid"]), s["group"], s["kinds"], s["feed"], len(stoppat),
                                len(s["pats"]), len(s["walks"]), len(walks), S(s["lines"])))
        stoppat.extend(s["pats"])
        walks.extend(s["walks"])
    sec["stops"] = b"".join(srec)
    sec["stoppat"] = b"".join(struct.pack("<HH", p, k) for p, k in stoppat)
    sec["walks"] = b"".join(struct.pack("<HH", j, min(t, 65535)) for j, t in walks)
    trip_ids.sort(key=lambda x: x[0].encode("utf-8"))
    sec["tripidx"] = struct.pack(f"<{len(trip_ids)}I", *(i for _, i in trip_ids))
    sec["strings"] = bytes(S.blob)
    sec["shapepts"] = b"".join(struct.pack("<ii", la, lo) for la, lo in shapepts)
    sec["psshape"] = struct.pack(f"<{len(psshape)}I", *psshape)

    names = ["strings", "feeds", "services", "routes", "stops", "patterns", "pstops",
             "trips", "times", "stoppat", "walks", "tripidx", "shapepts", "psshape"]
    counts = {"strings": len(S.blob), "feeds": len(feed_recs), "services": len(all_services),
              "routes": len(routes), "stops": len(stops), "patterns": len(patterns),
              "pstops": len(pstops), "trips": len(trip_recs), "times": len(times),
              "stoppat": len(stoppat), "walks": len(walks), "tripidx": len(trip_ids),
              "shapepts": len(shapepts), "psshape": len(psshape)}
    head = 4 + 2 + 2 + 16 + 4 + 2 + 2 + 8 * len(names)
    off = head
    table = b""
    body = b""
    for n in names:
        pad = (-off) % 4
        body += b"\0" * pad
        off += pad
        table += struct.pack("<II", off, counts[n])
        body += sec[n]
        off += len(sec[n])
    base_day = (base - dt.date(1970, 1, 1)).days
    hdr = b"TRN1" + struct.pack("<HHiiiiIHH", 2, head,min(lat), min(lon), max(lat), max(lon),
                                base_day, day_count, sbytes) + table
    assert len(hdr) == head
    with open(out, "wb") as f:
        f.write(hdr + body)
    last = base + dt.timedelta(days=day_count - 1)
    print(f"wrote {out}: {off / 1e6:.1f} MB, {len(stops)} stops, {len(routes)} lines, "
          f"{len(patterns)} patterns, {len(trip_recs)} trips; timetable until {last}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("preset", nargs="?", help="preset: " + ", ".join(PRESETS))
    ap.add_argument("--gtfs", action="append", default=[],
                    help="GTFS zip file or URL (repeat for more feeds)")
    ap.add_argument("--rt", action="append", default=[],
                    help="GTFS-realtime URL of the --gtfs feed at the same position: vehicle positions (small: best on a phone) or trip updates")
    ap.add_argument("--osm", help="Geofabrik region id or .osm.pbf: stops of the whole region")
    ap.add_argument("-o", "--output", help="output file (default: <preset>.trn or transit.trn)")
    ap.add_argument("--cache", default="osm-cache", help="download folder (default: osm-cache)")
    ap.add_argument("--days", type=int, default=0, help="keep only this many days of timetable")
    a = ap.parse_args()

    feeds_cfg = []
    osm_src = a.osm
    if a.preset:
        if a.preset not in PRESETS:
            sys.exit(f"unknown preset '{a.preset}' (known: {', '.join(PRESETS)})")
        feeds_cfg += PRESETS[a.preset]["gtfs"]
        osm_src = osm_src or PRESETS[a.preset].get("osm")
    for i, g in enumerate(a.gtfs):
        feeds_cfg.append((os.path.basename(g).split(".")[0], g, a.rt[i] if i < len(a.rt) else ""))
    if not feeds_cfg and not osm_src:
        ap.error("give a preset, --gtfs or --osm")

    feeds = []
    for name, src, rt in feeds_cfg:
        path = src
        if src.startswith("http"):
            # timetables change: always fresh
            path = download(src, a.cache, f"gtfs-{name.lower()}.zip", fresh=True)
        print(f"reading {name}")
        feeds.append(Feed(name, path, rt))

    osm = None
    if osm_src:
        pbf = osm_src
        if not os.path.exists(pbf):
            url = osm_src if osm_src.startswith("http") else geofabrik_url(osm_src)
            pbf = download(url, a.cache)
        print("reading OSM stops")
        osm = osm_stops(pbf)

    build(feeds, osm, a.output or f"{a.preset or 'transit'}.trn", a.days)


if __name__ == "__main__":
    main()
