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
FORMAT = 1

# Tags any query of the builder looks at; everything else is left out.
NODE_KEYS = ("natural", "highway", "place")
WAY_KEYS = ("building", "landuse", "natural", "leisure", "waterway", "barrier", "amenity")
RELATION_COVER = re.compile(r"^(park|garden|golf_course|nature_reserve)$")

M_PER_DEG_LAT = 110540.0
M_PER_DEG_LON_EQ = 111320.0


def region_file(cache_dir, region):
    """The region's extract, downloaded once (and resumed if cut off)."""
    folder = Path(cache_dir) / "osm"
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / f"{region.rsplit('/', 1)[-1]}.osm.pbf"
    done = path.with_suffix(".done")
    if not done.exists():
        print(f"   downloading {region} from Geofabrik")
        subprocess.run(["curl", "-sSL", "-C", "-", "--retry", "5", "-o", str(path),
                        f"{GEOFABRIK}/{region}-latest.osm.pbf"], check=True)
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
            if not any(key in obj.tags for key in NODE_KEYS):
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
