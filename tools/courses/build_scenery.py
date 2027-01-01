#!/usr/bin/env python3
"""Add the real surroundings to a race course file built by build_course.py.

Reads resources/courses/<id>.json, leaves its road untouched and writes a
"scenery" object next to it:

  terrain    heights (m, int16) on a grid in the course's map metres (x east,
             y north of the first point), out to the horizon. AWS Terrain
             Tiles (Terrarium). Cells next to the road are pulled to the
             course's own smoothed height so the road sits on the ground.
  cover      what covers the ground on the same grid (forest, rock, water,
             town ...): OpenStreetMap land use near the road, a per-course
             rule by height and slope further out.
  roadside   cover and height (half metres) at 20 m resolution around the
             road, for the near ground, the verges and the trees beside it.
  buildings  OSM building footprints (convex hull) with their height: every
             building near the road, and tall ones out to the skyline.
  landmarks  hand-placed: a tower, a mast, numbered hairpin signs.
  horizon    heights and cover on a 400 m grid 45 km out, for the far
             mountains past the terrain.

Grids are zlib-compressed and base64-encoded in the format Qt's qUncompress
reads (a 4-byte big-endian length, then the zlib stream).

Usage:
    python3 tools/courses/build_scenery.py              # every course
    python3 tools/courses/build_scenery.py mont-ventoux # one
    python3 tools/courses/build_scenery.py --horizon    # only the far mountains, into built courses

Downloads are cached in tools/courses/.cache (not in git). OpenStreetMap
comes from Geofabrik's regional extracts, read locally (osm_local.py); the
first run downloads the course's region and sets up pyosmium in a private
virtual environment.
Map data (c) OpenStreetMap contributors, ODbL. Terrain: AWS Terrain Tiles
(SRTM, EU-DEM, USGS 3DEP and others; see the attribution in each course).
"""
import base64
import hashlib
import io
import json
import math
import os
import re
import subprocess
import struct
import sys
import time
import urllib.parse
import urllib.request
import zlib
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

import osm_local

OSM = None   # the course's area of the map, set by build()

ROOT = Path(__file__).resolve().parents[2]
COURSE_DIR = ROOT / "resources" / "courses"
CACHE_DIR = Path(__file__).resolve().parent / ".cache"
USER_AGENT = "MaximumTrainer-course-builder"
TERRARIUM = "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"
TERRAIN_ZOOM = 12
# One degree square of 30 m heights, named by its south-west corner ("N51_00_W116_00").
COPERNICUS = ("https://copernicus-dem-30m.s3.amazonaws.com/Copernicus_DSM_COG_10_{square}_DEM/"
              "Copernicus_DSM_COG_10_{square}_DEM.tif")
ROADSIDE_ZOOM = 13   # ~13 m pixels for the fine ground beside the road

M_PER_DEG_LAT = 110540.0
M_PER_DEG_LON_EQ = 111320.0

# Ground cover classes, shared with src/race/racescenery.h.
MEADOW, FOREST, CONIFER, ROCK, WATER, TOWN, PARK, SNOW, FARMLAND, SCRUB, VINEYARD, LIMESTONE = range(1, 13)

CARVE_FLAT_M = 40.0      # the ground this close to the road is at its height
CARVE_RADIUS_M = 160.0   # and blends back into the real ground by here
FINE_CARVE_FLAT_M = 14.0     # the same on the fine roadside grid
FINE_CARVE_RADIUS_M = 90.0
ROADSIDE_STEP_M = 20.0


def alpine_rule(elevation, slope):
    if elevation > 3050:
        return SNOW
    if slope > 0.9 or elevation > 2550:
        return ROCK
    if elevation > 2050:
        return MEADOW
    if slope < 0.06 and elevation < 1100:
        return FARMLAND
    return CONIFER if elevation > 1300 else FOREST


def rockies_rule(elevation, slope):
    # The front ranges in winter: spruce and pine up to about 2200 m, snow above, bare rock on the walls.
    if slope > 1.0:
        return ROCK
    if elevation > 2200:
        return SNOW
    return CONIFER


def ventoux_rule(elevation, slope):
    # The summit is bare white limestone from about 1500 m; the lower slopes
    # are forest, the plain below vineyards and fields.
    if elevation > 1550:
        return LIMESTONE
    if slope > 1.0:
        return ROCK
    if elevation > 1100:
        return CONIFER
    if slope < 0.05 and elevation < 400:
        return VINEYARD if elevation < 300 else FARMLAND
    return FOREST if slope > 0.08 else SCRUB


def riviera_rule(elevation, slope):
    # The Ligurian coast: the sea, towns along the shore, olive terraces
    # (scrub) on the hills behind, woods higher up.
    if elevation < 1.0:
        return WATER
    if elevation < 60 and slope < 0.15:
        return TOWN
    if slope > 0.9:
        return ROCK
    if elevation < 450:
        return SCRUB
    return FOREST


# What a landmark set out along the road covers: metres across it, metres towards the road.
LANDMARK_CORNERS = {"parietti": [(-2.2, -1.8), (2.2, -1.8), (-2.2, 2.0), (2.2, 2.0)],
                    "flandersflags": [(-3.2, 0.3), (0.0, 0.3), (3.2, 0.3)],
                    "racetent": [(-12.0, -4.0), (12.0, -4.0), (-12.0, 8.0), (0.0, 8.0), (12.0, 8.0)]}
CLEAR_OF_HOUSES_M = 4.5
CLEAR_OF_ROAD_M = 8.0   # from the middle of the road, which the app draws a little inside sharp bends


def beside_road(landmark, points, route_xy, footprints):
    """Where the landmark stands, moved along or away from the road until no part of it is on it (bends) or in a house."""
    corners = LANDMARK_CORNERS[landmark["kind"]]
    rings = [] if landmark.get("replaces") else [list(zip(row[5::2], row[6::2])) for row in footprints]

    def in_a_house(px, py):
        def off(ring):
            crossings, nearest = 0, float("inf")
            for (ax, ay), (bx, by) in zip(ring, ring[1:] + ring[:1]):
                dx, dy = bx - ax, by - ay
                t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / ((dx * dx + dy * dy) or 1.0)))
                nearest = min(nearest, math.hypot(px - ax - t * dx, py - ay - t * dy))
                if (ay > py) != (by > py) and px < ax + (py - ay) * dx / dy:
                    crossings += 1
            return 0.0 if crossings % 2 else nearest
        return any(off(ring) < CLEAR_OF_HOUSES_M for ring in rings if math.hypot(ring[0][0] - px, ring[0][1] - py) < 150.0)

    def road_from(px, py):
        best = (float("inf"), 0.0, 0.0)
        for (ax, ay), (bx, by) in zip(route_xy, route_xy[1:]):
            dx, dy = bx - ax, by - ay
            t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / ((dx * dx + dy * dy) or 1.0)))
            nx, ny = ax + t * dx, ay + t * dy
            best = min(best, (math.hypot(px - nx, py - ny), nx, ny))
        return best

    side = 1.0 if landmark["rightM"] > 0 else -1.0
    for shift in sorted(range(-80, 81, 10), key=abs):
        for further in (0.0, 1.5, 3.0):
            index = min(range(len(points)), key=lambda i: abs(points[i][0] - landmark["atM"] - shift))
            (ax, ay), (bx, by) = route_xy[max(0, index - 1)], route_xy[min(len(points) - 1, index + 1)]
            along = math.hypot(bx - ax, by - ay) or 1.0
            out = landmark["rightM"] + side * further
            x, y = route_xy[index][0] + (by - ay) / along * out, route_xy[index][1] - (bx - ax) / along * out
            away, nx, ny = road_from(x, y)
            fx, fy = (nx - x) / (away or 1.0), (ny - y) / (away or 1.0)
            if all(road_from(x - fy * across + fx * front, y + fx * across + fy * front)[0] >= CLEAR_OF_ROAD_M
                   for across, front in corners) and not in_a_house(x, y):
                if shift or further:
                    print(f"   {landmark['kind']} at {landmark['atM']} m moved {shift} m along, {further} m out")
                return x, y
    raise SystemExit(f"no room beside the road for {landmark}")


def formentor_rule(elevation, slope):
    # The end of the Tramuntana: pine woods low down and in the valleys, bare grey-white limestone above.
    if elevation < 1.0:
        return WATER
    if slope > 0.55 or elevation > 230:
        return LIMESTONE
    if elevation < 110:
        return CONIFER
    return SCRUB


def flemish_rule(elevation, slope):
    # Fields and pastures; the few hilltops over 110 m are wooded.
    return FOREST if elevation > 110 and slope > 0.04 else FARMLAND


def city_rule(elevation, slope):
    return TOWN


def city_horizon_rule(elevation, slope):
    # Far from the city the hills are wooded.
    return FOREST if slope > 0.06 else TOWN


HORIZON_STEP_M = 400.0
HORIZON_MARGIN_M = 45000.0
HORIZON_ZOOM = 9


def horizon(spec, proj, xs, ys):
    """Heights and cover out to the far mountains, coarse, past the terrain."""
    step = HORIZON_STEP_M
    x0 = math.floor((min(xs) - HORIZON_MARGIN_M) / step) * step
    y0 = math.floor((min(ys) - HORIZON_MARGIN_M) / step) * step
    cols = int(math.ceil((max(xs) + HORIZON_MARGIN_M - x0) / step))
    rows = int(math.ceil((max(ys) + HORIZON_MARGIN_M - y0) / step))
    print(f"   horizon {cols}x{rows} at {step:.0f} m")
    heights = np.maximum(terrain_heights(proj, x0, y0, step, cols, rows, zoom=HORIZON_ZOOM), 0.0)
    slope = np.hypot(np.gradient(heights, step, axis=1), np.gradient(heights, step, axis=0))
    rule = np.vectorize(spec.get("horizon_rule", spec["rule"]), otypes=[np.uint8])
    return {"x0": x0, "y0": y0, "step": step, "cols": cols, "rows": rows,
            "heights": qt_compress(row_deltas(np.round(heights).astype(np.int64))),
            "classes": qt_compress(rule(heights, slope).tobytes())}


