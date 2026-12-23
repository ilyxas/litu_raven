"""Connect a native Raven MC process to the emulated ARM image, without hardware."""

from collections import Counter
from pathlib import Path
import subprocess
import sys

from arm_bench import Board, unpack

HELLO, HELLO_REPLY, PROBE, REPLY, RECEIPT, DIAGNOSTIC = range(1, 7)


def peer_turn(mc, data):
    print(len(data), *data, file=mc.stdin, flush=True)
    line = mc.stdout.readline()
    assert line, "native MC stopped"
    verified, *outbound = map(int, line.split())
    assert verified in (0, 1)
    return bool(verified), bytes(outbound)


def exchange(board, executable, ticks, slow=False):
    # A fresh process has no memory of any previous connection. The FC keeps
    # running the same binary and RTOS throughout both sessions.
    tag = hello = None
    counts = Counter()
    to_mc, to_arm = bytearray(), bytearray()
    with subprocess.Popen([str(executable)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True) as mc:
        for n in range(ticks):
            # Approximate 115200 8N1 with a budget of 11.52 bytes per ms per
            # direction. The recovery run deliberately fragments it further.
            budget = 2 + n % 2 if slow else (n + 1) * 288 // 25 - n * 288 // 25
            arm_tx = board.drain()
            to_mc.extend(arm_tx)
            verified, mc_tx = peer_turn(mc, to_mc[:budget])
            del to_mc[:budget]
            to_arm.extend(mc_tx)
            board.receive(to_arm[:budget])
            del to_arm[:budget]

            # Inspect complete frame writes independently of how the opposite
            # endpoint parses the fragmented stream. Never synthesize replies.
            for side, data in (("arm", arm_tx), ("mc", mc_tx)):
                if not data:
                    continue
                assert data[:1] == data[-1:] == b"~"
                for part in data[1:-1].split(b"~~"):
                    raw = b"~" + part + b"~"
                    current, body = unpack(raw)
                    if tag is None:
                        assert side == "arm" and not body and any(current)
                        tag = current
                    assert tag == current
                    if not body:
                        continue
                    kind = int.from_bytes(body[2:4], "big")
                    counts[side, kind] += 1
                    if side == "mc" and kind == HELLO:
                        hello = raw
        mc.stdin.close()
        assert mc.wait(timeout=5) == 0
    assert verified and hello
    assert counts["arm", HELLO_REPLY] == counts["arm", DIAGNOSTIC] == 1
    assert counts["arm", PROBE] == counts["mc", REPLY] >= 2
    assert counts["mc", PROBE] == counts["arm", REPLY] >= 1
    return tag, hello


def check(image, executable):
    board = Board(image)
    old_tag, old_hello = exchange(board, executable, 3300)

    # Disconnect without injecting an error. Require peer timeout and a new
    # discovery tag. The timeout is a link property, never an actuator deadline.
    for elapsed in range(1, 5101):
        board.tick()
        data = board.drain()
        if not data:
            continue
        tag, body = unpack(data)
        if not body:
            assert tag != old_tag and any(tag)
            break
        assert tag == old_tag
    else:
        raise AssertionError("discovery did not resume after MC loss")

    for offset in range(0, len(old_hello), 11):
        board.receive(old_hello[offset:offset + 11])
        assert not board.drain(), "reply to a stale Hello"
    for _ in range(20):
        board.tick()
        assert not board.drain()
    new_tag, _ = exchange(board, executable, 1820, slow=True)
    assert new_tag == tag
    print(f"Native MC and ARM image verified twice. Discovery resumed after {elapsed} simulated ticks.")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O so fixture assertions stay enabled")
    check(Path(sys.argv[1]).read_bytes(), Path(sys.argv[2]).resolve(strict=True))
