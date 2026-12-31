#!/usr/bin/env python3
"""Build a race course file from a list of waypoints.

Road geometry comes from OpenStreetMap routing (the public OSRM servers: car
routing for mountain roads, bike routing where car one-way rules would send
the course round extra blocks),
elevation from the EU-DEM 25 m model (OpenTopoData). The track is resampled
every STEP_M metres. Through a hairpin the DEM samples the hillside beside the
road, so the raw profile alternates flat bits and fake 15-20 % steps; a median
filter removes single spikes, then a 400 m moving average spreads each step
back over the road it belongs to. Output: resources/courses/<id>.json

Usage:
    python3 tools/courses/build_course.py            # build every course
    python3 tools/courses/build_course.py alpe-dhuez # build one

Map data (c) OpenStreetMap contributors, ODbL. Elevation: EU-DEM v1.1
(Copernicus Land Monitoring Service) via OpenTopoData.
"""
import json
import math
import sys
import time
import urllib.parse
import urllib.request
from pathlib import Path

STEP_M = 20.0
MEDIAN_WINDOW_M = 100.0
SMOOTH_WINDOW_M = 400.0
MAX_ABS_GRADE = 0.18
USER_AGENT = "MaximumTrainer-course-builder"
OUT_DIR = Path(__file__).resolve().parents[2] / "resources" / "courses"

ROUTERS = {
    "car": "https://router.project-osrm.org/route/v1/driving",
    "bike": "https://routing.openstreetmap.de/routed-bike/route/v1/driving",
}

