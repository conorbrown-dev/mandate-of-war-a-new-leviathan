"""Runs rts_layout_dump and checks that what it prints is a real layout.

    python tools/check_layout_dump.py <rts_layout_dump executable> <repository root>

The tool prints the simulation's fixed-point coordinates through printf, which cannot tell the
compiler's types apart at run time: a missed conversion prints nonsense without failing.
"""
import json
import os
import subprocess
import sys


def problems(output):
    lines = [line for line in output.splitlines() if line.startswith("LAYOUT ")]
    if len(lines) != 1:
        return [f"expected one LAYOUT line, found {len(lines)}"]
    try:
        layout = json.loads(lines[0][len("LAYOUT "):])
    except json.JSONDecodeError as error:
        return [f"the LAYOUT line is not JSON: {error}"]
    half_map = layout["map_size_km"] * 500.0
    found = []
    if len(layout["roads"]) != layout["public_road_count"] or not layout["roads"]:
        found.append("the road list does not match the road count")
    if len(layout["buildings"]) != layout["building_count"] or not layout["buildings"]:
        found.append("the building list does not match the building count")
    points = [(road[0], road[1]) for road in layout["roads"]] + [(road[2], road[3]) for road in layout["roads"]]
    points += [tuple(building) for building in layout["buildings"]]
    if any(abs(value) > half_map for point in points for value in point):
        found.append("a coordinate is off the map")
    if any((road[0], road[1]) == (road[2], road[3]) for road in layout["roads"]):
        found.append("a road starts where it ends")
    # a real layout spreads over the map; zeros and rounding noise do not
    if points and max(abs(value) for point in points for value in point) < half_map / 4:
        found.append("every coordinate is close to the middle of the map")
    return found


def main():
    executable, root = os.path.abspath(sys.argv[1]), sys.argv[2]
    done = subprocess.run([executable], cwd=root, capture_output=True, text=True, timeout=120)
    found = problems(done.stdout) if done.returncode == 0 else [f"the tool exited with {done.returncode}: {done.stderr[-500:]}"]
    for problem in found:
        print("layout dump:", problem)
    if not found:
        print("layout dump check passed")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