def add_horizon(course_id, spec):
    """Only the horizon, into a course built already (the rest left as it is)."""
    path = COURSE_DIR / f"{course_id}.json"
    course = json.loads(path.read_text(encoding="utf-8"))
    points = course["points"]
    proj = Projection(points[0][1], points[0][2])
    route_xy = [proj.to_map(p[1], p[2]) for p in points]
    print(f"[{course_id}] horizon")
    course["scenery"]["horizon"] = horizon(spec, proj, [p[0] for p in route_xy], [p[1] for p in route_xy])
    path.write_text(json.dumps(course, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
    print(f"[{course_id}] wrote {path.name}: {path.stat().st_size // 1024} KiB")


COURSES = {
    "central-park": {
        "regions": ["north-america/us/new-york", "north-america/us/new-jersey"],   # Geofabrik extracts
        "rule": city_rule, "horizon_rule": city_horizon_rule,
        "margin_m": 4000, "terrain_step_m": 100, "cover_margin_m": 1200,
        "near_buildings_m": 300, "near_min_m": 20, "tall_buildings_m": 4500, "tall_min_m": 90,
        "style": "newyork", "place_signs": False, "guard_rails": False,
        "landmarks": [
            {"kind": "fountain", "lat": 40.77406, "lon": -73.97087, "height": 8},    # Bethesda Fountain
            {"kind": "bowbridge", "lat": 40.77577, "lon": -73.97175, "height": 4},   # Bow Bridge, mid-span
            {"kind": "castle", "lat": 40.77943, "lon": -73.96913, "height": 20},     # Belvedere Castle
            # The skyline's own shapes, and the avenues beside the drive with their traffic (bearing: the way it runs).
            {"kind": "empirestate", "lat": 40.748567, "lon": -73.985665, "height": 443, "bearing": 118.9},
            {"kind": "chrysler", "lat": 40.751640, "lon": -73.975450, "height": 319, "bearing": 28.9},
            {"kind": "twintowers", "lat": 40.777960, "lon": -73.975132, "height": 122, "bearing": 28.9},
            {"kind": "twintowers", "lat": 40.788246, "lon": -73.967790, "height": 105, "bearing": 28.9},
            {"kind": "avenue", "lat": 40.781801, "lon": -73.960157, "height": 2, "bearing": 208.9},
            {"kind": "avenue", "lat": 40.783216, "lon": -73.959126, "height": 2, "bearing": 208.9},
            {"kind": "avenue", "lat": 40.784631, "lon": -73.958094, "height": 2, "bearing": 208.9},
            {"kind": "avenue", "lat": 40.786047, "lon": -73.957062, "height": 2, "bearing": 208.9},
            {"kind": "avenue", "lat": 40.775544, "lon": -73.976362, "height": 2, "bearing": 28.9},
            {"kind": "avenue", "lat": 40.776960, "lon": -73.975330, "height": 2, "bearing": 28.9},
            {"kind": "avenue", "lat": 40.794781, "lon": -73.962245, "height": 2, "bearing": 28.9},
            {"kind": "avenue", "lat": 40.796197, "lon": -73.961213, "height": 2, "bearing": 28.9},
            # A level lawn by the drive for the horse carriages' loop.
            {"kind": "carriagepath", "lat": 40.783089, "lon": -73.969361, "height": 2},
        ],
    },
    "longchamp": {
        "regions": ["europe/france/ile-de-france"],   # Geofabrik extracts
        "rule": city_rule, "horizon_rule": city_horizon_rule,
        "margin_m": 6000, "terrain_step_m": 100, "cover_margin_m": 2000,
        "near_buildings_m": 400, "tall_buildings_m": 7500, "tall_min_m": 60,
        "style": "paris", "place_signs": False, "guard_rails": False,
        "landmarks": [
            {"kind": "eiffel", "lat": 48.858370, "lon": 2.294481, "height": 330},
            # The Moulin de Longchamp, by the course; it stands in for the mill and the house beside it.
            {"kind": "windmill", "lat": 48.86379, "lon": 2.23523, "height": 20, "replaces": 18},
            # The racecourse: horses and rails by the road at its south end, on turf levelled to the road's height, and the great stand (its front is right of the bearing).
            {"kind": "racetrack", "lat": 48.852178, "lon": 2.234239, "height": 8, "bearing": 104.4, "level": 33.4},
            {"kind": "grandstand", "lat": 48.852439, "lon": 2.235440, "height": 16, "bearing": 104.4},
            {"kind": "grandstand", "lat": 48.861506, "lon": 2.231477, "height": 18, "bearing": 204.3, "replaces": 75},
        ],
    },
    "mont-royal": {
        "regions": ["https://download.bbbike.org/osm/bbbike/Montreal/Montreal.osm.pbf"],   # Quebec is 1.2 GB
        "rule": city_rule, "horizon_rule": city_horizon_rule,
        "margin_m": 6000, "terrain_step_m": 100, "cover_margin_m": 2000,
        "near_buildings_m": 300, "tall_buildings_m": 5000, "tall_min_m": 60,
        "style": "montreal", "place_signs": False, "guard_rails": False,
        "landmarks": [
            {"kind": "cross", "lat": 45.50878, "lon": -73.58735, "height": 31},   # Croix du mont Royal
            # Saint Joseph's Oratory, across the valley; it stands in for its map building.
            {"kind": "dome", "lat": 45.4922, "lon": -73.6175, "height": 97, "replaces": 1},
            # The transmitter tower near the top of the mountain.
            {"kind": "lattice", "lat": 45.505373, "lon": -73.5915072, "height": 100},
            # Sir George-Etienne Cartier's monument, moved some 100 m to the roadside so the trees leave it in
            # sight from the line, and the Olympic Stadium's leaning tower across the city, twice its size to be made out.
            {"kind": "cartier", "lat": 45.514992, "lon": -73.585838, "height": 30},
            {"kind": "olympicstadium", "lat": 45.55952, "lon": -73.55212, "height": 360, "bearing": 168},
        ],
    },
    "flanders": {
        "regions": ["europe/belgium"],   # Geofabrik extracts
        "rule": flemish_rule,
        "margin_m": 9000, "terrain_step_m": 100, "cover_margin_m": 2000,
        "near_buildings_m": 350, "tall_buildings_m": 0, "tall_min_m": 0,
        "style": "flemish", "place_signs": True, "guard_rails": False,
        # The lower Kwaremont is a sunken lane between earth banks; paddocks with white fences up the Paterberg (photographs).
        "earth_banks": [(1930, 2250)], "white_fences_m": [[6530, 6800]],
        "landmarks": [
            # Sint-Amandus on Kwaremont's square, and Berchem's church; they stand in for their map buildings.
            {"kind": "brickchurch", "lat": 50.77637, "lon": 3.52425, "height": 30, "replaces": 14},
            {"kind": "brickchurch", "lat": 50.79080, "lon": 3.50860, "height": 38, "replaces": 14},
            # The cyclists' chapel (Lieve Vrouw van de Fietsers) at the foot of the Kwaremont.
            {"kind": "roadchapel", "lat": 50.78395, "lon": 3.52525, "height": 6, "replaces": 5},
            # Race day: flags up both climbs, and the marquee on the plateau past the village.
            *({"kind": "flandersflags", "atM": at, "rightM": right, "height": 7}
              for at, right in ((60, 9.0), (1700, -9.0), (1960, 9.5), (2140, -9.5), (3060, 9.0), (3190, -9.0),
                                (6400, 10.0), (6560, -9.5), (6700, 9.5), (6850, 12.0))),
            {"kind": "racetent", "atM": 2960, "rightM": 26.0, "height": 8, "replaces": 14},
            {"kind": "racetent", "atM": 6860, "rightM": -30.0, "height": 8, "replaces": 14},
        ],
    },
    "lake-minnewanka": {
        "regions": ["north-america/canada/alberta"],   # Geofabrik extracts
        "rule": rockies_rule, "winter": True,
        "copernicus": "N51_00_W116_00",   # the terrain tiles have the lake 48 m too high
        "margin_m": 15000, "terrain_step_m": 100, "cover_margin_m": 2500,
        "near_buildings_m": 250, "tall_buildings_m": 0, "tall_min_m": 0,
        "style": "alpine", "place_signs": True, "guard_rails": True,
        "landmarks": [
            # A lodge where the road bends, and a level clearing by the road for the cross-country skiers' loop.
            {"kind": "lodge", "lat": 51.226407, "lon": -115.504838, "height": 13},
            {"kind": "skitrail", "lat": 51.228318, "lon": -115.502384, "height": 2},
        ],
    },
    "alpe-dhuez": {
        "regions": ["europe/france/rhone-alpes"],   # Geofabrik extracts
        "rule": alpine_rule,
        "margin_m": 15000, "terrain_step_m": 100, "cover_margin_m": 2000,
        "near_buildings_m": 250, "tall_buildings_m": 0, "tall_min_m": 0,
        "style": "alpine", "place_signs": True, "guard_rails": True,
        # The 21 numbered hairpins, counted down from the bottom.
        "hairpins_from": 21,
        # The lower bends, cut into the rock (photographs from the road); above La Garde it is grass and woods.
        "rock_cuttings": [(2130, 3370)], "rock_rise_m": 6.0,
        "landmarks": [
            # Notre-Dame des Neiges, above the last kilometre; it stands in for its map building.
            {"kind": "chapel", "lat": 45.08961, "lon": 6.06878, "height": 27, "replaces": 1},
            # The parish churches on the climb: Saint-Pierre at La Garde, Saint-Ferreol at Huez.
            {"kind": "whitechurch", "lat": 45.067039, "lon": 6.044183, "height": 22, "replaces": 6},
            {"kind": "mountainchurch", "lat": 45.077434, "lon": 6.053252, "height": 24, "replaces": 6},
        ],
    },
    "milan-sanremo": {
        "regions": ["europe/italy/nord-ovest"],   # Geofabrik extracts
        "rule": riviera_rule,
        "margin_m": 12000, "terrain_step_m": 100, "cover_margin_m": 2000,
        "near_buildings_m": 180, "tall_buildings_m": 0, "tall_min_m": 0,
        "style": "riviera", "place_signs": True, "guard_rails": True,
        "landmarks": [
            # The Torre dell'Arma, the watchtower on the point at Arma di Taggia.
            {"kind": "watchtower", "lat": 43.828413, "lon": 7.845721, "height": 12, "replaces": 5},
            # The lighthouse on Capo dell'Arma, with its keeper's house.
            {"kind": "lighthouse", "lat": 43.817313, "lon": 7.831732, "height": 22, "replaces": 10},
            # Villa Nobel, on the Corso Cavallotti into Sanremo.
            {"kind": "villa", "lat": 43.821248, "lon": 7.792755, "height": 18, "replaces": 4},
            # The co-cathedral of San Siro and its bell tower, by the finish.
            {"kind": "cathedral", "lat": 43.816817, "lon": 7.774201, "height": 42, "replaces": 8},
        ],
    },
    "cap-de-formentor": {
        "regions": ["europe/spain/islas-baleares"],   # Geofabrik extracts
        "rule": formentor_rule,
        "margin_m": 12000, "terrain_step_m": 100, "cover_margin_m": 2000,
        "near_buildings_m": 220, "tall_buildings_m": 0, "tall_min_m": 0,
        "style": "mallorca", "place_signs": True, "guard_rails": True,
        # Es Colomer, the rock in the sea below its viewpoint.
        "islets": [{"lat": 39.94508, "lon": 3.13118, "radius_m": 85, "height_m": 115}],
        # As in photographs from the road: cut into the rock up both climbs and along the cape.
        "rock_cuttings": [(2900, 3480), (3680, 4900), (13590, 13690), (13930, 15300), (17000, 18700)],
        # The stone walls below the lighthouse have battlements.
        "battlements": (18800, 19420),
        "rocky": [(2700, 5500), (12700, 15400)],
        # Open rock at the viewpoint: the map's wood is a few pines among it.
        "clearings": [{"lat": 39.9296, "lon": 3.1125, "radius_m": 420}],
        "landmarks": [
            # Far de Formentor, on its cliff at the end of the road.
            {"kind": "formentorlight", "lat": 39.96137, "lon": 3.21229, "height": 22, "replaces": 25, "ground_m": 182.5, "ledge_m": 32},
            # The monument to Antonio Parietti, who built the road:
            # really 50 m off it at the coll, here beside it past the crowd.
            {"kind": "parietti", "atM": 5540, "rightM": -11.0, "height": 6},
            # The Talaia d'Albercutx, the old watchtower on the peak above the Coll de la Creueta.
            {"kind": "watchtower", "lat": 39.92876, "lon": 3.11719, "height": 12, "replaces": 8},
        ],
    },
    "mont-ventoux": {
        "regions": ["europe/france/provence-alpes-cote-d-azur"],   # Geofabrik extracts
        "rule": ventoux_rule,
        "margin_m": 15000, "terrain_step_m": 100, "cover_margin_m": 2000,
        "near_buildings_m": 250, "tall_buildings_m": 0, "tall_min_m": 0,
        "style": "provence", "place_signs": True, "guard_rails": True,
        "landmarks": [
            # The red and white TDF mast on the summit station.
            {"kind": "mast", "lat": 44.17376, "lon": 5.27778, "height": 78},
            # Chalet Reynard, where the forest ends; it stands in for the restaurant's two buildings.
            {"kind": "chalet", "lat": 44.15246, "lon": 5.31903, "height": 12, "replaces": 16},
            # The Tom Simpson memorial, a granite stele 1.4 km below the top.
            {"kind": "memorial", "lat": 44.169711, "lon": 5.28618, "height": 2.8},
        ],
        # Snow poles line the road from Chalet Reynard to the summit (course metres).
        "snow_poles_m": [15400, 21400],
    },
    # A rowing course: the course runs on water, so nothing stands on it
    # (no barriers, lamps or shopfronts); Montreal's towers across the river.
    "montreal-olympic-basin": {
        "regions": ["https://download.bbbike.org/osm/bbbike/Montreal/Montreal.osm.pbf"],
        "rule": city_rule, "horizon_rule": city_horizon_rule,
        "margin_m": 6000, "terrain_step_m": 100, "cover_margin_m": 2000,
        "near_buildings_m": 400, "tall_buildings_m": 5000, "tall_min_m": 60,
        "style": "montreal", "place_signs": False, "guard_rails": False,
        "water": True,
        "landmarks": [],
    },
}

TERRAIN_ATTRIBUTION = ("Terrain: AWS Terrain Tiles (SRTM by NASA, EU-DEM by Copernicus, USGS 3DEP, "
                       "and others).")
COPERNICUS_ATTRIBUTION = " Copernicus DEM © DLR e.V. and Airbus Defence and Space GmbH, provided under COPERNICUS by the European Union and ESA."


def cached(key, fetch):
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    path = CACHE_DIR / hashlib.sha1(key.encode()).hexdigest()
    if path.exists():
        return path.read_bytes()
    data = fetch()
    path.write_bytes(data)
    return data


def fetch_url(url, data=None, attempts=4):
    for attempt in range(attempts):
        try:
            request = urllib.request.Request(url, data=data, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(request, timeout=300) as response:
                return response.read()
        except Exception as error:   # Overpass sheds load with 429/502/504
            print(f"   retry {attempt + 1}: {error}")
            time.sleep(15 * (attempt + 1))
    raise RuntimeError(f"download failed: {url}")


def http_get(url):
    return cached(url, lambda: fetch_url(url))


class Projection:
    """The course's map metres: x east, y north of its first point."""

    def __init__(self, lat0, lon0):
        self.lat0, self.lon0 = lat0, lon0
        self.lon_scale = M_PER_DEG_LON_EQ * math.cos(math.radians(lat0))

    def to_map(self, lat, lon):
        return (lon - self.lon0) * self.lon_scale, (lat - self.lat0) * M_PER_DEG_LAT

    def to_geo(self, x, y):
        return self.lat0 + y / M_PER_DEG_LAT, self.lon0 + x / self.lon_scale


def qt_compress(raw):
    return base64.b64encode(struct.pack(">I", len(raw)) + zlib.compress(raw, 9)).decode()


def row_deltas(grid):
    """int16 differences from the cell to the west (the first of each row is
    absolute): smooth ground compresses several times better."""
    deltas = np.diff(grid, axis=1, prepend=0)
    return deltas.astype("<i2").tobytes()


# ---- terrain -------------------------------------------------------------

def tile_xy(lat, lon, zoom):
    n = 2 ** zoom
    x = (lon + 180.0) / 360.0 * n
    y = (1.0 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2.0 * n
    return x, y


def terrain_heights(proj, x0, y0, step, cols, rows, zoom=TERRAIN_ZOOM):
    lat_a, lon_a = proj.to_geo(x0, y0)
    lat_b, lon_b = proj.to_geo(x0 + step * cols, y0 + step * rows)
    tx_a, ty_b = tile_xy(min(lat_a, lat_b), min(lon_a, lon_b), zoom)
    tx_b, ty_a = tile_xy(max(lat_a, lat_b), max(lon_a, lon_b), zoom)
    tiles_x = range(int(tx_a), int(tx_b) + 1)
    tiles_y = range(int(ty_a), int(ty_b) + 1)
    mosaic = np.zeros((len(tiles_y) * 256, len(tiles_x) * 256), dtype=np.float64)
    print(f"   {len(tiles_x) * len(tiles_y)} terrain tiles")
    for j, ty in enumerate(tiles_y):
        for i, tx in enumerate(tiles_x):
            png = http_get(TERRARIUM.format(z=zoom, x=tx, y=ty))
            rgb = np.asarray(Image.open(io.BytesIO(png)).convert("RGB")).astype(np.float64)
            mosaic[j * 256:(j + 1) * 256, i * 256:(i + 1) * 256] = (
                rgb[..., 0] * 256 + rgb[..., 1] + rgb[..., 2] / 256 - 32768)
    ys = y0 + step * (np.arange(rows) + 0.5)
    xs = x0 + step * (np.arange(cols) + 0.5)
    gx, gy = np.meshgrid(xs, ys)
    lat = proj.lat0 + gy / M_PER_DEG_LAT
    lon = proj.lon0 + gx / proj.lon_scale
    n = 2 ** zoom
    px = ((lon + 180.0) / 360.0 * n - tiles_x.start) * 256 - 0.5
    py = ((1.0 - np.arcsinh(np.tan(np.radians(lat))) / np.pi) / 2.0 * n - tiles_y.start) * 256 - 0.5
    ix = np.clip(np.floor(px).astype(int), 0, mosaic.shape[1] - 2)
    iy = np.clip(np.floor(py).astype(int), 0, mosaic.shape[0] - 2)
    fx = np.clip(px - ix, 0, 1)
    fy = np.clip(py - iy, 0, 1)
    top = mosaic[iy, ix] * (1 - fx) + mosaic[iy, ix + 1] * fx
    bottom = mosaic[iy + 1, ix] * (1 - fx) + mosaic[iy + 1, ix + 1] * fx
    return top * (1 - fy) + bottom * fy


def copernicus_heights(proj, x0, y0, step, cols, rows, square):
    """Heights from one Copernicus square, where the terrain tiles are wrong."""
    image = np.asarray(Image.open(io.BytesIO(http_get(COPERNICUS.format(square=square)))), dtype=np.float64)
    south = float(square[1:3]) * (1 if square[0] == "N" else -1)
    west = float(square[8:11]) * (1 if square[7] == "E" else -1)
    gx, gy = np.meshgrid(x0 + step * (np.arange(cols) + 0.5), y0 + step * (np.arange(rows) + 0.5))
    px = (proj.lon0 + gx / proj.lon_scale - west) * image.shape[1] - 0.5
    py = (south + 1.0 - proj.lat0 - gy / M_PER_DEG_LAT) * image.shape[0] - 0.5
    if px.min() < -1 or py.min() < -1 or px.max() > image.shape[1] or py.max() > image.shape[0]:
        raise SystemExit(f"the course's surroundings reach out of {square}")
    # It has the treetops in it: a narrow stand beside a clearing reads as a
    # spike. The lowest of each cell's neighbours, then the highest of those,
    # takes off what is narrower than three cells and leaves the hills.
    def nearby(grid, pick):
        padded = np.pad(grid, 1, mode="edge")
        rows_in, cols_in = grid.shape
        return pick([padded[1 + dy:1 + dy + rows_in, 1 + dx:1 + dx + cols_in] for dy in (-1, 0, 1) for dx in (-1, 0, 1)], axis=0)
    image = nearby(nearby(image, np.min), np.max)
    ix = np.clip(np.floor(px).astype(int), 0, image.shape[1] - 2)
    iy = np.clip(np.floor(py).astype(int), 0, image.shape[0] - 2)
    fx, fy = np.clip(px - ix, 0, 1), np.clip(py - iy, 0, 1)
    top = image[iy, ix] * (1 - fx) + image[iy, ix + 1] * fx
    bottom = image[iy + 1, ix] * (1 - fx) + image[iy + 1, ix + 1] * fx
    return top * (1 - fy) + bottom * fy


def distance_to_route(gx, gy, route_xy):
    """Distance from each grid point to the road, and the road index nearest."""
    best = np.full(gx.shape, np.inf)
    nearest = np.zeros(gx.shape, dtype=np.int64)
    for index in range(1, len(route_xy)):
        ax, ay = route_xy[index - 1]
        bx, by = route_xy[index]
        dx, dy = bx - ax, by - ay
        length_sq = dx * dx + dy * dy
        t = np.clip(((gx - ax) * dx + (gy - ay) * dy) / length_sq, 0, 1) if length_sq > 0 else 0
        d = np.hypot(gx - (ax + t * dx), gy - (ay + t * dy))
        closer = d < best
        best = np.where(closer, d, best)
        nearest = np.where(closer, index, nearest)
    return best, nearest


def distance_to_open_road(gx, gy, route_xy, covered):
    """distance_to_route(), leaving out the stretches in a tunnel."""
    if not any(covered):
        return distance_to_route(gx, gy, route_xy)
    best, nearest, start = np.full(gx.shape, np.inf), np.zeros(gx.shape, dtype=int), 0
    while start < len(covered):
        end = start
        while end < len(covered) and covered[end] == covered[start]:
            end += 1
        if not covered[start]:
            distance, index = distance_to_route(gx, gy, route_xy[start:end + 1])
            nearest = np.where(distance < best, index + start, nearest)
            best = np.minimum(best, distance)
        start = end
    return best, nearest


def road_level_round(gx, gy, route_xy, elevations, reach, covered):
    """The road's level carried out to each grid point within reach: every
    stretch in sight counts, the nearer the more, so the ground between two
    legs of a switchback slopes from one to the other. By the nearest leg
    alone it stood in two shelves with a cliff where they met."""
    total, weights = np.zeros(gx.shape), np.zeros(gx.shape)
    for index in range(1, len(route_xy)):
        if covered[index - 1]:
            continue
        ax, ay = route_xy[index - 1]
        bx, by = route_xy[index]
        dx, dy = bx - ax, by - ay
        length_sq = dx * dx + dy * dy
        t = np.clip(((gx - ax) * dx + (gy - ay) * dy) / length_sq, 0, 1) if length_sq > 0 else 0
        d = np.hypot(gx - (ax + t * dx), gy - (ay + t * dy))
        weight = np.where(d < reach, 1.0 / np.maximum(d, 3.0) ** 4 * np.clip(1.0 - d / reach, 0, 1), 0.0)
        total += weight * (elevations[index - 1] + (elevations[index] - elevations[index - 1]) * t)
        weights += weight
    return np.where(weights > 0, total / np.maximum(weights, 1e-30), 0.0)


# ---- land cover from OSM -------------------------------------------------

def under_snow(cover):
    """Winter: open ground lies under snow, a wood here is spruce and pine, and water is drawn as ice."""
    cover = np.where(np.isin(cover, (MEADOW, PARK, FARMLAND, SCRUB)), SNOW, cover)
    return np.where(cover == FOREST, CONIFER, cover).astype(np.uint8)


def cover_class(tags):
    landuse, natural, leisure = tags.get("landuse"), tags.get("natural"), tags.get("leisure")
    if natural == "water" or landuse in ("reservoir", "basin") or tags.get("waterway") == "riverbank":
        return WATER
    if natural == "glacier":
        return SNOW
    if landuse == "forest" or natural == "wood":
        return CONIFER if tags.get("leaf_type") == "needleleaved" else FOREST
    if natural in ("bare_rock", "scree", "shingle", "sand", "rock"):
        return ROCK
    if natural in ("scrub", "heath"):
        return SCRUB
    if natural in ("grassland", "fell") or landuse in ("meadow", "grass", "recreation_ground", "village_green"):
        return MEADOW
    if landuse == "vineyard":
        return VINEYARD
    if landuse in ("farmland", "orchard", "allotments", "farmyard", "greenhouse_horticulture"):
        return FARMLAND
    if leisure in ("park", "garden", "golf_course", "nature_reserve"):
        return PARK
    if leisure in ("pitch", "track"):
        return MEADOW
    if landuse in ("residential", "commercial", "industrial", "retail", "construction", "railway"):
        return TOWN
    return None


def join_rings(ways):
    """Joins member ways (lists of (lat, lon)) end to end into closed rings."""
    rings, open_ways = [], [list(w) for w in ways if len(w) >= 2]
    while open_ways:
        ring = open_ways.pop()
        changed = True
        while ring[0] != ring[-1] and changed:
            changed = False
            for k, other in enumerate(open_ways):
                if other[0] == ring[-1]:
                    ring += other[1:]
                elif other[-1] == ring[-1]:
                    ring += other[::-1][1:]
                elif other[-1] == ring[0]:
                    ring = other[:-1] + ring
                elif other[0] == ring[0]:
                    ring = other[::-1][:-1] + ring
                else:
                    continue
                open_ways.pop(k)
                changed = True
                break
        if len(ring) >= 4:
            rings.append(ring)
    return rings


def cover_polygons(south, west, north, east):
    box = (south, west, north, east)
    ways = OSM.select({"way"}, lambda t: "landuse" in t or "natural" in t
                      or re.search("park|garden|golf_course|pitch|track|nature_reserve", t.get("leisure", ""))
                      or t.get("waterway") == "riverbank", box=box)
    relations = OSM.select({"relation"}, lambda t: t.get("type") == "multipolygon" and (
        "landuse" in t or "natural" in t or re.search("park|garden|golf_course|nature_reserve", t.get("leisure", ""))),
        box=box)
    polygons = []   # (class, outer rings, inner rings)
    for element in ways + relations:
        kind = cover_class(element.get("tags", {}))
        if kind is None:
            continue
        if element["type"] == "way":
            geometry = [(p["lat"], p["lon"]) for p in element.get("geometry", [])]
            if len(geometry) >= 4 and geometry[0] == geometry[-1]:
                polygons.append((kind, [geometry], []))
        else:
            outer = [[(p["lat"], p["lon"]) for p in m.get("geometry", [])]
                     for m in element.get("members", []) if m.get("role") == "outer" and m.get("geometry")]
            inner = [[(p["lat"], p["lon"]) for p in m.get("geometry", [])]
                     for m in element.get("members", []) if m.get("role") == "inner" and m.get("geometry")]
            polygons.append((kind, join_rings(outer), join_rings(inner)))
    return polygons


def rasterise_cover(polygons, proj, x0, y0, step, cols, rows):
    image = Image.new("L", (cols, rows), 0)
    draw = ImageDraw.Draw(image)

    def pixels(ring):
        out = []
        for lat, lon in ring:
            x, y = proj.to_map(lat, lon)
            out.append(((x - x0) / step, (y0 + rows * step - y) / step))   # row 0 = north
        return out

    def area(ring):
        pts = pixels(ring)
        return abs(sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(pts, pts[1:] + pts[:1]))) / 2

    # Big areas first, so a park inside a town or a lake in a forest wins.
    # A park is only what it is not otherwise mapped as: the woods and lakes
    # inside it stay, even when they are mapped bigger than the park.
    ordered = sorted(polygons, key=lambda p: -sum(area(r) for r in p[1]))
    for kind, outers, inners in ordered:
        if kind == PARK:
            mask = Image.new("1", (cols, rows), 0)
            masked = ImageDraw.Draw(mask)
            for ring in outers:
                masked.polygon(pixels(ring), fill=1)
            for ring in inners:
                masked.polygon(pixels(ring), fill=0)
            under = np.asarray(image)
            keep = np.isin(under, (FOREST, CONIFER, WATER))
            image = Image.fromarray(np.where(np.asarray(mask) & ~keep, PARK, under).astype(np.uint8))
            draw = ImageDraw.Draw(image)
            continue
        for ring in outers:
            draw.polygon(pixels(ring), fill=kind)
        for ring in inners:
            draw.polygon(pixels(ring), fill=0)
    # Water over the land again: a patch of grass or wood mapped across the
    # edge of a pond must not cover it (Turtle Pond). Its islands stay land.
    for kind, outers, inners in polygons:
        if kind != WATER:
            continue
        mask = Image.new("1", (cols, rows), 0)
        masked = ImageDraw.Draw(mask)
        for ring in outers:
            masked.polygon(pixels(ring), fill=1)
        for ring in inners:
            masked.polygon(pixels(ring), fill=0)
        image = Image.fromarray(np.where(np.asarray(mask), WATER, np.asarray(image)).astype(np.uint8))
    # Row 0 of the stored grid is the south edge.
    return np.flipud(np.asarray(image)).copy()


# ---- buildings -----------------------------------------------------------

def building_height(tags):
    def number(text):
        try:
            return float(str(text).replace("m", "").strip().split(";")[0])
        except ValueError:
            return None
    height = number(tags.get("height", ""))
    if height:
        return height
    levels = number(tags.get("building:levels", ""))
    if levels:
        return levels * 3.2 + 1.5
    if tags.get("building") in ("church", "cathedral"):
        return 18.0
    if tags.get("building") in ("shed", "garage", "garages", "hut", "roof", "carport"):
        return 3.0
    return 8.0


def convex_hull(points):
    points = sorted(set(points))
    if len(points) < 3:
        return points

    def cross(o, a, b):
        return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])
    lower, upper = [], []
    for p in points:
        while len(lower) >= 2 and cross(lower[-2], lower[-1], p) <= 0:
            lower.pop()
        lower.append(p)
    for p in reversed(points):
        while len(upper) >= 2 and cross(upper[-2], upper[-1], p) <= 0:
            upper.pop()
        upper.append(p)
    return lower[:-1] + upper[:-1]


def simplify_hull(hull, max_points=10):
    """Drops the corners that change the outline least until \a max_points remain."""
    hull = list(hull)
    while len(hull) > max_points:
        def loss(k):
            a, b, c = hull[k - 1], hull[k], hull[(k + 1) % len(hull)]
            return abs((b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]))
        hull.pop(min(range(len(hull)), key=loss))
    return hull


