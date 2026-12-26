"""Loads tests/test-vectors.json, the GDFU codec vectors shared by the bootloader, proxy and app.

Keep this file identical in gdfu-bootloader and gdfu-proxy.
"""

from __future__ import annotations

from dataclasses import dataclass
import json
from pathlib import Path

from protocol import Frame, PacketType, Profile

VECTORS_PATH = Path(__file__).with_name("test-vectors.json")


@dataclass(frozen=True)
class Vector:
    name: str
    raw: bytes
    frame: Frame | None  # decoded frame for a valid vector, None for an invalid one
    error: str | None  # FrameError message fragment for an invalid vector


def _frame(fields: dict) -> Frame:
    return Frame(
        packet_type=PacketType(fields["type"]),
        profile=Profile(fields["profile"]),
        target_id=int(fields["target_id"], 16),
        session_id=int(fields["session_id"], 16),
        sequence=int(fields["sequence"], 16),
        offset=int(fields["offset"], 16),
        payload=bytes.fromhex(fields["payload"]),
        flags=fields["flags"],
    )


def load_vectors() -> list[Vector]:
    frames = json.loads(VECTORS_PATH.read_text(encoding="utf-8"))["frames"]
    return [
        Vector(
            name=entry["name"],
            raw=bytes.fromhex(entry["hex"]),
            frame=_frame(entry["frame"]) if entry["valid"] else None,
            error=None if entry["valid"] else entry["error"],
        )
        for entry in frames
    ]


def load_auth() -> dict:
    """The `auth` section: authenticated transfer (gdfu-bootloader docs/PROTOCOL_AUTH.md)."""
    return json.loads(VECTORS_PATH.read_text(encoding="utf-8"))["auth"]

def _auth_c_lines() -> list[str]:
    auth = load_auth()
    arrays = {name: auth[name] for name in ("key", "challenge", "app_nonce", "fingerprint", "k_enc", "k_mac")}
    arrays |= {f"beacon_{name}": auth["beacon"][name] for name in ("payload", "hex")}
    arrays |= {f"start_{name}": auth["start"][name] for name in ("image", "payload", "hex")}
    for index, data in enumerate(auth["data"]):
        arrays |= {f"data{index}_{name}": data[name] for name in ("plain", "payload", "hex") if name in data}
    lines = ["", "// Authenticated transfer: the `auth` section."]
    lines += [f"#define GDFU_AUTH_TARGET_ID 0x{auth['target_id']}u", f"#define GDFU_AUTH_SESSION_ID 0x{auth['session_id']}ULL"]
    lines += [f"#define GDFU_AUTH_DATA{index}_OFFSET 0x{data['offset']}u" for index, data in enumerate(auth["data"])]
    return lines + [f"static const uint8_t auth_vector_{name}[] = {_c_bytes(bytes.fromhex(value))};" for name, value in arrays.items()]

def _c_bytes(data: bytes) -> str:
    return "{ " + ", ".join(f"0x{byte:02X}" for byte in data) + " }" if data else "{ 0 }"


def c_header() -> str:
    """Renders the vectors as a C header so C codec tests need no JSON parser.

    Defines `gdfu_test_vectors[]`, `GDFU_TEST_VECTOR_COUNT` and the `auth_vector_*` arrays. Regenerate the committed copy with
    `python3 tests/vectors.py > tests/gdfu_test_vectors.h`; a host test fails when it is stale.
    """
    lines = [
        "// Generated from tests/test-vectors.json. Do not edit.",
        "// Regenerate: python3 tests/vectors.py > tests/gdfu_test_vectors.h",
        "#include <stdbool.h>",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        "typedef struct {",
        "  const char *name;",
        "  const uint8_t *raw;",
        "  size_t raw_len;",
        "  bool valid;",
        "  uint8_t type;",
        "  uint8_t profile;",
        "  uint8_t flags;",
        "  uint32_t target_id;",
        "  uint64_t session_id;",
        "  uint32_t sequence;",
        "  uint32_t offset;",
        "  const uint8_t *payload;",
        "  size_t payload_len;",
        "} gdfu_test_vector_t;",
        "",
    ]
    entries = []
    for index, vector in enumerate(load_vectors()):
        lines.append(f"static const uint8_t gdfu_test_raw_{index}[] = {_c_bytes(vector.raw)};")
        frame = vector.frame
        if frame is None:
            entries.append(
                f'  {{ "{vector.name}", gdfu_test_raw_{index}, {len(vector.raw)}u, false, '
                "0, 0, 0, 0, 0, 0, 0, NULL, 0 },"
            )
            continue
        lines.append(f"static const uint8_t gdfu_test_payload_{index}[] = {_c_bytes(frame.payload)};")
        entries.append(
            f'  {{ "{vector.name}", gdfu_test_raw_{index}, {len(vector.raw)}u, true, '
            f"{int(frame.packet_type)}u, {int(frame.profile)}u, 0x{frame.flags:02X}u, "
            f"0x{frame.target_id:08X}u, 0x{frame.session_id:016X}ULL, "
            f"0x{frame.sequence:08X}u, 0x{frame.offset:08X}u, "
            f"gdfu_test_payload_{index}, {len(frame.payload)}u }},"
        )
    lines += ["", "static const gdfu_test_vector_t gdfu_test_vectors[] = {", *entries, "};", ""]
    lines.append("#define GDFU_TEST_VECTOR_COUNT (sizeof(gdfu_test_vectors) / sizeof(gdfu_test_vectors[0]))")
    lines += _auth_c_lines()
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    print(c_header(), end="")
