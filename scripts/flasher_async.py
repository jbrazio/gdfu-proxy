#!/usr/bin/env python3
"""Cross-platform BLE-to-GFSK firmware streamer."""

import asyncio
import json
import struct
import sys
import time
import zipfile

from gatt_protocol import (
    PROXY_NAME,
    is_proxy_name,
    COMMAND_UUID,
    DATA_UUID,
    DISCOVERY_UUID,
    STATUS_UUID,
    application_chunks,
    application_transfer_bytes,
    select_live_target,
)

CHUNK_SIZE = 192
MAX_QUEUE_CHUNKS = 8
ERROR_RADIO = 13
TRANSFER_WAIT_S = 30.0  # the target keeps a silent session for 30 s


def crc16_nordic(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc = ((crc >> 8) & 0xFF) | ((crc << 8) & 0xFFFF)
        crc ^= byte
        crc ^= (crc & 0xFF) >> 4
        crc ^= ((crc << 8) << 4) & 0xFFFF
        crc ^= (((crc & 0xFF) << 4) << 1) & 0xFFFF
    return crc & 0xFFFF


async def find_proxy_device(scanner, timeout: float = 12.0):
    """Return first BLE device advertising the configured proxy name.

    Uses find_device_by_filter so scanning stops at the first match and
    advertisement local_name is honoured (macOS caches device.name=None)."""
    device = await scanner.find_device_by_filter(
        lambda d, ad: is_proxy_name(ad.local_name or d.name),
        timeout=timeout,
    )
    if device is None:
        raise SystemExit(f"ERROR: no GDFU proxy found in {timeout:.0f}s")
    return device


class BleakGatt:
    def __init__(self, device, client_class) -> None:
        self.client = client_class(device)
        self.notifications: asyncio.Queue[bytes] = asyncio.Queue()

    async def connect(self, retries: int = 3, retry_delay: float = 1.5) -> None:
        for attempt in range(retries):
            try:
                await self.client.connect()
                backend = getattr(self.client, "_backend", self.client)
                acquire_mtu = getattr(backend, "_acquire_mtu", None)
                if acquire_mtu is not None:
                    await acquire_mtu()
                return
            except Exception:
                if attempt + 1 == retries:
                    raise
                await asyncio.sleep(retry_delay)

    async def read(self, uuid: str) -> bytes:
        return bytes(await self.client.read_gatt_char(uuid))

    async def write(self, uuid: str, data: bytes, *, response: bool) -> None:
        await self.client.write_gatt_char(uuid, data, response=response)

    def max_write_without_response_size(self, uuid: str) -> int:
        characteristic = self.client.services.get_characteristic(uuid)
        if characteristic is None:
            raise RuntimeError(f"missing GATT characteristic {uuid}")
        return characteristic.max_write_without_response_size

    def require_write_without_response_size(self, uuid: str, minimum: int) -> int:
        size = self.max_write_without_response_size(uuid)
        if size < minimum:
            raise RuntimeError(f"BLE payload limit too small ({size} B; need {minimum} B)")
        return size

    async def wait_for_write_without_response_size(
        self, uuid: str, minimum: int, timeout: float = 10.0, poll_interval: float = 0.5
    ) -> int:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            size = max(self.max_write_without_response_size(uuid), self.client.mtu_size - 3)
            if size >= minimum:
                return size
            await asyncio.sleep(poll_interval)
        return self.require_write_without_response_size(uuid, minimum)

    async def start_notify(self, uuid: str) -> None:
        def received(_, data: bytearray) -> None:
            self.notifications.put_nowait(bytes(data))

        await self.client.start_notify(uuid, received)

    async def read_notification(self, timeout: float) -> bytes | None:
        try:
            return await asyncio.wait_for(self.notifications.get(), timeout)
        except TimeoutError:
            return None

    async def close(self) -> None:
        if self.client.is_connected:
            await self.client.disconnect()


def start_dfu_command(total_bytes: int, sd_size: int = 0, bl_size: int = 0) -> bytes:
    """Application-only (0x04), or SoftDevice (0x01) and/or bootloader (0x02)."""
    if sd_size or bl_size:
        mode = (0x01 if sd_size else 0) | (0x02 if bl_size else 0)
        return b"\x02" + struct.pack("<B3xIII", mode, sd_size, bl_size, 0)
    return b"\x02" + struct.pack("<B3xIII", 0x04, 0, 0, total_bytes)


def read_package(package):
    """Return (init, image, sd_size, bl_size) from the package's one image section."""
    manifest = json.loads(package.read("manifest.json"))["manifest"]
    for key in ("application", "softdevice_bootloader", "softdevice", "bootloader"):
        if key in manifest:
            section = manifest[key]
            image = package.read(section["bin_file"])
            sd_size = section.get("sd_size", len(image) if key == "softdevice" else 0)
            bl_size = section.get("bl_size", len(image) if key == "bootloader" else 0)
            if key != "application" and sd_size + bl_size != len(image):
                raise SystemExit("ERROR: manifest sd_size + bl_size does not match the image")
            return package.read(section["dat_file"]), image, sd_size, bl_size
    raise SystemExit("ERROR: manifest has no image section")


def parse_status(raw: bytes):
    if len(raw) < 10:
        return None
    return raw[0], struct.unpack(">I", raw[1:5])[0], struct.unpack(">I", raw[5:9])[0], raw[9]


async def read_status(gatt: BleakGatt):
    return parse_status(await gatt.read(STATUS_UUID))


async def wait_proxy_idle(gatt: BleakGatt, timeout: float = 45.0) -> bool:
    """Wait until the proxy leaves a busy/errored session.

    Notifications (subscribed at connect) drive the wait; a 1 s GATT read is
    only the fallback when no notification arrives, so IDLE is observed in
    ~100 ms instead of a full sleep tick."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        raw = await gatt.read_notification(1.0)
        if raw is None:
            raw = await gatt.read(STATUS_UUID)
        status = parse_status(raw)
        if status and status[0] == 1 and status[3] == 0:
            return True
        if status and status[0] == 4:
            await gatt.write(COMMAND_UUID, b"\x03", response=True)
    await gatt.write(COMMAND_UUID, b"\x04", response=True)
    await asyncio.sleep(2.0)
    status = await read_status(gatt)
    return bool(status and status[0] == 1)


async def wait_confirmed(gatt: BleakGatt, above: int, timeout: float = TRANSFER_WAIT_S):
    """Next STATUS with more than `above` confirmed bytes, or None after `timeout`.

    Error 13 is not final during a transfer: the proxy keeps the chunks and sends them again."""
    deadline = time.monotonic() + timeout
    while (left := deadline - time.monotonic()) > 0:
        status = parse_status(await gatt.read_notification(min(3.0, left)) or await gatt.read(STATUS_UUID))
        if status and status[2] > above:
            return status
        if status and status[0] == 4 and status[3] != ERROR_RADIO:
            raise SystemExit(f"ERROR: proxy error code {status[3]}")
    return None

async def finish(gatt: BleakGatt, timeout: float = TRANSFER_WAIT_S) -> None:
    """Sends FINISH_DFU and waits for IDLE. After error 13 it sends the command again: the target
    acknowledges a repeated FINISH."""
    await gatt.write(COMMAND_UUID, b"\x05", response=True)
    deadline = time.monotonic() + timeout
    while (left := deadline - time.monotonic()) > 0:
        status = parse_status(await gatt.read_notification(min(1.0, left)) or b"")
        if status and status[0] == 1 and status[3] == 0:
            return
        if status and status[0] == 4:
            if status[3] != ERROR_RADIO:
                raise SystemExit(f"ERROR: postvalidation failed (proxy error {status[3]})")
            await gatt.write(COMMAND_UUID, b"\x05", response=True)
    raise SystemExit(f"ERROR: FINISH not acknowledged within {timeout:.0f} s")

async def main() -> None:
    try:
        from bleak import BleakClient, BleakScanner
    except ImportError as error:
        raise SystemExit("ERROR: install updater dependency with: python3 -m pip install -r requirements.txt") from error

    package_path = sys.argv[1] if len(sys.argv) > 1 else "firmware/Heltec_t114_repeater.zip"
    limit_chunks = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    with zipfile.ZipFile(package_path) as package:
        init_data, image, sd_size, bl_size = read_package(package)
    if (sd_size or bl_size) and limit_chunks:
        raise SystemExit("ERROR: chunk-limited test mode is application-only")

    app_size = len(image)
    total_bytes = application_transfer_bytes(app_size, limit_chunks)
    print(f"=== Opening firmware package: {package_path} ===")
    print(f"Firmware image size: {app_size} bytes ({app_size / 1024:.1f} KB)")
    print(f"Computed image CRC16: 0x{crc16_nordic(image):04X}")

    device = await find_proxy_device(BleakScanner)
    print(f"\n[1] Connecting to proxy {device.name or PROXY_NAME} at {device.address}...")
    gatt = BleakGatt(device, BleakClient)
    try:
        await gatt.connect()
        await gatt.start_notify(STATUS_UUID)
        print("Connected. STATUS notifications enabled.")

        await gatt.write(COMMAND_UUID, b"\x03", response=True)
        if not await wait_proxy_idle(gatt):
            raise SystemExit("ERROR: proxy did not return to IDLE")

        print("[2] Discovering target...")
        target = None
        for _ in range(12):
            target = select_live_target(await gatt.read(DISCOVERY_UUID))
            if target:
                break
            await asyncio.sleep(0.5)
        if target is None:
            raise SystemExit("ERROR: target discovery failed")
        print(f"Target found: ID=0x{target.hex()}")
        selected = False
        for _ in range(12):
            await gatt.write(COMMAND_UUID, b"\x01" + target, response=True)
            for _ in range(3):
                status = parse_status(await gatt.read_notification(1.0) or b"")
                if status and status[0] in (1, 3):
                    selected = True
                    break
                if status and status[0] == 4:
                    print(f"SELECT rejected (error {status[3]}), retrying...")
                    break
            if selected:
                break
            await asyncio.sleep(0.5)
        if not selected:
            raise SystemExit("ERROR: target not selectable (beacon TTL may have expired)")

        print(f"[3] Sending START_DFU (sd={sd_size} B, bl={bl_size} B, app={0 if sd_size or bl_size else total_bytes} B)...")
        await gatt.write(COMMAND_UUID, start_dfu_command(total_bytes, sd_size, bl_size), response=True)
        streaming = False
        for _ in range(25):
            status = parse_status(await gatt.read_notification(1.0) or b"")
            if status and status[0] == 3:
                streaming = True
                break
            if status and status[0] == 4:
                raise SystemExit(f"ERROR: proxy error {status[3]} on START")
        if not streaming:
            raise SystemExit("ERROR: target did not enter STREAMING state")

        print(f"[4] Sending INIT packet ({len(init_data)} B)...")
        await gatt.write(DATA_UUID, init_data, response=True)
        if not await wait_confirmed(gatt, len(init_data) - 1):
            raise SystemExit("ERROR: INIT packet not acknowledged")

        # One proxy RF frame carries one BLE write. Refuse a default 20-byte
        # ATT MTU before START can erase the target's only application bank.
        chunk_size = min(CHUNK_SIZE, await gatt.wait_for_write_without_response_size(DATA_UUID, CHUNK_SIZE))
        chunks = application_chunks(image[:total_bytes], chunk_size)
        print(f"[5] Notification-driven streaming: {len(chunks)} chunks ({total_bytes} B)...")
        started = time.monotonic()
        sent_chunks = confirmed_bytes = last_print = 0
        while sent_chunks < len(chunks) and sent_chunks < MAX_QUEUE_CHUNKS:
            await gatt.write(DATA_UUID, chunks[sent_chunks], response=False)
            sent_chunks += 1
        while confirmed_bytes < total_bytes:
            status = await wait_confirmed(gatt, len(init_data) + confirmed_bytes)
            if not status:
                raise SystemExit(f"ERROR: no progress for {TRANSFER_WAIT_S:.0f} s")
            confirmed_bytes = status[2] - len(init_data)
            confirmed_chunks = confirmed_bytes // chunk_size
            if confirmed_chunks >= last_print + 25 or confirmed_bytes >= total_bytes:
                last_print = (confirmed_chunks // 25) * 25
                elapsed = time.monotonic() - started
                print(f"  Chunk {confirmed_chunks}/{len(chunks)}: {confirmed_bytes}/{total_bytes} B [{elapsed:.0f}s elapsed]")
            while sent_chunks < len(chunks) and sent_chunks * chunk_size - confirmed_bytes < MAX_QUEUE_CHUNKS * chunk_size:
                await gatt.write(DATA_UUID, chunks[sent_chunks], response=False)
                sent_chunks += 1

        if limit_chunks == 0 or total_bytes == app_size:
            print("[6] Sending FINISH_DFU command...")
            # Postvalidation (CRC16 + bank activation) runs on the target and
            # can still fail for up to ~10 s; confirm IDLE before declaring success.
            await finish(gatt)
            print("=== FIRMWARE FLASH PROCESS COMPLETED SUCCESSFULLY! ===")
        else:
            await gatt.write(COMMAND_UUID, b"\x03", response=True)
            print(f"[Test mode] {total_bytes} bytes flashed and verified on RF.")
    finally:
        await gatt.close()


if __name__ == "__main__":
    asyncio.run(main())
