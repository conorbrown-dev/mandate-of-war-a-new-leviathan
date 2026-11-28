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

Besides the names float and double it counts what brings floating point in without
them (literals such as 1.5, .5, 1e6 or 0x1p4, which also covers
decltype(1.0e6), and the float_t spellings), and the single-precision rounding
the simulation keeps on purpose (legacy::Single, legacy::held and the single_*
helpers), so that it cannot spread. Another name for any of these is refused. It
reads text, not types: floating point that arrives through `auto` from a function
that returns it, or arithmetic on a stored legacy::Single, is not seen.

Exceptions live only in sim/purity_allowlist.txt, each with a reason and the
migration step that removes it (or says that none does until the user decides).
The list is a ratchet: counts may only go down.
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
    "numbers": "its constants are floating point; use the binary angles and trig tables",
    "complex": "floating-point arithmetic and libm; use mow::sim::Fixed",
    "valarray": "floating-point arithmetic and libm; use mow::sim::Fixed",
    "cfloat": "the rules have no floating point whose limits they could need",
    "float.h": "the rules have no floating point whose limits they could need",
    "cfenv": "the rules must not depend on the floating-point environment",
    "fenv.h": "the rules must not depend on the floating-point environment",
    "stdfloat": "game rules use mow::sim::Fixed, not floating point",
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
# Project headers that are allowed only where an allowlist entry says so. Each includer counts.
RATCHETED_INCLUDES = {
    "data/parsed_numbers.hpp": "floating-point conversions for the data parser only; nothing new may use them",
}
GODOT_INCLUDE = re.compile(r"godot", re.IGNORECASE)
# Headers of the layers around the simulation (the folders of the repository's src/). Dependencies
# point inwards: the content layer hands the simulation its definitions, and the simulation never
# reaches out for them.
OUTER_LAYER_INCLUDE = re.compile(r"(?:^|/)(?:bridge|content|content_id|edge|map|mod|replay|stats)/")

# A floating-point literal: with a point, with a decimal exponent, or hexadecimal with a binary
# exponent. Not a part of a longer word or number (v1.x, 0x1E5, 1'2E5) and not an integer.
FLOAT_LITERAL = re.compile(
    r"(?<![\w.'])(?:"
    r"0[xX](?:[0-9a-fA-F']*\.[0-9a-fA-F']*(?:[pP][+-]?\d+)?|[0-9a-fA-F']+[pP][+-]?\d+)"
    r"|(?:\d[\d']*\.(?:\d[\d']*)?|\.\d[\d']*)(?:[eE][+-]?\d+)?"
    r"|\d[\d']*[eE][+-]?\d+"
    r")\w*")

# What must not be given a second name, which would hide its later uses from the counts.
_HIDDEN = r"(?:float|double|long\s+double|Coord)"
NUMBER_ALIAS = re.compile(
    r"\busing\s+\w+\s*=\s*(?:const\s+)?(?:(?:::)?(?:std::)?" + _HIDDEN + r"\b|(?:\w*::)*Single\s*;)"
    r"|\btypedef\s+(?:const\s+)?(?:" + _HIDDEN + r"|(?:\w*::)*Single)\s+\w+\s*;"
    r"|#\s*define\s+\w+\s+(?:" + _HIDDEN + r"|(?:\w*::)*Single)\s*$"
    r"|\bnamespace\s+\w+\s*=\s*(?:\w*::)*legacy\s*;")

