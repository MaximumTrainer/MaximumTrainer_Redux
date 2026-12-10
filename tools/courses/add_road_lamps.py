#!/usr/bin/env python3
"""Line a course's road with street lamps where the map has few.

OpenStreetMap maps only some lamps (24 round Central Park's 9.6 km, whose
drives are lit all along). This adds one every SPACING metres, sides
alternating, at the road's edge like build_scenery.py's mapped lamps, and
keeps clear of the lamps already there and of the road's other legs.

    tools/courses/add_road_lamps.py resources/courses/central-park.json [--spacing 36]
"""
import argparse
import json
import math

M_PER_DEG_LAT = 110540.0
M_PER_DEG_LON_EQ = 111320.0
EDGE_M = 5.5            # from the road's middle, as build_scenery.py puts a mapped lamp
CLEAR_OF_LAMPS_M = 14.0
CLEAR_OF_ROAD_M = 4.5   # from the middle of any other leg


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("course")
    parser.add_argument("--spacing", type=float, default=36.0)
    args = parser.parse_args()
    with open(args.course) as handle:
        course = json.load(handle)
    points = course["points"]
    lat0, lon0 = points[0][1], points[0][2]
    lon_scale = M_PER_DEG_LON_EQ * math.cos(math.radians(lat0))
    road = [((lon - lon0) * lon_scale, (lat - lat0) * M_PER_DEG_LAT, distance)
            for distance, lat, lon, _ in points]
    lamps = course["scenery"]["road"]["lamps"]

    def near_other_leg(x, y, distance):
        for rx, ry, rd in road:
            if abs(rd - distance) > 60.0 and math.hypot(rx - x, ry - y) < CLEAR_OF_ROAD_M + EDGE_M:
                return True
        return False

    added = []
    side = 1.0
    along = args.spacing / 2.0
    total = road[-1][2]
    segment = 0
    while along < total:
        while road[segment + 1][2] < along:
            segment += 1
        (ax, ay, ad), (bx, by, bd) = road[segment], road[segment + 1]
        share = (along - ad) / max(bd - ad, 1e-6)
        hx, hy = bx - ax, by - ay
        length = math.hypot(hx, hy) or 1.0
        hx, hy = hx / length, hy / length
        x = ax + (bx - ax) * share + hy * side * EDGE_M
        y = ay + (by - ay) * share - hx * side * EDGE_M
        if (all(math.hypot(x - lx, y - ly) >= CLEAR_OF_LAMPS_M for lx, ly in lamps + added)
                and not near_other_leg(x, y, along)):
            added.append([round(x, 1), round(y, 1)])
        side = -side
        along += args.spacing
    lamps.extend(added)
    with open(args.course, "w") as handle:
        json.dump(course, handle, separators=(",", ":"), ensure_ascii=False)
        handle.write("\n")
    print(f"{len(added)} lamps added, {len(lamps)} in all")


if __name__ == "__main__":
    main()
