"""OpenStreetMap from Geofabrik's regional extracts, read locally.

The public Overpass servers are run by volunteers and often refuse or time
out under load; the same data downloads reliably as one file per region
(download.geofabrik.de). A course's area is read out of its region once and
kept in the cache, in the shape Overpass returns ("elements" with tags,
geometry, members), and the builder's queries become filters over it.

Needs pyosmium; build_scenery.py sets up a private virtual environment for it.

Map data (c) OpenStreetMap contributors, ODbL.
"""
import json
import math
import re
import subprocess
from pathlib import Path

import numpy as np

GEOFABRIK = "https://download.geofabrik.de"
# Bump when the read-out changes, so cached areas are read again.
FORMAT = 2

# Tags any query of the builder looks at; everything else is left out.
NODE_KEYS = ("natural", "highway", "place", "shop")
SHOP_AMENITIES = {"cafe", "bar", "pub", "restaurant", "fast_food", "ice_cream", "pharmacy", "bank"}
WAY_KEYS = ("building", "landuse", "natural", "leisure", "waterway", "barrier", "amenity")
RELATION_COVER = re.compile(r"^(park|garden|golf_course|nature_reserve)$")

M_PER_DEG_LAT = 110540.0
M_PER_DEG_LON_EQ = 111320.0


def region_file(cache_dir, region):
    """The region's extract, downloaded once (and resumed if cut off): a
    Geofabrik region path, or the https URL of a smaller city extract."""
    folder = Path(cache_dir) / "osm"
    folder.mkdir(parents=True, exist_ok=True)
    if region.startswith("https://"):   # a city extract (BBBike), named by its file
        path = folder / region.rsplit("/", 1)[-1].lower()
        url = region
    else:
        path = folder / f"{region.rsplit('/', 1)[-1]}.osm.pbf"
        url = f"{GEOFABRIK}/{region}-latest.osm.pbf"
    done = path.with_suffix(".done")
    if not done.exists():
        print(f"   downloading {url}")
        subprocess.run(["curl", "-sSL", "-C", "-", "--retry", "5", "-o", str(path), url], check=True)
        done.write_text("ok\n")
    return path


def read_area(pbf, south, west, north, east):
    """Every element of \a pbf inside the box that the builder may ask for,
    as Overpass would return it with "out geom"."""
    import osmium

    def inside(lat, lon):
        return south <= lat <= north and west <= lon <= east

    def wanted_relation(tags):
        if tags.get("type") != "multipolygon":
            return False
        return "landuse" in tags or "natural" in tags or RELATION_COVER.match(tags.get("leisure", "")) is not None

    # 1: the land-cover multipolygons, and the ways they are drawn with.
    relations = {}
    for relation in osmium.FileProcessor(str(pbf), osmium.osm.RELATION):
        tags = dict(relation.tags)
        if wanted_relation(tags):
            relations[relation.id] = (tags, [(m.ref, m.role) for m in relation.members if m.type == "w"])
    member_ways = {ref for _, members in relations.values() for ref, _ in members}

    # 2: tagged nodes and ways in the box, with their coordinates.
    elements = []
    geometry_of = {}
    processor = (osmium.FileProcessor(str(pbf), osmium.osm.NODE | osmium.osm.WAY)
                 .with_locations()
                 .with_filter(osmium.filter.EmptyTagFilter()))
    for obj in processor:
        if obj.is_node():
            if not (any(key in obj.tags for key in NODE_KEYS) or obj.tags.get("amenity") in SHOP_AMENITIES
                    or obj.tags.get("tourism") == "hotel"):
                continue
            location = obj.location
            if location.valid() and inside(location.lat, location.lon):
                elements.append({"type": "node", "id": obj.id, "lat": location.lat, "lon": location.lon,
                                 "tags": dict(obj.tags)})
            continue
        relevant = any(key in obj.tags for key in WAY_KEYS)
        if not relevant and obj.id not in member_ways:
            continue
        points = [(n.lat, n.lon) for n in obj.nodes if n.location.valid()]
        if not points:
            continue
        # Every piece of a multipolygon's outline, so its rings close even
        # where it reaches out of the box.
        if obj.id in member_ways:
            geometry_of[obj.id] = points
        if not any(inside(lat, lon) for lat, lon in points):
            continue
        if relevant:
            elements.append({"type": "way", "id": obj.id, "tags": dict(obj.tags),
                             "geometry": [{"lat": lat, "lon": lon} for lat, lon in points]})

    # 3: outline ways without tags of their own.
    missing = member_ways - set(geometry_of)
    if missing:
        processor = (osmium.FileProcessor(str(pbf), osmium.osm.NODE | osmium.osm.WAY)
                     .with_locations()
                     .with_filter(osmium.filter.IdFilter(missing).enable_for(osmium.osm.WAY)))
        for obj in processor:
            if obj.is_way():
                points = [(n.lat, n.lon) for n in obj.nodes if n.location.valid()]
                if points:
                    geometry_of[obj.id] = points

    for relation_id, (tags, members) in relations.items():
        kept = [{"type": "way", "ref": ref, "role": role,
                 "geometry": [{"lat": lat, "lon": lon} for lat, lon in geometry_of[ref]]}
                for ref, role in members if ref in geometry_of]
        if any(inside(p["lat"], p["lon"]) for member in kept for p in member["geometry"]):
            elements.append({"type": "relation", "id": relation_id, "tags": tags, "members": kept})
    return elements


