#!/usr/bin/env python3
"""End-to-end checks of mow_runner (S13): the headless runner, with no Godot.

Run by CTest as `runner_end_to_end`. Needs the runner's path and the repository root:

    python tools/check_runner.py <path to mow_runner> <repository root>

What it proves, through the program a person would run:
  * the same options give the same hashes on every tick printed (it is deterministic);
  * a different seed or different orders give a different match (the hash can tell them apart);
  * a match saved at tick T and loaded in a new process reaches the same hash as the one that never
    stopped;
  * a recorded match plays back with exit status 0, and a replay with one byte changed does not;
  * bad arguments and bad files are refused with exit status 1 and a message, never a crash.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

ORDERS = """\
# the player's orders; the AI plays itself
0 0 queue_unit 0 -12000 500
0 0 move $engineer -12300 400
120 0 move $engineer -12600 -300
"""


def run(runner, root, *args, expect=0):
    done = subprocess.run([runner, *args], cwd=root, capture_output=True, text=True, timeout=600)
    if done.returncode != expect:
        raise AssertionError(f"mow_runner {' '.join(args)} exited {done.returncode}, expected {expect}\n"
                             f"stdout: {done.stdout}\nstderr: {done.stderr}")
    return done


def hashes(done):
    return re.findall(r"(?:tick|final) tick=(\d+) hash=([0-9a-f]{16})", done.stdout)


def final(done):
    found = re.findall(r"final tick=(\d+) hash=([0-9a-f]{16})", done.stdout)
    assert found, "no final line:\n" + done.stdout
    return found[-1]


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 1
    runner, root = sys.argv[1], sys.argv[2]
    work = tempfile.mkdtemp(prefix="mow_runner_check_")
    try:
        orders = os.path.join(work, "orders.txt")
        with open(orders, "w") as handle:
            handle.write(ORDERS)
        base = ["--scenario", "broken_strait", "--ticks", "300", "--hash-every", "50", "--commands", orders]

        first = run(runner, root, *base)
        second = run(runner, root, *base)
        assert hashes(first) == hashes(second) and len(hashes(first)) >= 7, "the same options must give the same hashes"
        assert first.stdout == second.stdout, "and the same output"

        other_seed = run(runner, root, *base, "--seed", "4242")
        assert final(other_seed) != final(first), "another seed is another match"
        no_orders = run(runner, root, "--scenario", "broken_strait", "--ticks", "300")
        assert final(no_orders) != final(first), "a match with no orders is a different match"

        # Save at 150, load in a new process, run on: the same place as the match that never stopped.
        save = os.path.join(work, "match.mows")
        straight = run(runner, root, "--scenario", "broken_strait", "--ticks", "300", "--commands", orders)
        saving = run(runner, root, "--scenario", "broken_strait", "--ticks", "150", "--commands", orders,
                     "--save-at", "150", "--save-to", save)
        assert "saved tick=150" in saving.stdout and os.path.exists(save)
        loaded = run(runner, root, "--load", save, "--ticks", "300", "--commands", orders)
        assert final(loaded) == final(straight), "load and continue must reach the hash of the uninterrupted run"

        # Record a match and play it back.
        replay = os.path.join(work, "match.mowr")
        recorded = run(runner, root, "--scenario", "broken_strait", "--ticks", "250", "--commands", orders,
                       "--record", replay)
        played = run(runner, root, "--replay", replay)
        assert final(played) == final(recorded), "a replay ends where its match ended"
        assert "played back to the same state" in played.stdout

        # One changed byte in the middle of the file: refused by the checksum (exit 1).
        damaged = os.path.join(work, "damaged.mowr")
        data = bytearray(open(replay, "rb").read())
        data[len(data) // 2] ^= 0x01
        open(damaged, "wb").write(data)
        refused = run(runner, root, "--replay", damaged, expect=1)
        assert "checksum" in refused.stderr

        # Bad arguments and files.
        run(runner, root, expect=1)
        run(runner, root, "--scenario", "broken_strait", expect=1)
        run(runner, root, "--scenario", "no_such_scenario", "--ticks", "10", expect=1)
        run(runner, root, "--scenario", "broken_strait", "--ticks", "ten", expect=1)
        run(runner, root, "--load", os.path.join(work, "nothing.mows"), "--ticks", "10", expect=1)
        bad_orders = os.path.join(work, "bad.txt")
        with open(bad_orders, "w") as handle:
            handle.write("0 0 fly_to_the_moon 1 2\n")
        run(runner, root, "--scenario", "broken_strait", "--ticks", "10", "--commands", bad_orders, expect=1)
        print("mow_runner end-to-end checks passed")
        return 0
    except AssertionError as problem:
        print("mow_runner end-to-end check FAILED:", problem)
        return 1
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
