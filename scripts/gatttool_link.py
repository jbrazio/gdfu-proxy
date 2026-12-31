#!/usr/bin/env python3
"""gatttool link: legacy interactive-gatttool transport for hardware tests.

Extracted from flasher_async.py before the Bleak rewrite (b3e97cd6~1).
Only tests/hardware/* consumes it; the flasher itself runs on Bleak now.
"""

import os
import pty
import re
import select
import signal
import subprocess
import time
from functools import lru_cache

from gatt_protocol import COMMAND_UUID, STATUS_UUID, GattContractError, proxy_address, value_handles

IDLE, STREAMING, ERROR = 1, 3, 4  # STATUS byte 0

def crc16_nordic(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc = ((crc >> 8) & 0xFF) | ((crc << 8) & 0xFFFF)
        crc ^= b
        crc ^= (crc & 0xFF) >> 4
        crc ^= ((crc << 8) << 4) & 0xFFFF
        crc ^= (((crc & 0xFF) << 4) << 1) & 0xFFFF
    return crc & 0xFFFF


HCI_DEV = os.environ.get("GDFU_HCI")  # unset: gatttool uses the default adapter


def scan(timeout: float = 12.0) -> None:
    subprocess.run(
        ["bluetoothctl", "--timeout", str(int(timeout)), "scan", "on"],
        capture_output=True, text=True, timeout=timeout + 10,
    )

@lru_cache
def address_type(mac: str) -> str:
    """"public" (ESP32 proxy) or "random" (Companion Bootloader), as BlueZ saw it in a scan.

    The address itself does not tell: public addresses can also start with the bits of a random one.
    BlueZ forgets a device soon after a scan, so scan again if it does not know this one."""
    for known in (True, False):
        if not known:
            scan()
        info = subprocess.run(["bluetoothctl", "info", mac], capture_output=True, text=True, timeout=15)
        if match := re.search(r"\((public|random)\)", info.stdout):
            return match.group(1)
    return "public"  # gatttool's own default

def find_proxy_mac(adapter: str = HCI_DEV, timeout: float = 12.0) -> str:
    """Scan BLE for a GDFU proxy; return its MAC address.

    A test-rig convenience: proxies come and go, so discovery is by name and
    the MAC is only used to open the GATT connection. bluetoothctl only prints
    [NEW] lines on first sighting, so the authoritative list comes from
    `bluetoothctl devices` after the scan refreshes the cache.
    """
    scan(timeout)
    devices = subprocess.run(
        ["bluetoothctl", "devices"], capture_output=True, text=True, timeout=15,
    )
    mac = proxy_address(devices.stdout)
    if mac is None:
        raise SystemExit(f"ERROR: no GDFU proxy found in {timeout:.0f}s")
    return mac

class AsyncGatt:
    def __init__(self, mac: str, adapter: str = HCI_DEV):
        self.mac = mac
        self.adapter = adapter
        self.handles: dict[str, str] = {}
        kind = address_type(mac)  # before the fork
        self.master, slave = pty.openpty()
        self.pid = os.fork()
        if self.pid == 0:
            os.close(self.master)
            os.dup2(slave, 0)
            os.dup2(slave, 1)
            os.dup2(slave, 2)
            os.close(slave)
            command = ["gatttool"]
            if self.adapter:
                command += ["-i", self.adapter]
            os.execvp("gatttool", [*command, "-t", kind, "-b", self.mac, "-I"])
        os.close(slave)
        self.buf = ""

    def send_line(self, line: str):
        os.write(self.master, (line + "\n").encode())

    def connect(self) -> None:
        """Connect and find the handles by UUID: they differ between proxies and releases."""
        if "Connection successful" not in self.send_and_wait("connect", "Connection successful", timeout=12.0):
            raise SystemExit(f"ERROR: cannot connect to {self.mac}")
        self.send_and_wait("mtu 247", "MTU was exchanged successfully")
        self.send_line("characteristics")
        listing, end = "", time.time() + 8.0
        while not self.handles:
            if select.select([self.master], [], [], 0.05)[0]:
                listing += os.read(self.master, 2048).decode(errors="ignore")
            try:
                self.handles = value_handles(listing)
            except GattContractError:
                if time.time() > end:
                    raise

    def read(self, uuid: str) -> bytes:
        return self.read_handle(self.handles[uuid])

    def write(self, uuid: str, data: bytes) -> None:
        if not self.write_req(self.handles[uuid], data.hex()):
            raise SystemExit(f"ERROR: {self.mac} did not acknowledge a write to {uuid}")

    def command(self, data: bytes) -> None:
        self.write(COMMAND_UUID, data)

    def wait_state(self, state: int, timeout: float) -> bytes:
        """Poll STATUS until it reports `state`; return the last value read."""
        end = time.time() + timeout
        while True:
            status = self.read(STATUS_UUID)
            if status[:1] == bytes([state]) or time.time() >= end:
                return status
            time.sleep(0.2)

    def send_and_wait(self, command: str, response: str, timeout: float = 6.0) -> str:
        self.buf = ""
        self.send_line(command)
        start = time.time()
        while time.time() - start < timeout:
            r, _, _ = select.select([self.master], [], [], 0.05)
            if r:
                try:
                    self.buf += os.read(self.master, 2048).decode(errors="ignore")
                except OSError:
                    break
            if response in self.buf:
                after = self.buf.split(response, 1)[1]
                if "[LE]>" in after and "Notification handle" not in after.split("[LE]>", 1)[0]:
                    result = self.buf
                    self.buf = ""
                    return result
        result = self.buf
        self.buf = ""
        return result

    def read_handle(self, handle: str) -> bytes:
        output = self.send_and_wait(f"char-read-hnd {handle}", "Characteristic value/descriptor:")
        match = re.search(r"Characteristic value/descriptor:\s*((?:[0-9A-Fa-f]{2}\s*)+)", output)
        return bytes.fromhex(match.group(1)) if match else b""

    def write_req(self, handle: str, data: str) -> bool:
        return "Characteristic value was written" in self.send_and_wait(
            f"char-write-req {handle} {data}", "Characteristic value was written"
        )

    def close(self) -> None:
        try:
            self.send_line("quit")
        except OSError:
            pass
        time.sleep(0.3)
        try:
            os.close(self.master)
        except OSError:
            pass
        for _ in range(20):
            try:
                pid, _ = os.waitpid(self.pid, os.WNOHANG)
            except ChildProcessError:
                return
            if pid:
                return
            time.sleep(0.1)
        try:
            os.kill(self.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
