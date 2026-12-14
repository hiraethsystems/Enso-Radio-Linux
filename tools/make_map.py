#!/usr/bin/env python3
"""Builds the globe's map lines and place names for the app.

Sources:
  - Natural Earth 1:10m vectors, v5.1.2 (naturalearthdata.com; public
    domain): coastlines, land borders, lakes, rivers. Downloaded once into
    the cache folder and checked against the SHA-256 sums below.
  - Natural Earth 1:50m countries, v5.1.2, for where each country's name
    goes, and GeoNames cities1000 (geonames.org, CC BY 4.0) for towns: the
    files tools/rb_to_stations.py uses, in third_party/geodata/. Downloaded
    if missing. GeoNames changes daily, so it has no fixed SHA-256.

Borders and country names follow the project's rules (CLAUDE.md, "Country
labels"), not Natural Earth's defaults:
  - Crimea is Ukraine's: the line across the isthmus is left out and the one
    through the Kerch Strait is a border. Natural Earth's separate Donbas
    lines aren't used at all.
  - Gaza and the Occupied West Bank are named, and bordered like any country.
  - The UK's nations are named, with thin lines between them.
  - Breakaway states the station list doesn't name (Northern Cyprus,
    Somaliland) aren't named, and Somaliland has no line.
  - Other disputed borders and ceasefire lines are dashed.

Output, in --out:
  earth-lines.pack (little-endian): b"ENSL", version u32, chunks u32,
    points u32; per chunk: kind u8, lod u8, pad u16, lat0 lat1 lon0 lon1 f32
    (degrees, its bounds), first point u32, points u32; then the points:
    lat f32, lon f32, km along the line f32. A point with lat 999 ends a line.
    Kinds and levels of detail: KINDS and LODS below.
  earth-names.txt: "C|name|lat|lon|min zoom|max zoom" for countries and
    "T|name|lat|lon|population|capital (0/1)" for towns, biggest first.

  python3 tools/make_map.py --cache third_party --out assets-build
"""
import argparse
import hashlib
import json
import math
import os
import struct
import sys
import urllib.request
import zipfile

NE_BASE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/v5.1.2/geojson/"
GEONAMES_URL = "https://download.geonames.org/export/dump/cities1000.zip"
NE_SHA256 = {
    "ne_50m_admin_0_countries":
        "3e458fc036ad0a66411f2c1e6cac49c5d7bfb81cb1123bc513b22511a2b7fdeb",
    "ne_10m_coastline": "6f75ae0e0de157b14946e2255eb1f5486d9a13819032e26d4610852d296788f6",
    "ne_10m_lakes": "2d036f53dedec578001c5c30c2959ee7d4eebc1306900fa4367c49929ec8f2d9",
    "ne_10m_rivers_lake_centerlines":
        "bb854a900ecbd3b408df46d5e16e3e0f974ba55993f9d8b5c26e855273c0905a",
    "ne_10m_admin_0_boundary_lines_land":
        "74d9c16229c095fde65943a9919e337682f044bcebccb120764f38edf3b70f4a",
    "ne_10m_admin_0_boundary_lines_map_units":
        "9ecd9fa2238fa175b596b40142bf664162ef6be3c757679cd2901ce0ed9944e6",
}

# Keep in step with linux/maplines.c.
KINDS = ["coast", "border", "disputed", "nation", "lake", "river"]
# (simplification tolerance, chunk size), degrees.
LODS = [(0.025, 30.0), (0.005, 15.0), (0.0, 5.0)]
MAX_STEP = 0.5   # no piece of line longer than this: they are drawn straight
BREAK = (999.0, 0.0, 0.0)

# Country names as the station list has them, where Natural Earth differs.
COUNTRY_NAMES = {
    "United States of America": "United States",
    "People's Republic of China": "China",
    "Turkey": "Türkiye",
    "Czech Republic": "Czechia",
    "Ivory Coast": "Côte d'Ivoire",
    "Cape Verde": "Cabo Verde",
    "Democratic Republic of the Congo": "DR Congo",
    "Republic of the Congo": "Congo",
    "Macau": "Macao",
    "The Bahamas": "Bahamas",
    "The Gambia": "Gambia",
    "East Timor": "Timor-Leste",
    "United States Virgin Islands": "US Virgin Islands",
    "Federated States of Micronesia": "Micronesia",
    "Australian Indian Ocean Territories": "",
    "Ashmore and Cartier Islands": "",
    "Siachen Glacier": "",
    "Turkish Republic of Northern Cyprus": "",
    "Somaliland": "",
    "Palestine": "",       # Gaza and Occupied West Bank, below
    "United Kingdom": "",  # below
}
# name, lat, lon, min zoom, max zoom
EXTRA_COUNTRIES = [
    ("United Kingdom", 54.40, -2.12, 1.7, 5.2),
    ("England", 52.70, -1.40, 5.2, 8.5),
    ("Scotland", 56.90, -4.30, 5.2, 8.5),
    ("Wales", 52.35, -3.75, 5.2, 9.0),
    ("Northern Ireland", 54.65, -6.75, 5.2, 9.0),
    ("Gaza", 31.40, 34.36, 5.5, 11.0),
    ("Occupied West Bank", 32.00, 35.27, 5.5, 10.0),
]