def simplify_outline(points, tolerance=1.5):
    """Douglas-Peucker on a closed outline (no repeated end point)."""
    def reduce(chain):
        if len(chain) < 3:
            return chain
        a, b = chain[0], chain[-1]
        dx, dy = b[0] - a[0], b[1] - a[1]
        length = math.hypot(dx, dy) or 1e-9
        worst, worst_d = 0, -1.0
        for k in range(1, len(chain) - 1):
            d = abs(dy * (chain[k][0] - a[0]) - dx * (chain[k][1] - a[1])) / length
            if d > worst_d:
                worst, worst_d = k, d
        if worst_d <= tolerance:
            return [a, b]
        return reduce(chain[:worst + 1])[:-1] + reduce(chain[worst:])
    if len(points) < 4:
        return list(points)
    far = max(range(len(points)), key=lambda k: math.hypot(points[k][0] - points[0][0], points[k][1] - points[0][1]))
    first = reduce(points[:far + 1])
    second = reduce(points[far:] + [points[0]])
    return first[:-1] + second[:-1]


def signed_area(points):
    return sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(points, points[1:] + points[:1])) / 2


def is_convex(polygon):
    """Every corner turns left and it winds round once (no star shapes)."""
    n = len(polygon)
    if n < 3:
        return False
    for k in range(n):
        a, b, c = polygon[k - 1], polygon[k], polygon[(k + 1) % n]
        if (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0]) < -1e-6:
            return False
    area = signed_area(polygon)
    return area > 0 and abs(area - polygon_area(convex_hull(polygon))) <= 0.01 * area + 1e-6


