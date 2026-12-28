#!/usr/bin/env python3
"""
Extract road speed limits from OpenStreetMap data into an S60Maps
speed limit file (.spl), for offline use on the phone.

    pip install osmium
    python3 extract_speedlimits.py bulgaria            # Geofabrik region id
    python3 extract_speedlimits.py path/to/region.osm.pbf -o bg.spl

Copy the .spl file(s) to the phone's speed limit folder (Settings, default
E:\\data\\S60Maps\\speedlimits\\). Every *.spl file in the folder is used, so
neighbouring countries can be added side by side.

Region ids are Geofabrik's (https://download.geofabrik.de), e.g. "bulgaria",
"germany", "us/california"; see --list. Downloads are kept in --cache.

File format (little endian), coordinates in 1e-5 degrees ("E5"):
    header   "SPL1" u16 version u16 header_size
             i32 min_lat i32 min_lon i32 max_lat i32 max_lon (E5, bounds)
             u32 cell_size (E5) u32 cell_count u32 index_offset u32 reserved
    index    cell_count + 1 entries sorted by key: u32 key, u32 offset
             key = (lat_cell + 9000) * 36000 + (lon_cell + 18000),
             lat_cell = floor(lat_E5 / cell_size); the last entry is a
             sentinel (key 0xFFFFFFFF, offset = end of the cell data)
    cell     u16 count, then count polylines:
             u8 limit_forward u8 limit_backward u8 flags u8 points
             points x (i16 lat, i16 lon) relative to the cell's south-west
             corner. Limits: 0 unknown, 255 no limit, else km/h (mph when
             flags bit 0 is set). Forward is the direction of the points.
A road is stored in every cell its segments come within MARGIN of, so the
phone only ever needs the one cell it is in.
"""

import argparse
import json
import math
import os
import re
import struct
import sys
import urllib.request

CELL = 1000          # E5 = 0.01 degree (~1.1 km x 0.8 km)
MARGIN = 40          # E5 (~40 m): roads this close to a cell are in it too
MAX_SEG = 500        # E5: longer segments are split (i16 offsets, cell lookups)
MAX_POINTS = 255
SIMPLIFY = 2         # E5 (~2 m): shape tolerance

ROADS = {
    "motorway", "trunk", "primary", "secondary", "tertiary", "unclassified",
    "residential", "living_street", "road", "motorway_link", "trunk_link",
    "primary_link", "secondary_link", "tertiary_link",
}

# Implicit limits ("maxspeed=BG:urban", "maxspeed:type=DE:rural", ...), from
# https://wiki.openstreetmap.org/wiki/Default_speed_limits; extend as needed.
# (urban, rural, trunk, motorway, living_street); None: no default / no limit
ZONES = {
    "AT": (50, 100, 100, 130, 5),  "BE": (50, 90, 120, 120, 20),
    "BG": (50, 90, 120, 140, 20),  "BY": (60, 90, 90, 110, 20),
    "CH": (50, 80, 100, 120, 20),  "CY": (50, 80, 100, 100, None),
    "CZ": (50, 90, 110, 130, 20),  "DE": (50, 100, None, None, None),
    "DK": (50, 80, 80, 130, 15),   "EE": (50, 90, 90, 110, 20),
    "ES": (50, 90, 100, 120, 20),  "FI": (50, 80, 100, 120, 20),
    "FR": (50, 80, 110, 130, 20),  "GB": (30, 60, 70, 70, None),
    "GR": (50, 90, 110, 130, 20),  "HR": (50, 90, 110, 130, 10),
    "HU": (50, 90, 110, 130, 20),  "IE": (50, 80, 100, 120, None),
    "IT": (50, 90, 110, 130, None),"LT": (50, 90, 120, 130, 20),
    "LU": (50, 90, 90, 130, 20),   "LV": (50, 90, 90, 110, 20),
    "MD": (50, 90, 90, 110, 20),   "ME": (50, 80, 100, 130, None),
    "MK": (50, 80, 100, 130, 20),  "NL": (50, 80, 100, 100, 15),
    "NO": (50, 80, 80, 110, 7),    "PL": (50, 90, 120, 140, 20),
    "PT": (50, 90, 100, 120, 20),  "RO": (50, 90, 100, 130, 20),
    "RS": (50, 80, 100, 130, 10),  "RU": (60, 90, 90, 110, 20),
    "SE": (50, 70, 90, 110, 7),    "SI": (50, 90, 110, 130, 10),
    "SK": (50, 90, 130, 130, 20),  "TR": (50, 90, 110, 120, 20),
    "UA": (50, 90, 110, 130, 20),  "BA": (50, 80, 100, 130, None),
    "AL": (40, 80, 90, 110, None), "XK": (50, 80, 100, 130, None),
}
MPH_COUNTRIES = {"GB", "US", "LR", "MM"}
ZONE_KIND = {"urban": 0, "rural": 1, "trunk": 2, "motorway": 3,
             "living_street": 4, "nsl_single": 1, "nsl_dual": 2}