# (name, regex, reason). Applied to code with comments AND string literals removed.
BANNED_TOKENS = [
    ("godot", re.compile(r"godot", re.IGNORECASE), "the simulation must not know Godot exists"),
    # rts::Coord was the simulation's other name for float until S24b-5 deleted it. It stays in
    # this pattern so that it cannot come back unnoticed.
    ("float", re.compile(r"\b(?:float|Coord)\b"), "game rules use mow::sim::Fixed, not floating point"),
    ("double", re.compile(r"\bdouble\b"), "game rules use mow::sim::Fixed, not floating point"),
    ("float-type", re.compile(r"\b(?:float_t|double_t|b?float(?:16|32|64|128)_t|_Float\d+x?|__float\d+|__fp16)\b"),
     "this is floating point by another spelling"),
    ("float-literal", FLOAT_LITERAL,
     "a floating-point literal brings in floating point; write whole numbers, Fixed::from_ratio or from_raw"),
    ("number-alias", NUMBER_ALIAS,
     "another name for a floating type or for legacy::Single would hide its uses from this check"),
    # The single-precision rounding kept on purpose (simulation/legacy_single.hpp). It decides
    # finishing ticks and pinned outcomes, so it stays where it is, and goes no further.
    ("legacy::Single", re.compile(r"\bSingle\b"),
     "kept single-precision arithmetic must not spread; new rules count whole ticks and use Fixed or Amount"),
    ("legacy::held", re.compile(r"\blegacy::held\b|(?<![\w.])(?<!->)held\s*\("),
     "kept single-precision rounding must not spread; new rules keep a Fixed as it is"),
    ("single-helper", re.compile(r"\b(?:held_single|data_seconds|single_[a-z]\w*)\b|(?<![\w.])(?<!->)single\s*\("),
     "kept single-precision rounding must not spread; new rules keep a Fixed as it is"),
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
            elif header in RATCHETED_INCLUDES:
                found.append((number, f"include:{header}", RATCHETED_INCLUDES[header], raw_lines[number - 1]))
            elif OUTER_LAYER_INCLUDE.search(header):
                found.append((number, "include:outer-layer",
                              "the simulation depends on no layer around it; definitions come through data/definition_source.hpp",
                              raw_lines[number - 1]))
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
                          f"the allowlist may only shrink (removal: {entry['step']})")
        elif entry["used"] < entry["max"]:
            errors.append(f"{where}: '{entry['token']}' in {entry['glob']} occurs only {entry['used']} times; "
                          f"lower max_count from {entry['max']} to {entry['used']} (or delete the entry) so the ratchet holds")
    return errors, occurrences


def suggested_step(relative):
    """A starting point for the removal step of a new entry; whoever adds it must check it."""
    if relative.startswith(("src/data/", "src/util/host_io", "src/ecs/components/factions")):
        return "S25"
    if relative.startswith("src/network/"):
        return "S26"
    return "STATE THE STEP"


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
        lines.append(f"{relative} | {token} | {count} | STATE WHY ({reasons[token]}) | {suggested_step(relative)}")
    return lines


