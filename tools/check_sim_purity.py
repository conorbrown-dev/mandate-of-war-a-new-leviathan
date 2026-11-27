#!/usr/bin/env python3
"""Banned-token check for mow_sim.

Scans sim/include and sim/src for anything that would break determinism or the
layering (see CLAUDE.md, "Determinism rules" and docs/architecture/migration-plan.md
section 2). Comments and string literals are ignored, so prose may mention these
words freely. Tests under sim/tests are not scanned: they may use libm as an oracle.

    python tools/check_sim_purity.py                # check ./sim
    python tools/check_sim_purity.py --root sim     # explicit root
    python tools/check_sim_purity.py --self-test    # test the checker itself
    python tools/check_sim_purity.py --suggest      # print allowlist lines for files that have none

Exceptions live only in sim/purity_allowlist.txt, each with a reason and the
migration step that removes it. The list is a ratchet: counts may only go down.
Exit status: 0 clean, 1 violations, 2 usage error.
"""
import argparse
import fnmatch
import pathlib
import re
import sys
from collections import defaultdict

SCAN_DIRS = ("include", "src")
EXTENSIONS = {".hpp", ".h", ".cpp", ".cc", ".inc", ".inl"}

BANNED_INCLUDES = {
    "random": "use mow::sim::Pcg32; standard distributions differ between implementations",
    "chrono": "simulation time is measured in ticks, never a clock",
    "ctime": "simulation time is measured in ticks, never a clock",
    "time.h": "simulation time is measured in ticks, never a clock",
    "cmath": "no libm in rules; use mow::sim::Fixed, trig tables and integer sqrt",
    "math.h": "no libm in rules; use mow::sim::Fixed, trig tables and integer sqrt",
    "thread": "no threads in the simulation",
    "mutex": "no threads in the simulation",
    "future": "no threads in the simulation",
    "condition_variable": "no threads in the simulation",
    "filesystem": "no file access in the simulation; loading belongs in mow_content",
    "fstream": "no file access in the simulation; loading belongs in mow_content",
    "iostream": "no console I/O in the simulation; use the project logger interface",
    "cstdio": "no file or console I/O in the simulation",
    "stdio.h": "no file or console I/O in the simulation",
    "unordered_map": "iteration order differs between standard libraries; use a sorted or ID-indexed container",
    "unordered_set": "iteration order differs between standard libraries; use a sorted or ID-indexed container",
    "windows.h": "no platform headers in the simulation",
    "winsock2.h": "no networking in the simulation",
    "sys/socket.h": "no networking in the simulation",
}
GODOT_INCLUDE = re.compile(r"godot", re.IGNORECASE)

# (name, regex, reason). Applied to code with comments AND string literals removed.
BANNED_TOKENS = [
    ("godot", re.compile(r"godot", re.IGNORECASE), "the simulation must not know Godot exists"),
    # rts::Coord (sim/src/simulation/coord.hpp) is another name for float, so it counts as one. Drop it
    # from this pattern only when the alias is no longer floating point.
    ("float", re.compile(r"\b(?:float|Coord)\b"), "game rules use mow::sim::Fixed, not floating point (Coord is float)"),
    ("double", re.compile(r"\bdouble\b"), "game rules use mow::sim::Fixed, not floating point"),
    ("rand(", re.compile(r"(?<![\w.>])(?:std::)?s?rand\s*\("), "use mow::sim::Pcg32"),
    ("time(", re.compile(r"(?<![\w.>])(?:std::)?time\s*\("), "time is measured in ticks"),
    ("std::chrono", re.compile(r"\bstd::chrono\b"), "time is measured in ticks"),
    ("std-random", re.compile(r"\bstd::(?:random_device|mt19937\w*|minstd_rand\w*|default_random_engine|\w+_distribution|shuffle)\b"),
     "use mow::sim::Pcg32"),
    ("unordered_", re.compile(r"\bunordered_\w+"), "iteration order is not specified; use an ordered or ID-indexed container"),
    ("getenv", re.compile(r"\bgetenv\b"), "no environment access in the simulation"),
]
SORT = re.compile(r"\bstd::(?:ranges::)?sort\b")
SORT_MARKER = "total-order"
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]')