class LocalOsm:
    """A course's area of the map, and the builder's queries over it."""

    def __init__(self, elements):
        self.elements = elements

    @classmethod
    def for_course(cls, cache_dir, course_id, regions, box):
        """\a regions: the Geofabrik extracts the area spans."""
        south, west, north, east = box
        name = "+".join(region.rsplit("/", 1)[-1] for region in regions)
        path = Path(cache_dir) / "osm" / f"{course_id}-{FORMAT}-{name}-{south:.4f}_{west:.4f}_{north:.4f}_{east:.4f}.json"
        if path.exists():
            return cls(json.loads(path.read_text())["elements"])
        elements = {}
        for region in regions:
            pbf = region_file(cache_dir, region)
            print(f"   reading {pbf.name} for {course_id}")
            # Extracts overlap at their borders; an element in two is kept once.
            for element in read_area(pbf, south, west, north, east):
                elements[(element["type"], element["id"])] = element
        elements = list(elements.values())
        path.write_text(json.dumps({"elements": elements}))
        print(f"   {len(elements)} map elements kept")
        return cls(elements)

    # -- filters ---------------------------------------------------------

    def select(self, kinds, tags, box=None, around=None, center=False):
        """Elements of the given \a kinds ("node", "way", "relation") whose tags
        pass \a tags (a function of the tag dict), inside \a box (south, west,
        north, east) or within around = (radius_m, [(lat, lon), ...]) of the
        line through those points."""
        near = _Around(*around) if around else None
        result = []
        for element in self.elements:
            if element["type"] not in kinds or not tags(element.get("tags", {})):
                continue
            points = _points(element)
            if not points:
                continue
            if box and not any(box[0] <= lat <= box[2] and box[1] <= lon <= box[3] for lat, lon in points):
                continue
            if near and not near.reaches(points):
                continue
            if center:
                lats = [lat for lat, _ in points]
                lons = [lon for _, lon in points]
                element = dict(element, center={"lat": (min(lats) + max(lats)) / 2,
                                                "lon": (min(lons) + max(lons)) / 2})
            result.append(element)
        return result


def _points(element):
    if element["type"] == "node":
        return [(element["lat"], element["lon"])]
    if element["type"] == "way":
        return [(p["lat"], p["lon"]) for p in element.get("geometry", [])]
    return [(p["lat"], p["lon"]) for m in element.get("members", []) for p in m.get("geometry", [])]