NONE = 255


def parse_maxspeed(value):
    """'50' -> (50, False); '30 mph' -> (30, True); 'none' -> (255, False);
    'BG:urban' -> (50, False); unknown -> (0, False)"""
    if not value:
        return 0, False
    v = value.split(";")[0].strip()
    m = re.match(r"^(\d+)\s*(mph|km/h|kmh)?$", v)
    if m:
        n = int(m.group(1))
        return (min(n, 254), m.group(2) == "mph") if n > 0 else (0, False)
    if v == "none":
        return NONE, False
    m = re.match(r"^([A-Z]{2})(?:-[A-Z0-9]+)?:(.+)$", v)
    if m:
        cc, kind = m.group(1), m.group(2).lower()
        z = re.match(r"^zone:?(\d+)$", kind)
        if z:
            return int(z.group(1)), cc in MPH_COUNTRIES
        if cc in ZONES and kind in ZONE_KIND:
            s = ZONES[cc][ZONE_KIND[kind]]
            return (s if s else (NONE if kind == "motorway" else 0)), cc in MPH_COUNTRIES
    return 0, False


def way_limits(tags):
    """(forward, backward, mph) for the direction of the way's nodes"""
    base, mph = parse_maxspeed(tags.get("maxspeed"))
    if not base:  # implicit limit documented in another tag
        for k in ("maxspeed:type", "source:maxspeed", "zone:maxspeed", "zone:traffic"):
            base, mph = parse_maxspeed(tags.get(k))
            if base:
                break
    fwd, fmph = parse_maxspeed(tags.get("maxspeed:forward"))
    bwd, bmph = parse_maxspeed(tags.get("maxspeed:backward"))
    fwd, bwd = (fwd or base), (bwd or base)
    mph = mph or (fmph if fwd else False) or (bmph if bwd else False)
    oneway = tags.get("oneway")
    if oneway in ("yes", "true", "1"):
        bwd = 0
    elif oneway == "-1":
        fwd = 0
    return fwd, bwd, mph


def simplify(pts, tol):
    """Douglas-Peucker on E5 points (lon scaled ~ by cos(lat))"""
    if len(pts) < 3:
        return pts
    k = math.cos(math.radians(pts[0][0] / 1e5))
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        ax, ay = pts[a][1] * k, pts[a][0]
        bx, by = pts[b][1] * k, pts[b][0]
        dx, dy = bx - ax, by - ay
        L = math.hypot(dx, dy)
        best, bi = -1.0, -1
        for i in range(a + 1, b):
            px, py = pts[i][1] * k - ax, pts[i][0] - ay
            d = abs(px * dy - py * dx) / L if L else math.hypot(px, py)
            if d > best:
                best, bi = d, i
        if best > tol:
            keep[bi] = True
            stack += [(a, bi), (bi, b)]
    return [p for p, f in zip(pts, keep) if f]