COURSES = {
    "central-park": {
        "name": "Central Park loop",
        "place": "Central Park, New York, USA",
        "laps": 2,
        "loop": True,
        "router": "bike",
        "dem": "srtm30m",   # EU-DEM covers Europe only
        # The full Park Drive loop, ridden counter-clockwise as cyclists do:
        # up the East Drive, over Harlem Hill, down the West Drive.
        "waypoints": [
            (40.76680, -73.97380), (40.78500, -73.96050), (40.79740, -73.95560),
            (40.79600, -73.96000), (40.78300, -73.96900), (40.76900, -73.98000),
            (40.76680, -73.97380),
        ],
    },
    "longchamp": {
        "name": "Longchamp loop",
        "place": "Bois de Boulogne, Paris, France",
        "laps": 6,
        "loop": True,
        "router": "bike",
        # Carrefour de Longchamp -> Route des Tribunes -> Anneau de Longchamp
        # -> Allee de la Reine Marguerite -> Carrefour de Longchamp.
        "waypoints": [
            (48.86360, 2.23960), (48.86220, 2.23060), (48.85910, 2.22920),
            (48.85170, 2.23650), (48.85110, 2.24180), (48.85630, 2.24340),
            (48.86360, 2.23960),
        ],
    },
    "mont-royal": {
        "name": "Mont-Royal circuit",
        "place": "Mont Royal, Montréal, Canada",
        "laps": 3,
        "climbs": [{"name": "Camillien-Houde", "atM": 1200, "fromM": 400, "toM": 2200},
                   {"name": "Côte de la Polytechnique", "atM": 6200, "fromM": 5800, "toM": 6600},
                   {"name": "Côte Pagnuelo", "atM": 9450, "fromM": 9200, "toM": 9800}],
        "loop": True,
        "router": "osm",   # the race circuit, street by street (one-ways closed for the race)
        "regions": ["https://download.bbbike.org/osm/bbbike/Montreal/Montreal.osm.pbf"],   # Quebec is 1.2 GB
        "dem": "srtm30m",
        # The Grand Prix Cycliste de Montréal circuit, also the 2026 Worlds
        # circuit: up Voie Camillien-Houde, round the Université de Montréal
        # over Polytechnique, up Pagnuelo, round Parc Jeanne-Mance and up
        # Avenue du Parc to the line. Waypoints are (street, lat, lon).
        "waypoints": [
            ("Avenue du Parc", 45.51560, -73.58380),
            ("Voie Camillien-Houde", 45.51000, -73.59150), ("Voie Camillien-Houde", 45.50500, -73.59300),
            ("Chemin Remembrance", 45.49900, -73.60000),
            ("Chemin de la Côte-des-Neiges", 45.49550, -73.61400),
            ("Avenue Gatineau", 45.49650, -73.61950), ("Avenue Maréchal", 45.49760, -73.62140),
            ("Avenue Decelles", 45.49750, -73.62000),
            ("Chemin de Polytechnique", 45.49850, -73.61720), ("Chemin de Polytechnique", 45.50000, -73.61500),
            ("Chemin de la Rampe", 45.50200, -73.61200),
            ("Boulevard Édouard-Montpetit", 45.50700, -73.61500),
            ("Avenue Vincent-D'Indy", 45.51000, -73.61350),
            ("Chemin de la Côte-Sainte-Catherine", 45.51300, -73.61100),
            ("Avenue Pagnuelo", 45.51300, -73.60700), ("Avenue Pagnuelo", 45.51200, -73.60450),
            ("Boulevard du Mont-Royal", 45.51350, -73.59800), ("Boulevard du Mont-Royal", 45.51500, -73.59250),
            ("Avenue du Mont-Royal Ouest", 45.51700, -73.58600), ("Avenue du Mont-Royal Ouest", 45.51880, -73.58300),
            ("Rue Saint-Urbain", 45.51700, -73.58100), ("Rue Saint-Urbain", 45.51500, -73.57850),
            ("Avenue des Pins Ouest", 45.51250, -73.57650),
            ("Avenue du Parc", 45.51250, -73.57900), ("Avenue du Parc", 45.51560, -73.58380),
        ],
    },
    "flanders": {
        "name": "Flanders hills",
        "place": "Oude Kwaremont and Paterberg, Belgium",
        "laps": 2,
        "loop": True,
        "router": "osm",
        "regions": ["europe/belgium"],
        "surfaces": True,
        "climbs": [{"name": "Oude Kwaremont", "atM": 2000, "fromM": 1200, "toM": 3220},
                   {"name": "Paterberg", "atM": 6600, "fromM": 6440, "toM": 6800}],
        # The Paterberg's real wall: 360 m at 12.8 %, a fifth of it at 20 %.
        "hills": [{"fromM": 6440, "grades": [(60, 0.07), (60, 0.11), (60, 0.155), (60, 0.20), (60, 0.16), (60, 0.07)]}],
        "smooth_m": 120,   # short climbs: a longer window would flatten them
        # The last two climbs of the Tour of Flanders: from Berchem up the Oude
        # Kwaremont, along the Ronse Baan, down to the Middelloopstraat, up the
        # Paterberg and back past Berchem's church. Waypoints are (street, lat, lon).
        "waypoints": [
            ("Parklaan", 50.78965, 3.51475),
            ("Parklaan", 50.79177, 3.51968),
            ("Broektestraat", 50.78880, 3.52420),
            ("Broektestraat", 50.78519, 3.52504),
            ("Broektestraat", 50.78028, 3.52578),
            ("Schilderstraat", 50.77516, 3.52610),
            ("Schilderstraat", 50.77159, 3.52850),
            ("Schilderstraat", 50.76902, 3.53079),
            ("Ronse Baan", 50.76836, 3.53062),
            ("Ronse Baan", 50.76642, 3.54144),
            ("Lamontstraat", 50.76702, 3.54543),
            ("Kalkovenstraat", 50.77137, 3.54684),
            ("Middelloopstraat", 50.77962, 3.54437),
            ("Paterbergstraat", 50.78240, 3.54648),
            ("Stooktestraat", 50.78385, 3.54842),
            ("Stooktestraat", 50.78898, 3.54437),
            ("Bruggestraat", 50.78916, 3.53502),
            ("Bruggestraat", 50.78976, 3.52991),
            ("Berchemstraat", 50.79132, 3.51475),
            ("Berchemstraat", 50.78998, 3.51016),
            ("Stationsstraat", 50.78954, 3.51037),
            ("Parklaan", 50.78965, 3.51475),
        ],
    },
    "alpe-dhuez": {
        "name": "Alpe d'Huez",
        "place": "Bourg-d'Oisans → Huez, France",
        "laps": 1,
        "climbs": [{"name": "Alpe d'Huez", "atM": 6000, "fromM": 1400, "toM": 14267}],
        "loop": False,
        "router": "car",
        "waypoints": [(45.05570, 6.03130), (45.07280, 6.04760), (45.09144, 6.06908)],
    },
    "milan-sanremo": {
        "name": "Milan-San Remo",
        "place": "Imperia → Sanremo, Italy",
        "laps": 1,
        # Every course gives each climb's foot and top: the app's scan only
        # marks road over 5 %, which cuts a long steady climb short.
        "climbs": [{"name": "Cipressa", "atM": 9500, "fromM": 6460, "toM": 11720},
                   {"name": "Poggio", "atM": 26000, "fromM": 23700, "toM": 27360}],
        "loop": False,
        "router": "car",
        # Along the cliffs the DEM cells beside the coast road catch the sea or
        # the rock face, a fake 8 % bump every few hundred metres; the real
        # road is near flat there, and both climbs are long enough to keep
        # their shape over this window.
        "smooth_m": 1000,
        # The race's finale: along the Via Aurelia from Imperia, up the
        # Cipressa (SP47) from San Lorenzo al Mare through Costarainera and
        # down the SP77 to Aregai, then the Poggio from the Aurelia and down into Sanremo to
        # the line on Via Roma.
        "waypoints": [
            (43.87620, 8.01570), (43.85310, 7.96300), (43.85560, 7.95940),
            (43.85270, 7.95480), (43.85460, 7.94590), (43.85580, 7.94170),
            (43.85160, 7.93170), (43.85050, 7.93000), (43.84310, 7.91570),
            (43.81860, 7.82560), (43.81835, 7.82885), (43.81894, 7.83120),
            (43.82409, 7.82340), (43.82830, 7.81490), (43.83100, 7.81390),
            (43.81580, 7.77570),
        ],
    },
    "mont-ventoux": {
        "name": "Mont Ventoux",
        "place": "Bédoin → summit, France",
        "laps": 1,
        "climbs": [{"name": "Mont Ventoux", "atM": 12000, "fromM": 400, "toM": 21565}],
        "loop": False,
        "router": "car",
        "waypoints": [(44.12380, 5.17970), (44.17410, 5.27880)],
    },
    "cap-de-formentor": {
        "name": "Cap de Formentor",
        "place": "Port de Pollença → lighthouse, Mallorca, Spain",
        "laps": 1,
        "climbs": [{"name": "Coll de la Creueta", "atM": 4240, "fromM": 2440, "toM": 5440}, {"name": "Es Fumat", "atM": 13240, "party": True},
                   {"name": "Far de Formentor", "atM": 19400}],
        "loop": False,
        "router": "car",
        # Beside the cliffs the model reads the rock, not the road, as on Milan-San Remo.
        "fill_dips_m": 400,
        "smooth_m": 600,
        "max_grade": 0.11,
        # The model has the mountain's height over the tunnel, not the road's.
        "tunnels": [{"fromM": 13700, "toM": 13900}],
        # Along the peninsula's one road to its end, the car park at the lighthouse.
        "waypoints": [(39.90721, 3.08264), (39.96041, 3.21185)],
        "last_ways": [305901481, 1341946140],   # the hairpins below the light
        # The model misses the knoll the light stands on: its lamp is 210 m over the sea
        # on a 22 m tower, the car park a few metres below its foot.
        "last_climb": (19240, 180),
    },
    "lake-minnewanka": {
        "name": "Lake Minnewanka loop",
        "place": "Banff National Park, Canada",
        "laps": 2,
        "loop": True,
        "router": "osm",
        "regions": ["north-america/canada/alberta"],
        "dem": "srtm30m",
        # From the lake down the Minnewanka Loop Road past Bankhead, then back up
        # past Johnson and Two Jack lakes. Waypoints are (street, lat, lon).
        "waypoints": [
            ("Minnewanka Loop Road", 51.24737, -115.50039),
            ("Minnewanka Loop Road", 51.23957, -115.51417),
            ("Minnewanka Loop Road", 51.22461, -115.53177),
            ("Lake Minnewanka Road", 51.21581, -115.52619),
            ("Lake Minnewanka Road", 51.20994, -115.51844),
            ("Lake Minnewanka Road", 51.21094, -115.50498),
            ("Lake Minnewanka Road", 51.22792, -115.50295),
            ("Lake Minnewanka Road", 51.23380, -115.49049),
            ("Lake Minnewanka Road", 51.24214, -115.49447),
            ("Minnewanka Loop Road", 51.24737, -115.50039),
        ],
    },
    # A rowing course: the lane down the middle of the water, level.
    "montreal-olympic-basin": {
        "name": "Olympic Basin",
        "place": "Île Notre-Dame, Montréal, Canada",
        "sport": "rowing",
        "laps": 1,
        "loop": False,
        "router": "water",
        "water_level_m": 7.0,
        "regions": ["https://download.bbbike.org/osm/bbbike/Montreal/Montreal.osm.pbf"],
        "dem": "srtm30m",
        # The 1976 Olympic regatta course: 2000 m from the south end of the
        # basin to the finish by the grandstands, down the middle between its banks.
        "waypoints": [(45.498581, -73.520810), (45.507517, -73.523510), (45.516176, -73.526131)],
    },
}


