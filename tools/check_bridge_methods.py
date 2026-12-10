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
  - a DEBUG note does not start with `dev:` (test, capture, demo, profile, benchmark
    (`*_benchmark.gd`) and validation scripts only) or `dev+main:` (also main.gd), a gameplay script calls
    a DEBUG method it is not allowed to, or the number of DEBUG methods differs
    from `#! debug_max` (the same ratchet),
  - an order could go round a network match's lockstep session. In a network match
    every order is taken by the simulation's order sink, which all of its issuers
    pass through (Simulation::submit_commands). So:
      * only the files in QUEUE_WRITERS may put anything in the command queue, and
        every Simulation::issue_* ends in submit_commands;
      * the bridge (gdextension/ and src/bridge/) touches neither the queue nor the
        sink (net_match.cpp sets the sink), and steps the simulation only in
        frame_clock.cpp, which asks the network match for each tick;
      * a COMMAND method reaches an issuer, and no method but a DEBUG one (each
        refused during a network match) calls a mutator of the world;
      * debug_allowed refuses in a network match, and the methods that step the
        simulation by themselves (STEPS_ALONE) do nothing in one.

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
    """Scripts that exist to test, capture, demo, profile or benchmark, not to play."""
    name = relative.rsplit("/", 1)[-1]
    return (name == "test.gd" or name.startswith(("test_", "capture_", "demo_", "profile_"))
            or name.endswith("_benchmark.gd") or "/validation/" in "/" + relative)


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
                            f"a developer hook may only be used by test, capture, demo, profile, benchmark and validation scripts")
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


# What may write to the command queue: the issuers' funnel, the replay feed, loading a save, the
# queue itself and the lockstep session.
QUEUE_WRITERS = ("sim/src/simulation/command_issue.cpp", "sim/src/simulation/playback_system.cpp",
                 "sim/src/simulation/simulation_state.cpp", "sim/src/simulation/command_manager.cpp",
                 "sim/src/simulation/command_manager.hpp", "sim/src/simulation/simulation.hpp",
                 "net/src/lockstep.cpp")
QUEUE_WRITE = re.compile(r"\b(inject_local_commands?|queue_received_commands)\b")
# What the bridge may not do, and the one file that may.
BRIDGE_FORBIDDEN = (
    (re.compile(r"\bcommand_manager\s*\("), None, "reaches into the command queue"),
    (QUEUE_WRITE, None, "puts commands in the queue, past the order sink"),
    (re.compile(r"\bprocess_command"), None, "applies a command by itself"),
    (re.compile(r"\bset_order_sink\b"), "src/bridge/net_match.cpp", "sets the order sink, which is the network match's"),
    (re.compile(r"(?:\.|->)\s*step\s*\(\s*\)"), "src/bridge/frame_clock.cpp", "steps the simulation past the frame clock's gate"),
)
# Simulation's direct mutators: they change one machine's world and no other.
MUTATORS = ("create_unit", "create_unit_with_type", "create_faction_base", "destroy_unit", "move_unit",
            "move_unit_with_route", "queue_unit_move_with_route", "move_units_formation", "stop_unit", "attack_unit",
            "patrol_unit", "return_unit", "build_structure", "install_fob", "requisition_unit", "harvest_resource",
            "defend_area", "apply_damage", "set_unit_faction", "enable_ai", "assign_material_site", "assign_fuel_depot",
            "set_reinforcement_resources", "configure_key_site_victory", "set_landing_zone", "begin_control_point_battle",
            "block_civilian_area", "configure_world_size", "set_unit_cap_per_player", "queue_structure", "queue_road",
            "queue_faction_unit", "track_player_intelligence", "set_ground_fuel_burn")
MUTATOR_CALL = re.compile(r"(?:(?:\.|->)\s*|rts::bridge::)(%s|move_formation)\s*\(" % "|".join(MUTATORS))
# What counts as reaching an issuer, from a bridge method.
ISSUER_CALL = re.compile(r"\b(issue_[a-z_]+|submit_command|rts::bridge::(?:queue_unit|queue_structure|queue_road|"
                         r"engineer_build|destroy_site|select_reinforcement_zone))\s*\(")
