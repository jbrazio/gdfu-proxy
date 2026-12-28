"""Runs the weak-link model against the real loop() of the firmware on the host.

    python3 tests/test_weak_link.py [--src DIR] --outage DATA@50:21   # one run, prints the result
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from protocol import Frame, PacketType, Profile, decode_frame, encode_frame
from test_proxy_session import relay_code
from weak_link import APP_WAITS, TARGET_ID, App, Outage, Target, report

ROOT = Path(__file__).parents[1]
BLE_MS = 20  # one BLE write or notification
IMAGE = bytes(i * 7 & 0xFF for i in range(445456))  # 109 pages: the target erases for 9.3 s

def build(output: str, src: Path = ROOT / "src") -> Path:
    source, binary = Path(output) / "harness.cpp", Path(output) / "harness"
    source.write_text((ROOT / "tests/weak_link_harness.cpp").read_text().replace(
        "// FIRMWARE_CODE", relay_code((src / "main.cpp").read_text())))
    subprocess.run(["c++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(src), str(source),
                    *(str(src / name) for name in ("gdfu_burst.c", "gdfu_frame.c", "gdfu_proxy_state.c")),
                    "-o", str(binary)], check=True)
    return binary

def simulate(binary: Path, target: Target, app: App, log: list | None = None) -> float:
    """Runs one update and returns its time in ms. `log` gets (ms, frame) for each frame the proxy sent."""
    with subprocess.Popen([str(binary)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as process:
        begun = now = 0
        for line in process.stdout:
            kind, at, *data = line.split()
            now, value = int(at), bytes.fromhex("".join(data))
            answer = []
            writes = []
            if kind == "T":
                frame = decode_frame(value)
                if log is not None:
                    log.append((now - begun, frame))
                for ready, reply, fast in target.receive(now, frame):
                    start = int(ready) + (3 if fast else 8)
                    raw = encode_frame(reply)
                    answer.append(f"R {start} {start + (len(raw) + 18) // 10} {raw.hex()}")
            elif not begun:
                begun = now
                beacon = encode_frame(target.beacon()).hex()
                target.challenge_ms += now
                answer += [f"R {now + 10} {now + 17} {beacon}", f"C {now + 50} 01{TARGET_ID:08x}", f"W {now + 100}"]
            elif not app.step:
                if kind == "W":
                    writes = app.start(now)
            else:
                writes = app.status(now + BLE_MS, value) if kind == "S" else app.tick(now)
                if app.result is not None:
                    process.stdin.write("Q\n")
                    return now - begun
            answer += [f"{write} {now + BLE_MS} {data.hex()}" for write, data in writes]
            if kind == "W" and app.step:
                answer.append(f"W {now + 100}")
            process.stdin.write("\n".join(answer + [".\n"]))
            process.stdin.flush()
    raise AssertionError("the harness stopped")

class WeakLinkTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.output = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.output.cleanup)
        cls.binary = build(cls.output.name)

    def update(self, *outages: str, waits: str = "released", key: bool = False) -> tuple[App, Target, list]:
        target, app, log = Target([Outage(text) for text in outages], key), App(IMAGE, APP_WAITS[waits], key), []
        simulate(self.binary, target, app, log)
        return app, target, log

    def assert_complete(self, app: App, target: Target) -> None:
        self.assertEqual(app.result, "ok")
        self.assertEqual(bytes(target.image[:len(IMAGE)]), IMAGE)
        self.assertEqual(target.erases, 1)

    def test_update_without_loss(self) -> None:
        for key in (False, True):
            with self.subTest(key=key):
                app, target, _ = self.update(key=key)
                self.assert_complete(app, target)
                self.assertEqual(target.lost, 0)

    def test_short_outage_in_each_step_is_repaired(self) -> None:
        """Frames or replies lost for 3 s: no second erase, no double write."""
        for kind in ("SET_TX_POWER", "DATA@0", "DATA@50", "DATA@99.9", "FINISH@100"):
            for direction in ("both", "tx"):
                for key in (False, True):
                    with self.subTest(kind=kind, direction=direction, key=key):
                        kind_at, _, percent = kind.partition("@")
                        app, target, _ = self.update(f"{kind_at}@{percent or 0}:3:{direction}", waits="resume", key=key)
                        self.assert_complete(app, target)
                        self.assertGreater(target.lost, 0)

    def test_lost_start_ack_does_not_erase_again(self) -> None:
        app, target, log = self.update("START:10:tx", waits="resume")
        self.assert_complete(app, target)
        self.assertGreater(sum(frame.packet_type.name == "START" for _, frame in log), 1)

    def test_released_app_stops_a_transfer_that_the_proxy_continues(self) -> None:
        """Error 13 during DATA is not final: the proxy keeps the chunks and sends them again."""
        app, target, _ = self.update("DATA@50:20")
        self.assertEqual((app.result, target.finished), ("DATA: proxy error 13", None))
        app, target, _ = self.update("DATA@50:20", "FINISH@100:20", waits="resume")
        self.assert_complete(app, target)

    def test_idle_clock_after_the_start_ack(self) -> None:
        """A repeated START holds a plain session open. With a key it does not, and NACK 16 follows."""
        for key, late_reply in ((False, "ACK"), (True, "NACK")):
            with self.subTest(key=key):
                target = Target([], key)
                payload = App(IMAGE, APP_WAITS["resume"], key).start_payload
                start = Frame(PacketType.START, Profile.MHZ_433, TARGET_ID, 7, 0, 0, payload)
                (ready, reply, _), = target.receive(0, start)
                self.assertEqual(ready, 109 * 85)
                for after, expected in ((0, "ACK"), (29000, "ACK"), (30000, late_reply)):
                    (_, reply, _), = target.receive(ready + after, start)
                    self.assertEqual(reply.packet_type.name, expected)
                self.assertEqual(target.erases, 1)

if __name__ == "__main__":
    if len(sys.argv) == 1:
        unittest.main()
    parser = argparse.ArgumentParser()
    parser.add_argument("--src", type=Path, default=ROOT / "src")
    parser.add_argument("--outage", action="append", default=[])
    parser.add_argument("--app", choices=APP_WAITS, default="released")
    parser.add_argument("--key", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        target, app = Target([Outage(text) for text in args.outage], args.key), App(IMAGE, APP_WAITS[args.app], args.key)
        print(report(app, target, simulate(build(directory, args.src), target, app)))
