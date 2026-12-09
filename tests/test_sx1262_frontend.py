from pathlib import Path
import os
import subprocess
import tempfile
import unittest


class Sx1262FrontEndTests(unittest.TestCase):
    def test_external_switch_and_existing_board_defaults(self):
        root = Path(__file__).resolve().parents[1]
        compiler = os.environ.get("CXX", "c++")
        variants = {
            "heltec": [],
            "xiao": ["SX1262_PIN_RXEN=38"],
            "dxlr30": ["SX1262_PIN_RXEN=10", "SX1262_PIN_TXEN=11",
                       "SX1262_DIO2_AS_RF_SWITCH=0", "SX1262_DIO3_AS_TCXO=0"],
        }
        for board, defines in variants.items():
            with self.subTest(board=board), tempfile.TemporaryDirectory() as output:
                binary = Path(output) / "frontend-test.exe"
                includes = [root / "tests/sx1262_mocks", root / "src"]
                sources = [root / "tests/test_sx1262_frontend.cpp", root / "src/sx1262.cpp"]
                if Path(compiler).stem.lower() == "cl":
                    args = [compiler, "/nologo", "/std:c++14", "/EHsc", "/W4", "/WX", "/wd4127",
                            *[f"/D{x}" for x in defines], *[f"/I{x}" for x in includes],
                            *map(str, sources), f"/Fe:{binary}"]
                else:
                    args = [compiler, "-std=c++11", "-Wall", "-Wextra", "-Werror",
                            *[f"-D{x}" for x in defines], *[f"-I{x}" for x in includes],
                            *map(str, sources), "-o", str(binary)]
                subprocess.run(args, cwd=output, check=True)
                subprocess.run([str(binary)], check=True)
