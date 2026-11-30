#!/usr/bin/env python3
"""A cross-platform golden's comparison can fail, and says what it should when it does.

    check_scripted_golden.py <golden program> <repo root> [scripted|skirmish]

Runs the comparison against damaged copies of tests/golden/<scripted|skirmish>_match.hashes (never against
the file itself) and checks that each one fails, that the message names the match and the first
differing tick and says how to record again, and that no copy was rewritten.
"""
import pathlib
import subprocess
import sys
import tempfile

program, root = sys.argv[1], pathlib.Path(sys.argv[2])
kind = sys.argv[3] if len(sys.argv) > 3 else "scripted"
if kind not in ("scripted", "skirmish"):
    sys.exit(f"unknown golden: {kind}")
golden = root / "tests" / "golden" / f"{kind}_match.hashes"
original = golden.read_bytes()
lines = original.decode("utf-8").replace("\r\n", "\n").split("\n")
failures = []


def compare(path):
    done = subprocess.run([program, "--file", str(path)], cwd=root, capture_output=True, text=True, errors="replace",
                          timeout=1500)
    return done.returncode, done.stdout


def expect(what, condition, output=""):
    if condition:
        print("ok: " + what)
    else:
        failures.append(what)
        print("FAILED: " + what + "\n" + output[-2000:])


def first(predicate, start=0):
    return next(i for i in range(start, len(lines)) if predicate(lines[i]))


def other_hash(text):
    return text[:-1] + ("0" if text[-1] != "0" else "1")


# The second match's fourth checkpoint: not the first line that could differ, so the message has to
# name the right match and tick, and the matches before it have to compare equal to get there.
first_match = first(lambda l: l.startswith("scenario "))
second_match = first(lambda l: l.startswith("scenario "), first_match + 1)
name = lines[second_match].split()[1]
at = second_match + 4
tick = lines[at].split()[0]

with tempfile.TemporaryDirectory(prefix="mow_golden_check_") as folder:
    folder = pathlib.Path(folder)

    def damaged(file_name, index, text, newline="\n"):
        copy = list(lines)
        copy[index] = text
        path = folder / file_name
        path.write_bytes(newline.join(copy).encode("utf-8"))
        return path

    # Written with CRLF: line endings are not a difference, so the run still gets as far as the damaged line.
    path = damaged("one_hash.hashes", at, other_hash(lines[at]), "\r\n")
    before = path.read_bytes()
    code, out = compare(path)
    expect("a changed hash fails", code == 1 and "MATCH (" not in out.replace("MISMATCH", ""), out)
    expect("the message names the match", f"scenario '{name}'" in out, out)
    expect("and the first differing tick", f"first differing tick {tick} " in out, out)
    expect("and says how to record again", f"mow_{kind}_golden --record" in out, out)
    expect("and that a new recording is committed with its cause",
           "TOGETHER WITH the change that caused it" in out, out)
    expect("the damaged copy was not rewritten", path.read_bytes() == before)

    header = first(lambda l: l.startswith("content-hash "))
    path = damaged("content.hashes", header, other_hash(lines[header]))
    before = path.read_bytes()
    code, out = compare(path)
    expect("other data is reported as a data difference", code == 1 and "the data differs" in out, out)
    expect("that copy was not rewritten", path.read_bytes() == before)

    missing = folder / "missing.hashes"
    code, out = compare(missing)
    expect("a missing recording fails", code == 1 and "no recording" in out, out)
    expect("and is not created", not missing.exists())

expect("the checked-in recording was not touched", golden.read_bytes() == original)
if failures:
    sys.exit(f"{len(failures)} check(s) failed")
print("the golden comparison fails as it should")
