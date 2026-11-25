#!/usr/bin/env python3
"""Every method the Godot bridge binds must be classified.

    python tools/check_bridge_methods.py              # check the repository
    python tools/check_bridge_methods.py --self-test  # test the checker itself

gdextension/bridge_methods.txt lists each bound method as `name | class | note`
(COMMAND, QUERY, SETUP, DRIVER, IO or BYPASS; see that file's header). This script
fails when:
  - a method is bound in gdextension/gd_extension.cpp but not classified,
  - a classified method is not bound,
  - a class is unknown, or a method is listed twice,
  - a BYPASS note does not name the S12 slice that removes it,
  - the number of BYPASS methods differs from `#! bypass_max`. It is a ratchet:
    it may only go down, and must be lowered in the same change that removes one.

Needs no Godot. Exit status: 0 clean, 1 problems, 2 usage error.
"""
import argparse
import pathlib
import re
import sys

CLASSES = {"COMMAND", "QUERY", "SETUP", "DRIVER", "IO", "BYPASS"}
BIND = re.compile(r'D_METHOD\("([A-Za-z0-9_]+)"')
RATCHET = re.compile(r"^#!\s*bypass_max\s*=\s*(\d+)\s*$")


def bound_methods(source_text):
    return BIND.findall(source_text)


def parse_manifest(text):
    entries, problems, bypass_max = {}, [], None
    for number, line in enumerate(text.splitlines(), start=1):
        stripped = line.strip()
        ratchet = RATCHET.match(stripped)
        if ratchet:
            bypass_max = int(ratchet.group(1))
            continue
        if not stripped or stripped.startswith("#"):
            continue
        fields = [f.strip() for f in stripped.split("|", 2)]
        if len(fields) == 2:
            fields.append("")  # the note may be empty
        if len(fields) != 3 or not fields[0]:
            problems.append(f"manifest line {number}: expected 'name | class | note'")
            continue
        name, cls, note = fields
        if cls not in CLASSES:
            problems.append(f"manifest line {number}: '{name}' has unknown class '{cls}' (use one of {sorted(CLASSES)})")
        if name in entries:
            problems.append(f"manifest line {number}: '{name}' is listed twice")
        if cls == "BYPASS" and not note.startswith("S12"):
            problems.append(f"manifest line {number}: BYPASS '{name}' must say which S12 slice removes it (note starts with 'S12')")
        entries[name] = (cls, note)
    return entries, problems, bypass_max


def check(source_text, manifest_text):
    bound = bound_methods(source_text)
    entries, problems, bypass_max = parse_manifest(manifest_text)
    seen = set()
    for name in bound:
        if name in seen:
            problems.append(f"'{name}' is bound twice in gd_extension.cpp")
        seen.add(name)
        if name not in entries:
            problems.append(f"'{name}' is bound but not classified: add a line to gdextension/bridge_methods.txt "
                            f"(COMMAND, QUERY, SETUP, DRIVER, IO or BYPASS)")
    for name in entries:
        if name not in seen:
            problems.append(f"'{name}' is classified but no longer bound: delete its line from gdextension/bridge_methods.txt")
    bypass = sorted(n for n, (c, _) in entries.items() if c == "BYPASS")
    if bypass_max is None:
        problems.append("manifest has no '#! bypass_max = N' line")
    elif len(bypass) > bypass_max:
        problems.append(f"{len(bypass)} BYPASS methods, allowed {bypass_max}: a new mutation outside the command queue is not allowed ({', '.join(bypass)})")
    elif len(bypass) < bypass_max:
        problems.append(f"only {len(bypass)} BYPASS methods: lower '#! bypass_max' from {bypass_max} to {len(bypass)} so the ratchet holds")
    return problems, bound, entries


def self_test():
    source = 'D_METHOD("a")  D_METHOD("b", "x")  D_METHOD("c")'
    good = "#! bypass_max = 1\na | QUERY | \nb | COMMAND | \nc | BYPASS | S12: becomes a command\n"
    cases = [
        (source, good, 0),
        (source, good.replace("c | BYPASS | S12: becomes a command\n", ""), 2),            # c unclassified + ratchet low
        (source, good + "d | QUERY | \n", 1),                                              # d not bound
        (source, good.replace("QUERY", "WIBBLE"), 1),                                      # unknown class
        (source, good.replace("S12: becomes a command", "later"), 1),                      # bypass without a slice
        (source, good.replace("bypass_max = 1", "bypass_max = 0"), 1),                     # a new bypass
        (source, good.replace("bypass_max = 1", "bypass_max = 2"), 1),                     # ratchet not lowered
        (source, good + "a | QUERY | \n", 1),                                              # listed twice
        (source + ' D_METHOD("a")', good, 1),                                              # bound twice
    ]
    failures = 0
    for index, (src, manifest, expected) in enumerate(cases):
        problems, _, _ = check(src, manifest)
        if len(problems) != expected:
            failures += 1
            print(f"SELF-TEST FAIL case {index}: expected {expected} problem(s), got {len(problems)}: {problems}")
    if failures:
        return 1
    print(f"check_bridge_methods self-test: {len(cases)} cases passed")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--root", default=None, help="repository root (default: next to this script)")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    root = pathlib.Path(args.root) if args.root else pathlib.Path(__file__).resolve().parent.parent
    source = root / "gdextension" / "gd_extension.cpp"
    manifest = root / "gdextension" / "bridge_methods.txt"
    for path in (source, manifest):
        if not path.exists():
            print(f"error: {path} not found", file=sys.stderr)
            return 2
    problems, bound, entries = check(source.read_text(encoding="utf-8", errors="replace"),
                                     manifest.read_text(encoding="utf-8"))
    if problems:
        print("bridge method classification FAILED:\n", file=sys.stderr)
        for problem in problems:
            print("  " + problem, file=sys.stderr)
        return 1
    counts = {}
    for cls, _ in entries.values():
        counts[cls] = counts.get(cls, 0) + 1
    summary = ", ".join(f"{counts[c]} {c}" for c in sorted(counts))
    print(f"all {len(bound)} bridge methods are classified ({summary}).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
