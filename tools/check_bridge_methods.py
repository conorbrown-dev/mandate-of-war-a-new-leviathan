#!/usr/bin/env python3
"""Every method the Godot bridge binds must be classified.

    python tools/check_bridge_methods.py              # check the repository
    python tools/check_bridge_methods.py --self-test  # test the checker itself

gdextension/bridge_methods.txt lists each bound method as `name | class | note`
(COMMAND, QUERY, SETUP, DRIVER, IO, DEBUG or BYPASS; see that file's header). This
script fails when:
  - a method is bound in gdextension/gd_extension.cpp but not classified,
  - a classified method is not bound,
  - a class is unknown, or a method is listed twice,
  - a BYPASS note does not name the S12 slice that removes it,
  - the number of BYPASS methods differs from `#! bypass_max`. It is a ratchet:
    it may only go down, and must be lowered in the same change that removes one,
  - a DEBUG method does not begin with its debug_allowed guard (without it a normal
    game could use it), or a method of another class has one,
  - a DEBUG note does not start with `dev:` (test, capture, demo, profile and
    validation scripts only) or `dev+main:` (also main.gd), a gameplay script calls
    a DEBUG method it is not allowed to, or the number of DEBUG methods differs
    from `#! debug_max` (the same ratchet).

Needs no Godot. Exit status: 0 clean, 1 problems, 2 usage error.
"""
import argparse
import pathlib
import re
import sys

CLASSES = {"COMMAND", "QUERY", "SETUP", "DRIVER", "IO", "DEBUG", "BYPASS"}
BIND = re.compile(r'D_METHOD\("([A-Za-z0-9_]+)"')
RATCHET = re.compile(r"^#!\s*(bypass_max|debug_max)\s*=\s*(\d+)\s*$")


def bound_methods(source_text):
    return BIND.findall(source_text)


def parse_manifest(text):
    entries, problems, limits = {}, [], {}
    for number, line in enumerate(text.splitlines(), start=1):
        stripped = line.strip()
        ratchet = RATCHET.match(stripped)
        if ratchet:
            limits[ratchet.group(1)] = int(ratchet.group(2))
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
        if cls == "DEBUG" and not (note.startswith("dev:") or note.startswith("dev+main:")):
            problems.append(f"manifest line {number}: DEBUG '{name}' must say who may call it (note starts with 'dev:' or 'dev+main:')")
        entries[name] = (cls, note)
    return entries, problems, limits


def is_dev_script(relative):
    """Scripts that exist to test, capture, demo or profile, not to play."""
    name = relative.rsplit("/", 1)[-1]
    return (name == "test.gd" or name.startswith(("test_", "capture_", "demo_", "profile_"))
            or "/validation/" in "/" + relative)


def debug_misuse(entries, scripts):
    """scripts: {relative path: text}. Returns problems for DEBUG methods called by gameplay scripts."""
    problems = []
    for name, (cls, note) in sorted(entries.items()):
        if cls != "DEBUG":
            continue
        pattern = re.compile(r'"%s"|\b%s\(' % (re.escape(name), re.escape(name)))
        for relative, text in sorted(scripts.items()):
            if not pattern.search(text) or is_dev_script(relative):
                continue
            if relative.endswith("main.gd") and note.startswith("dev+main:"):
                continue
            problems.append(f"DEBUG method '{name}' is called from {relative}, a gameplay script: "
                            f"a developer hook may only be used by test, capture, demo, profile and validation scripts")
    return problems


def guard_problems(source_text, entries):
    """A DEBUG method's first statement is its own guard, and nothing else is guarded."""
    problems = []
    debug = sorted(n for n, (c, _) in entries.items() if c == "DEBUG")
    for name in debug:
        first = re.compile(r'\b(?:int64_t|int|bool|void)\s+%s\s*\([^;{}]*\)(?:\s*const)?\s*\{\s*'
                           r'if \(!debug_allowed\("%s"\)\) return\b' % (name, name))
        if not first.search(source_text):
            problems.append(f"DEBUG method '{name}' must begin with 'if (!debug_allowed(\"{name}\")) return ...;', "
                            f"so that a normal game cannot use it")
    for name in re.findall(r'debug_allowed\("([A-Za-z0-9_]+)"\)', source_text):
        if name not in debug:
            problems.append(f"'{name}' is guarded as a debug method but not classified DEBUG")
    return problems


