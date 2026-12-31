#!/usr/bin/env python3
"""Add the real road past a point-to-point course's finish.

A race stops at the line, and a workout turns round there, but the road goes
on: this chains the OpenStreetMap ways past the end and writes them to the
course as "onward", points like the road's own, metres past its end first.

    python3 tools/courses/build_onward.py            # every course below
    python3 tools/courses/build_onward.py mont-ventoux

Map data (c) OpenStreetMap contributors, ODbL.
"""
import json
import math
import sys
import urllib.parse
import urllib.request

import build_course

STEP_M = 10.0
MAX_ABS_GRADE = 0.1
OVERPASS = "https://overpass-api.de/api/interpreter"

# The ways in order, and how far to follow them.
ONWARD = {
    "alpe-dhuez": {"ways": [91229843, 119558967], "metres": 260.0, "dem": "eudem25m"},
    "mont-ventoux": {"ways": [477088553, 478884775, 187234433], "metres": 420.0, "dem": "eudem25m"},
    "milan-sanremo": {"ways": [854921235, 22815228, 713430183, 854261333, 854261332, 713430184],
                      "metres": 390.0, "dem": "eudem25m"},
    # A dead end: only what is left of the car park at the lighthouse.
    "cap-de-formentor": {"level": True, "metres": 14.0},
}


def way_points(ids):
    query = f"[out:json][timeout:40];way(id:{','.join(map(str, ids))});out geom;"
    request = urllib.request.Request(OVERPASS, data=("data=" + urllib.parse.quote(query)).encode(),
                                     headers={"User-Agent": build_course.USER_AGENT})
    with urllib.request.urlopen(request, timeout=60) as response:
        found = {way["id"]: [(n["lat"], n["lon"]) for n in way["geometry"]] for way in json.load(response)["elements"]}
    return [found[way] for way in ids]


def onward(course, spec):
    end = course["points"][-1]
    if spec.get("level"):
        before = course["points"][-2]
        share = STEP_M / 2.0 / (end[0] - before[0])
        steps = range(1, int(spec["metres"] / (STEP_M / 2.0)) + 1)
        return [[step * STEP_M / 2.0, round(end[1] + (end[1] - before[1]) * share * step, 6),
                 round(end[2] + (end[2] - before[2]) * share * step, 6), end[3]] for step in steps]
    chain = []
    at = (end[1], end[2])
    for index, way in enumerate(way_points(spec["ways"])):
        if index == 0:
            # Join it ahead of the finish: the nearest point more than 15 m on, facing on.
            before = course["points"][-4]
            lon_scale = math.cos(math.radians(at[0]))
            facing = (at[0] - before[1], (at[1] - before[2]) * lon_scale)
            ahead = [i for i, p in enumerate(way) if build_course.haversine_m(at, p) > 15.0
                     and (p[0] - at[0]) * facing[0] + (p[1] - at[1]) * lon_scale * facing[1] > 0.0]
            first = min(ahead, key=lambda i: build_course.haversine_m(at, way[i]))
            onwards = len([i for i in ahead if i > first]) >= len([i for i in ahead if i < first])
            way = way[first:] if onwards else way[first::-1]
        elif build_course.haversine_m(at, way[-1]) < build_course.haversine_m(at, way[0]):
            way = way[::-1]
        chain += way
        at = chain[-1]
    samples = build_course.resample([(end[1], end[2])] + chain, STEP_M)
    samples = [s for s in samples if s[0] <= spec["metres"]]
    heights = build_course.smooth(build_course.elevations(samples, spec["dem"]), 8, False)
    heights = [height + end[3] - heights[0] for height in heights]
    heights = build_course.limit_grades([s[0] for s in samples], heights, MAX_ABS_GRADE)
    return [[round(d, 1), round(lat, 6), round(lon, 6), round(height, 1)]
            for (d, lat, lon), height in zip(samples[1:], heights[1:])]


def main(argv):
    for course_id in argv or ONWARD:
        path = build_course.OUT_DIR / f"{course_id}.json"
        course = json.loads(path.read_text(encoding="utf-8"))
        points = onward(course, ONWARD[course_id])
        rebuilt = {}
        for key, value in course.items():
            if key != "onward":
                rebuilt[key] = value
            if key == "points":
                rebuilt["onward"] = points
        path.write_text(json.dumps(rebuilt, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
        print(course_id, len(points), "points,", points[-1][0], "m on, to", points[-1][3], "m")


if __name__ == "__main__":
    main(sys.argv[1:])