class _Around:
    """Overpass's around: within radius_m of a line through the points, tested
    on the element's corners and the middles of its sides."""

    def __init__(self, radius_m, line):
        self.radius = radius_m
        self.lat0 = line[0][0]
        self.lon_scale = M_PER_DEG_LON_EQ * math.cos(math.radians(self.lat0))
        xy = np.asarray([self._xy(lat, lon) for lat, lon in line])
        if len(xy) == 1:
            xy = np.vstack([xy, xy])
        self.a = xy[:-1]
        self.d = np.diff(xy, axis=0)
        self.len_sq = np.maximum((self.d ** 2).sum(axis=1), 1e-9)
        self.box = (xy[:, 0].min() - radius_m, xy[:, 1].min() - radius_m,
                    xy[:, 0].max() + radius_m, xy[:, 1].max() + radius_m)

    def _xy(self, lat, lon):
        return ((lon - 0.0) * self.lon_scale, (lat - self.lat0) * M_PER_DEG_LAT)

    def reaches(self, points):
        xy = [self._xy(lat, lon) for lat, lon in points]
        xy += [((p[0] + q[0]) / 2, (p[1] + q[1]) / 2) for p, q in zip(xy, xy[1:])]
        for x, y in xy:
            if not (self.box[0] <= x <= self.box[2] and self.box[1] <= y <= self.box[3]):
                continue
            t = np.clip(((x - self.a[:, 0]) * self.d[:, 0] + (y - self.a[:, 1]) * self.d[:, 1]) / self.len_sq, 0.0, 1.0)
            if np.min(np.hypot(x - self.a[:, 0] - t * self.d[:, 0], y - self.a[:, 1] - t * self.d[:, 1])) <= self.radius:
                return True
        return False


ROUTE_ROADS = {"motorway", "trunk", "primary", "secondary", "tertiary", "unclassified", "residential",
               "living_street", "primary_link", "secondary_link", "tertiary_link"}


def road_route(cache_dir, regions, waypoints):
    """The shortest way by road through \\a waypoints, each (street name, lat,
    lon) and snapped to that street, so a race circuit follows the streets it
    is ridden on. One-way rules are ignored (the roads are closed for a race)
    and footpaths left out; named service roads (campus roads) are allowed.
    Returns [(lat, lon), ...]."""
    import heapq
    import osmium

    pad = 0.01
    south = min(lat for _, lat, _ in waypoints) - pad
    north = max(lat for _, lat, _ in waypoints) + pad
    west = min(lon for _, _, lon in waypoints) - pad
    east = max(lon for _, _, lon in waypoints) + pad
    links, where, streets = {}, {}, {}
    for region in regions:
        processor = osmium.FileProcessor(str(region_file(cache_dir, region)),
                                         osmium.osm.NODE | osmium.osm.WAY).with_locations()
        for way in processor:
            if not way.is_way():
                continue
            kind = way.tags.get("highway")
            if kind not in ROUTE_ROADS and not (kind == "service" and "name" in way.tags):
                continue
            nodes = [(n.ref, n.location.lat, n.location.lon) for n in way.nodes if n.location.valid()]
            if not any(south <= lat <= north and west <= lon <= east for _, lat, lon in nodes):
                continue
            name = way.tags.get("name", "")
            for (a, a_lat, a_lon), (b, b_lat, b_lon) in zip(nodes, nodes[1:]):
                where[a], where[b] = (a_lat, a_lon), (b_lat, b_lon)
                streets.setdefault(name, set()).update((a, b))
                metres = math.hypot((b_lon - a_lon) * M_PER_DEG_LON_EQ * math.cos(math.radians(a_lat)),
                                    (b_lat - a_lat) * M_PER_DEG_LAT)
                links.setdefault(a, []).append((b, metres))
                links.setdefault(b, []).append((a, metres))

    def snap(street, lat, lon):
        if street not in streets:
            raise RuntimeError(f"no road named {street!r} near the course")
        scale = math.cos(math.radians(lat))
        return min(streets[street], key=lambda n: (where[n][0] - lat) ** 2 + ((where[n][1] - lon) * scale) ** 2)

    def shortest(start, goal):
        best, previous, queue = {start: 0.0}, {}, [(0.0, start)]
        while queue:
            distance, node = heapq.heappop(queue)
            if node == goal:
                break
            if distance > best[node]:
                continue
            for neighbour, metres in links.get(node, []):
                if distance + metres < best.get(neighbour, math.inf):
                    best[neighbour] = distance + metres
                    previous[neighbour] = node
                    heapq.heappush(queue, (distance + metres, neighbour))
        if goal not in previous and goal != start:
            raise RuntimeError("waypoints are not connected by road")
        path = [goal]
        while path[-1] != start:
            path.append(previous[path[-1]])
        return path[::-1]

    snapped = [snap(*waypoint) for waypoint in waypoints]
    route = [snapped[0]]
    for start, goal in zip(snapped, snapped[1:]):
        route += shortest(start, goal)[1:]
    return [where[node] for node in route]


