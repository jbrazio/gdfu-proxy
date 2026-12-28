"""Scripted GDFU target and app that lose frames in groups, for the proxy retry timing.

The same model runs in two places:
- on the host against the real loop() of src/main.cpp (tests/test_weak_link.py);
- on the bench: this file drives a second SX1262 board over a serial port and the proxy over BLE.

    python3 tests/weak_link.py /dev/ttyUSB0 AA:BB:CC:DD:EE:FF --outage DATA@50:21 --app new

An outage is TYPE@PERCENT:SECONDS[:rx|:tx]. It starts with the first TYPE frame sent at or after
PERCENT of the image. For SECONDS the target loses every frame (rx), every reply (tx), or both.

The serial board needs a firmware that takes `T <hex>` or `F <hex>` lines (send with old or fast
timing), returns to receive, and prints `R <us> <rssi> <hex>` for each received frame.
The model checks no tags: with --key it only follows the clock and size rules of a protected target.
"""

from __future__ import annotations

import argparse
import asyncio
from pathlib import Path
import sys
import time

from protocol import (CAP_AUTH, CAP_FAST_LINK, FLAG_MORE, NACK_AUTH, Frame, FrameError, PacketType, Profile,
                      decode_frame, encode_frame)

TARGET_ID = 0x5C520066
# Limits of the target, gdfu-bootloader src/radio/gdfu_config.h.
SESSION_TIMEOUT_MS = 30000
CHALLENGE_LIFETIME_MS = 60000
FINISH_ACK_WINDOW_MS = 12000
ERASE_MS_PER_PAGE = 85
NACK_SESSION, NACK_SEQUENCE, NACK_BUSY = 4, 6, 14
# Seconds the app waits for each step, gdfu lib/dfu.ts. "new" and "resume" are proposals of issue #66.
# With "resume" the app does not stop at error 13 during a transfer: the proxy keeps the chunks and
# starts again. After error 13 on FINISH it sends FINISH_DFU again.
LONG_WAITS = {"START": 110, "INIT": 30, "DATA": 30, "FINISH": 30}
APP_WAITS = {"released": {"START": 25, "INIT": 5, "DATA": 6, "FINISH": 15},
             "new": LONG_WAITS, "resume": LONG_WAITS | {"resume": True}}
INIT_BYTES = 14
TAG_BYTES = 8
STATUS_IDLE, STATUS_STREAMING, STATUS_ERROR = 1, 3, 4
ERROR_RADIO = 13


class Outage:
    def __init__(self, text: str) -> None:
        trigger, seconds, *direction = text.split(":")
        kind, _, percent = trigger.partition("@")
        self.kind = PacketType[kind]
        self.percent = float(percent or 0)
        self.ms = float(seconds) * 1000
        self.direction = direction[0] if direction else "both"
        if self.direction not in ("both", "rx", "tx"):
            raise ValueError(f"unknown direction in {text}")
        self.start: float | None = None

    def loses(self, now: float, direction: str) -> bool:
        return (self.start is not None and self.start <= now < self.start + self.ms
                and self.direction in ("both", direction))