def fetch(path, url):
    if not os.path.exists(path):
        print("downloading", url, flush=True)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        urllib.request.urlretrieve(url, path + ".part")
        os.replace(path + ".part", path)
    return path


def ne_file(cache, name, folder="naturalearth"):
    """A Natural Earth layer's features."""
    path = fetch(os.path.join(cache, folder, name + ".geojson"), NE_BASE + name + ".geojson")
    with open(path, "rb") as f:
        data = f.read()
    got = hashlib.sha256(data).hexdigest()
    if got != NE_SHA256[name]:
        sys.exit("SHA-256 mismatch for %s: %s" % (path, got))
    return json.loads(data)["features"]


def paths(geom):
    """A geometry's lines and rings, as lists of (lon, lat)."""
    t, c = geom["type"], geom["coordinates"]
    if t == "LineString":
        return [c]
    if t in ("MultiLineString", "Polygon"):
        return c
    if t == "MultiPolygon":
        return [ring for poly in c for ring in poly]
    raise ValueError(t)


def border_kind(p):
    """The kind for a land border, or None to leave it out."""
    cls, ua = p["FEATURECLA"], p["FCLASS_UA"]
    sides = {p["ADM0_LEFT"], p["ADM0_RIGHT"]}
    if sides == {"Russia", "Ukraine"} and ua == "Admin-1 boundary":
        return None  # the Crimean isthmus
    if p["TYPE"] == "Water Indicator" and ua == "International boundary (verify)":
        return "border"  # the Kerch Strait
    if "Somaliland" in sides and "Somalia" in sides:
        return None
    if cls in ("Lease limit", "Overlay limit"):
        return None  # military zones, buffer zones, leases
    if cls == "International boundary (verify)" or "Palestine" in sides:
        return "border"
    return "disputed"


def collect(cache):
    """Yields (kind, first lod it is in, [(lon, lat), ...])."""
    for f in ne_file(cache, "ne_10m_coastline"):
        if f["properties"]["featurecla"] == "Coastline":
            for line in paths(f["geometry"]):
                yield "coast", 0, line
    for f in ne_file(cache, "ne_10m_admin_0_boundary_lines_land"):
        kind = border_kind(f["properties"])
        if kind:
            for line in paths(f["geometry"]):
                yield kind, 0, line
    for f in ne_file(cache, "ne_10m_admin_0_boundary_lines_map_units"):
        if f["properties"]["ADM0_A3"] == "GBR":
            for line in paths(f["geometry"]):
                yield "nation", 0, line
    for f in ne_file(cache, "ne_10m_lakes"):
        rank = f["properties"]["scalerank"]
        for ring in paths(f["geometry"]):
            yield "lake", 0 if rank <= 1 else 1 if rank <= 5 else 2, ring
    for f in ne_file(cache, "ne_10m_rivers_lake_centerlines"):
        p = f["properties"]
        if p["featurecla"] == "River" and f["geometry"]:
            rank = p["scalerank"]
            for line in paths(f["geometry"]):
                yield "river", 0 if rank <= 2 else 1 if rank <= 6 else 2, line


def simplify(line, tol):
    """Douglas-Peucker, in degrees with longitude scaled by the latitude."""
    if tol <= 0 or len(line) < 3:
        return line
    k = math.cos(math.radians(sum(p[1] for p in line) / len(line)))
    pts = [(p[0] * k, p[1]) for p in line]
    keep = [False] * len(line)
    keep[0] = keep[-1] = True
    stack = [(0, len(line) - 1)]
    while stack:
        a, b = stack.pop()
        ax, ay = pts[a]
        dx, dy = pts[b][0] - ax, pts[b][1] - ay
        l2 = dx * dx + dy * dy
        worst, at = tol * tol, -1
        for i in range(a + 1, b):
            x, y = pts[i][0] - ax, pts[i][1] - ay
            t = max(0.0, min(1.0, (x * dx + y * dy) / l2)) if l2 else 0.0
            d = (x - t * dx) ** 2 + (y - t * dy) ** 2
            if d > worst:
                worst, at = d, i
        if at >= 0:
            keep[at] = True
            stack += [(a, at), (at, b)]
    return [p for p, kept in zip(line, keep) if kept]


def extent(line):
    return max(max(p[i] for p in line) - min(p[i] for p in line) for i in (0, 1))


