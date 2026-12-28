"""Runs the hardware scripts on the host against fake gatttool and bluetoothctl commands."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).parents[1]
PUBLIC, RANDOM = "02:00:00:00:00:01", "F0:00:00:00:00:02"

# Knows a device only after a scan, as BlueZ does.
BLUETOOTHCTL = f"""#!{sys.executable}
import pathlib, sys
scanned = pathlib.Path(__file__).with_name("scanned")
if "scan" in sys.argv:
    scanned.touch()
elif sys.argv[1] == "devices":
    print("Device {RANDOM} GDFU 0x0000002")
elif scanned.exists():
    print("Device", sys.argv[2], "(random)" if sys.argv[2] == "{RANDOM}" else "(public)")
else:
    print("Device", sys.argv[2], "not available")
"""

# Two live targets, one session on the target side: the second proxy (random address) gets NACK 14.
GATTTOOL = f"""#!{sys.executable}
import sys
mac = sys.argv[sys.argv.index("-b") + 1]
kind = sys.argv[sys.argv.index("-t") + 1]
random = mac == "{RANDOM}"
base = 0x18 if random else 0x32
handles = {{base + 3 * i: uuid for i, uuid in enumerate(("20", "21", "30", "32", "31"))}}
targets = bytes([2]) + b"".join(bytes([0, 0, 0, i, 1, 0xC4, 0, 9]) for i in (1, 2))
state = error = 0
prompt = lambda: print(f"[{{mac}}][LE]> ", end="", flush=True)
prompt()
for line in sys.stdin:
    command, *args = line.split()
    if command == "connect" and kind == ("random" if random else "public"):
        state = 1
        print("Connection successful")
    elif command == "mtu":
        print("MTU was exchanged successfully: 247")
    elif command == "characteristics":
        for handle, uuid in handles.items():
            print(f"handle: 0x{{handle - 1:04x}}, char properties: 0x12, char value handle: 0x{{handle:04x}}, "
                  f"uuid: 7e4c2a10-8b31-4f9d-a600-0000000000{{uuid}}")
            prompt()
    elif command == "char-read-hnd":
        value = {{"20": targets, "32": bytes([state, 0, 0, 0, 0, 0, 0, 0, 0, error, 0])}}[handles[int(args[0], 16)]]
        print("Characteristic value/descriptor:", value.hex(" "))
    elif command == "char-write-req":
        uuid, data = handles[int(args[0], 16)], bytes.fromhex(args[1])
        if uuid == "30":
            state, error = (4, 14) if data[0] == 2 and random else (3 if data[0] == 2 else 1, 0)
        print("Characteristic value was written successfully")
        prompt()
        print(f"Notification handle = 0x{{base + 9:04x}} value: 01 00 00 00 00 00 00 00 00 00 00")
    elif command == "quit":
        break
    prompt()
"""

class GatttoolLinkTests(unittest.TestCase):
    def test_scripts_find_handles_and_address_types(self) -> None:
        """Catches fixed handles, and a Companion Bootloader opened as a public address."""
        with tempfile.TemporaryDirectory() as directory:
            for name, code in (("bluetoothctl", BLUETOOTHCTL), ("gatttool", GATTTOOL)):
                path = Path(directory) / name
                path.write_text(code)
                path.chmod(0o755)
            environment = {**os.environ, "PATH": f"{directory}:{os.environ['PATH']}"}
            runs = [(["test_two_targets.py", PUBLIC, RANDOM], "ACCEPTANCE: PASS"),
                    (["test_concurrent_sessions.py", PUBLIC, RANDOM], "ISOLATION: PASS"),
                    (["test_end_to_end_ota.py", PUBLIC], "=== SUCCESS")]
            processes = [subprocess.Popen([sys.executable, ROOT / "tests/hardware" / arguments[0], *arguments[1:]],
                                          env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                         for arguments, _ in runs]
            for process, (arguments, expected) in zip(processes, runs):
                output = process.communicate(timeout=60)[0]
                with self.subTest(script=arguments[0]):
                    self.assertEqual(process.returncode, 0, output)
                    self.assertIn(expected, output)

if __name__ == "__main__":
    unittest.main()
