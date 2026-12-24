# Packs Natural Earth (public domain) coastlines, borders and cities into
# data/map.bin, which is built into the firmware. UK towns of about 5,000 people
# or more come from GeoNames (geonames.org, CC BY 4.0).
# To reuse a downloaded copy: python make_map.py cities5000.zip
import io
import json
import os
import ssl
import struct
import sys
import unicodedata
import urllib.request
import zipfile
from concurrent.futures import ThreadPoolExecutor

import certifi

BASE = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/"
LAYERS = ["ne_50m_coastline", "ne_50m_admin_0_boundary_lines_land", "ne_10m_populated_places_simple"]
TOWNS = "https://download.geonames.org/export/dump/cities5000.zip"
CTX = ssl.create_default_context(cafile=certifi.where())


def load(name):
    with urllib.request.urlopen(BASE + name + ".geojson", timeout=40, context=CTX) as r:
        return json.load(r)["features"]


def load_towns():
    if len(sys.argv) > 1:
        with open(sys.argv[1], "rb") as f:
            data = f.read()
    else:
        with urllib.request.urlopen(TOWNS, timeout=90, context=CTX) as r:
            data = r.read()
    text = zipfile.ZipFile(io.BytesIO(data)).read("cities5000.txt").decode("utf-8")
    return [row for row in (line.split("\t") for line in text.splitlines()) if row[8] == "GB"]


def q(value):  # degrees to int16, about 600 m resolution
    return max(-32767, min(32767, round(value * 32767 / 180)))


with ThreadPoolExecutor(3) as pool:
    coast, borders, places = pool.map(load, LAYERS)

chunks, points = [], []
for kind, features in ((0, coast), (1, borders)):
    for f in features:
        g = f["geometry"]
        if not g:
            continue
        for line in [g["coordinates"]] if g["type"] == "LineString" else g["coordinates"]:
            pts = [(q(p[0]), q(p[1])) for p in line]
            for i in range(0, len(pts) - 1, 31):  # pieces share their end points
                part = pts[i:i + 32]
                xs, ys = [p[0] for p in part], [p[1] for p in part]
                chunks.append(struct.pack("<IHHhhhh", len(points), len(part), kind, min(xs), max(xs), min(ys), max(ys)))
                points += part

cities = []


def add_city(name, lon, lat, people):
    name = unicodedata.normalize("NFKD", name).encode("ascii", "ignore").decode()
    if name and len(name) <= 14:
        cities.append((-people, q(lon), q(lat), name))


for f in places:
    p = f["properties"]
    if p["adm0_a3"] != "GBR":  # GeoNames covers the UK
        add_city(p["name"], *f["geometry"]["coordinates"][:2], int(p.get("pop_max") or 0))
for t in load_towns():
    add_city(t[1], float(t[5]), float(t[4]), int(t[14]))
cities.sort()  # biggest first, so they win when labels collide

out = struct.pack("<III", len(chunks), len(points), len(cities)) + b"".join(chunks)
out += b"".join(struct.pack("<hh", *p) for p in points)
out += b"".join(struct.pack("<hh16s", x, y, n.encode()) for _, x, y, n in cities)
os.makedirs("data", exist_ok=True)
with open("data/map.bin", "wb") as f:
    f.write(out)
print(len(chunks), "pieces,", len(points), "points,", len(cities), "cities,", len(out), "bytes")