COBBLES = {"sett", "cobblestone", "unhewn_cobblestone"}


def cobbled_stretches(cache_dir, regions, samples, shortest_m=60.0):
    """Where the route runs on cobbles, as the map tags its roads: a list of
    {"type", "fromM", "toM"}. \\a samples: (metres, lat, lon) along it.
    Each sample takes the surface of the nearest road running its way."""
    import osmium

    lats, lons = [s[1] for s in samples], [s[2] for s in samples]
    scale = M_PER_DEG_LON_EQ * math.cos(math.radians(lats[0]))
    pad = 0.001
    segments = []   # ax, ay, bx, by, cobbled
    for region in regions:
        processor = osmium.FileProcessor(str(region_file(cache_dir, region)),
                                         osmium.osm.NODE | osmium.osm.WAY).with_locations()
        for way in processor:
            if not way.is_way() or way.tags.get("highway") not in ROUTE_ROADS:
                continue
            nodes = [(n.location.lat, n.location.lon) for n in way.nodes if n.location.valid()]
            if not any(min(lats) - pad <= lat <= max(lats) + pad and min(lons) - pad <= lon <= max(lons) + pad for lat, lon in nodes):
                continue
            cobbled = way.tags.get("surface") in COBBLES
            for (a_lat, a_lon), (b_lat, b_lon) in zip(nodes, nodes[1:]):
                segments.append((a_lon * scale, a_lat * M_PER_DEG_LAT, b_lon * scale, b_lat * M_PER_DEG_LAT, cobbled))
    table = np.asarray(segments, dtype=float)
    start, way = table[:, :2], table[:, 2:4] - table[:, :2]
    length = np.maximum(np.hypot(way[:, 0], way[:, 1]), 1e-6)
    flags = []
    for index, (_, lat, lon) in enumerate(samples):
        here = np.asarray([lon * scale, lat * M_PER_DEG_LAT])
        before, after = samples[max(0, index - 1)], samples[min(len(samples) - 1, index + 1)]
        along = np.asarray([(after[2] - before[2]) * scale, (after[1] - before[1]) * M_PER_DEG_LAT])
        along = along / max(1e-6, float(np.hypot(*along)))
        t = np.clip(((here - start) * way).sum(axis=1) / length ** 2, 0.0, 1.0)
        away = np.hypot(*(start + way * t[:, None] - here).T)
        # A road crossing the route is near it too: weigh the direction in.
        away = away + 8.0 * (1.0 - np.abs((way @ along) / length))
        flags.append(bool(table[int(np.argmin(away)), 4]))
    stretches = []
    for (distance, _, _), cobbled in zip(samples, flags):
        if not cobbled:
            continue
        if stretches and distance - stretches[-1]["toM"] <= shortest_m:
            stretches[-1]["toM"] = round(distance + 10.0, 1)
        else:
            stretches.append({"type": "cobbles", "fromM": round(max(0.0, distance - 10.0), 1), "toM": round(distance + 10.0, 1)})
    return [s for s in stretches if s["toM"] - s["fromM"] >= shortest_m]