def e5(x):
    return int(round(x * 1e5))


def cell_of(v):
    return v // CELL  # floor for negatives too


def key_of(lat_cell, lon_cell):
    return (lat_cell + 9000) * 36000 + (lon_cell + 18000)


class Collector:
    def __init__(self, tagged_only):
        self.tagged_only = tagged_only
        self.cells = {}   # key -> list of (fwd, bwd, flags, [(lat, lon) E5 absolute])
        self.roads = self.tagged = 0
        self.bounds = [10 ** 9, 10 ** 9, -10 ** 9, -10 ** 9]

    def add_way(self, tags, coords):
        fwd, bwd, mph = way_limits(tags)
        if self.tagged_only and not fwd and not bwd:
            return
        pts = simplify([(e5(lat), e5(lon)) for lat, lon in coords], SIMPLIFY)
        if len(pts) < 2:
            return
        self.roads += 1
        self.tagged += bool(fwd or bwd)
        # split long segments
        dense = [pts[0]]
        for a, b in zip(pts, pts[1:]):
            n = max(1, int(math.ceil(max(abs(b[0] - a[0]), abs(b[1] - a[1])) / MAX_SEG)))
            for i in range(1, n + 1):
                dense.append((a[0] + (b[0] - a[0]) * i // n, a[1] + (b[1] - a[1]) * i // n))
        b = self.bounds
        for la, lo in dense:
            b[0] = min(b[0], la); b[1] = min(b[1], lo)
            b[2] = max(b[2], la); b[3] = max(b[3], lo)
        # segments per cell, kept as runs of consecutive segments
        runs = {}  # key -> list of point lists
        for i in range(len(dense) - 1):
            (la0, lo0), (la1, lo1) = dense[i], dense[i + 1]
            for cy in range(cell_of(min(la0, la1) - MARGIN), cell_of(max(la0, la1) + MARGIN) + 1):
                for cx in range(cell_of(min(lo0, lo1) - MARGIN), cell_of(max(lo0, lo1) + MARGIN) + 1):
                    k = key_of(cy, cx)
                    lst = runs.setdefault(k, [])
                    if lst and lst[-1][1] == i:  # continues the previous segment
                        lst[-1][0].append(dense[i + 1])
                        lst[-1][1] = i + 1
                    else:
                        lst.append([[dense[i], dense[i + 1]], i + 1])
        flags = 1 if mph else 0
        for k, lst in runs.items():
            out = self.cells.setdefault(k, [])
            for points, _ in lst:
                for s in range(0, len(points) - 1, MAX_POINTS - 1):
                    out.append((fwd, bwd, flags, points[s:s + MAX_POINTS]))

    def write(self, path):
        # untagged roads only matter next to tagged ones (they stop a nearby
        # road's limit being shown on them); elsewhere nothing would show
        for k in list(self.cells):
            if not any(fwd or bwd for fwd, bwd, _, _ in self.cells[k]):
                del self.cells[k]
        keys = sorted(self.cells)
        header_size = 40
        index_offset = header_size
        blobs, offsets = [], []
        pos = index_offset + (len(keys) + 1) * 8
        for k in keys:
            lat_cell = k // 36000 - 9000
            lon_cell = k % 36000 - 18000
            oy, ox = lat_cell * CELL, lon_cell * CELL
            lines = self.cells[k][:65535]
            parts = [struct.pack("<H", len(lines))]
            for fwd, bwd, flags, pts in lines:
                parts.append(struct.pack("<BBBB", fwd, bwd, flags, len(pts)))
                parts.append(b"".join(struct.pack("<hh", la - oy, lo - ox) for la, lo in pts))
            blob = b"".join(parts)
            offsets.append(pos)
            blobs.append(blob)
            pos += len(blob)
        b = self.bounds
        with open(path, "wb") as f:
            f.write(b"SPL1" + struct.pack("<HH", 1, header_size))
            f.write(struct.pack("<iiii", b[0], b[1], b[2], b[3]))
            f.write(struct.pack("<IIII", CELL, len(keys), index_offset, 0))
            for k, o in zip(keys, offsets):
                f.write(struct.pack("<II", k, o))
            f.write(struct.pack("<II", 0xFFFFFFFF, pos))
            for blob in blobs:
                f.write(blob)
        return pos


def geofabrik_url(region):
    idx = json.load(urllib.request.urlopen(
        "https://download.geofabrik.de/index-v1-nogeom.json", timeout=60))
    for feat in idx["features"]:
        p = feat["properties"]
        if p["id"] == region or p.get("urls", {}).get("pbf", "").endswith("/" + region + "-latest.osm.pbf"):
            return p["urls"]["pbf"]
    sys.exit(f"unknown Geofabrik region '{region}' (see --list)")


def list_regions():
    idx = json.load(urllib.request.urlopen(
        "https://download.geofabrik.de/index-v1-nogeom.json", timeout=60))
    for feat in sorted(idx["features"], key=lambda f: f["properties"]["id"]):
        p = feat["properties"]
        print(f'{p["id"]:30} {p["name"]}')


def download(url, cache):
    os.makedirs(cache, exist_ok=True)
    path = os.path.join(cache, url.rsplit("/", 1)[1])
    if not os.path.exists(path):
        print(f"downloading {url}")
        tmp = path + ".part"
        req = urllib.request.Request(url, headers={"User-Agent": "S60Maps-speedlimit-extract/1.0"})
        with urllib.request.urlopen(req, timeout=120) as r, open(tmp, "wb") as f:
            while True:
                chunk = r.read(1 << 20)
                if not chunk:
                    break
                f.write(chunk)
        os.replace(tmp, path)
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("source", nargs="?", help="Geofabrik region id, .osm.pbf file or URL")
    ap.add_argument("-o", "--output", help="output file (default: <region>.spl)")
    ap.add_argument("--cache", default="osm-cache", help="download folder (default: osm-cache)")
    ap.add_argument("--tagged-only", action="store_true",
                    help="only roads with a known limit (smaller file, but on an untagged "
                         "road the limit of a nearby tagged one may be shown)")
    ap.add_argument("--list", action="store_true", help="list Geofabrik region ids")
    args = ap.parse_args()
    if args.list:
        return list_regions()
    if not args.source:
        ap.error("give a region id or .osm.pbf file")

    import osmium  # pip install osmium

    src = args.source
    if src.startswith(("http://", "https://")):
        pbf = download(src, args.cache)
    elif os.path.exists(src):
        pbf = src
    else:
        pbf = download(geofabrik_url(src), args.cache)
    name = os.path.basename(pbf).split(".")[0].replace("-latest", "")
    out = args.output or name + ".spl"

    col = Collector(args.tagged_only)

    class Handler(osmium.SimpleHandler):
        def way(self, w):
            hw = w.tags.get("highway")
            if hw not in ROADS or w.tags.get("area") == "yes":
                return
            coords = []
            for n in w.nodes:
                if n.location.valid():
                    coords.append((n.location.lat, n.location.lon))
            tags = {k: w.tags.get(k) for k in (
                "maxspeed", "maxspeed:forward", "maxspeed:backward", "maxspeed:type",
                "source:maxspeed", "zone:maxspeed", "zone:traffic", "oneway") if w.tags.get(k)}
            col.add_way(tags, coords)

    print(f"reading {pbf}")
    Handler().apply_file(pbf, locations=True, idx="flex_mem")
    size = col.write(out)
    print(f"{out}: {col.roads} roads ({col.tagged} with a limit), "
          f"{len(col.cells)} cells, {size / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
