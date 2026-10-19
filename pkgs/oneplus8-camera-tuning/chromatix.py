# SPDX-License-Identifier: GPL-2.0-or-later
"""Read the observed QTI V2 LSC34/LSC40 tables without choosing ISP policy.

The caller selects a module symbol and each hierarchy branch explicitly.
Neither a first-match module nor a first-AEC branch proves stock mode selection.
"""

import argparse
import hashlib
import json
import math
import struct
from pathlib import Path

POINTS = 221
PLANE_BYTES = 888  # 221 floats followed by four serialization padding bytes.
GOLDEN_BYTES = 16 + 4 * PLANE_BYTES
LAYOUTS = {"lsc34": (160, GOLDEN_BYTES), "lsc40": (192, GOLDEN_BYTES + 48)}
LEVELS = (
    ("lens_position", 32),
    ("drc_gain", 32),
    ("hdr_aec", 64),
    ("led_idx", 24),
    ("aec", 48),
)


def _slice(blob, offset, size):
    if offset < 0 or size < 0 or offset > len(blob) or size > len(blob) - offset:
        raise ValueError("QTI section or symbol exceeds its containing data")
    return blob[offset : offset + size]


class ChromatixV2:
    """Bounded symbol access for the preserved Parameter Parser V2 format."""

    def __init__(self, blob: bytes):
        if (
            len(blob) < 160
            or not blob.startswith(b"QTI Chromatix Header")
            or b"Parameter Parser V2.0.0" not in blob[:152]
        ):
            raise ValueError("Unsupported QTI tuning header")
        table, count = struct.unpack_from("<II", blob, 152)
        if table < 160 or count != 3:
            raise ValueError("Unexpected QTI section table")
        sections = {}
        directory = _slice(blob, table, count * 24)
        for pos in range(0, len(directory), 24):
            kind, offset, size = struct.unpack_from("<3Q", directory, pos)
            if kind in sections or offset < table + count * 24:
                raise ValueError("Duplicate section or overlap with section directory")
            sections[kind] = _slice(blob, offset, size)
        if set(sections) != {0, 1, 2} or len(sections[0]) % 72:
            raise ValueError("Unexpected QTI symbol section")
        self.symbols = {}
        for pos in range(0, len(sections[0]), 72):
            (key,) = struct.unpack_from("<Q", sections[0], pos)
            try:
                name = sections[0][pos + 8 : pos + 40].rstrip(b"\0").decode("ascii")
            except UnicodeDecodeError as error:
                raise ValueError("Non-ASCII QTI symbol") from error
            offset, size = struct.unpack_from("<2Q", sections[0], pos + 56)
            if key in self.symbols:
                raise ValueError("Duplicate QTI symbol identifier")
            self.symbols[key] = (name, _slice(sections[1], offset, size))

    def entry(self, key, expected):
        found = self.symbols.get(key)
        if found is None or found[0] != expected:
            raise ValueError(f"Symbol {key} does not have expected layout {expected}")
        return found[1]

    def module(self, name, key=None):
        if key is None:
            matches = [key for key, (label, _) in self.symbols.items() if label == name]
            if len(matches) != 1:
                raise ValueError(
                    "Module is missing or ambiguous; select its symbol identifier"
                )
            key = matches[0]
        return key, self.entry(key, name)


def _meshes(data, count, record_size):
    if count < 1 or len(data) != count * record_size:
        raise ValueError("Shading count does not match the serialized table extent")
    rows = []
    for pos in range(0, len(data), record_size):
        (low,) = struct.unpack_from("<f", data, pos)
        (high,) = struct.unpack_from("<f", data, pos + 8)
        if not (math.isfinite(low) and math.isfinite(high) and 0 < low <= high):
            raise ValueError("Invalid shading CCT range")
        planes = [
            list(struct.unpack_from("<221f", data, pos + 16 + c * PLANE_BYTES))
            for c in range(4)
        ]
        if not all(
            math.isfinite(value) and value > 0 for plane in planes for value in plane
        ):
            raise ValueError("Invalid shading gain or golden coefficient")
        # LSC40's trailing fields are preserved without assigning unproven meanings.
        rows.append(
            {
                "low": low,
                "high": high,
                "planes": planes,
                "extra_hex": data[pos + GOLDEN_BYTES : pos + record_size].hex(),
            }
        )
    return rows


def decode_shading(blob, module, symbol_id=None, branches=(0, 0, 0, 0, 0)):
    """Extract the chosen branch and golden reference, retaining provenance."""
    prefix, _, stage = module.partition("_")
    if (
        prefix not in LAYOUTS
        or stage not in ("ife", "bps")
        or len(branches) != len(LEVELS)
    ):
        raise ValueError("Unsupported shading module or branch path")
    parser = ChromatixV2(blob)
    key, data = parser.module(module, symbol_id)
    root_size, ambient_size = LAYOUTS[prefix]
    if len(data) != root_size:
        raise ValueError("Unexpected shading module root size")
    count, child, golden_count, golden_key = struct.unpack_from(
        "<4Q", data, root_size - 32
    )
    chain = [{"symbol_id": key, "symbol": module}]
    for (suffix, size), branch in zip(LEVELS, branches):
        name = f"mod_{prefix}_{suffix}_data"
        data = parser.entry(child, name)
        if count < 1 or len(data) != count * size or not 0 <= branch < count:
            raise ValueError(f"Invalid branch or table extent at {name}")
        pos = branch * size
        chain.append(
            {
                "symbol_id": child,
                "symbol": name,
                "branch": branch,
                "count": count,
                "trigger_hex": data[pos : pos + size - 16].hex(),
            }
        )
        count, child = struct.unpack_from("<2Q", data, pos + size - 16)
    ambient_name = f"mod_{prefix}_cct_data"
    golden_name = f"mod_{prefix}_golden_cct_data"
    return {
        "source_sha256": hashlib.sha256(blob).hexdigest(),
        "chain": chain,
        "planes": ["R", "Gr", "Gb", "B"],
        "points_per_plane": POINTS,
        "ambient": {
            "symbol_id": child,
            "symbol": ambient_name,
            "rows": _meshes(parser.entry(child, ambient_name), count, ambient_size),
        },
        "golden": {
            "symbol_id": golden_key,
            "symbol": golden_name,
            "rows": _meshes(
                parser.entry(golden_key, golden_name), golden_count, GOLDEN_BYTES
            ),
        },
        "qualification": {
            "stock_runtime_branch_selection": False,
            "sensor_orientation_and_mode_mapping": False,
            "applied_to_phone": False,
        },
    }


if __name__ == "__main__":
    arguments = argparse.ArgumentParser(description=__doc__)
    arguments.add_argument("source", type=Path)
    arguments.add_argument("module")
    arguments.add_argument("--symbol-id", type=int)
    arguments.add_argument("--branches", type=int, nargs=5, default=(0, 0, 0, 0, 0))
    args = arguments.parse_args()
    result = decode_shading(
        args.source.read_bytes(), args.module, args.symbol_id, args.branches
    )
    result["source"] = str(args.source)
    print(json.dumps(result, indent=2))