def convex_pieces(outline):
    """Splits an anticlockwise outline into convex pieces: ear clipping, then
    merging triangles back while they stay convex (Hertel-Mehlhorn). A bent
    terrace stays a bent terrace instead of a wedge of its hull."""
    if is_convex(outline):
        return [outline]
    remaining = list(outline)
    triangles = []

    def inside(p, a, b, c):
        def side(u, v, w):
            return (v[0] - u[0]) * (w[1] - u[1]) - (v[1] - u[1]) * (w[0] - u[0])
        return side(a, b, p) >= 0 and side(b, c, p) >= 0 and side(c, a, p) >= 0
    guard = 0
    while len(remaining) > 3 and guard < 1000:
        guard += 1
        n = len(remaining)
        for k in range(n):
            a, b, c = remaining[k - 1], remaining[k], remaining[(k + 1) % n]
            if (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0]) <= 1e-9:
                continue
            if any(inside(p, a, b, c) for p in remaining if p not in (a, b, c)):
                continue
            triangles.append([a, b, c])
            remaining.pop(k)
            break
        else:
            return None   # not a simple outline: fall back to the hull
    triangles.append(remaining)
    pieces = triangles
    merged = True
    while merged:
        merged = False
        for i in range(len(pieces)):
            for j in range(i + 1, len(pieces)):
                p, q = pieces[i], pieces[j]
                for k in range(len(p)):
                    u, v = p[k], p[(k + 1) % len(p)]
                    if v in q and u in q and q[(q.index(v) + 1) % len(q)] == u:
                        around = q[q.index(u) + 1:] + q[:q.index(u) + 1]   # from after u, round to u
                        joined = p[:k + 1] + around[:around.index(v)] + p[k + 1:]
                        if is_convex(joined):
                            pieces[i] = joined
                            pieces.pop(j)
                            merged = True
                        break
                if merged:
                    break
            if merged:
                break
    return pieces