def http_json(url):
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=60) as response:
        return json.load(response)


def route_geometry(waypoints, router):
    coords = ";".join(f"{lon:.6f},{lat:.6f}" for lat, lon in waypoints)
    url = (f"{ROUTERS[router]}/{coords}"
           "?overview=full&geometries=geojson&continue_straight=true")
    data = http_json(url)
    if data.get("code") != "Ok":
        raise RuntimeError(f"routing failed: {data.get('code')} {data.get('message')}")
    return [(lat, lon) for lon, lat in data["routes"][0]["geometry"]["coordinates"]]


def haversine_m(a, b):
    lat1, lon1 = map(math.radians, a)
    lat2, lon2 = map(math.radians, b)
    h = (math.sin((lat2 - lat1) / 2) ** 2
         + math.cos(lat1) * math.cos(lat2) * math.sin((lon2 - lon1) / 2) ** 2)
    return 2 * 6371000.0 * math.asin(math.sqrt(h))


def prune_detours(points, close_m=15.0, max_share=0.25):
    """Cut out-and-back spurs and small side loops the router adds when a
    waypoint sits just off the road: any stretch that returns to within
    close_m of where it left, and is shorter than max_share of the route."""
    cumulative = [0.0]
    for previous, current in zip(points, points[1:]):
        cumulative.append(cumulative[-1] + haversine_m(previous, current))
    limit = max_share * cumulative[-1]
    kept, index = [], 0
    while index < len(points):
        kept.append(points[index])
        rejoin = None
        for later in range(len(points) - 1, index + 1, -1):
            detour = cumulative[later] - cumulative[index]
            if 3 * close_m < detour <= limit and haversine_m(points[index], points[later]) < close_m:
                rejoin = later
                break
        index = rejoin if rejoin is not None else index + 1
    return kept