def self_test():
    def tokens(source):
        return sorted({t for _, t, _, _ in scan_text(source)})

    cases = [
        ("float x;", ["float"]),
        # rts::Coord was the simulation's other name for float (deleted in S24b-5). It stays
        # counted, so it cannot come back unnoticed.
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
        # Floating-point literals bring in floating point without its name.
        ("auto a = 1.0f;", ["float-literal"]),
        ("auto a = 1.;", ["float-literal"]),
        ("auto a = .5;", ["float-literal"]),
        ("auto a = x ? .25L : 2;", ["float-literal"]),
        ("auto a = 1e6;", ["float-literal"]),
        ("auto a = 9E-3;", ["float-literal"]),
        ("auto a = 1'000.5;", ["float-literal"]),
        ("auto a = 0x1p4;", ["float-literal"]),
        ("auto a = 0x1.8P-2;", ["float-literal"]),
        ("auto a = 0x.8p1f;", ["float-literal"]),
        ("#define HALF 0.5", ["float-literal"]),
        # ...including double named without writing it
        ("void f(decltype(1.0e6) value);", ["float-literal"]),
        ("int a = 0x1E5; int b = 0xEF + 1; auto c = 0x1'2E5u; auto d = 0b1010; long e = 1'000'000ll;", []),
        ("x.y = v1.x + a[2].b + p2->e5 + std::get<0>(t).second; int e1 = kV2.size(); f(args...);", []),
        ('const char* version = "1.2.3"; char dot = \'.\';   // 2.5 and 1e6\n/* 0x1p4 */', []),
        # The other spellings of floating types
        ("std::float_t a; double_t b;", ["float-type"]),
        ("std::float64_t a; _Float32 b; __float128 c;", ["float-type"]),
        ("int float_total; int is_float_type;", []),
        ("#include <numbers>", ["include:<numbers>"]),
        ("#include <cfloat>", ["include:<cfloat>"]),
        ("#include <cfenv>", ["include:<cfenv>"]),
        ("#include <stdfloat>", ["include:<stdfloat>"]),
        ("#include <complex>", ["include:<complex>"]),
        # The single-precision rounding that is kept on purpose may not spread.
        ("legacy::Single a;", ["legacy::Single"]),
        ("using legacy::Single; const Single b = Single::from_int(1);", ["legacy::Single"]),
        ("auto x = legacy::held(v);", ["legacy::held"]),
        ("using legacy::held;", ["legacy::held"]),
        ("using namespace rts::legacy; auto x = held (v);", ["legacy::held"]),
        ("port.held = 1; auto held = ports.find(id); if (held->second.owner == held.owner) mix(held); p->held(1);", []),
        ("auto x = combat::held_single(v);", ["single-helper"]),
        ("auto x = transport::single_rounded(v) + single_whole(7);", ["single-helper"]),
        ("auto x = single_ms_of_ticks(t);", ["single-helper"]),
        ("auto x = single(land.width);", ["single-helper"]),
        ("auto x = combat::data_seconds(seconds);", ["single-helper"]),
        ('part.single("x"); p->single(1); int single = 0; bool singleton(); fixed_through_single(v);', []),
        # The parser's conversions are for data only: a new includer is a new use.
        ('#include "data/parsed_numbers.hpp"', ["include:data/parsed_numbers.hpp"]),
        # No header of a layer around the simulation, by whatever path.
        ('#include "content/definitions.hpp"', ["include:outer-layer"]),
        ('#include "content/json/json_parser.hpp"', ["include:outer-layer"]),
        ('#include "../../src/edge/numbers.hpp"', ["include:outer-layer"]),
        ('#include "data/definition_source.hpp"\n#include <map>\n#include "simulation/match_record.hpp"', []),
        # No other name for a floating type or for the old one: every use must stay in sight.
        ("using Scalar = float;", ["float", "number-alias"]),
        ("using Wide = long double;", ["double", "number-alias"]),
        ("template <class T> using Real = const double;", ["double", "number-alias"]),
        ("typedef float Scalar;", ["float", "number-alias"]),
        ("#define SCALAR float", ["float", "number-alias"]),
        ("using S = rts::legacy::Single;", ["legacy::Single", "number-alias"]),
        ("typedef legacy::Single S;", ["legacy::Single", "number-alias"]),
        ("namespace old = rts::legacy;", ["number-alias"]),
        ("using legacy::Single;", ["legacy::Single"]),
        ("using Map = std::map<int, int>; using Total = std::array<Single, 2>;", ["legacy::Single"]),
    ]
    failures = 0
    for source, expected in cases:
        got = tokens(source)
        if got != sorted(expected):
            failures += 1
            print(f"SELF-TEST FAIL: {source!r}: expected {sorted(expected)}, got {got}")
    # The ratchet counts every use, not every line.
    counted = [
        ("legacy::Single a = Single::from_int(1);", "legacy::Single", 2),
        ("auto x = legacy::held(legacy::held(a) + b);", "legacy::held", 2),
        ("auto x = combat::held_single(a) + transport::single_rounded(single(b));", "single-helper", 3),
        ("auto x = 0.5f * 2.0 + 1e3;", "float-literal", 3),
    ]
    for source, token, expected in counted:
        got = sum(1 for _, name, _, _ in scan_text(source) if name == token)
        if got != expected:
            failures += 1
            print(f"SELF-TEST FAIL: {source!r}: expected {expected} of {token}, got {got}")
    # The line number of a hit must survive comment stripping.
    hits = scan_text("int a;\n/* x\n y */\nfloat f;\n")
    if [h[0] for h in hits] != [4]:
        failures += 1
        print(f"SELF-TEST FAIL: line number tracking: {hits}")
    if failures:
        print(f"{failures} self-test case(s) failed")
        return 1
    print(f"check_sim_purity self-test: {len(cases) + len(counted) + 1} cases passed")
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
