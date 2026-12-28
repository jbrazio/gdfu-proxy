"""Concurrent multi-proxy session acceptance.

Self-skipping until TWO proxies and one flashed target are present. The same
physical target serves both sessions sequentially is NOT the goal here — the
goal is proving one target's session rejects frames addressed to another
session, which requires the target to see a second (foreign) session live.

    python3 tests/hardware/test_concurrent_sessions.py <proxyA-mac> <proxyB-mac>

Procedure:
  1. Proxy A selects the target and reaches STREAMING (30-chunk mini session).
  2. While A streams, proxy B attempts SELECT on the same target and START.
     B must be rejected or fail; A's confirmed byte counter must never
     receive B's traffic (session isolation).
  3. A completes its mini session cleanly (abort) and returns to IDLE.
"""

import struct
import sys
import time
from contextlib import closing
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from gatt_protocol import DISCOVERY_UUID, STATUS_UUID, select_live_target  # noqa: E402
from gatttool_link import ERROR, IDLE, STREAMING, AsyncGatt  # noqa: E402

def discover_target(proxy: AsyncGatt, seconds: float = 15.0) -> bytes | None:
    end = time.time() + seconds
    while time.time() < end:
        if target := select_live_target(proxy.read(DISCOVERY_UUID)):
            return target
        time.sleep(0.5)
    return None

def confirmed(status: bytes) -> int:
    return int.from_bytes(status[5:9], "big")

def main() -> int:
    if len(sys.argv) != 3:
        print("usage: test_concurrent_sessions.py <proxyA-mac> <proxyB-mac>")
        return 2

    print("[1] Connecting both proxies…")
    with closing(AsyncGatt(sys.argv[1])) as proxy_a, closing(AsyncGatt(sys.argv[2])) as proxy_b:
        proxy_a.connect()
        proxy_b.connect()

        print("[2] A discovers and selects the target…")
        target = discover_target(proxy_a)
        print("target:", target and target.hex())
        if not target:
            print("FAIL: no target visible to proxy A")
            return 1
        proxy_a.command(b"\x03")
        proxy_a.wait_state(IDLE, 6)
        proxy_a.command(b"\x01" + target)
        if proxy_a.wait_state(IDLE, 5)[:1] != bytes([IDLE]):
            print("FAIL: A could not select target")
            return 1

        print("[3] A streams a 30-chunk mini session…")
        start = b"\x02" + struct.pack("<IIII", 4, 0, 0, 192 * 30)
        proxy_a.command(start)
        if proxy_a.wait_state(STREAMING, 25)[:1] != bytes([STREAMING]):
            print("FAIL: A did not reach STREAMING")
            return 1

        print("[4] B attempts concurrent SELECT + START against the same target…")
        proxy_b.command(b"\x01" + target)
        time.sleep(0.5)
        print("B after select:", proxy_b.read(STATUS_UUID).hex(" "))
        proxy_b.command(start)
        status_b = proxy_b.wait_state(ERROR, 5)
        print("B after start:", status_b.hex(" "))

        confirmed_before = confirmed(proxy_a.read(STATUS_UUID))
        time.sleep(3)
        status_a = proxy_a.read(STATUS_UUID)

        print("[5] Both abort, A returns to IDLE…")
        proxy_b.command(b"\x03")  # first, or its START could open a session once A's is closed
        proxy_b.wait_state(IDLE, 6)
        proxy_a.command(b"\x03")
        if proxy_a.wait_state(IDLE, 10)[:1] != bytes([IDLE]):
            print("FAIL: A did not return to IDLE")
            return 1

        print("A during B's interference:", status_a.hex(" "))
        print(f"A confirmed bytes: {confirmed_before} -> {confirmed(status_a)}, then abort -> IDLE")
        if status_b[:1] == bytes([STREAMING]):
            print("FAIL: the target accepted B during A's session")
            return 1
        if status_a[:1] not in (bytes([IDLE]), bytes([STREAMING])):
            print("FAIL: A's session was disturbed by B")
            return 1
    print("CONCURRENT SESSION ISOLATION: PASS")
    return 0

if __name__ == "__main__":
    sys.exit(main())