def footprint_pieces(points):
    """Convex pieces of a building outline: its hull when that is close to the
    real shape, else the real (simplified) outline cut into convex parts."""
    hull = convex_hull(points)
    if len(hull) < 3:
        return []
    outline = [p for k, p in enumerate(points) if k == 0 or p != points[k - 1]]
    if len(outline) > 1 and outline[0] == outline[-1]:
        outline.pop()
    outline = simplify_outline(outline)
    if len(outline) < 3 or polygon_area(outline) > 0.8 * polygon_area(hull):
        return [simplify_hull(hull)]
    if signed_area(outline) < 0:
        outline.reverse()
    pieces = convex_pieces(outline)
    # An outline OSM draws oddly (touching itself, doubled back) can split
    # into nonsense; then the plain hull it is.
    if not pieces or not all(is_convex(piece) for piece in pieces) \
            or abs(sum(polygon_area(piece) for piece in pieces) - polygon_area(outline)) > 0.03 * polygon_area(outline):
        return [simplify_hull(hull)]
    return [simplify_hull(piece) for piece in pieces]


# Walls and roofs (0xRRGGBB) by the look of the place; small buildings get a
# pitched roof where that is the local way.
STYLES = {
    "newyork": {"walls": [0xa0624c, 0x7a5545, 0xd6ccb6, 0x8a9fb4, 0xa8aaad, 0xc9b79c],
                "roofs": [0x5a5a5e], "pitched_below_m": 0, "tower_walls": [0x8a9fb4, 0x9fb3c4, 0xb8bcc0, 0xc9c0ae]},
    "paris": {"walls": [0xe0d6be, 0xd2c7ae, 0xe8e0cc], "roofs": [0x7d8690],
              "pitched_below_m": 10, "tower_walls": [0x8fa6ba, 0xa9b6c2, 0x7d93a8]},
    "alpine": {"walls": [0xece6da, 0xe2d9c6, 0x8a5e3c, 0xd8cfbd], "roofs": [0x55555a, 0x6b5a4a],
               "pitched_below_m": 16, "tower_walls": [0xece6da]},
    "montreal": {"walls": [0x9a5a42, 0xa86a4e, 0x7a4a3a, 0x8c8478, 0xb0a48e, 0xc9b79c],
                 "roofs": [0x5a5a5e], "pitched_below_m": 0, "tower_walls": [0x8a9fb4, 0x9fb3c4, 0xb8bcc0, 0x6f7f8f]},
    "riviera": {"walls": [0xe8c48a, 0xe0a882, 0xd98f6e, 0xf0dcb0, 0xe6b8a0, 0xd8cfbd], "roofs": [0xb55a3c, 0xa8533a, 0x9a6a50],
                "pitched_below_m": 14, "tower_walls": [0xe8c48a]},
    "mallorca": {"walls": [0xe6d3ac, 0xd9c08f, 0xf1ebdd, 0xf4efe4, 0xdcc7a0], "roofs": [0xc08a5c, 0xb5784c, 0xa96c46],
                 "pitched_below_m": 14, "tower_walls": [0xe6d3ac]},
    "flemish": {"walls": [0xa8614a, 0x94584a, 0xb97f66, 0xc29a74, 0xece6da, 0xa86f58, 0xb58a70, 0xe6dcc6], "roofs": [0xa04a34, 0x8c4432, 0x50525a, 0x5a4a46],
                "pitched_below_m": 14, "tower_walls": [0xa35a44]},
    "provence": {"walls": [0xe3cfa6, 0xd9bf93, 0xeadcc0, 0xcfae84], "roofs": [0xb55a3c, 0xa8533a, 0xc06a48],
                 "pitched_below_m": 13, "tower_walls": [0xe3cfa6]},
}

NAMED_COLOURS = {"white": 0xf2f2f2, "grey": 0x9a9a9a, "gray": 0x9a9a9a, "red": 0xa8473a, "brown": 0x7a5a42,
                 "beige": 0xd8ccb0, "yellow": 0xe0c878, "black": 0x3a3a3a, "darkgrey": 0x6a6a6a,
                 "darkgray": 0x6a6a6a, "lightgrey": 0xc4c4c4, "lightgray": 0xc4c4c4, "silver": 0xb8bcc0,
                 "blue": 0x6a86a8, "green": 0x6a8a5a, "orange": 0xc8783c, "tan": 0xc8b08a, "cream": 0xeee4cc}


def tag_colour(text):
    if not text:
        return None
    text = text.strip().lower()
    if text.startswith("#") and len(text) in (4, 7):
        if len(text) == 4:
            text = "#" + "".join(c * 2 for c in text[1:])
        try:
            return int(text[1:], 16)
        except ValueError:
            return None
    return NAMED_COLOURS.get(text)


def building_look(element, height, style):
    tags = element.get("tags", {})
    pick = lambda options, salt: options[(element["id"] * 2654435761 + salt) % len(options)]
    tall = height >= 40
    wall = tag_colour(tags.get("building:colour")) or pick(style["tower_walls" if tall else "walls"], 1)
    roof = tag_colour(tags.get("roof:colour")) or pick(style["roofs"], 2)
    shape = tags.get("roof:shape", "")
    if shape in ("gabled", "hipped", "pyramidal", "gambrel", "mansard", "half-hipped", "saltbox", "skillion"):
        pitched = 1
    elif shape == "flat":
        pitched = 0
    else:
        pitched = 1 if height <= style["pitched_below_m"] else 0
    return wall, roof, pitched


ROAD_CLEARANCE_M = 6.5   # road half width, verge posts and a pavement


def polygon_area(points):
    return abs(sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(points, points[1:] + points[:1]))) / 2


def clear_of_road(hull, route_xy, further=0.0):
    """Cuts a convex footprint back from every stretch of road it comes
    within ROAD_CLEARANCE_M of; the road line comes from routing and the
    buildings from OSM, so they do not always agree by a few metres."""
    clearance = ROAD_CLEARANCE_M + further
    if not hull:
        return hull
    cx = sum(p[0] for p in hull) / len(hull)
    cy = sum(p[1] for p in hull) / len(hull)
    reach = max(math.hypot(p[0] - cx, p[1] - cy) for p in hull) + clearance
    for a, b in zip(route_xy, route_xy[1:]):
        dx, dy = b[0] - a[0], b[1] - a[1]
        length = math.hypot(dx, dy)
        if length < 0.01:
            continue
        t = max(0.0, min(1.0, ((cx - a[0]) * dx + (cy - a[1]) * dy) / (length * length)))
        if math.hypot(cx - (a[0] + t * dx), cy - (a[1] + t * dy)) > reach:
            continue
        # Keep what lies beyond the clearance line on the building's side,
        # and past the ends of the stretch keep what is clear of its end.
        nx, ny = -dy / length, dx / length
        side = 1.0 if (cx - a[0]) * nx + (cy - a[1]) * ny >= 0 else -1.0
        def inside(p):
            along = ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length
            if along < -clearance or along > length + clearance:
                return True
            return side * ((p[0] - a[0]) * nx + (p[1] - a[1]) * ny) >= clearance
        def cross(p, q):
            # Where p-q meets the clearance line.
            dp = side * ((p[0] - a[0]) * nx + (p[1] - a[1]) * ny) - clearance
            dq = side * ((q[0] - a[0]) * nx + (q[1] - a[1]) * ny) - clearance
            # Kept on the edge: past a stretch's end the kept region is not a
            # plain half plane, and an unclamped crossing can fly off.
            u = min(1.0, max(0.0, dp / (dp - dq))) if dp != dq else 0.0
            return (p[0] + (q[0] - p[0]) * u, p[1] + (q[1] - p[1]) * u)
        clipped = []
        for k, p in enumerate(hull):
            q = hull[(k + 1) % len(hull)]
            if inside(p):
                clipped.append(p)
                if not inside(q):
                    clipped.append(cross(p, q))
            elif inside(q):
                clipped.append(cross(p, q))
        hull = clipped
        if len(hull) < 3:
            return []
    return hull


def too_close(hull, route_xy):
    """Whether any wall still comes onto the road; such a building is left out."""
    def distance(p):
        best = math.inf
        for a, b in zip(route_xy, route_xy[1:]):
            dx, dy = b[0] - a[0], b[1] - a[1]
            length_sq = dx * dx + dy * dy
            t = max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length_sq)) if length_sq else 0.0
            best = min(best, math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy))
        return best
    cx = sum(p[0] for p in hull) / len(hull)
    cy = sum(p[1] for p in hull) / len(hull)
    radius = max(math.hypot(p[0] - cx, p[1] - cy) for p in hull)
    if distance((cx, cy)) > radius + ROAD_CLEARANCE_M:
        return False
    for k, p in enumerate(hull):
        q = hull[(k + 1) % len(hull)]
        for step in range(5):
            wall = (p[0] + (q[0] - p[0]) * step / 4, p[1] + (q[1] - p[1]) * step / 4)
            if distance(wall) < ROAD_CLEARANCE_M - 0.5:
                return True
    return False


def buildings(spec, route_geo, proj, bbox, route_xy, base_of):
    found = {}
    if spec["near_buildings_m"] > 0:
        line = route_geo[::10] + [route_geo[-1]]
        for element in OSM.select({"way"}, lambda t: "building" in t, around=(spec["near_buildings_m"], line)):
            if building_height(element.get("tags", {})) >= spec.get("near_min_m", 0):
                found[element["id"]] = element
    if spec["tall_buildings_m"] > 0:
        south, west, north, east = bbox
        pad_lat = spec["tall_buildings_m"] / M_PER_DEG_LAT
        pad_lon = spec["tall_buildings_m"] / proj.lon_scale
        box = (south - pad_lat, west - pad_lon, north + pad_lat, east + pad_lon)
        tall = lambda t: "building" in t and (re.search("^([4-9][0-9]|[1-9][0-9][0-9])", t.get("height", ""))
                                              or re.search("^([1-9][0-9])", t.get("building:levels", "")))
        for element in OSM.select({"way"}, tall, box=box):
            if building_height(element.get("tags", {})) >= spec["tall_min_m"]:
                found[element["id"]] = element
    result = []
    for element in found.values():
        geometry = element.get("geometry", [])
        if len(geometry) < 3:
            continue
        points = [proj.to_map(p["lat"], p["lon"]) for p in geometry]
        height = min(building_height(element.get("tags", {})), 550.0)
        wall, roof, pitched = building_look(element, height, STYLES[spec["style"]])
        pieces = footprint_pieces(points)
        if len(pieces) > 3:
            pitched = 0   # a roof per piece would look like a row of tents; wings of an L keep theirs
        base = None
        for piece in pieces:
            # A little further back where one cut leaves it on the road's edge
            # (bends): dropping the piece left a gap in the building.
            for further in (0.0, 0.5, 1.0, 2.0, 3.0):
                trimmed = clear_of_road(clear_of_road(piece, route_xy, further), route_xy, further)
                if not trimmed or not too_close(trimmed, route_xy):
                    break
            piece = trimmed
            if len(piece) < 3 or polygon_area(piece) < (12.0 if len(pieces) == 1 else 4.0) or too_close(piece, route_xy):
                continue
            if base is None:
                base = base_of(convex_hull(points))
            flat = [round(height, 1), wall, roof, pitched, round(base, 1)]
            # Stored to 0.1 m; the hull of the rounded corners stays convex.
            for x, y in convex_hull([(round(x, 1), round(y, 1)) for x, y in piece]):
                flat += [x, y]
            result.append(flat)
    return like_the_place(result, spec["style"])