def strip(text, remove_strings):
    """Blank out comments (and optionally string/char literals), keeping line structure."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if c == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                i += 1
        elif c == "/" and nxt == "*":
            i += 2
            while i < n and not (text[i] == "*" and i + 1 < n and text[i + 1] == "/"):
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            i += 2
            out.append(" ")
        elif c == '"' or (c == "'" and not (out and (out[-1].isalnum() or out[-1] == "_"))):
            quote = c
            if not remove_strings:
                out.append(c)
            i += 1
            while i < n and text[i] != quote and text[i] != "\n":
                if text[i] == "\\" and i + 1 < n:
                    if not remove_strings:
                        out.append(text[i])
                    i += 1
                if not remove_strings:
                    out.append(text[i])
                i += 1
            if i < n and text[i] == quote:
                if not remove_strings:
                    out.append(quote)
                i += 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def scan_text(text):
    """Returns a list of (line_number, token, reason, source_line)."""
    found = []
    raw_lines = text.splitlines()
    with_strings = strip(text, remove_strings=False).splitlines()
    code = strip(text, remove_strings=True).splitlines()
    for number, line in enumerate(with_strings, start=1):
        match = INCLUDE.match(line)
        if match:
            header = match.group(1)
            if GODOT_INCLUDE.search(header):
                found.append((number, "include:godot", "the simulation must not know Godot exists", raw_lines[number - 1]))
            elif header in BANNED_INCLUDES:
                found.append((number, f"include:<{header}>", BANNED_INCLUDES[header], raw_lines[number - 1]))
    for number, line in enumerate(code, start=1):
        if INCLUDE.match(line):
            continue
        for name, pattern, reason in BANNED_TOKENS:
            for _ in pattern.finditer(line):
                found.append((number, name, reason, raw_lines[number - 1]))
        if SORT.search(line) and SORT_MARKER not in raw_lines[number - 1]:
            found.append((number, "std::sort", f"equal elements sort differently on different standard libraries; "
                          f"use a strict total order with an ID tie-break (or stable_sort) and mark the line `// {SORT_MARKER}`",
                          raw_lines[number - 1]))
    found.sort(key=lambda item: (item[0], item[1]))
    return found


def load_allowlist(path):
    entries = []
    if not path.exists():
        return entries
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        fields = [f.strip() for f in stripped.split(" | ")]
        if len(fields) != 5 or not fields[2].isdigit() or not fields[3] or not fields[4]:
            raise ValueError(f"{path}:{number}: expected 'path | token | max_count | reason | removal step'")
        entries.append({"glob": fields[0], "token": fields[1], "max": int(fields[2]), "reason": fields[3],
                        "step": fields[4], "line": number, "used": 0})
    return entries


def check(root):
    """Returns (list of error strings, total occurrences scanned)."""
    errors = []
    entries = load_allowlist(root / "purity_allowlist.txt")
    occurrences = 0
    for directory in SCAN_DIRS:
        base = root / directory
        if not base.exists():
            continue
        for path in sorted(p for p in base.rglob("*") if p.suffix in EXTENSIONS):
            relative = path.relative_to(root).as_posix()
            text = path.read_text(encoding="utf-8", errors="replace")
            for number, token, reason, source in scan_text(text):
                occurrences += 1
                entry = next((e for e in entries if e["token"] == token and fnmatch.fnmatch(relative, e["glob"])), None)
                if entry is not None:
                    entry["used"] += 1
                    continue
                errors.append(f"{root.name}/{relative}:{number}: banned '{token}': {reason}\n    {source.strip()}")
    for entry in entries:
        where = f"{root.name}/purity_allowlist.txt:{entry['line']}"
        if entry["used"] > entry["max"]:
            errors.append(f"{where}: '{entry['token']}' in {entry['glob']} occurs {entry['used']} times, allowed {entry['max']}; "
                          f"the allowlist may only shrink (removed by {entry['step']})")
        elif entry["used"] < entry["max"]:
            errors.append(f"{where}: '{entry['token']}' in {entry['glob']} occurs only {entry['used']} times; "
                          f"lower max_count from {entry['max']} to {entry['used']} (or delete the entry) so the ratchet holds")
    return errors, occurrences


# Which migration step removes a banned token from legacy code, by path prefix
# (docs/architecture/migration-plan.md). Used only to label --suggest output.
STEP_BY_PATH = [
    ("src/spatial/", "S15"), ("src/simulation/terrain", "S15"), ("src/simulation/road_network", "S15"),
    ("src/simulation/off_road", "S15"), ("src/simulation/airfield_approach", "S15"),
    ("src/pathfinding/", "S16"),
    ("src/combat/", "S18"),
    ("src/simulation/vision_map", "S19"), ("src/simulation/sighting_log", "S19"),
    ("src/logistics/", "S20"), ("src/ecs/components/aircraft", "S20"), ("src/ecs/components/airbase", "S20"),
    ("src/ecs/components/carrier", "S20"), ("src/ecs/components/naval", "S20"), ("src/ecs/components/recovery", "S20"),
    ("src/ecs/components/vtol", "S20"), ("src/ecs/components/intelligence", "S19"),
    ("src/production/", "S21"), ("src/ecs/components/production", "S21"), ("src/ecs/components/resources", "S21"),
    ("src/ecs/components/harvester", "S21"),
    ("src/ecs/components/territorial", "S22"), ("src/simulation/power_grid", "S22"), ("src/simulation/ports", "S22"),
    ("src/simulation/control_point", "S22"), ("src/simulation/reinforcement", "S22"),
    ("src/ai/", "S23"),
    ("src/data/", "S25"), ("src/util/host_io", "S25"), ("src/ecs/components/factions", "S25"),
    ("src/network/", "S24"),
    ("src/simulation/", "S17"), ("src/ecs/", "S17"),
]
TOKEN_STEP = {"std::chrono": "S14", "include:<chrono>": "S14", "include:<ctime>": "S14"}


def suggested_step(relative, token):
    if token in TOKEN_STEP:
        return TOKEN_STEP[token]
    for prefix, step in STEP_BY_PATH:
        if relative.startswith(prefix):
            return step
    return "S24"


def suggest(root):
    """Allowlist lines for (file, token) pairs that no existing entry covers."""
    entries = load_allowlist(root / "purity_allowlist.txt")
    counts = defaultdict(int)
    reasons = {}
    for directory in SCAN_DIRS:
        base = root / directory
        if not base.exists():
            continue
        for path in sorted(p for p in base.rglob("*") if p.suffix in EXTENSIONS):
            relative = path.relative_to(root).as_posix()
            text = path.read_text(encoding="utf-8", errors="replace")
            for _, token, reason, _ in scan_text(text):
                if any(e["token"] == token and fnmatch.fnmatch(relative, e["glob"]) for e in entries):
                    continue
                counts[(relative, token)] += 1
                reasons[token] = reason
    lines = []
    for (relative, token), count in sorted(counts.items()):
        step = suggested_step(relative, token)
        lines.append(f"{relative} | {token} | {count} | legacy, not yet converted ({reasons[token]}) | {step}")
    return lines


def self_test():
    def tokens(source):
        return sorted({t for _, t, _, _ in scan_text(source)})

    cases = [
        ("float x;", ["float"]),
        # Coord is another name for float until it becomes Fixed: renaming one to the other
        # must not take it out of the check's sight
        ("Coord x;", ["float"]),
        ("rts::Coord at(const rts::Coord* p);", ["float"]),
        ("auto v = to_coord(x); CoordList list; int kCoordCount;", []),
        ("// Coord in a comment\nint x;", []),
        ("// float in a comment\nint x;", []),
        ('const char* s = "double float rand(";', []),
        ("/* double */ int a;", []),
        ("#include <random>", ["include:<random>"]),
        ("#include <godot_cpp/godot.hpp>", ["include:godot"]),
        ('#include "godot/x.hpp"', ["include:godot"]),
        ("#include <unordered_map>\nstd::unordered_map<int,int> m;", ["include:<unordered_map>", "unordered_"]),
        ("int operand(int);", []),
        ("auto r = rand();", ["rand("]),
        ("auto t = time(nullptr);", ["time("]),
        ("obj.time(3); p->time(4);", []),
        ("std::sort(a, b);", ["std::sort"]),
        ("std::sort(a, b);  // total-order: ties broken by entity id", []),
        ("int x = 1'000'000; char c = 'a'; double d;", ["double"]),
        ("auto n = std::chrono::steady_clock::now();", ["std::chrono"]),
        ("std::mt19937 g; std::uniform_int_distribution<int> d;", ["std-random"]),
        ("auto p = std::getenv(\"X\");", ["getenv"]),
        ("int a; /* multi\nline float */ int b;", []),
        ('R"(float)";', []),
    ]
    failures = 0
    for source, expected in cases:
        got = tokens(source)
        if got != sorted(expected):
            failures += 1
            print(f"SELF-TEST FAIL: {source!r}: expected {sorted(expected)}, got {got}")
    # The line number of a hit must survive comment stripping.
    hits = scan_text("int a;\n/* x\n y */\nfloat f;\n")
    if [h[0] for h in hits] != [4]:
        failures += 1
        print(f"SELF-TEST FAIL: line number tracking: {hits}")
    if failures:
        print(f"{failures} self-test case(s) failed")
        return 1
    print(f"check_sim_purity self-test: {len(cases) + 1} cases passed")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--root", default=None, help="the sim directory (default: ./sim next to this script's repository root)")
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--suggest", action="store_true", help="print allowlist lines for files that have none")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    root = pathlib.Path(args.root) if args.root else pathlib.Path(__file__).resolve().parent.parent / "sim"
    root = root.resolve()
    if not (root / "include").exists() and not (root / "src").exists():
        print(f"error: {root} does not look like the sim directory", file=sys.stderr)
        return 2
    if args.suggest:
        for line in suggest(root):
            print(line)
        return 0
    try:
        errors, occurrences = check(root)
    except ValueError as problem:
        print(f"error: {problem}", file=sys.stderr)
        return 2
    if errors:
        print("mow_sim purity check FAILED:\n", file=sys.stderr)
        for error in errors:
            print(error, file=sys.stderr)
        print(f"\n{len(errors)} problem(s). mow_sim must stay deterministic and engine-free (CLAUDE.md). "
              f"Fix the code; an exception needs an entry with a reason in sim/purity_allowlist.txt.", file=sys.stderr)
        return 1
    print(f"mow_sim purity check passed ({occurrences} allowlisted occurrence(s)).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
