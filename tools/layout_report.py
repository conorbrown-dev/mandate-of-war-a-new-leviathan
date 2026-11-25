#!/usr/bin/env python3
"""Compares two generated layouts (the old GDScript one and the new deterministic one).

    godot --headless --path godot/project --script res://capture_layout.gd | grep ^LAYOUT > old.txt
    build/windows/rts_layout_dump > new.txt
    python tools/layout_report.py old.txt new.txt layout_report.svg

Prints a table of counts and writes an SVG map: the scenario's landmasses, bases and sites,
the old roads and buildings in orange, the new ones in blue.
"""
import json
import math
import pathlib
import sys


def load(path):
    text = pathlib.Path(path).read_text(encoding="utf-8").strip().splitlines()[-1]
    return json.loads(text[text.index("{"):])


def length(road):
    return math.dist(road[:2], road[2:])


def stats(layout):
    lengths = [length(r) for r in layout["roads"]] or [0.0]
    return {
        "roads": len(layout["roads"]),
        "total road length (km)": round(sum(lengths) / 1000, 1),
        "shortest road (m)": round(min(lengths)),
        "longest road (m)": round(max(lengths)),
        "buildings": len(layout["buildings"]),
        "village feeders": layout["feeder_count"],
        "power nodes": layout["power_nodes"],
        "power lines": layout["power_lines"],
    }


def svg(old, new, scenario, size=900, half=20000):
    def px(v):
        return (v + half) / (2 * half) * size

    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}" viewBox="0 0 {size} {size}">',
           f'<rect width="{size}" height="{size}" fill="#16232b"/>']
    for land in scenario["theater"]["landmasses"]:
        (cx, cy), (w, h) = land["center"], land["size"]
        out.append(f'<rect x="{px(cx - w / 2):.1f}" y="{px(cy - h / 2):.1f}" width="{w / (2 * half) * size:.1f}" '
                   f'height="{h / (2 * half) * size:.1f}" fill="#2b3a2f" stroke="#3f5545"/>')
    for layout, colour, shift in ((old, "#ff9d3d", -3), (new, "#47c7ff", 3)):
        for r in layout["roads"]:
            out.append(f'<line x1="{px(r[0]) + shift * 0.2:.1f}" y1="{px(r[1]):.1f}" x2="{px(r[2]) + shift * 0.2:.1f}" '
                       f'y2="{px(r[3]):.1f}" stroke="{colour}" stroke-width="1.6" stroke-opacity="0.8"/>')
        for b in layout["buildings"]:
            out.append(f'<circle cx="{px(b[0]):.1f}" cy="{px(b[1]):.1f}" r="1.6" fill="{colour}" fill-opacity="0.85"/>')
    for side in scenario["sides"]:
        out.append(f'<circle cx="{px(side["spawn"][0]):.1f}" cy="{px(side["spawn"][1]):.1f}" r="6" fill="none" stroke="#ffffff" stroke-width="2"/>')
    out.append('<text x="12" y="22" fill="#ff9d3d" font-family="monospace" font-size="14">old (GDScript, Godot RNG)</text>')
    out.append('<text x="12" y="42" fill="#47c7ff" font-family="monospace" font-size="14">new (deterministic, PCG32)</text>')
    out.append("</svg>")
    return "\n".join(out)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    old, new = load(sys.argv[1]), load(sys.argv[2])
    old_stats, new_stats = stats(old), stats(new)
    print(f"{'':28}{'old':>10}{'new':>10}")
    for key in old_stats:
        print(f"{key:28}{old_stats[key]:>10}{new_stats[key]:>10}")
    if len(sys.argv) > 3:
        root = pathlib.Path(__file__).resolve().parent.parent
        scenario = json.loads((root / "data/scenarios/broken_strait/scenario.json").read_text(encoding="utf-8"))
        pathlib.Path(sys.argv[3]).write_text(svg(old, new, scenario), encoding="utf-8")
        print("map written to", sys.argv[3])
    return 0


if __name__ == "__main__":
    sys.exit(main())