FIELDSTONE = (0xa89a82, 0x978a76)   # as inFieldstone() in raceview_road.cpp
SUMMIT_WHITE = 0xefece6


def like_the_place(rows, style):
    """Where the map gives no height (building_height()'s 8 m) and no colour:
    what the houses there are really like, by the place."""
    for row in rows:
        height, wall, roof, pitched, base = row[:5]
        if style == "provence" and base > 1800 and height < 60:
            row[1:3] = SUMMIT_WHITE, 0x8c8a86   # the Ventoux's observatory
        if height != 8.0:
            continue
        roll = int(hashlib.md5(repr((wall, roof, base)).encode()).hexdigest(), 16) % 100
        area = polygon_area(list(zip(row[5::2], row[6::2])))
        if style == "flemish" and pitched:
            # Low village houses under a big roof, mostly brick.
            if roll < 65:
                row[0] = 4.8
            if wall in (0xece6da, 0xe6dcc6) and roll % 2:
                row[1] = 0x94584a if roll % 4 == 1 else 0xa86f58
        elif style == "provence" and 1300 < base < 1700 and area < 250:
            row[0] = 4.8   # the huts and chalets round Chalet Reynard
        elif style == "alpine" and base > 1650 and 330 < area < 4500:
            # The ski station's blocks of flats.
            row[0] = 14.3 + 3.2 * (roll % 4)
            row[3] = 0
            if roll < 45:
                row[1] = 0x74503a
        elif style == "riviera" and base > 190 and roll < 50:
            row[1] = FIELDSTONE[roll % 2]   # Cipressa, Costarainera
    return rows


# ---- road furniture, places, churches -------------------------------------

def route_points(route_geo, every=5):
    return route_geo[::every] + [route_geo[-1]]


TREE_REACH_M = 80.0      # mapped trees kept this far from the road
TREE_ROW_STEP_M = 8.0    # a mapped row of trees gets one every 8 m
TREE_CLEARANCE_M = 4.5   # never on the road or its verge posts


def mapped_trees(route_geo, proj, route_xy):
    """Single trees and tree rows mapped in OSM near the road (cities often
    import their street-tree surveys): [x, y, height or 0, kind], kind 0
    broadleaf, 1 conifer, 2 plane tree (the Paris avenue tree)."""
    mapped = OSM.select({"node", "way"}, lambda t: t.get("natural") in ("tree", "tree_row"),
                        around=(TREE_REACH_M, route_points(route_geo)))
    route = np.asarray(route_xy)
    seg_a, seg_d = route[:-1], np.diff(route, axis=0)
    seg_len_sq = np.maximum((seg_d ** 2).sum(axis=1), 1e-9)

    def distance(x, y):
        t = np.clip(((x - seg_a[:, 0]) * seg_d[:, 0] + (y - seg_a[:, 1]) * seg_d[:, 1]) / seg_len_sq, 0.0, 1.0)
        return float(np.min(np.hypot(x - seg_a[:, 0] - t * seg_d[:, 0], y - seg_a[:, 1] - t * seg_d[:, 1])))

    def height_of(tags):
        for key in ("height", "est_height"):
            try:
                return round(min(40.0, float(tags.get(key, "").split()[0])), 1)
            except (ValueError, IndexError):
                pass
        return 0
    def kind_of(tags):
        if tags.get("leaf_type") == "needleleaved":
            return 1
        return 2 if tags.get("genus") == "Platanus" or tags.get("species", "").startswith("Platanus") else 0

    found = {}
    for element in mapped:
        tags = element.get("tags", {})
        if element["type"] == "node":
            if tags.get("natural") != "tree":
                continue
            spots = [proj.to_map(element["lat"], element["lon"])]
        else:
            line = [proj.to_map(p["lat"], p["lon"]) for p in element.get("geometry", [])]
            spots = []
            for a, b in zip(line, line[1:]):
                length = math.hypot(b[0] - a[0], b[1] - a[1])
                for k in range(max(1, int(length / TREE_ROW_STEP_M))):
                    t = k * TREE_ROW_STEP_M / length if length else 0.0
                    spots.append((a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t))
        for x, y in spots:
            near = distance(x, y)
            if TREE_CLEARANCE_M <= near <= TREE_REACH_M:
                found[(round(x, 1), round(y, 1))] = [round(x, 1), round(y, 1), height_of(tags), kind_of(tags)]
    return list(found.values())


def ground_at(heights, x0, y0, step, x, y):
    row = min(max(int((y - y0) / step), 0), heights.shape[0] - 1)
    col = min(max(int((x - x0) / step), 0), heights.shape[1] - 1)
    return float(heights[row, col])


def cut_into_rock(spec, points, xy, heading, sides, fine_heights, fx0, fy0, fine_step):
    """Marks in `sides` where the road runs in a rock cutting."""
    count = len(xy)
    if not spec.get("rock_cuttings"):
        return
    # A road cut into the mountain: rock on the hill's side, a parapet on the drop's.
    # The height data is too coarse for the cutting itself, so it goes by the slope across the road.
    rise = np.zeros((count, 2))
    for k in range(count):
        hx, hy = heading[k]
        for side, sign in ((0, -1.0), (1, 1.0)):
            rise[k, side] = np.mean([ground_at(fine_heights, fx0, fy0, fine_step, xy[k][0] + hy * sign * out, xy[k][1] - hx * sign * out)
                                     - points[k][3] for out in (16.0, 24.0, 32.0)])
    window = np.ones(5) / 5.0
    rise = np.stack([np.convolve(np.pad(rise[:, side], 2, mode="edge"), window, mode="valid") for side in (0, 1)], axis=1)
    for start, end in spec.get("rock_cuttings", []):
        for k in range(count):
            if not start <= points[k][0] <= end:
                continue
            uphill = int(rise[k, 1] > rise[k, 0])
            if rise[k, uphill] > spec.get("rock_rise_m", 0.8):
                sides[k, uphill] = 4
            if rise[k, 1 - uphill] < -1.0:
                sides[k, 1 - uphill] = 2
    if spec.get("rock_cuttings"):
        # Whole runs: a gap of a point or two is closed, a lone point is dropped.
        for side in (0, 1):
            for kind in (2, 4):
                for k in range(2, count - 2):
                    if sides[k, side] == 0 and kind in sides[k - 2:k, side] and kind in sides[k + 1:k + 3, side]:
                        sides[k, side] = kind
                for k in range(1, count - 1):
                    if sides[k, side] == kind and kind not in (sides[k - 1, side], sides[k + 1, side]):
                        sides[k, side] = 0


def furniture(spec, points, route_geo, proj, fine_heights, fx0, fy0, fine_step, tunnels):
    """Per road point, left and right: 0 none, 1 guard rail, 2 stone wall,
    3 fence, 4 rock the road is cut into (earth banks in Flanders), 5 a wall with battlements; and the street lamps along the road."""
    xy = [proj.to_map(p[1], p[2]) for p in points]
    count = len(xy)
    sides = np.zeros((count, 2), dtype=np.uint8)
    kinds = {"guard_rail": 1, "wall": 2, "retaining_wall": 2, "city_wall": 2, "fence": 3, "railing": 3}
    barriers = OSM.select({"way"}, lambda t: re.search("^(guard_rail|wall|retaining_wall|fence|railing)$",
                                                       t.get("barrier", "")),
                          around=(25, route_points(route_geo)))
    heading = []
    for k in range(count):
        a, b = xy[max(0, k - 1)], xy[min(count - 1, k + 1)]
        length = math.hypot(b[0] - a[0], b[1] - a[1]) or 1.0
        heading.append(((b[0] - a[0]) / length, (b[1] - a[1]) / length))
    for element in barriers:
        kind = kinds.get(element.get("tags", {}).get("barrier"))
        geometry = [proj.to_map(p["lat"], p["lon"]) for p in element.get("geometry", [])]
        if not kind or len(geometry) < 2:
            continue
        # Densify the barrier to 5 m and mark the road points it runs beside.
        dense = []
        for a, b in zip(geometry, geometry[1:]):
            steps = max(1, int(math.hypot(b[0] - a[0], b[1] - a[1]) / 5.0))
            dense += [(a[0] + (b[0] - a[0]) * t / steps, a[1] + (b[1] - a[1]) * t / steps) for t in range(steps)]
        for x, y in dense:
            k = min(range(count), key=lambda i: (xy[i][0] - x) ** 2 + (xy[i][1] - y) ** 2)
            dx, dy = x - xy[k][0], y - xy[k][1]
            across = dx * heading[k][1] - dy * heading[k][0]   # > 0: right of the road
            along = dx * heading[k][0] + dy * heading[k][1]
            if 3.0 < abs(across) < 14.0 and abs(along) < 12.0:
                sides[k, 0 if across < 0 else 1] = kind
    if spec["guard_rails"]:
        # Where the ground falls away beside a mountain road there is a rail.
        def ground(x, y):
            col = int((x - fx0) / fine_step)
            row = int((y - fy0) / fine_step)
            if 0 <= row < fine_heights.shape[0] and 0 <= col < fine_heights.shape[1]:
                return fine_heights[row, col]
            return None
        for k in range(count):
            for side, sign in ((0, -1.0), (1, 1.0)):
                if sides[k, side]:
                    continue
                hx, hy = heading[k]
                probe = (xy[k][0] + hy * sign * 16.0, xy[k][1] - hx * sign * 16.0)
                below = ground(*probe)
                if below is not None and points[k][3] - below > 3.5:
                    sides[k, side] = 1
    for start, end in spec.get("earth_banks", []):
        for k in range(count):
            if start <= points[k][0] <= end:
                sides[k] = 4
    cut_into_rock(spec, points, xy, heading, sides, fine_heights, fx0, fy0, fine_step)
    from_m, to_m = spec.get("battlements", (0.0, -1.0))
    for k in range(count):
        if from_m <= points[k][0] <= to_m:
            sides[k][sides[k] == 2] = 5
    for tunnel in tunnels:
        for k in range(count):
            if tunnel["fromM"] - 8.0 <= points[k][0] <= tunnel["toM"] + 8.0:
                sides[k] = 0
    # A lamp mapped on the road itself goes to the edge of it.
    lamps = []
    for element in OSM.select({"node"}, lambda t: t.get("highway") == "street_lamp",
                              around=(20, route_points(route_geo))):
        x, y = proj.to_map(element["lat"], element["lon"])
        k = min(range(count), key=lambda i: (xy[i][0] - x) ** 2 + (xy[i][1] - y) ** 2)
        dx, dy = x - xy[k][0], y - xy[k][1]
        across = dx * heading[k][1] - dy * heading[k][0]
        if abs(across) < 5.5:
            side = 1.0 if across >= 0 else -1.0
            shift = side * 5.5 - across
            x, y = x + heading[k][1] * shift, y - heading[k][0] * shift
        lamps.append([round(x, 1), round(y, 1)])
    print(f"   {int((sides > 0).sum())} barrier points, {len(lamps)} lamps")
    return sides, lamps


