"""Compiles and runs the proxy session/discovery engine on the host."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from protocol import CAP_AUTH, CAP_AUTH_SUPPORTED, CAP_FAST_LINK, decode_frame, parse_beacon
from vectors import load_auth


def extract(firmware: str, name: str) -> str:
    """Returns the firmware function or class that starts with `name {`."""
    start = firmware.index(name + " {")
    end = firmware.index("{", start) + 1
    depth = 1
    while depth:
        depth += (firmware[end] == "{") - (firmware[end] == "}")
        end += 1
    return firmware[start:end]

def relay_code(firmware: str) -> str:
    """Returns the firmware code of the relay path, from the BLE writes to the radio calls."""
    between = lambda start, end: firmware[firmware.index(start):firmware.index(end)]
    names = ["void writeU32(uint8_t *dst, uint32_t value)", "uint32_t readU32(const uint8_t *src)",
             "void publishStatus(uint8_t state)", "void cancelRfOperation()", "void clearTransfer()",
             "static bool tryDecode(const uint8_t *buf, size_t avail, gdfu_frame_t *out)",
             "bool decodeAirFrame(const uint8_t *fifo, size_t len, gdfu_frame_t *out)",
             "static bool rfOpArm()", """bool sendGdfuFrame(uint8_t type, const uint8_t *payload, uint16_t length, uint32_t timeout_ms,
                   uint8_t max_retries)""", "static bool sendAppAbort()",
             "static void abortSessionOverRf(uint8_t error)", "static bool loadBurstFrame()",
             "static bool startDataBurst()", "void rfOpFinish(bool ok)", "bool rfOpStartAckStage()",
             "void rfOpFailAttempt()", "void serviceRfOps()", "void serviceRadioQueue()"]
    return "\n".join([between("constexpr uint8_t STATUS_IDLE", "Preferences radioPreferences;"),
                      *(extract(firmware, name) for name in names),
                      between("class DataCallbacks", "// reinitRadio() resets the SX1262"),
                      extract(firmware, "void loop()")])

class ProxySessionTests(unittest.TestCase):
    def test_session_and_discovery_rules_run_on_host(self) -> None:
        """Catches proxy session rules diverging from PROTOCOL_DFU_GFSK.md before flashing."""
        root = Path(__file__).parents[1]
        source = root / "tests" / "test_gdfu_proxy_state.c"
        state_c = root / "src" / "gdfu_proxy_state.c"
        include = root / "src"
        self.assertTrue(source.exists(), "tests/test_gdfu_proxy_state.c missing")
        self.assertTrue(state_c.exists(), "src/gdfu_proxy_state.c missing")

        with tempfile.TemporaryDirectory() as output:
            binary = Path(output) / "gdfu-proxy-state-test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(include), str(source), str(state_c), "-o", str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)

    def test_burst_bookkeeping_runs_on_host(self) -> None:
        root = Path(__file__).parents[1]
        with tempfile.TemporaryDirectory() as output:
            binary = Path(output) / "burst-test"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(root / "src"),
                            str(root / "tests/test_gdfu_burst.c"), str(root / "src/gdfu_burst.c"),
                            str(root / "src/gdfu_radio_settings.c"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_firmware_burst_callers_on_host(self) -> None:
        root = Path(__file__).parents[1]
        firmware = (root / "src/main.cpp").read_text()
        names = ["static bool rfOpArm()", "static bool loadBurstFrame()", "static bool startDataBurst()", "void rfOpFinish(bool ok)", "bool rfOpStartAckStage()", "void rfOpFailAttempt()", "void serviceRfOps()", "void serviceRadioQueue()"]
        harness = (root / "tests/burst_caller_harness.cpp").read_text()
        harness = harness.replace("// FIRMWARE_FUNCTIONS", "\n".join(extract(firmware, n) for n in names))
        with tempfile.TemporaryDirectory() as output:
            source = Path(output) / "harness.cpp"
            source.write_text(harness)
            binary = Path(output) / "harness"
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root / "src"),
                            str(source), str(root / "src/gdfu_burst.c"), str(root / "src/gdfu_frame.c"), str(root / "src/gdfu_proxy_state.c"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_firmware_relays_sealed_and_plain_sessions(self) -> None:
        """Catches the proxy changing, resending or reordering a sealed payload, or mishandling NACK 16."""
        root = Path(__file__).parents[1]
        firmware = (root / "src/main.cpp").read_text()
        harness = (root / "tests/relay_harness.cpp").read_text().replace("// FIRMWARE_CODE", relay_code(firmware))
        with tempfile.TemporaryDirectory() as output:
            source = Path(output) / "harness.cpp"
            source.write_text(harness)
            binary = Path(output) / "harness"
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root / "src"), str(source),
                            *(str(root / "src" / name) for name in ("gdfu_burst.c", "gdfu_frame.c", "gdfu_proxy_state.c")),
                            "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, stdout=subprocess.DEVNULL)

            auth = load_auth()
            result = subprocess.run([str(binary), auth["beacon"]["hex"], auth["start"]["payload"],
                                     *(data["payload"] for data in auth["data"])],
                                    capture_output=True, text=True, check=True)
        target_auth, *frames = result.stdout.split()
        caps = CAP_FAST_LINK | CAP_AUTH | CAP_AUTH_SUPPORTED
        self.assertEqual(target_auth, f"{auth['target_id']}{caps:02X}{auth['challenge']}{auth['fingerprint']}")
        self.assertEqual(frames[int(auth["start"]["sequence"], 16)], auth["start"]["hex"])
        data = auth["data"][1]
        self.assertEqual(frames[int(data["sequence"], 16)], data["hex"])

    def test_beacon_payload_parser_reads_the_auth_vector(self) -> None:
        auth = load_auth()
        beacon = parse_beacon(decode_frame(bytes.fromhex(auth["beacon"]["hex"])).payload)
        self.assertEqual(beacon, (5, CAP_FAST_LINK | CAP_AUTH | CAP_AUTH_SUPPORTED, bytes.fromhex(auth["challenge"]),
                                  bytes.fromhex(auth["fingerprint"])))
        self.assertEqual(parse_beacon(b"\x05\x01"), (5, 1, bytes(16), bytes(4)))
        self.assertEqual(parse_beacon(b""), (0, 0, bytes(16), bytes(4)))

    def test_firmware_ble_callbacks_on_host(self) -> None:
        """Failed radio writes restore the read value; a disconnect drops the queued command;
        discovery and TARGET_AUTH carry the capabilities and challenge."""
        root = Path(__file__).parents[1]
        firmware = (root / "src/main.cpp").read_text()
        names = ["void publishConfig()", "void publishTxPower()", "static bool radioConfigBusy()",
                 "void publishDiscovery()", "class TargetAuthCallbacks : public BLECharacteristicCallbacks",
                 "class ServerCallbacks : public BLEServerCallbacks",
                 "class ConfigCallbacks : public BLECharacteristicCallbacks",
                 "class TxPowerCallbacks : public BLECharacteristicCallbacks"]
        harness = (root / "tests/ble_callbacks_harness.cpp").read_text()
        harness = harness.replace("// FIRMWARE_CODE", "\n".join(extract(firmware, n) + ";" for n in names))
        with tempfile.TemporaryDirectory() as output:
            source = Path(output) / "harness.cpp"
            source.write_text(harness)
            binary = Path(output) / "harness"
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root / "src"),
                            str(source), str(root / "src/gdfu_proxy_state.c"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_burst_gap_of_the_sx1262_driver_on_host(self) -> None:
        """Catches frames of a burst that come too close together for a target that restarts its receiver."""
        root = Path(__file__).parents[1]
        with tempfile.TemporaryDirectory() as output:
            binary = Path(output) / "sx1262-burst-gap-test"
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root / "tests/arduino_stubs"),
                            "-I", str(root / "src"), str(root / "tests/test_sx1262_burst_gap.cpp"),
                            str(root / "src/sx1262.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_oled_schedule_rules_run_on_host(self) -> None:
        """OLED scheduling must stay bounded during streaming."""
        root = Path(__file__).parents[1]
        src = root / "src"
        test = root / "tests" / "test_oled_schedule.cpp"
        self.assertTrue(test.exists(), "tests/test_oled_schedule.cpp missing")
        self.assertTrue((src / "oled_schedule.h").exists(), "src/oled_schedule.h missing")
        with tempfile.TemporaryDirectory() as output:
            binary = Path(output) / "oled-schedule-test"
            subprocess.run(
                ["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(src),
                 str(test), "-o", str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)

    def test_file_management_rules_run_on_host(self) -> None:
        """Upload rules plus the GFSK ZIP package validator, including hostile archives."""
        root = Path(__file__).parents[1]
        src = root / "src"
        with tempfile.TemporaryDirectory() as output:
            binary = Path(output) / "gdfu-file-test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(src),
                 str(root / "tests" / "test_gdfu_file.c"),
                 str(src / "gdfu_file.c"), str(src / "gdfu_frame.c"), "-o", str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)

    def test_radio_settings_rules_run_on_host(self) -> None:
        """Persisted radio settings default invalid or missing values safely."""
        root = Path(__file__).parents[1]
        src = root / "src"
        with tempfile.TemporaryDirectory() as output:
            binary = Path(output) / "gdfu-radio-settings-test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(src),
                 str(root / "tests" / "test_gdfu_radio_settings.c"),
                 str(src / "gdfu_radio_settings.c"), "-o", str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)


    def test_ble_name_uses_the_bt_address_tail(self) -> None:
        """Catches the advertised name drifting from the Companion Bootloader and the app."""
        root = Path(__file__).parents[1]
        src = root / "src"
        with tempfile.TemporaryDirectory() as output:
            binary = Path(output) / "gdfu-ble-name-test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(src),
                 str(root / "tests" / "test_gdfu_ble_name.c"),
                 str(src / "gdfu_ble_name.c"), "-o", str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)

if __name__ == "__main__":
    unittest.main()