class Target:
    """Session rules of gdfu-bootloader src/radio/dfu_transport_radio.c. Times are in ms."""

    def __init__(self, outages: list[Outage], key: bool = False, challenge_age_ms: float = 0) -> None:
        self.outages, self.key = outages, key
        self.challenge_ms = -challenge_age_ms
        self.session: int | None = None
        self.clock = self.busy_until = 0.0
        self.fast = False
        self.confirmed = self.size = self.erases = self.lost = self.heard = 0
        self.last_data: tuple[int, int] | None = None
        self.image = bytearray()
        self.finished: tuple[float, Frame] | None = None

    def beacon(self) -> Frame:
        payload = bytes([1, CAP_FAST_LINK | (CAP_AUTH if self.key else 0)]) + (bytes(range(20)) if self.key else b"")
        return Frame(PacketType.BEACON, Profile.MHZ_433, TARGET_ID, 0, 0, 0, payload)

    def _close(self) -> None:
        self.session, self.fast = None, False
        self.challenge_ms = float("-inf")  # a new challenge: a START sealed before this is refused

    def receive(self, now: float, frame: Frame) -> list[tuple[float, Frame, bool]]:
        """Replies as (time ready to send, frame, fast timing); a lost reply is left out."""
        if frame.target_id != TARGET_ID:
            return []
        for outage in self.outages:
            if (outage.start is None and frame.packet_type == outage.kind
                    and frame.offset * 100 >= outage.percent * self.size):
                outage.start = now
        if now < self.busy_until or any(outage.loses(now, "rx") for outage in self.outages):
            self.lost += 1
            return []
        self.heard += 1
        reply = self._handle(now, frame)
        if reply is None:
            return []
        ready = max(now, self.busy_until)
        if any(outage.loses(ready, "tx") for outage in self.outages):
            self.lost += 1
            return []
        kind, offset, payload, fast = reply
        return [(ready, Frame(kind, frame.profile, TARGET_ID, frame.session_id, frame.sequence, offset, payload), fast)]

    def _handle(self, now: float, frame: Frame) -> tuple[PacketType, int, bytes, bool] | None:
        def ack(offset: int, payload: bytes = b"", fast: bool = False):
            return PacketType.ACK, offset, payload, fast

        def nack(code: int, fast: bool = False):
            return PacketType.NACK, code, b"", fast

        if self.finished:  # finish_ack_window(), then reset
            at, finish = self.finished
            same = (frame.packet_type, frame.session_id, frame.sequence) == (
                finish.packet_type, finish.session_id, finish.sequence)
            return ack(self.confirmed) if same and now < at + FINISH_ACK_WINDOW_MS else None
        if self.session is not None and now - self.clock >= SESSION_TIMEOUT_MS:
            self._close()

        if frame.packet_type == PacketType.START:
            if self.session is not None:
                if frame.session_id != self.session:
                    return nack(NACK_BUSY)
                if not self.key:
                    self.clock = now
                return ack(self.confirmed)
            if self.key and (len(frame.payload) != 36 or now - self.challenge_ms >= CHALLENGE_LIFETIME_MS):
                return nack(NACK_AUTH)
            self.session, self.confirmed, self.last_data = frame.session_id, 0, None
            self.size = int.from_bytes(frame.payload[12:16], "little")
            self.image.clear()
            self.erases += 1
            self.clock = self.busy_until = now + -(-self.size // 4096) * ERASE_MS_PER_PAGE
            return ack(0)
        if self.session is None or frame.session_id != self.session:
            return nack(NACK_SESSION)
        if not self.key:
            self.clock = now
        if frame.packet_type == PacketType.SET_TX_POWER:
            if self.key and self.confirmed:
                return nack(NACK_SEQUENCE)
            self.fast = len(frame.payload) == 2 and bool(frame.payload[1] & CAP_FAST_LINK)
            return ack(self.confirmed, bytes([CAP_FAST_LINK]) if self.fast else b"")
        if frame.packet_type == PacketType.DATA:
            more = self.fast and bool(frame.flags & FLAG_MORE)
            if (frame.sequence, frame.offset) != self.last_data:
                if frame.offset != self.confirmed:
                    if more:
                        return None
                    return ack(self.confirmed, fast=True) if self.fast else nack(NACK_SEQUENCE)
                if frame.offset:
                    self.image += frame.payload[:len(frame.payload) - TAG_BYTES] if self.key else frame.payload
                self.confirmed += len(frame.payload)
                self.last_data = frame.sequence, frame.offset
                self.clock = now
            return None if more else ack(self.confirmed, fast=self.fast)
        if frame.packet_type == PacketType.FINISH:
            if len(self.image) < self.size:
                return nack(NACK_SEQUENCE)
            self.finished = now, frame
            return ack(self.confirmed)
        if frame.packet_type == PacketType.ABORT:
            if self.key:
                return nack(NACK_AUTH)
            self._close()
            return ack(0)
        return None


class App:
    """The transfer steps of gdfu lib/dfu.ts after SELECT_TARGET, with its wait for each step."""

    def __init__(self, image: bytes, waits: dict[str, float], key: bool = False) -> None:
        self.image, self.waits, self.size = image, waits, len(image)
        step = 192 - TAG_BYTES if key else 192
        tag = bytes(TAG_BYTES) if key else b""
        self.start_payload = b"\x04" + bytes(11) + len(image).to_bytes(4, "little") + (bytes(20) if key else b"")
        self.chunks = [bytes(INIT_BYTES) + tag] + [image[i:i + step] + tag for i in range(0, len(image), step)]
        self.total = sum(map(len, self.chunks))
        self.step = ""
        self.deadline = 0.0
        self.sent_chunks = self.sent = self.confirmed = 0
        self.longest_wait = 0.0
        self.moved = 0.0
        self.result: str | None = None  # "ok", or the reason of the failure

    def _enter(self, now: float, step: str) -> None:
        self.longest_wait = max(self.longest_wait, now - self.moved)
        self.step, self.moved, self.deadline = step, now, now + self.waits[step] * 1000

    def start(self, now: float) -> list[tuple[str, bytes]]:
        self.moved = now
        self._enter(now, "START")
        return [("C", b"\x02" + self.start_payload)]

    def _fail(self, reason: str) -> list[tuple[str, bytes]]:
        self.result = f"{self.step}: {reason}"
        return [("C", b"\x03")]

    def tick(self, now: float) -> list[tuple[str, bytes]]:
        if self.result is None and now >= self.deadline:
            return self._fail(f"no answer in {self.waits[self.step]} s")
        return []

    def _send(self, chunks: int) -> list[tuple[str, bytes]]:
        writes = []
        while self.sent_chunks < len(self.chunks) and len(writes) < chunks:
            writes.append(("D", self.chunks[self.sent_chunks]))
            self.sent += len(self.chunks[self.sent_chunks])
            self.sent_chunks += 1
        return writes

    def status(self, now: float, value: bytes) -> list[tuple[str, bytes]]:
        """Handles one STATUS value; returns the BLE writes that follow."""
        late = self.tick(now)
        if late or self.result is not None:
            return late
        state, confirmed, error = value[0], int.from_bytes(value[5:9], "big"), value[9]
        if state == STATUS_ERROR and error == ERROR_RADIO and self.step != "START" and self.waits.get("resume"):
            return [("C", b"\x05")] if self.step == "FINISH" else []
        if state == STATUS_ERROR:
            return self._fail(f"proxy error {error}")
        if self.step == "START":
            if state == STATUS_STREAMING:
                self._enter(now, "INIT")
                return self._send(1)
        elif self.step in ("INIT", "DATA"):
            if confirmed > self.confirmed:
                self.confirmed = confirmed
                self._enter(now, "DATA")
                if confirmed >= self.total:
                    self._enter(now, "FINISH")
                    return [("C", b"\x05")]
                return self._send((8 * 192 - (self.sent - confirmed)) // 192)
        elif state == STATUS_IDLE and error == 0:
            self._enter(now, "FINISH")
            self.result = "ok"
        return []


def report(app: App, target: Target, now: float) -> str:
    complete = target.finished is not None and bytes(target.image[:app.size]) == app.image
    return (f"app: {app.result}; target: {'complete' if complete else 'NOT complete'}, {target.erases} erase(s), "
            f"{target.heard} frames heard, {target.lost} lost; {now / 1000:.1f} s, "
            f"longest wait of the app {app.longest_wait / 1000:.1f} s")


async def bench(args: argparse.Namespace) -> int:
    import serial
    from bleak import BleakClient
    sys.path.insert(0, str(Path(__file__).parents[1] / "scripts"))
    from gatt_protocol import COMMAND_UUID, DATA_UUID, DISCOVERY_UUID, STATUS_UUID

    port = serial.Serial(args.port, 921600, timeout=0)
    zero = time.monotonic()
    now = lambda: (time.monotonic() - zero) * 1000
    target = Target([Outage(text) for text in args.outage], args.key)
    app = App(bytes(i * 7 & 0xFF for i in range(args.size)), APP_WAITS[args.app], args.key)
    replies: list[tuple[float, Frame, bool]] = []

    async def radio() -> None:
        pending, next_beacon = b"", 0.0
        while True:
            if target.session is None and target.finished is None and now() >= next_beacon:
                replies.append((now(), target.beacon(), False))
                next_beacon = now() + 5000
            pending += port.read(port.in_waiting)
            *lines, pending = pending.split(b"\n")
            for line in lines:
                words = line.split()
                if len(words) == 4 and words[0] == b"R":
                    try:
                        frame = decode_frame(bytes.fromhex(words[3].decode()))
                    except (FrameError, ValueError):
                        continue
                    if args.verbose:
                        print(f"{now():9.0f} {frame.packet_type.name} seq={frame.sequence} offset={frame.offset}")
                    replies.extend(target.receive(now(), frame))
            for reply in [reply for reply in replies if reply[0] <= now()]:
                replies.remove(reply)
                port.write((("F " if reply[2] else "T ") + encode_frame(reply[1]).hex() + "\n").encode())
            await asyncio.sleep(0.001)

    async def client() -> None:
        async with BleakClient(args.proxy) as ble:
            values: asyncio.Queue[bytes] = asyncio.Queue()
            await ble.start_notify(STATUS_UUID, lambda _, value: values.put_nowait(bytes(value)))
            await ble.write_gatt_char(COMMAND_UUID, b"\x03", response=True)
            await asyncio.sleep(5)
            wanted = TARGET_ID.to_bytes(4, "big")
            while wanted not in bytes(await ble.read_gatt_char(DISCOVERY_UUID)):
                await asyncio.sleep(0.5)
            await ble.write_gatt_char(COMMAND_UUID, b"\x01" + wanted, response=True)
            await asyncio.sleep(0.5)
            while not values.empty():
                values.get_nowait()
            writes = app.start(now())
            while True:
                for kind, data in writes:
                    await ble.write_gatt_char(COMMAND_UUID if kind == "C" else DATA_UUID, data, response=kind == "C")
                if app.result is not None:
                    await asyncio.sleep(5)  # lets the ABORT go out before the disconnect
                    return
                try:
                    writes = app.status(now(), await asyncio.wait_for(values.get(), 0.25))
                except asyncio.TimeoutError:
                    writes = app.tick(now())

    air = asyncio.create_task(radio())
    transfer = asyncio.create_task(client())
    await asyncio.wait({air, transfer}, return_when=asyncio.FIRST_COMPLETED)
    air.cancel()
    transfer.cancel()
    for task in (air, transfer):
        if task.done() and not task.cancelled() and task.exception():
            raise task.exception()
    print(report(app, target, now()))
    return 0 if app.result == "ok" else 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("port", help="serial port of the scripted radio")
    parser.add_argument("proxy", help="BLE address of the proxy under test")
    parser.add_argument("--outage", action="append", default=[], metavar="TYPE@PERCENT:SECONDS[:rx|:tx]")
    parser.add_argument("--app", choices=APP_WAITS, default="released", help="waits of the app")
    parser.add_argument("--key", action="store_true", help="clock rules of a target with a device key")
    parser.add_argument("--size", type=int, default=40960, help="image size in bytes, a multiple of 4")
    parser.add_argument("--verbose", action="store_true", help="print each received frame")
    sys.exit(asyncio.run(bench(parser.parse_args())))