def place_signs(points, route_geo, proj):
    """A name sign where the road comes into each village or town."""
    xy = [proj.to_map(p[1], p[2]) for p in points]
    signs = []
    for element in OSM.select({"node"}, lambda t: "name" in t and re.search("^(village|town|hamlet|city)$",
                                                                        t.get("place", "")),
                              around=(1500, route_points(route_geo, 10))):
        reach = {"hamlet": 250.0, "village": 450.0, "town": 700.0, "city": 900.0}[element["tags"]["place"]]
        centre = proj.to_map(element["lat"], element["lon"])
        inside = [k for k, (x, y) in enumerate(xy) if math.hypot(x - centre[0], y - centre[1]) < reach]
        if not inside or inside[0] < 3:   # the start is already inside it
            continue
        k = inside[0]
        a, b = xy[k - 1], xy[min(len(xy) - 1, k + 1)]
        length = math.hypot(b[0] - a[0], b[1] - a[1]) or 1.0
        hx, hy = (b[0] - a[0]) / length, (b[1] - a[1]) / length
        x, y = xy[k][0] + hy * 6.5, xy[k][1] - hx * 6.5   # on the right
        signs.append({"kind": "placesign", "x": round(x, 1), "y": round(y, 1), "height": 2.4,
                      "text": element["tags"]["name"]})
    print(f"   {len(signs)} place signs: {', '.join(s['text'] for s in signs)}")
    return signs


def make_room(landmarks, footprints):
    """A landmark drawn in full takes the place of its building on the map
    (and of any whose middle is within its "replaces" metres), and of the
    plain steeple that building would get."""
    def inside(x, y, row):
        ring = list(zip(row[5::2], row[6::2]))
        hit = False
        for (ax, ay), (bx, by) in zip(ring, ring[1:] + ring[:1]):
            if (ay > y) != (by > y) and x < ax + (y - ay) * (bx - ax) / (by - ay):
                hit = not hit
        return hit
    def near(x, y, row, room):
        xs, ys = row[5::2], row[6::2]
        return math.hypot(sum(xs) / len(xs) - x, sum(ys) / len(ys) - y) < room
    full = [(mark, mark.pop("replaces")) for mark in landmarks if mark.get("replaces")]
    for mark, room in full:
        footprints[:] = [row for row in footprints
                         if not inside(mark["x"], mark["y"], row) and not near(mark["x"], mark["y"], row, room)]
        landmarks[:] = [other for other in landmarks if other["kind"] != "steeple"
                        or math.hypot(other["x"] - mark["x"], other["y"] - mark["y"]) > 60.0]


def churches(route_geo, proj, route_xy):
    worship = lambda t: (re.search("^(church|chapel|cathedral)$", t.get("building", ""))
                         or (t.get("amenity") == "place_of_worship" and "building" in t))
    found = []
    for element in OSM.select({"way"}, worship, around=(1500, route_points(route_geo, 10)), center=True):
        centre = element.get("center")
        if not centre:
            continue
        x, y = proj.to_map(centre["lat"], centre["lon"])
        if min(math.hypot(x - rx, y - ry) for rx, ry in route_xy) < ROAD_CLEARANCE_M + 4.0:
            continue
        # One church mapped by its parts gets one steeple.
        if any(other["kind"] == "steeple" and math.hypot(other["x"] - x, other["y"] - y) < 60.0 for other in found):
            continue
        found.append({"kind": "steeple", "x": round(x, 1), "y": round(y, 1), "height": 28})
    print(f"   {len(found)} churches")
    return found


# Shopfronts: 0 any shop, 1 cafe or bar, 2 restaurant, 3 pharmacy, 4 hotel,
# 5 bakery, 6 bike shop. Drawn as an awning and an icon, without names: a
# name would go out of date with the map, and fill the streets with words.
def shop_type(tags):
    amenity = tags.get("amenity", "")
    if amenity in ("cafe", "bar", "pub", "ice_cream"):
        return 1
    if amenity in ("restaurant", "fast_food"):
        return 2
    if amenity == "pharmacy":
        return 3
    if tags.get("tourism") == "hotel":
        return 4
    shop = tags.get("shop")
    if shop in ("bakery", "pastry"):
        return 5
    if shop == "bicycle":
        return 6
    if shop or amenity == "bank":
        return 0
    return None


def shopfronts(route_geo, proj):
    """Shops, cafes and hotels on the street the course rides along."""
    found = []
    for element in OSM.select({"node"}, lambda t: shop_type(t) is not None, around=(30, route_points(route_geo))):
        kind = shop_type(element.get("tags", {}))
        x, y = proj.to_map(element["lat"], element["lon"])
        found.append([round(x, 1), round(y, 1), kind])
    found.sort()
    print(f"   {len(found)} shopfronts")
    return found


# ---- hairpins ------------------------------------------------------------

def hairpins(points, proj, numbered_from):
    """Numbered signs on the outside of each hairpin, counted down from the bottom."""
    xy = [proj.to_map(p[1], p[2]) for p in points]
    segment = [math.atan2(xy[k + 1][1] - xy[k][1], xy[k + 1][0] - xy[k][0]) for k in range(len(xy) - 1)]
    turn = [0.0] + [math.remainder(segment[k] - segment[k - 1], 2 * math.pi) for k in range(1, len(segment))] + [0.0]
    half = 4   # how much the road turns over 180 m
    window = [sum(turn[max(0, k - half):k + half + 1]) for k in range(len(turn))]
    ends = int(300 / ROADSIDE_STEP_M)   # a turn into the start or finish town is no hairpin
    chosen = []
    for k in sorted(range(ends, len(window) - ends), key=lambda k: -abs(window[k])):
        if abs(window[k]) < math.radians(130):
            break
        if all(abs(k - other) > 2 * half for other in chosen):
            chosen.append(k)
    chosen.sort()
    print(f"   {len(chosen)} hairpins found")
    if len(chosen) != numbered_from:
        raise RuntimeError(f"expected {numbered_from} hairpins, found {len(chosen)}")
    signs = []
    for number, k in zip(range(numbered_from, 0, -1), chosen):
        h = segment[min(k, len(segment) - 1)]
        side = -1.0 if window[k] > 0 else 1.0   # turning left: the outside is on the right
        x = xy[k][0] + math.sin(h) * side * 9.0
        y = xy[k][1] - math.cos(h) * side * 9.0
        signs.append({"kind": "hairpin", "x": round(x, 1), "y": round(y, 1), "number": number,
                      "elevation": round(points[k][3])})
    return signs


# ---- the course ----------------------------------------------------------