# Bridge methods that move the simulation on by themselves, outside the frame clock.
STEPS_ALONE = ("skirmish_update", "skirmish_verify_replay")
NETWORK_GUARD = re.compile(r"session\(\)\.networked\(\)")


def code_only(text):
    """The text with // comments blanked, so that prose is not read as a call."""
    return re.sub(r"//[^\n]*", "", text)


def body_of(source_text, signature):
    """The braces-matched body that follows the first match of `signature`, or None."""
    found = signature.search(source_text)
    if not found:
        return None
    start = source_text.index("{", found.end() - 1)
    depth = 0
    for index in range(start, len(source_text)):
        if source_text[index] == "{":
            depth += 1
        elif source_text[index] == "}":
            depth -= 1
            if depth == 0:
                return source_text[start:index + 1]
    return None


def method_body(source_text, name):
    return body_of(source_text, re.compile(r"\n[ \t]+(?:[\w:<>]+[ \t]+)+%s[ \t]*\([^;{}]*\)[ \t]*(?:const[ \t]*)?\{" % name))


def debug_seam_problems(source, entries):
    """The debug write seam (src/bridge/debug_access.hpp) is used by DEBUG methods only.
    `source` has no comments."""
    rest = source
    for name, (cls, _) in entries.items():
        if cls == "DEBUG":
            body = method_body(rest, name)
            if body is not None:
                rest = rest.replace(body, "{}", 1)
    if "debug_world(" not in rest.replace(" ", ""):
        return []
    return ["debug_world() is used outside a DEBUG method, so a normal game could change a world directly"]


def routing_problems(source_text, entries):
    """The bridge methods: orders reach an issuer, and nothing but DEBUG changes the world."""
    problems = []
    source = code_only(source_text)
    for name, (cls, _) in sorted(entries.items()):
        body = method_body(source, name)
        if body is None:
            problems.append(f"'{name}': its definition was not found in gd_extension.cpp, so its routing is not checked")
            continue
        if cls == "COMMAND" and not ISSUER_CALL.search(body):
            problems.append(f"COMMAND '{name}' reaches no issuer, so a network match could not take its order")
        if cls != "DEBUG":
            for mutator in MUTATOR_CALL.findall(body):
                # The bridge's own queueing method is itself an order.
                if not ISSUER_CALL.search(f"rts::bridge::{mutator}("):
                    problems.append(f"'{name}' calls the mutator '{mutator}', which would change this machine's world alone")
                elif re.search(r"(?:\.|->)\s*%s\s*\(" % mutator, body):
                    problems.append(f"'{name}' calls the mutator '{mutator}', which would change this machine's world alone")
        if name in STEPS_ALONE and not NETWORK_GUARD.search(body):
            problems.append(f"'{name}' steps the simulation by itself and must do nothing during a network match")
    problems += debug_seam_problems(source, entries)
    guard = body_of(source, re.compile(r"\bbool debug_allowed\s*\([^)]*\)\s*\{"))
    if guard is None or not NETWORK_GUARD.search(guard):
        problems.append("debug_allowed must refuse during a network match")
    return problems


def source_routing_problems(files):
    """files: {path relative to the root: text} for sim/src, net, gdextension and src/bridge."""
    problems = []
    for path, text in sorted(files.items()):
        text = code_only(text)
        if path.startswith(("sim/src/", "net/")) and path not in QUEUE_WRITERS and QUEUE_WRITE.search(text):
            problems.append(f"{path} puts commands in the queue: only {', '.join(QUEUE_WRITERS)} may")
        if path.startswith(("gdextension/", "src/bridge/")):
            for pattern, allowed, what in BRIDGE_FORBIDDEN:
                if path != allowed and pattern.search(text):
                    problems.append(f"{path} {what}")
    issuers = files.get("sim/src/simulation/command_issue.cpp")
    if issuers is not None:
        issuers = code_only(issuers)
        for name in re.findall(r"\bsize_t Simulation::(issue_[a-z_]+)\s*\(", issuers):
            body = body_of(issuers, re.compile(r"\bsize_t Simulation::%s\s*\([^{]*\{" % name))
            through = r"\b(submit_commands|issue_[a-z_]+)\s*\("
            if body is None or not re.search(through, body):
                problems.append(f"Simulation::{name} does not go through submit_commands, where the order sink is")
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


