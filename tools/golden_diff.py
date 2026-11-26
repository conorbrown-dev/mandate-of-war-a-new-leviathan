#!/usr/bin/env python3
"""Compares two legacy golden recordings and says what a Stage D slice changed.

    python tools/golden_diff.py <approved recording> <candidate recording>

For each scenario: the final tick, the entities left and the result (win, loss, draw) in both,
and the first sampled tick at which the two fingerprints part. A fingerprint is a hash of the
whole simulation, so any difference at all, however small, makes it differ; the final tick, the
entity count and the result are what tell you whether the match played out differently.

This is the table the plan promises before a new golden replaces the old one (Stage D).
"""
import re
import sys

RESULT = {"-1": "still playing", "0": "side 0 wins", "1": "side 1 wins", "2": "draw"}


def parse(path):
    scenarios = {}
    current = None
    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\r\n")
        match = re.match(r"scenario (\S+) final_tick=(\d+) entities=(\d+) result=(-?\d+) digest=(\w+)", line)
        if match:
            name = match.group(1)
            current = {"final_tick": int(match.group(2)), "entities": int(match.group(3)),
                       "result": match.group(4), "digest": match.group(5), "samples": {}}
            scenarios[name] = current
            continue
        sample = re.match(r"\s+(\d+) (\w+)", line)
        if sample and current is not None:
            current["samples"][int(sample.group(1))] = sample.group(2)
    return scenarios


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    old, new = parse(sys.argv[1]), parse(sys.argv[2])
    print(f"{'scenario':18} {'final tick':>14} {'entities':>12} {'result':>26} {'fingerprints first differ':>26}")
    for name in sorted(set(old) | set(new)):
        a, b = old.get(name), new.get(name)
        if a is None or b is None:
            print(f"{name:18} only in {'the candidate' if a is None else 'the approved recording'}")
            continue
        differ = next((t for t in sorted(a["samples"]) if a["samples"][t] != b["samples"].get(t)), None)
        ticks = f"{a['final_tick']}" if a["final_tick"] == b["final_tick"] else f"{a['final_tick']} -> {b['final_tick']}"
        entities = f"{a['entities']}" if a["entities"] == b["entities"] else f"{a['entities']} -> {b['entities']}"
        result = RESULT[a["result"]] if a["result"] == b["result"] else f"{RESULT[a['result']]} -> {RESULT[b['result']]}"
        first = "identical" if differ is None and a["digest"] == b["digest"] else (f"tick {differ}" if differ is not None else "only in the final digest")
        print(f"{name:18} {ticks:>14} {entities:>12} {result:>26} {first:>26}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
