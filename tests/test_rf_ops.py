from pathlib import Path
import os
import subprocess
import tempfile
import unittest


def function(source, name):
    start = source.index("void " + name + "() {")
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


class RfOperationsTests(unittest.TestCase):
    def test_ack_rearming_and_retry_recovery(self):
        root = Path(__file__).resolve().parents[1]
        source = (root / "src/main.cpp").read_text(encoding="utf-8")
        harness = (root / "tests/rf_ops_harness.cpp.in").read_text(encoding="utf-8")
        harness = harness.replace("// INSERT_OPERATIONS", "\n".join(
            function(source, name) for name in ("rfOpFailAttempt", "serviceRfOps")))
        compiler = os.environ.get("CXX", "c++")
        with tempfile.TemporaryDirectory() as output:
            test = Path(output) / "rf_ops.cpp"
            binary = Path(output) / "rf_ops.exe"
            test.write_text(harness, encoding="utf-8")
            if Path(compiler).stem.lower() == "cl":
                args = [compiler, "/nologo", "/std:c++17", "/EHsc", "/W4",
                        f"/I{root / 'src'}", str(test), f"/Fe:{binary}"]
            else:
                args = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        f"-I{root / 'src'}", str(test), "-o", str(binary)]
            subprocess.run(args, cwd=output, check=True)
            subprocess.run([str(binary)], check=True)