def routing_self_test():
    entries = {"order": ("COMMAND", ""), "look": ("QUERY", ""), "hack": ("DEBUG", ""), "skirmish_update": ("DRIVER", "")}
    guard = "\nbool debug_allowed(const char* m) { if (session().networked()) { return false; } return true; }"
    good = (guard + "\n    bool order(int a) const { return rts::bridge::queue_unit(sim(), a); }"
            "\n    int look() const { return sim().unit_count(0); }"
            "\n    void hack() { if (!debug_allowed(\"hack\")) return; sim().destroy_unit(1); }"
            "\n    void skirmish_update(double ms) { if (session().networked()) return; skirmish_->update(ms); }")
    method_cases = [
        (good, 0),
        (good.replace("rts::bridge::queue_unit(sim(), a)", "sim().apply_damage(a, 1)"), 2),   # no issuer, and a mutator
        (good.replace("sim().unit_count(0)", "(sim().stop_unit(1), 0)"), 1),                  # a query that mutates
        (good.replace("if (session().networked()) return; skirmish", "skirmish"), 1),          # a driver that steps alone
        (good.replace("if (session().networked()) { return false; } ", ""), 1),                # debug allowed in a match
    ]
    file_cases = [
        ({"sim/src/ai/x.cpp": "q.inject_local_command(c);"}, 1),
        ({"sim/src/simulation/playback_system.cpp": "q.inject_local_commands(due);"}, 0),
        ({"src/bridge/session.cpp": "simulation_.command_manager().clear();"}, 1),
        ({"src/bridge/session.cpp": "simulation_.step();"}, 1),
        ({"src/bridge/frame_clock.cpp": "simulation_.step();  // inject_local_command in a comment"}, 0),
        ({"gdextension/gd_extension.cpp": "s.set_order_sink({});"}, 1),
        ({"src/bridge/session.cpp": "simulation_.queue_received_commands(orders);"}, 1),
        ({"sim/src/simulation/command_issue.cpp":
              "size_t Simulation::issue_a(int x) { return issue_commands({x}); }\n"
              "size_t Simulation::issue_b(int x) { return world_.commands.inject(x); }\n"}, 1),
    ]
    method_cases += [
        (good.replace("sim().destroy_unit(1);", "debug_world(sim()).destroy_unit(1);"), 0),
        (good.replace("sim().unit_count(0)", "(debug_world(sim()).enable_ai(false), 0)"), 2),   # a query uses the seam
    ]
    failures = 0
    for index, (text, expected) in enumerate(method_cases):
        problems = routing_problems(text, entries)
        if len(problems) != expected:
            failures += 1
            print(f"SELF-TEST FAIL routing case {index}: expected {expected} problem(s), got {len(problems)}: {problems}")
    for index, (files, expected) in enumerate(file_cases):
        problems = source_routing_problems(files)
        if len(problems) != expected:
            failures += 1
            print(f"SELF-TEST FAIL source case {index}: expected {expected} problem(s), got {len(problems)}: {problems}")
    if not failures:
        print(f"check_bridge_methods routing self-test: {len(method_cases) + len(file_cases)} cases passed")
    return failures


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
    scripts_benchmark = {"godot/project/tools/battle_benchmark.gd": 'call("c")'}
    scripts_benchmark_lookalike = {"godot/project/benchmark_panel.gd": 'call("c")'}
    debug_cases = [
        (debug, scripts_ok, 0),
        (debug, scripts_bad, 1),                                                           # a gameplay script calls a hook
        (debug, scripts_main, 1),                                                          # main.gd needs dev+main
        (debug, scripts_benchmark, 0),                                                     # a benchmark script may
        (debug, scripts_benchmark_lookalike, 1),                                           # only a *_benchmark.gd name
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
    failures += routing_self_test()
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
    source_text = source.read_text(encoding="utf-8", errors="replace")
    problems, bound, entries = check(source_text, manifest.read_text(encoding="utf-8"), scripts)
    problems += routing_problems(source_text, entries)
    files = {p.relative_to(root).as_posix(): p.read_text(encoding="utf-8", errors="replace")
             for folder in ("sim/src", "net", "gdextension", "src/bridge")
             for p in sorted((root / folder).rglob("*")) if p.suffix in (".cpp", ".hpp")}
    problems += source_routing_problems(files)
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