def build(course_id, spec):
    path = COURSE_DIR / f"{course_id}.json"
    course = json.loads(path.read_text(encoding="utf-8"))
    points = course["points"]
    proj = Projection(points[0][1], points[0][2])
    route_xy = [proj.to_map(p[1], p[2]) for p in points]
    route_geo = [(p[1], p[2]) for p in points]
    xs = [p[0] for p in route_xy]
    ys = [p[1] for p in route_xy]

    # The map out as far as any query reaches: land cover, tall buildings on
    # the skyline, villages and churches within 1.5 km.
    global OSM
    reach = max(spec["cover_margin_m"], spec["tall_buildings_m"], 1600.0) + 200.0
    south, west = proj.to_geo(min(xs) - reach, min(ys) - reach)
    north, east = proj.to_geo(max(xs) + reach, max(ys) + reach)
    OSM = osm_local.LocalOsm.for_course(CACHE_DIR, course_id, spec["regions"],
                                        (round(south, 4), round(west, 4), round(north, 4), round(east, 4)))

    step = spec["terrain_step_m"]
    margin = spec["margin_m"]
    x0 = math.floor((min(xs) - margin) / step) * step
    y0 = math.floor((min(ys) - margin) / step) * step
    cols = int(math.ceil((max(xs) + margin - x0) / step))
    rows = int(math.ceil((max(ys) + margin - y0) / step))
    print(f"[{course_id}] terrain {cols}x{rows} at {step} m")
    square = spec.get("copernicus")
    ground = (lambda *grid, **_: copernicus_heights(proj, *grid, square)) if square else (lambda *grid, **zoom: terrain_heights(proj, *grid, **zoom))
    heights = ground(x0, y0, step, cols, rows)
    gx, gy = np.meshgrid(x0 + step * (np.arange(cols) + 0.5), y0 + step * (np.arange(rows) + 0.5))
    # Over a tunnel the mountain stays: only the road in the open shapes the ground.
    tunnels = [(t["fromM"], t["toM"]) for t in course.get("tunnels", [])]
    covered = [any(a < (points[i][0] + points[i + 1][0]) / 2.0 < b for a, b in tunnels) for i in range(len(points) - 1)]
    road_distance, road_index = distance_to_open_road(gx, gy, route_xy, covered)
    def over_tunnel(px, py):
        return np.asarray(covered + [False])[distance_to_route(px, py, route_xy)[1]] if any(covered) else np.zeros(px.shape, dtype=bool)
    road_height = np.asarray([p[3] for p in points])[road_index]
    share = np.clip((CARVE_RADIUS_M - road_distance) / (CARVE_RADIUS_M - CARVE_FLAT_M), 0, 1)
    pull = np.where(over_tunnel(gx, gy), 0.0, share * share * (3 - 2 * share))
    heights = heights * (1 - pull) + road_height * pull
    # No course is below sea level.
    heights = np.maximum(heights, 0.0)

    # Fine land cover around the road, from OSM.
    lat_s, lat_n = min(p[1] for p in points), max(p[1] for p in points)
    lon_w, lon_e = min(p[2] for p in points), max(p[2] for p in points)
    cover_margin = spec["cover_margin_m"]
    fine_step = 20.0
    fx0 = math.floor((min(xs) - cover_margin) / fine_step) * fine_step
    fy0 = math.floor((min(ys) - cover_margin) / fine_step) * fine_step
    fcols = int(math.ceil((max(xs) + cover_margin - fx0) / fine_step))
    frows = int(math.ceil((max(ys) + cover_margin - fy0) / fine_step))
    south, west = proj.to_geo(fx0, fy0)
    north, east = proj.to_geo(fx0 + fcols * fine_step, fy0 + frows * fine_step)
    print(f"[{course_id}] land cover {fcols}x{frows} at {fine_step:.0f} m")
    polygons = cover_polygons(south, west, north, east)
    print(f"   {len(polygons)} areas")
    fine = rasterise_cover(polygons, proj, fx0, fy0, fine_step, fcols, frows)

    # Coarse cover everywhere: the rule by height and slope, then OSM where known.
    dzdx = np.gradient(heights, step, axis=1)
    dzdy = np.gradient(heights, step, axis=0)
    slope = np.hypot(dzdx, dzdy)
    rule = np.vectorize(spec["rule"], otypes=[np.uint8])
    coarse = rule(heights, slope)
    # Each coarse cell inside the fine grid takes the fine cell under its centre.
    fi = ((gx - fx0) / fine_step).astype(int)
    fj = ((gy - fy0) / fine_step).astype(int)
    inside = (fi >= 0) & (fi < fcols) & (fj >= 0) & (fj < frows)
    known = np.zeros_like(coarse)
    known[inside] = fine[fj[inside], fi[inside]]
    coarse = np.where(known > 0, known, coarse).astype(np.uint8)
    # Fine cells OSM says nothing about take the rule too.
    fgx, fgy = np.meshgrid(fx0 + fine_step * (np.arange(fcols) + 0.5), fy0 + fine_step * (np.arange(frows) + 0.5))
    ci = np.clip(((fgx - x0) / step).astype(int), 0, cols - 1)
    cj = np.clip(((fgy - y0) / step).astype(int), 0, rows - 1)
    rule_fine = rule(heights[cj, ci], slope[cj, ci])
    fine = np.where(fine > 0, fine, rule_fine).astype(np.uint8)
    for clearing in spec.get("clearings", []):
        cx, cy = proj.to_map(clearing["lat"], clearing["lon"])
        for east, north, cover in ((gx, gy, coarse), (fgx, fgy, fine)):
            wooded = (cover == FOREST) | (cover == CONIFER)
            open_rock = np.sin(east / 17.0 + 1.3 * np.sin(north / 23.0)) + np.sin(north / 13.0 + 1.7 * np.sin(east / 31.0)) > 0.1
            near = wooded & (np.hypot(east - cx, north - cy) < clearing["radius_m"])
            cover[near] = np.where(open_rock, LIMESTONE, SCRUB)[near]
    # Bare limestone showing through the grass and scrub beside these stretches.
    for start, end in spec.get("rocky", []):
        near_road = [xy for point, xy in zip(points, route_xy) if start <= point[0] <= end][::3]
        for east, north, cover in ((gx, gy, coarse), (fgx, fgy, fine)):
            away = np.min([np.hypot(east - x, north - y) for x, y in near_road], axis=0)
            bare = np.sin(east / 15.0 + 1.4 * np.sin(north / 21.0)) + np.sin(north / 11.0 + 1.6 * np.sin(east / 27.0)) > 0.0
            cover[((cover == MEADOW) | (cover == SCRUB)) & bare & (away < 700.0)] = LIMESTONE
    if spec.get("winter"):
        coarse, fine = under_snow(coarse), under_snow(fine)

    print(f"[{course_id}] roadside ground")
    fine_heights = np.maximum(ground(fx0, fy0, fine_step, fcols, frows, zoom=ROADSIDE_ZOOM), 0.0)
    fine_distance, _ = distance_to_open_road(fgx, fgy, route_xy, covered)
    fine_road = road_level_round(fgx, fgy, route_xy, [p[3] for p in points], FINE_CARVE_RADIUS_M, covered)
    share = np.clip((FINE_CARVE_RADIUS_M - fine_distance) / (FINE_CARVE_RADIUS_M - FINE_CARVE_FLAT_M), 0, 1)
    fine_pull = np.where(over_tunnel(fgx, fgy), 0.0, share * share * (3 - 2 * share))
    fine_heights = fine_heights * (1 - fine_pull) + fine_road * fine_pull

    for landmark in spec["landmarks"]:
        # Rock under a building on a cliff's edge, falling away steeply past it.
        if "ledge_m" in landmark:
            mx, my = proj.to_map(landmark["lat"], landmark["lon"])
            away = np.hypot(fgx - mx, fgy - my)
            level = landmark["ground_m"]
            fine_heights = np.maximum(fine_heights, level - 1.2 * np.maximum(0.0, away - landmark["ledge_m"]))

    for islet in spec.get("islets", []):
        # A sea stack too small for the height model: steep sides, a jagged top.
        mx, my = proj.to_map(islet["lat"], islet["lon"])
        for east, north, grid, cover in ((gx, gy, heights, coarse), (fgx, fgy, fine_heights, fine)):
            dx, dy = east - mx, north - my
            around = np.arctan2(dy, dx)
            out = np.hypot(dx, dy) / (islet["radius_m"] * (1.0 + 0.16 * np.sin(3.0 * around + 1.0) + 0.09 * np.sin(5.0 * around)))
            jagged = 0.82 + 0.18 * np.sin(dx / 17.0 + 0.6) * np.cos(dy / 21.0)
            rock = islet["height_m"] * jagged * np.clip(1.0 - out ** 1.3, 0.0, 1.0) ** 0.9
            grid[...] = np.maximum(grid, rock)
            cover[rock > 2.0] = LIMESTONE

    if square:
        # A lake drawn a little up its bank is shore there: the app would raise a dam to hold it.
        bank = np.hypot(*np.gradient(fine_heights, fine_step))
        fine = np.where((fine == WATER) & (bank > 0.2), rule_fine, fine).astype(np.uint8)

    lat_box = (lat_s, lon_w, lat_n, lon_e)
    print(f"[{course_id}] buildings")
    # The camera starts behind the line, and the road runs on past the
    # finish: keep those stretches clear too.
    def extended(a, b, metres):
        length = math.hypot(b[0] - a[0], b[1] - a[1]) or 1.0
        return (a[0] + (a[0] - b[0]) / length * metres, a[1] + (a[1] - b[1]) / length * metres)
    clear_route = [extended(route_xy[0], route_xy[2], 60.0)] + route_xy + [extended(route_xy[-1], route_xy[-3], 40.0)]
    route_elevations = np.asarray([p[3] for p in points])
    route_array = np.asarray(route_xy)
    seg_ax, seg_ay = route_array[:-1, 0], route_array[:-1, 1]
    seg_dx, seg_dy = np.diff(route_array[:, 0]), np.diff(route_array[:, 1])
    seg_len_sq = np.maximum(seg_dx * seg_dx + seg_dy * seg_dy, 1e-9)

    def sample(grid, gx0, gy0, gstep, x, y):
        fx = min(max((x - gx0) / gstep - 0.5, 0.0), grid.shape[1] - 1.001)
        fy = min(max((y - gy0) / gstep - 0.5, 0.0), grid.shape[0] - 1.001)
        i, j = int(fx), int(fy)
        tx, ty = fx - i, fy - j
        south = grid[j, i] * (1 - tx) + grid[j, i + 1] * tx
        north = grid[j + 1, i] * (1 - tx) + grid[j + 1, i + 1] * tx
        return south * (1 - ty) + north * ty

    def ground(x, y):
        if fx0 <= x < fx0 + fcols * fine_step and fy0 <= y < fy0 + frows * fine_step:
            return sample(fine_heights, fx0, fy0, fine_step, x, y)
        return sample(heights, x0, y0, step, x, y)

    def base_of(hull):
        """A house on a street stands at the street's level; one further off
        on the lowest ground under it, so it never floats."""
        best, street = math.inf, 0.0
        for x, y in hull:
            t = np.clip(((x - seg_ax) * seg_dx + (y - seg_ay) * seg_dy) / seg_len_sq, 0.0, 1.0)
            d = np.hypot(x - seg_ax - t * seg_dx, y - seg_ay - t * seg_dy)
            k = int(np.argmin(d))
            if d[k] < best:
                best = float(d[k])
                street = float(route_elevations[k] + (route_elevations[k + 1] - route_elevations[k]) * t[k])
        lowest = min(ground(x, y) for x, y in hull)
        if best < 30.0:
            share = max(0.0, (best - 15.0) / 15.0)   # street level, easing to the ground by 30 m
            return street * (1 - share) + lowest * share
        return lowest

    footprints = buildings(spec, route_geo, proj, lat_box, clear_route, base_of)
    print(f"   {len(footprints)} buildings")

    landmarks = []
    for landmark in spec["landmarks"]:
        if "atM" in landmark:   # beside the road: metres along it, to its right (negative: left)
            x, y = beside_road(landmark, points, route_xy, footprints)
        else:
            x, y = proj.to_map(landmark["lat"], landmark["lon"])
        landmarks.append({"kind": landmark["kind"], "x": round(x, 1), "y": round(y, 1),
                          "height": landmark["height"], **({"text": landmark["text"]} if "text" in landmark else {}),
                          **{key: landmark[key] for key in ("bearing", "level") if key in landmark},
                          **({"replaces": landmark["replaces"]} if landmark.get("replaces") else {})})
    if spec.get("hairpins_from"):
        landmarks += hairpins(points, proj, spec["hairpins_from"])
    if spec["place_signs"]:
        landmarks += place_signs(points, route_geo, proj)
    landmarks += churches(route_geo, proj, route_xy)
    make_room(landmarks, footprints)
    print(f"[{course_id}] road furniture")
    if spec.get("water"):
        sides, lamps = np.zeros((len(points), 2), dtype=np.uint8), []
    else:
        sides, lamps = furniture(spec, points, route_geo, proj, fine_heights, fx0, fy0, fine_step, course.get("tunnels", []))
    trees = mapped_trees(route_geo, proj, route_xy)
    print(f"   {len(trees)} mapped trees")
    shops = [] if spec.get("water") else shopfronts(route_geo, proj)

    course["scenery"] = {
        "terrain": {"x0": x0, "y0": y0, "step": step, "cols": cols, "rows": rows,
                    "heights": qt_compress(row_deltas(np.round(heights).astype(np.int64)))},
        "cover": {"x0": x0, "y0": y0, "step": step, "cols": cols, "rows": rows,
                  "classes": qt_compress(coarse.tobytes())},
        "roadside": {"x0": fx0, "y0": fy0, "step": fine_step, "cols": fcols, "rows": frows,
                     "classes": qt_compress(fine.tobytes()),
                     "heights": qt_compress(row_deltas(np.round(fine_heights * 2).astype(np.int64)))},
        "buildings": footprints,
        "landmarks": landmarks,
        "road": {"step": ROADSIDE_STEP_M, "barriers": qt_compress(sides.tobytes()), "lamps": lamps,
                 **({"whiteFences": spec["white_fences_m"]} if spec.get("white_fences_m") else {}),
                 **({"snowPoles": spec["snow_poles_m"]} if spec.get("snow_poles_m") else {})},
        "trees": trees,
        "shops": shops,
        "style": spec["style"],
        **({"winter": True} if spec.get("winter") else {}),
        "horizon": horizon(spec, proj, xs, ys),
    }
    base = course["attribution"].split(" Terrain:")[0]
    course["attribution"] = f"{base} {TERRAIN_ATTRIBUTION}{COPERNICUS_ATTRIBUTION if square else ''}"
    path.write_text(json.dumps(course, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
    sizes = {k: len(json.dumps(v)) // 1024 for k, v in course["scenery"].items()}
    print(f"[{course_id}] wrote {path.name}: {path.stat().st_size // 1024} KiB {sizes}")


def ensure_pyosmium():
    """Run under the private environment that has pyosmium, making it first."""
    try:
        import osmium  # noqa: F401
        return
    except ImportError:
        pass
    venv = CACHE_DIR / "venv"
    python = venv / "bin" / "python"
    if not python.exists():
        print("setting up pyosmium in tools/courses/.cache/venv")
        subprocess.run([sys.executable, "-m", "venv", "--system-site-packages", str(venv)], check=True)
        subprocess.run([str(python), "-m", "pip", "install", "-q", "osmium"], check=True)
    os.execv(str(python), [str(python), *sys.argv])


def main(argv):
    if argv[1:2] == ["--horizon"]:
        for course_id in argv[2:] or list(COURSES):
            add_horizon(course_id, COURSES[course_id])
        return
    ensure_pyosmium()
    for course_id in argv[1:] or list(COURSES):
        build(course_id, COURSES[course_id])


if __name__ == "__main__":
    main(sys.argv)