def check(source_text, manifest_text, scripts=None):
    bound = bound_methods(source_text)
    entries, problems, limits = parse_manifest(manifest_text)
    problems += debug_misuse(entries, scripts or {})
    problems += guard_problems(source_text, entries)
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
    for cls, key, why in (("BYPASS", "bypass_max", "a new mutation outside the command queue is not allowed"),
                          ("DEBUG", "debug_max", "a new developer hook needs a decision, not a drive-by")):
        found = sorted(n for n, (c, _) in entries.items() if c == cls)
        limit = limits.get(key)
        if limit is None:
            problems.append(f"manifest has no '#! {key} = N' line")
        elif len(found) > limit:
            problems.append(f"{len(found)} {cls} methods, allowed {limit}: {why} ({', '.join(found)})")
        elif len(found) < limit:
            problems.append(f"only {len(found)} {cls} methods: lower '#! {key}' from {limit} to {len(found)} so the ratchet holds")
    return problems, bound, entries


def self_test():
    source = 'D_METHOD("a")  D_METHOD("b", "x")  D_METHOD("c")'
    good = "#! bypass_max = 1\n#! debug_max = 0\na | QUERY | \nb | COMMAND | \nc | BYPASS | S12: becomes a command\n"
    debug = "#! bypass_max = 0\n#! debug_max = 1\na | QUERY | \nb | COMMAND | \nc | DEBUG | dev: kills a unit for tests\n"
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
    scripts_ok = {"godot/project/test_x.gd": 'call("c")', "godot/project/main.gd": 'call("a")'}
    scripts_bad = {"godot/project/hud.gd": 'call("c")'}
    scripts_main = {"godot/project/main.gd": 'call("c")'}
    debug_cases = [
        (debug, scripts_ok, 0),
        (debug, scripts_bad, 1),                                                           # a gameplay script calls a hook
        (debug, scripts_main, 1),                                                          # main.gd needs dev+main
        (debug.replace("dev:", "dev+main:"), scripts_main, 0),
        (debug.replace("dev: kills", "kills"), scripts_ok, 1),                             # no 'dev:' prefix
        (debug.replace("debug_max = 1", "debug_max = 0"), scripts_ok, 1),                  # a new hook
        (debug.replace("debug_max = 1", "debug_max = 2"), scripts_ok, 1),                  # ratchet not lowered
    ]
    guarded = source + ' void c() { if (!debug_allowed("c")) return; act(); }'
    guard_cases = [
        (guarded, debug, 0),
        (source, debug, 1),                                                                # no guard at all
        (source + ' void c() { act(); if (!debug_allowed("c")) return; }', debug, 1),      # not the first statement
        (guarded + ' bool b() const { if (!debug_allowed("b")) return false; }', debug, 1),  # a COMMAND guarded
        (guarded, good, 1),                                                                # reclassified, guard left
    ]
    failures = 0
    for index, (src, manifest, expected) in enumerate(guard_cases):
        problems, _, _ = check(src, manifest)
        if len(problems) != expected:
            failures += 1
            print(f"SELF-TEST FAIL guard case {index}: expected {expected} problem(s), got {len(problems)}: {problems}")
    for index, (src, manifest, expected) in enumerate(cases):
        problems, _, _ = check(src, manifest)
        if len(problems) != expected:
            failures += 1
            print(f"SELF-TEST FAIL case {index}: expected {expected} problem(s), got {len(problems)}: {problems}")
    for index, (manifest, scripts, expected) in enumerate(debug_cases):
        problems, _, _ = check(guarded, manifest, scripts)
        if len(problems) != expected:
            failures += 1
            print(f"SELF-TEST FAIL debug case {index}: expected {expected} problem(s), got {len(problems)}: {problems}")
    if failures:
        return 1
    print(f"check_bridge_methods self-test: {len(cases) + len(debug_cases) + len(guard_cases)} cases passed")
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
    scripts = {p.relative_to(root).as_posix(): p.read_text(encoding="utf-8", errors="replace")
               for p in sorted((root / "godot" / "project").rglob("*.gd")) if ".godot" not in p.parts}
    problems, bound, entries = check(source.read_text(encoding="utf-8", errors="replace"),
                                     manifest.read_text(encoding="utf-8"), scripts)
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
