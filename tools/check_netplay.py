#!/usr/bin/env python3
"""A network match between two processes on this machine (CTest netplay_two_processes).

    python tools/check_netplay.py <path to mow_netplay> <repository root>

Starts mow_netplay twice, one hosting and one joining on 127.0.0.1, and checks:
  - an ordinary match: both run it, with the same whole-state hash after every tick, and
    both players' orders run on both machines;
  - one machine's state changed alone: both report the desync at the same checkpoint tick;
  - one machine with other content: both are refused, with the reason;
  - one machine that stops answering: the other gives it up and says at which tick.
Connects to nothing outside this machine. Exit status: 0 all as expected, 1 otherwise.
"""
import re
import socket
import subprocess
import sys
import tempfile
import time

TICKS = 160
LIMIT = 240  # seconds for any one match


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def start(program, root, arguments):
    output = tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace")
    process = subprocess.Popen([program, *arguments], cwd=root, stdout=output, stderr=subprocess.STDOUT)
    return process, output


def text_of(output):
    output.seek(0)
    return output.read()


def play(program, root, host_extra=(), join_extra=(), join_is_left_running=False):
    """Returns ((host status, host output), (join status, join output))."""
    port = str(free_port())
    host, host_out = start(program, root, ["--host", port, "--ticks", str(TICKS), *host_extra])
    join, join_out = start(program, root, ["--join", port, "--ticks", str(TICKS), *join_extra])
    try:
        host_status = host.wait(timeout=LIMIT)
        if join_is_left_running:
            join_status = join.poll()
        else:
            join_status = join.wait(timeout=LIMIT)
    finally:
        # Only the two processes started here.
        for process in (host, join):
            if process.poll() is None:
                process.kill()
                process.wait(timeout=30)
    return (host_status, text_of(host_out)), (join_status, text_of(join_out))


def hashes(output):
    return {int(tick): value for tick, value in re.findall(r"^tick (\d+) hash ([0-9a-f]{16})\s*$", output, re.M)}


def fail(name, why, host, join):
    print(f"netplay check FAILED, {name}: {why}")
    for who, (status, output) in (("host", host), ("join", join)):
        print(f"--- {who}: exit {status}\n" + "\n".join(output.splitlines()[-15:]))
    sys.exit(1)


def main():
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    program, root = sys.argv[1], sys.argv[2]
    began = time.monotonic()

    host, join = play(program, root)
    if host[0] != 0 or join[0] != 0:
        fail("an ordinary match", "both should finish", host, join)
    mine, theirs = hashes(host[1]), hashes(join[1])
    if sorted(mine) != list(range(1, TICKS + 1)) or mine != theirs:
        different = sorted(t for t in set(mine) | set(theirs) if mine.get(t) != theirs.get(t))
        fail("an ordinary match", f"the hashes differ or are missing from tick {different[:1]}", host, join)
    ran = [re.search(r"^ran player0 (\d+) player1 (\d+)", side[1], re.M) for side in (host, join)]
    if not all(ran) or ran[0].groups() != ran[1].groups() or min(int(n) for n in ran[0].groups()) < 4:
        fail("an ordinary match", "both players' orders should run, alike on both machines", host, join)
    print(f"ordinary match: {TICKS} ticks, identical hashes, orders run {ran[0].groups()}")

    host, join = play(program, root, join_extra=["--tamper-at", "47"])
    ticks = [re.search(r"^desync tick (\d+)", side[1], re.M) for side in (host, join)]
    after = re.search(r"^tampered after tick (\d+)", join[1], re.M)
    if host[0] != 2 or join[0] != 2 or not all(ticks) or not after:
        fail("a desync", "both should report one", host, join)
    expected = (int(after.group(1)) // 20 + 1) * 20   # the first checkpoint after the change
    if {int(t.group(1)) for t in ticks} != {expected} or f"desync at tick {expected}" not in host[1]:
        fail("a desync", f"both should name tick {expected}", host, join)
    print(f"desync: state changed after tick {after.group(1)}, both report tick {expected}")

    host, join = play(program, root, join_extra=["--other-content"])
    if host[0] != 3 or join[0] != 3 or any("content hash differs" not in side[1] for side in (host, join)) or hashes(host[1]):
        fail("other content", "both should be refused before any tick", host, join)
    print("other content: refused by both, no tick ran")

    host, join = play(program, root, host_extra=["--silence-seconds", "3"], join_extra=["--freeze-at", "40"],
                      join_is_left_running=True)
    if host[0] != 4 or not re.search(r"player 1 has not answered for 3 seconds \(waiting at tick \d+; the last order heard from it was for tick \d+, ours had been sent through tick \d+\)", host[1]):
        fail("a silent peer", "the host should give it up and say where", host, join)
    print("silent peer: " + re.search(r"^stopped .*$", host[1], re.M).group(0))

    print(f"netplay check passed in {time.monotonic() - began:.0f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
