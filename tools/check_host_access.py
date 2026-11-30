#!/usr/bin/env python3
"""Nothing in a host's C++ may write to a running match except by command.

    python tools/check_host_access.py              # check the repository
    python tools/check_host_access.py --self-test  # test the checker itself

Simulation's direct writes are private, so the compiler refuses a host that calls one
(tests/test_host_access.cpp proves it for each). C++ still lets a friend in, and any file can
name a friend, so this check says who may:

  - the TESTS' seam (SimulationTestAccess, test_access(), tests/support/) and the two test
    probes: only tests/, sim/tests/ and benchmark/;
  - the DEBUG seam (SimulationDebugAccess, debug_world(), src/bridge/debug_access.hpp): the
    header itself, the extension (whose uses tools/check_bridge_methods.py holds to DEBUG
    methods), the netplay tool's deliberate fault, and tests/;
  - Simulation has exactly the friends in FRIENDS, and each friend's type is defined only in
    its own file;
  - no production file includes anything from a tests folder, no build file puts one on an
    include path, and nothing redefines `private` or `protected`.

It reads text, not types. Exit status: 0 clean, 1 problems, 2 usage error.
"""
import argparse
import pathlib
import re
import sys

ROOTS = ("sim/include", "sim/src", "sim/tests", "src", "gdextension", "net", "tools", "tests", "benchmark")
CXX = (".cpp", ".hpp", ".h", ".cc", ".inl")
TEST_FOLDERS = ("tests/", "sim/tests/", "benchmark/")
SIMULATION = "sim/src/simulation/simulation.hpp"

# Each friend of Simulation, and the one file (or folder) that may define it.
FRIENDS = {
    "WorldSetup": "sim/src/simulation/world_setup.hpp",
    "SimulationTestAccess": "tests/support/simulation_test_access.hpp",
    "SimulationDebugAccess": "src/bridge/debug_access.hpp",
    "WorldResourcesProbe": "tests/",
    "WorldReuseProbe": "tests/",
}
TEST_SEAM = re.compile(r"\b(SimulationTestAccess|WorldResourcesProbe|WorldReuseProbe)\b|\btest_access\s*\(|"
                       r"simulation_test_access")
DEBUG_SEAM = re.compile(r"\bSimulationDebugAccess\b|\bdebug_world\s*\(|debug_access\.hpp")
DEBUG_USERS = ("src/bridge/debug_access.hpp", "gdextension/gd_extension.cpp", "tools/mow_netplay.cpp")
FRIEND_LINE = re.compile(r"^\s*friend\s+(?:class|struct)\s+(\w+)\s*;")
ANY_FRIEND = re.compile(r"^\s*friend\b")
TESTS_INCLUDE = re.compile(r'^\s*#\s*include\s*["<][^">]*\btests/')
REDEFINES = re.compile(r"^\s*#\s*define\s+(private|protected)\b")


def code_only(text):
    """The text with comments blanked (line numbers kept), so that prose is not read as code."""
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def file_problems(path, text):
    """path: relative to the repository root, with forward slashes."""
    problems = []
    in_tests = path.startswith(TEST_FOLDERS)
    friends = []
    for number, line in enumerate(code_only(text).splitlines(), start=1):
        where = f"{path}:{number}"
        friend = FRIEND_LINE.match(line)
        if path == SIMULATION and ANY_FRIEND.match(line):
            if not friend or friend.group(1) not in FRIENDS:
                problems.append(f"{where}: Simulation has a friend this check does not know: {line.strip()}")
            else:
                friends.append(friend.group(1))
            continue
        if REDEFINES.match(line):
            problems.append(f"{where}: redefines an access specifier")
        for name, home in FRIENDS.items():
            if re.search(r"\b(class|struct)\s+%s\b(?!\s*;)" % name, line) and not path.startswith(home):
                problems.append(f"{where}: defines '{name}', a friend of Simulation, outside {home}")
        if in_tests:
            continue
        if TEST_SEAM.search(line):
            problems.append(f"{where}: names the tests' write seam, which no host may use")
        if TESTS_INCLUDE.match(line):
            problems.append(f"{where}: production code includes a file from a tests folder")
        if DEBUG_SEAM.search(line) and path not in DEBUG_USERS:
            problems.append(f"{where}: names the debug write seam; only {', '.join(DEBUG_USERS)} may")
    if path == SIMULATION:
        for name in FRIENDS:
            if name != "WorldSetup" and friends.count(name) != 1:
                problems.append(f"{path}: expected one 'friend ... {name};' declaration")
    return problems


