"""GATT discovery helpers shared by RF flashers."""

import re
from typing import NamedTuple

SERVICE_UUID = "7e4c2a10-8b31-4f9d-a600-000000000000"
DISCOVERY_UUID = "7e4c2a10-8b31-4f9d-a600-000000000020"
TARGET_AUTH_UUID = "7e4c2a10-8b31-4f9d-a600-000000000021"  # absent on older proxies
COMMAND_UUID = "7e4c2a10-8b31-4f9d-a600-000000000030"
DATA_UUID = "7e4c2a10-8b31-4f9d-a600-000000000031"
STATUS_UUID = "7e4c2a10-8b31-4f9d-a600-000000000032"
CCCD_UUID = "00002902-0000-1000-8000-00805f9b34fb"
REQUIRED_UUIDS = (DISCOVERY_UUID, COMMAND_UUID, DATA_UUID, STATUS_UUID)


CAP_AUTH = 0x02  # the target accepts only authenticated updates

class GattContractError(RuntimeError):
    pass

class TargetAuth(NamedTuple):
    target_id: bytes
    caps: int
    challenge: bytes
    fingerprint: bytes


def _normalize_uuid(value: str) -> str:
    value = value.lower()
    if len(value) == 4:
        return f"0000{value}-0000-1000-8000-00805f9b34fb"
    return value


def value_handles(listing: str) -> dict[str, str]:
    """Return current value handles for required proxy characteristics."""
    handles: dict[str, str] = {}
    for handle, uuid in re.findall(
        r"(?:char\s+)?value\s+handle\s*[:=]\s*(0x[0-9a-f]+).*?uuid\s*[:=]\s*([0-9a-f-]+)",
        listing,
        re.IGNORECASE,
    ):
        handles[_normalize_uuid(uuid)] = handle.lower()
    missing = [uuid for uuid in REQUIRED_UUIDS if uuid not in handles]
    if missing:
        raise GattContractError(f"proxy missing required characteristic(s): {', '.join(missing)}")
    return {uuid: handles[uuid] for uuid in REQUIRED_UUIDS}


def status_cccd_handle(handles: dict[str, str], descriptors: str) -> str:
    """Find STATUS's CCCD between STATUS and next characteristic value handle."""
    status = int(handles[STATUS_UUID], 16)
    next_values = sorted(int(value, 16) for value in handles.values() if int(value, 16) > status)
    upper = next_values[0] if next_values else 0x10000
    for handle, uuid in re.findall(
        r"handle\s*[:=]\s*(0x[0-9a-f]+).*?uuid\s*[:=]\s*([0-9a-f-]+)",
        descriptors,
        re.IGNORECASE,
    ):
        value = int(handle, 16)
        if status < value < upper and _normalize_uuid(uuid) == CCCD_UUID:
            return handle.lower()
    raise GattContractError("proxy STATUS characteristic has no CCCD")


def controller_address(adapter: str, listing: str) -> str:
    """Return adapter address from `hciconfig -a` output."""
    match = re.search(
        rf"\b{re.escape(adapter)}:\s+Type:.*?\n\s*BD Address:\s*([0-9A-Fa-f:]{{17}})",
        listing,
        re.DOTALL,
    )
    if not match:
        raise GattContractError(f"Bluetooth adapter {adapter} not found")
    return match.group(1).upper()


def bluetoothctl_scan_commands(adapter_address: str) -> str:
    """Interactive bluetoothctl input pinned to one controller."""
    return f"select {adapter_address}\nscan on\n"


PROXY_NAME = "GFSK DFU PROXY"  # proxies and Companion Bootloaders released before the hashed name

def is_proxy_name(name: str | None) -> bool:
    """ESP32 proxy and Companion Bootloader: `GDFU 0x<hex>`; releases before 2026.12.2: `GFSK DFU PROXY`."""
    name = (name or "").strip().upper()
    return name == PROXY_NAME or name.startswith("GDFU 0X")

def proxy_address(output: str) -> str | None:
    """Return MAC from `[NEW|CHG] Device <MAC> <name>` / `Device <MAC> <name>` lines only."""
    clean = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", output).replace("\r", "\n")
    for match in re.finditer(
        r"(?:^|\s)Device\s+((?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2})\s+(.*)$", clean, re.MULTILINE
    ):
        if is_proxy_name(match.group(2)):
            return match.group(1).upper()
    return None


def application_transfer_bytes(app_size: int, limit_chunks: int = 0, chunk_size: int = 192) -> int:
    """Return RF DATA bytes; only a complete application may need final padding."""
    if app_size < 0 or limit_chunks < 0 or chunk_size <= 0:
        raise ValueError("invalid transfer size")
    requested = min(app_size, limit_chunks * chunk_size) if limit_chunks else app_size
    return (requested + 3) & ~3


def application_chunks(image: bytes, chunk_size: int = 192) -> tuple[bytes, ...]:
    """Split application DATA; pad final partial flash word with FF."""
    if not image or chunk_size <= 0:
        return ()
    chunks = tuple(image[index : index + chunk_size] for index in range(0, len(image), chunk_size))
    last = chunks[-1]
    if len(last) % 4:
        last += b"\xff" * (4 - len(last) % 4)
        chunks = (*chunks[:-1], last)
    return chunks


def select_live_target(discovery: bytes) -> bytes | None:
    """Return ID for fresh target with longest advertised TTL."""
    if not discovery:
        return None
    best: tuple[int, bytes] | None = None
    for index in range(min(discovery[0], 16)):
        base = 1 + index * 8
        if base + 8 > len(discovery):
            break
        ttl = int.from_bytes(discovery[base + 6 : base + 8], "big")
        if ttl and (best is None or ttl > best[0]):
            best = (ttl, discovery[base : base + 4])
    return best[1] if best else None

def protected_targets(discovery: bytes) -> set[bytes]:
    """Return IDs of targets with a device key; empty for proxies that send no capabilities."""
    count = discovery[0] if discovery else 0
    if len(discovery) < 1 + count * 10:
        return set()
    caps = discovery[1 + count * 9 :]
    return {discovery[1 + i * 8 : 5 + i * 8] for i in range(count) if caps[i] & CAP_AUTH}

def parse_target_auth(value: bytes) -> TargetAuth | None:
    """Parse TARGET_AUTH; None when no live target is selected."""
    if len(value) < 25:
        raise GattContractError("TARGET_AUTH is shorter than 25 bytes")
    if not any(value[:4]):
        return None
    return TargetAuth(value[:4], value[4], value[5:21], value[21:25])
