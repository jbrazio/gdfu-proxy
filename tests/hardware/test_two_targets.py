"""Two-target vicinity acceptance.

Self-skipping until a second flashed target is present. Pass the BLE MACs of
TWO proxies on argv (each proxy sees the same RF vicinity):

    python3 tests/hardware/test_two_targets.py <proxyA-mac> <proxyB-mac>

Procedure:
  1. Both proxies must list the same two target IDs with independent TTLs.
  2. Select target 1 through proxy A and target 2 through proxy B; both
     selections must succeed independently (no cross-talk ACKs).
  3. Reverse the mapping and confirm both still succeed.
"""

import sys
import time
from contextlib import closing
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from gatt_protocol import DISCOVERY_UUID, STATUS_UUID  # noqa: E402
from gatttool_link import IDLE, AsyncGatt  # noqa: E402

def discover_targets(proxy: AsyncGatt, seconds: float = 15.0) -> dict[str, int]:
    """Poll DISCOVERY until two distinct live targets are seen; return id→ttl."""
    seen: dict[str, int] = {}
    end = time.time() + seconds
    while len(seen) < 2 and time.time() < end:
        raw = proxy.read(DISCOVERY_UUID)
        for index in range(raw[0] if raw else 0):
            entry = raw[1 + index * 8 : 9 + index * 8]
            ttl = int.from_bytes(entry[6:8], "big")
            if len(entry) == 8 and ttl > 0:
                seen[entry[:4].hex()] = ttl
        time.sleep(0.5)
    return seen

def idle(status: bytes) -> bool:
    return len(status) >= 10 and status[0] == IDLE and status[9] == 0

def select_targets(proxy_a: AsyncGatt, target_a: str, proxy_b: AsyncGatt, target_b: str) -> bool:
    proxy_a.command(b"\x01" + bytes.fromhex(target_a))
    proxy_b.command(b"\x01" + bytes.fromhex(target_b))
    time.sleep(0.5)
    status_a, status_b = proxy_a.read(STATUS_UUID), proxy_b.read(STATUS_UUID)
    print("A:", status_a.hex(" "), "B:", status_b.hex(" "))
    return idle(status_a) and idle(status_b)

def abort_both(proxy_a: AsyncGatt, proxy_b: AsyncGatt) -> bool:
    proxy_a.command(b"\x03")
    proxy_b.command(b"\x03")
    # The proxy sends ABORT over RF for up to about 4 s if the target does not answer.
    return idle(proxy_a.wait_state(IDLE, 6)) and idle(proxy_b.wait_state(IDLE, 6))

def main() -> int:
    if len(sys.argv) != 3:
        print("usage: test_two_targets.py <proxyA-mac> <proxyB-mac>")
        return 2

    print("[1] Connecting to both proxies…")
    with closing(AsyncGatt(sys.argv[1])) as proxy_a, closing(AsyncGatt(sys.argv[2])) as proxy_b:
        proxy_a.connect()
        proxy_b.connect()

        print("[2] Waiting for two distinct live targets…")
        seen_a = discover_targets(proxy_a)
        seen_b = discover_targets(proxy_b)
        print("proxy A targets:", seen_a)
        print("proxy B targets:", seen_b)
        if len(seen_a) < 2 or len(seen_b) < 2:
            print("FAIL: need two live targets visible to each proxy")
            return 1
        common = sorted(set(seen_a) & set(seen_b))
        if len(common) < 2:
            print("FAIL: proxies do not share two common targets")
            return 1
        target_one, target_two = common[0], common[1]

        print("[3] Independent selection: A→t1, B→t2")
        if not select_targets(proxy_a, target_one, proxy_b, target_two):
            print("FAIL: independent selection not accepted")
            return 1

        print("[4] Reverse mapping: A→t2, B→t1 (after abort both)")
        if not abort_both(proxy_a, proxy_b):
            print("FAIL: a proxy did not return to IDLE")
            return 1
        if not select_targets(proxy_a, target_two, proxy_b, target_one):
            print("FAIL: reversed independent selection not accepted")
            return 1
        abort_both(proxy_a, proxy_b)
    print("TWO-TARGET VICINITY ACCEPTANCE: PASS")
    return 0

if __name__ == "__main__":
    sys.exit(main())