def segments(line):
    """(lon, lat) pairs, split to MAX_STEP, without the edges Natural Earth
    adds where the map is cut (180 degrees and the South Pole)."""
    for a, b in zip(line, line[1:]):
        if abs(a[0]) > 179.99 and abs(b[0]) > 179.99:
            continue
        if a[1] < -89.9 or b[1] < -89.9 or a == b:
            continue
        n = max(1, math.ceil(max(abs(b[0] - a[0]), abs(b[1] - a[1])) / MAX_STEP))
        prev = a
        for i in range(1, n + 1):
            p = b if i == n else tuple(a[j] + (b[j] - a[j]) * i / n for j in (0, 1))
            yield prev, p
            prev = p


def km(a, b):
    k = math.cos(math.radians((a[1] + b[1]) / 2))
    return math.hypot((a[0] - b[0]) * k, a[1] - b[1]) * 111.195


def write_lines(cache, out):
    chunks = {}  # (kind, lod, row, col) -> points
    for kind, first_lod, line in collect(cache):
        line = [tuple(p[:2]) for p in line]
        for lod, (tol, size) in enumerate(LODS):
            # Too small to see at this level: islets and ponds.
            if lod < first_lod or (lod < 2 and kind in ("coast", "lake") and
                                   extent(line) < tol * 2):
                continue
            cur, end, along = None, None, 0.0
            for a, b in segments(simplify(line, tol)):
                key = (KINDS.index(kind), lod, int((a[1] + b[1] + 180) / 2 // size),
                       int((a[0] + b[0] + 360) / 2 // size))
                pts = chunks.setdefault(key, [])
                if key != cur or a != end:
                    if pts:
                        pts.append(BREAK)
                    pts.append((a[1], a[0], along))
                along += km(a, b)
                pts.append((b[1], b[0], along))
                cur, end = key, b
    index, body, first = [], [], 0
    totals = {}
    for (kind, lod, row, col), pts in sorted(chunks.items()):
        real = [p for p in pts if p[0] < 900]
        lats, lons = [p[0] for p in real], [p[1] for p in real]
        index.append(struct.pack("<BBH4f2I", kind, lod, 0, min(lats), max(lats), min(lons),
                                 max(lons), first, len(pts)))
        body.append(b"".join(struct.pack("<3f", *p) for p in pts))
        first += len(pts)
        totals[KINDS[kind], lod] = totals.get((KINDS[kind], lod), 0) + len(pts)
    path = os.path.join(out, "earth-lines.pack")
    with open(path, "wb") as f:
        f.write(struct.pack("<4s3I", b"ENSL", 1, len(index), first))
        f.write(b"".join(index))
        f.write(b"".join(body))
    print("wrote %s: %d chunks, %d points, %.1f MB" % (path, len(index), first,
                                                      os.path.getsize(path) / 1e6))
    for k, n in sorted(totals.items()):
        print("  %-9s lod %d: %d" % (*k, n))


def write_names(cache, out):
    geo = os.path.join(cache, "geodata")
    rows = []
    for feat in ne_file(cache, "ne_50m_admin_0_countries", "geodata"):
        p = feat["properties"]
        name = COUNTRY_NAMES.get(p["NAME_EN"], p["NAME_EN"])
        if name:
            z = p["MIN_LABEL"]
            rows.append((name, p["LABEL_Y"], p["LABEL_X"], z, max(6.5, z + 3.5)))
    rows += EXTRA_COUNTRIES
    rows.sort(key=lambda r: (r[3], r[0]))
    towns = []
    with zipfile.ZipFile(fetch(os.path.join(geo, "cities1000.zip"), GEONAMES_URL)) as z:
        for line in z.read("cities1000.txt").decode("utf-8").splitlines():
            c = line.split("\t")
            # Not parts of towns, nor abandoned, destroyed or historical ones.
            if c[7] in ("PPLX", "PPLQ", "PPLW", "PPLH", "PPLCH") or "|" in c[1]:
                continue
            towns.append((int(c[14] or 0), c[1], float(c[4]), float(c[5]), int(c[7] == "PPLC")))
    towns.sort(key=lambda t: (-t[0], t[1], t[2], t[3]))
    path = os.path.join(out, "earth-names.txt")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("# Made by tools/make_map.py. Countries: Natural Earth (public domain).\n"
                "# Towns: GeoNames (geonames.org), CC BY 4.0.\n")
        for name, lat, lon, lo, hi in rows:
            f.write("C|%s|%.4f|%.4f|%.1f|%.1f\n" % (name, lat, lon, lo, hi))
        for pop, name, lat, lon, cap in towns:
            f.write("T|%s|%.4f|%.4f|%d|%d\n" % (name, lat, lon, pop, cap))
    print("wrote %s: %d countries, %d towns, %.1f MB" % (path, len(rows), len(towns),
                                                        os.path.getsize(path) / 1e6))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--cache", default="third_party",
                    help="holds geodata/ and naturalearth/")
    ap.add_argument("--out", default="assets-build")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    write_lines(args.cache, args.out)
    write_names(args.cache, args.out)


if __name__ == "__main__":
    main()
