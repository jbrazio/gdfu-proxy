"""Compiles and runs the proxy session/discovery engine on the host."""
from pathlib import Path
import subprocess
import tempfile
import unittest


def extract(firmware: str, name: str) -> str:
    """Returns the firmware function or class that starts with `name {`."""
    start = firmware.index(name + " {")
    end = firmware.index("{", start) + 1
    depth = 1
    while depth:
        depth += (firmware[end] == "{") - (firmware[end] == "}")
        end += 1
    return firmware[start:end]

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