def close_loop_seam(points, close_m=15.0, max_spur_m=300.0):
    """A loop whose first waypoint sits just off the circuit starts and ends
    with an out-and-back spur, so the lap begins with a hairpin. Start the
    lap where the spur leaves the circuit instead: the furthest-apart pair,
    one near each end, that are within close_m of each other and cut off a
    stretch much longer than the gap between them. Points are (lat, lon, ...)."""
    cumulative = [0.0]
    for previous, current in zip(points, points[1:]):
        cumulative.append(cumulative[-1] + haversine_m(previous[:2], current[:2]))
    total = cumulative[-1]
    best = None
    for first in range(len(points)):
        if cumulative[first] > max_spur_m:
            break
        for last in range(len(points) - 1, first, -1):
            if total - cumulative[last] > max_spur_m:
                break
            gap = haversine_m(points[first][:2], points[last][:2])
            cut = cumulative[first] + total - cumulative[last]
            if gap < close_m and cut >= 2 * gap + 10.0 and (best is None or cut > best[0]):
                best = (cut, first, last)
    if best is None:
        return points
    _, first, last = best
    return points[first:last + 1] + [points[first]]


def resample(points, step_m):
    cumulative = [0.0]
    for previous, current in zip(points, points[1:]):
        cumulative.append(cumulative[-1] + haversine_m(previous, current))
    total = cumulative[-1]
    samples, segment = [], 0
    distance = 0.0
    while distance <= total:
        while segment < len(points) - 2 and cumulative[segment + 1] < distance:
            segment += 1
        span = cumulative[segment + 1] - cumulative[segment]
        t = 0.0 if span <= 0 else (distance - cumulative[segment]) / span
        lat = points[segment][0] + t * (points[segment + 1][0] - points[segment][0])
        lon = points[segment][1] + t * (points[segment + 1][1] - points[segment][1])
        samples.append((distance, lat, lon))
        distance += step_m
    if samples[-1][0] < total:
        samples.append((total, points[-1][0], points[-1][1]))
    return samples


