"""End-to-end update of one target through a proxy.

    python3 tests/hardware/test_end_to_end_ota.py [<proxy-mac>]

WARNING: this replaces the target's application with a 16-byte dummy image that does not run.
Use only a target with SWD or an easy double reset, or you cannot get it back into update mode.
"""

import struct
import sys
import time
from contextlib import closing
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from gatt_protocol import DATA_UUID, DISCOVERY_UUID, STATUS_UUID, select_live_target  # noqa: E402
from gatttool_link import AsyncGatt, crc16_nordic, find_proxy_mac  # noqa: E402

mac = sys.argv[1] if len(sys.argv) > 1 else find_proxy_mac()

print("[1] Connecting to the proxy...")
with closing(AsyncGatt(mac)) as proxy:
    proxy.connect()

    print("[2] Reading Discovery...")
    target = select_live_target(proxy.read(DISCOVERY_UUID))
    if not target:
        print("Waiting 2s for fresh beacon...")
        time.sleep(2)
        target = select_live_target(proxy.read(DISCOVERY_UUID))
    if not target:
        raise SystemExit("FAIL: the proxy lists no live target; put the target in update mode")
    print(f"Discovered target ID: 0x{target.hex()}")

    print(f"[3] Selecting target 0x{target.hex()}...")
    proxy.command(b"\x01" + target)

    print("[4] Checking status (expect 01 IDLE)...")
    print("Status:", proxy.read(STATUS_UUID).hex(" "))

    # Build dfu_start_packet_t: mode=0x04 (app only), sd_size=0, bl_size=0, app_size=16
    print("[5] Sending START_DFU command (cmd=2, app_size=16)...")
    proxy.command(b"\x02" + struct.pack("<IIII", 0x04, 0, 0, 16))

    print("[6] Waiting for target START acceptance...")
    time.sleep(3)

    print("[7] Checking Status (expect 03 STREAMING)...")
    print("Status:", proxy.read(STATUS_UUID).hex(" "))

    # Build correct 14-byte init packet:
    test_image = b"\x00\x00\x04\x20\x09\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    init_body = struct.pack("<HHIHH", 0x0052, 0x0001, 1, 1, 0xFFFE)
    init_packet = init_body + struct.pack("<H", crc16_nordic(test_image))
    print(f"[8] Sending INIT packet (length={len(init_packet)}): {init_packet.hex()}")
    proxy.write(DATA_UUID, init_packet)

    print("[9] Waiting for INIT packet RF processing...")
    time.sleep(2)

    print("[10] Checking Status...")
    print("Status:", proxy.read(STATUS_UUID).hex(" "))

    print("[11] Sending DATA packet (16 bytes application image)...")
    proxy.write(DATA_UUID, test_image)

    print("[12] Waiting for DATA packet RF processing...")
    time.sleep(2)

    print("[13] Checking Status...")
    print("Status:", proxy.read(STATUS_UUID).hex(" "))

    print("[14] Sending FINISH_DFU command (cmd=5)...")
    proxy.command(b"\x05")

    print("[15] Waiting for FINISH verification & activation...")
    time.sleep(3)

    print("[16] Checking final Status (expect 01 IDLE, error 0)...")
    status = proxy.read(STATUS_UUID)
    print("Final Status:", status.hex(" "))

if status[:1] != b"\x01" or status[9:10] != b"\x00":
    raise SystemExit("FAIL: the proxy did not report IDLE without an error")
print("\n=== SUCCESS: Full OTA flow executed end-to-end! ===")
