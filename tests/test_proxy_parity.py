"""Compiles the proxy copy of the GDFU frame codec and checks Python parity."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from protocol import FLAG_MORE, FrameError, Profile, decode_frame, encode_frame
from vectors import load_vectors


class ProxyParityTests(unittest.TestCase):
    def test_proxy_codec_round_trips_canonical_vectors(self) -> None:
        """Catches proxy firmware framing drifting from the canonical Python codec."""
        root = Path(__file__).parents[1]
        frame_c = root / "src" / "gdfu_frame.c"
        cli_c = root / "tests" / "gdfu_frame_cli.c"
        self.assertTrue(frame_c.exists(), "src/gdfu_frame.c missing")

        with tempfile.TemporaryDirectory() as output:
            binary = Path(output) / "gdfu-proxy-frame"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(root / "src"), str(frame_c), str(cli_c), "-o", str(binary)],
                check=True,
            )
            for vector in load_vectors():
                with self.subTest(vector=vector.name):
                    if vector.frame is None:
                        with self.assertRaisesRegex(FrameError, vector.error):
                            decode_frame(vector.raw)
                        expected = "invalid"
                    else:
                        self.assertEqual(decode_frame(vector.raw), vector.frame)
                        self.assertEqual(encode_frame(vector.frame), vector.raw)
                        expected = vector.raw.hex()
                    result = subprocess.run(
                        [str(binary), "roundtrip", vector.raw.hex()],
                        capture_output=True, text=True, check=True,
                    )
                    self.assertEqual(result.stdout.strip(), expected)

    def test_vectors_cover_fast_link_and_every_profile(self) -> None:
        """Catches the shared file losing coverage of MORE or a radio profile."""
        frames = [vector.frame for vector in load_vectors() if vector.frame is not None]
        self.assertTrue(any(frame.flags & FLAG_MORE for frame in frames))
        self.assertTrue({Profile.MHZ_433, Profile.MHZ_915} <= {frame.profile for frame in frames})


if __name__ == "__main__":
    unittest.main()