DEMS = {
    "eudem25m": "EU-DEM v1.1 (Copernicus)",
    "srtm30m": "SRTM 30 m (NASA)",
}


def elevations(samples, dem):
    result = []
    for start in range(0, len(samples), 100):
        batch = samples[start:start + 100]
        locations = "|".join(f"{lat:.6f},{lon:.6f}" for _, lat, lon in batch)
        data = http_json(f"https://api.opentopodata.org/v1/{dem}?locations={locations}")
        if data.get("status") != "OK":
            raise RuntimeError(f"elevation lookup failed: {data}")
        result.extend(r["elevation"] if r["elevation"] is not None else float("nan")
                      for r in data["results"])
        time.sleep(1.1)  # the public API allows one request per second
    return result


def window_values(values, index, half, wrap):
    if wrap:
        count = len(values) - 1  # a loop's last sample repeats the first
        return [values[(index + offset) % count] for offset in range(-half, half + 1)]
    return values[max(0, index - half): index + half + 1]


def fill_dips(values, window_points):
    """Closes dips narrower than the window: a road along a sea cliff read
    from the water below it. A hill keeps its height."""
    half = max(1, window_points // 2)
    highest = [max(window_values(values, i, half, False)) for i in range(len(values))]
    return [min(window_values(highest, i, half, False)) for i in range(len(values))]


def median_filter(values, window_points, wrap):
    half = max(1, window_points // 2)
    return [sorted(w)[len(w) // 2] for w in
            (window_values(values, i, half, wrap) for i in range(len(values)))]


def smooth(values, window_points, wrap):
    half = max(1, window_points // 2)
    return [sum(w) / len(w) for w in
            (window_values(values, i, half, wrap) for i in range(len(values)))]


def level_tunnels(distances, elevations_m, tunnels):
    """Under a mountain the road runs straight from one mouth to the other."""
    MOUTH_M = 30.0   # clear of the rock face over each
    levelled = list(elevations_m)
    for tunnel in tunnels:
        first = max(i for i, d in enumerate(distances) if d <= tunnel["fromM"] - MOUTH_M)
        last = min(i for i, d in enumerate(distances) if d >= tunnel["toM"] + MOUTH_M)
        for index in range(first, last + 1):
            share = (distances[index] - distances[first]) / (distances[last] - distances[first])
            levelled[index] = elevations_m[first] + share * (elevations_m[last] - elevations_m[first])
    return levelled


def along_last_ways(route, ids):
    """The route up to where the first of these OpenStreetMap ways starts, then along them, end to end."""
    query = f"[out:json][timeout:40];way(id:{','.join(map(str, ids))});out geom;"
    request = urllib.request.Request("https://overpass-api.de/api/interpreter", data=("data=" + urllib.parse.quote(query)).encode(),
                                     headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=60) as response:
        found = {way["id"]: [(n["lat"], n["lon"]) for n in way["geometry"]] for way in json.load(response)["elements"]}
    first = found[ids[0]]
    nearest = {end: min(range(len(route)), key=lambda i: haversine_m(route[i], first[end])) for end in (0, -1)}
    joins = min((0, -1), key=lambda end: haversine_m(route[nearest[end]], first[end]))
    route = list(route[:nearest[joins] + 1])
    for way in (found[i] for i in ids):
        route += way[::-1] if haversine_m(route[-1], way[-1]) < haversine_m(route[-1], way[0]) else way
    return route


def limit_grades(distances, elevations_m, max_grade):
    limited = [elevations_m[0]]
    for index in range(1, len(elevations_m)):
        run = distances[index] - distances[index - 1]
        rise = elevations_m[index] - limited[-1]
        cap = max_grade * run
        limited.append(limited[-1] + max(-cap, min(cap, rise)))
    return limited


def shape_hills(samples, elevations_m, hills):
    """The model's 25 m cells are too coarse for a hill of a few hundred
    metres: give it its known gradients, (metres, grade) from the foot, and
    ease the road either side into its foot and its top."""
    EASE_M = 250.0
    shaped = list(elevations_m)
    distances = [s[0] for s in samples]
    def at(distance):
        index = min(range(len(distances)), key=lambda i: abs(distances[i] - distance))
        return elevations_m[index]
    for hill in hills:
        length = sum(metres for metres, _ in hill["grades"])
        rise = sum(metres * grade for metres, grade in hill["grades"])
        foot, top = hill["fromM"], hill["fromM"] + length
        # Its middle stays at the model's height.
        foot_m = (at(foot) + at(top) - rise) / 2.0
        for index, distance in enumerate(distances):
            if foot <= distance <= top:
                height, along = foot_m, distance - foot
                for metres, grade in hill["grades"]:
                    height += min(metres, max(0.0, along)) * grade
                    along -= metres
                shaped[index] = height
            elif foot - EASE_M < distance < foot:
                shaped[index] += (foot_m - at(foot)) * (1.0 - (foot - distance) / EASE_M)
            elif top < distance < top + EASE_M:
                shaped[index] += (foot_m + rise - at(top)) * (1.0 - (distance - top) / EASE_M)
    return shaped


def build(course_id, spec):
    if spec["router"] == "osm" or spec.get("surfaces"):
        import osm_local
        cache = Path(__file__).resolve().parent / ".cache"
    print(f"[{course_id}] routing {len(spec['waypoints'])} waypoints")
    if spec["router"] == "water":   # on water the course is the line between the waypoints
        route = list(spec["waypoints"])
    elif spec["router"] == "osm":
        route = prune_detours(osm_local.road_route(cache, spec["regions"], spec["waypoints"]))
    else:
        route = prune_detours(route_geometry(spec["waypoints"], spec["router"]))
    if spec["loop"]:
        route = close_loop_seam(route)
    if "last_ways" in spec:
        route = along_last_ways(route, spec["last_ways"])
    samples = resample(route, STEP_M)
    dem = spec.get("dem", "eudem25m")
    if "water_level_m" in spec:   # still water is level: no elevation to look up
        raw = [spec["water_level_m"]] * len(samples)
    else:
        print(f"[{course_id}] {samples[-1][0] / 1000:.2f} km, {len(samples)} samples; fetching elevation")
        raw = elevations(samples, dem)
    known = [e for e in raw if not math.isnan(e)]
    raw = [e if not math.isnan(e) else known[0] for e in raw]
    distances = [s[0] for s in samples]
    if "fill_dips_m" in spec:
        raw = fill_dips(raw, int(spec["fill_dips_m"] / STEP_M))
    raw = level_tunnels(distances, raw, spec.get("tunnels", []))
    wrap = spec["loop"]
    despiked = median_filter(raw, int(MEDIAN_WINDOW_M / STEP_M), wrap)
    smoothed = limit_grades(distances, smooth(despiked, int(spec.get("smooth_m", SMOOTH_WINDOW_M) / STEP_M), wrap),
                            spec.get("max_grade", MAX_ABS_GRADE))
    if "hills" in spec:
        smoothed = shape_hills(samples, smoothed, spec["hills"])
    if "last_climb" in spec:
        start_m, end_height_m = spec["last_climb"]
        index = min(range(len(distances)), key=lambda i: abs(distances[i] - start_m))
        foot_m, foot_height_m = distances[index], smoothed[index]
        for i in range(index, len(distances)):
            share = (distances[i] - foot_m) / (distances[-1] - foot_m)
            eased = share - 0.06 * math.sin(2.0 * math.pi * share)
            smoothed[i] = foot_height_m + (end_height_m - foot_height_m) * eased
    if spec["loop"]:
        # A lap has to end where it started, or every lap would climb or drop.
        drift = smoothed[-1] - smoothed[0]
        total = distances[-1]
        smoothed = [e - drift * (d / total) for e, d in zip(smoothed, distances)]

    surfaces = []
    if spec.get("surfaces"):
        surfaces = osm_local.cobbled_stretches(cache, spec["regions"], samples)
        print(f"[{course_id}] cobbles: " + ", ".join(f"{s['fromM']:.0f}-{s['toM']:.0f} m" for s in surfaces))

    climb = sum(max(0.0, b - a) for a, b in zip(smoothed, smoothed[1:]))
    course = {
        "id": course_id,
        "name": spec["name"],
        "place": spec["place"],
        **({"sport": spec["sport"]} if "sport" in spec else {}),
        "laps": spec["laps"],
        "loop": spec["loop"],
        "attribution": f"Map data © OpenStreetMap contributors (ODbL). Elevation: {DEMS[dem]}.",
        "lapDistanceM": round(distances[-1], 1),
        "lapClimbM": round(climb, 1),
        **({"climbs": spec["climbs"]} if "climbs" in spec else {}),
        **({"tunnels": spec["tunnels"]} if "tunnels" in spec else {}),
        **({"surfaces": surfaces} if surfaces else {}),
        "points": [[round(d, 1), round(lat, 6), round(lon, 6), round(e, 1)]
                   for (d, lat, lon), e in zip(samples, smoothed)],
    }
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    out = OUT_DIR / f"{course_id}.json"
    out.write_text(json.dumps(course, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
    gain = smoothed[-1] - smoothed[0]
    print(f"[{course_id}] wrote {out.name}: lap {distances[-1] / 1000:.2f} km, "
          f"climb {climb:.0f} m, net {gain:+.0f} m, avg {100 * gain / distances[-1]:.1f} %")


def main(argv):
    wanted = argv[1:] or list(COURSES)
    for course_id in wanted:
        build(course_id, COURSES[course_id])


if __name__ == "__main__":
    main(sys.argv)