def build_file_problems(path, text):
    problems = []
    code = re.sub(r"#[^\n]*", "", text)
    for call in re.finditer(r"\b(?:target_)?include_directories\s*\(([^)]*)\)", code):
        if re.search(r"(?<![\w-])tests(?![\w-])", call.group(1)):
            problems.append(f"{path}: puts a tests folder on an include path")
    return problems


def check(root):
    problems = []
    seen = 0
    for folder in ROOTS:
        for file in sorted((root / folder).rglob("*")):
            if file.suffix not in CXX or not file.is_file():
                continue
            seen += 1
            problems += file_problems(file.relative_to(root).as_posix(), file.read_text(encoding="utf-8", errors="replace"))
    for name in ("CMakeLists.txt", "sim/CMakeLists.txt"):
        problems += build_file_problems(name, (root / name).read_text(encoding="utf-8"))
    if seen < 100:
        problems.append(f"only {seen} C++ files found: the check is looking in the wrong place")
    return problems


def self_test():
    good_header = "\n".join(f"    friend struct {name};" for name in FRIENDS)
    clean = [
        ("tests/test_x.cpp", "test_access(sim).create_unit(a, b);"),
        ("benchmark/b.cpp", '#include "../tests/support/simulation_test_access.hpp"'),
        ("gdextension/gd_extension.cpp", "rts::bridge::debug_world(*sim).destroy_unit(1);"),
        ("src/content/a.cpp", "// a comment that says test_access(sim) is not a use"),
        (SIMULATION, good_header),
    ]
    dirty = [
        ("src/content/a.cpp", "test_access(sim).create_unit(a, b);", "tests' write seam"),
        ("gdextension/gd_extension.cpp", "rts::test_access (*sim).destroy_unit(1);", "tests' write seam"),
        ("tools/mow_runner.cpp", '#include "../tests/support/simulation_test_access.hpp"', "tests' write seam"),
        ("tools/mow_runner.cpp", '#include "../tests/fx.hpp"', "includes a file from a tests folder"),
        ("src/bridge/session.cpp", "debug_world(simulation_).enable_ai(false);", "debug write seam"),
        ("tools/mow_runner.cpp", '#include "bridge/debug_access.hpp"', "debug write seam"),
        ("src/content/a.cpp", "struct SimulationTestAccess { int x; };", "defines 'SimulationTestAccess'"),
        ("src/content/a.cpp", "struct WorldReuseProbe { static void f(); };", "defines 'WorldReuseProbe'"),
        ("src/content/a.cpp", "class WorldSetup { };", "defines 'WorldSetup'"),
        ("src/content/a.cpp", "#define private public", "access specifier"),
        (SIMULATION, good_header + "\n    friend class Skirmish;", "does not know"),
        (SIMULATION, "    friend class WorldSetup;", "expected one"),
    ]
    failures = []
    for path, text in clean:
        found = file_problems(path, text)
        if found:
            failures.append(f"clean sample {path} was refused: {found}")
    for path, text, expected in dirty:
        found = file_problems(path, text)
        if not any(expected in problem for problem in found):
            failures.append(f"violation not found in {path}: {text!r} (got {found})")
    if not build_file_problems("x", "target_include_directories(rts_content PUBLIC ${CMAKE_SOURCE_DIR}/tests)"):
        failures.append("a tests include path was not found")
    if build_file_problems("x", "target_include_directories(a PUBLIC ${CMAKE_SOURCE_DIR}/src)\nadd_executable(t tests/a.cpp)"):
        failures.append("a clean build file was refused")
    for failure in failures:
        print("self-test FAILED:", failure)
    print(f"self-test: {len(clean) + len(dirty) + 2 - len(failures)} of {len(clean) + len(dirty) + 2} passed")
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--repo", default=str(pathlib.Path(__file__).resolve().parent.parent))
    arguments = parser.parse_args()
    if arguments.self_test:
        return self_test()
    problems = check(pathlib.Path(arguments.repo))
    for problem in problems:
        print(problem)
    print(f"host write access: {len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
