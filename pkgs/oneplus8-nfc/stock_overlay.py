"""Locate a reviewed IN2017 NFC overlay in a saved OxygenOS 13.1 DTBO image."""

import argparse
import struct
from pathlib import Path

from prepare import fdt_properties, require, sha

PARTITION_SIZE = 24 * 1024 * 1024
RECORD = struct.Struct(">8I")
# NFC fragment, slider fragment, digest of the entire reviewed FDT including fixups.
# The DTBO table index varies across slots.
PROJECTS = {
    19821: (57, 72, "a7090d6a670ee8d9a8e93c3d45fac17bbd40430e0a3a0cf6ded2aec95e59aeb4"),
    19855: (64, 80, "9d6ce6f94c70bcdce46ef50994342023495642ca22d47b361a085eef9f75dfa7"),
}


def entries(image):
    """Accept the contiguous, uncompressed v0 tables in the reviewed archives."""
    require(RECORD.size <= len(image) <= PARTITION_SIZE, "Invalid DTBO image size")
    magic, total, header, stride, count, start, page, version = RECORD.unpack_from(
        image
    )
    require(
        magic == 0xD7B7AB1E
        and header == stride == start == RECORD.size
        and page == 4096
        and version == 0,
        "Unsupported DTBO table",
    )
    cursor = start + count * stride
    require(1 <= count <= 64 and cursor < total <= len(image), "Invalid DTBO bounds")
    for index in range(count):
        length, offset, *metadata = RECORD.unpack_from(image, start + index * stride)
        require(
            not any(metadata) and offset == cursor and 0 < length <= total - cursor,
            "Invalid DTBO entry",
        )
        cursor += length
        payload = image[offset:cursor]
        yield index, payload, fdt_properties(payload)
    require(cursor == total, "Unaccounted DTBO data")


def locate(image, expected_sha256, project):
    require(project in PROJECTS, "Unsupported project")
    require(sha(image) == expected_sha256, "DTBO image digest mismatch")
    model = f"Qualcomm Technologies, Inc. kona MTP {project}\0".encode()
    number = struct.pack(">I", project)
    match = None
    for index, payload, tree in entries(image):
        by_name = tree.get(("/", "model")) == model
        by_id = tree.get(("/", "oplus,dtsi_no")) == number
        require(by_name == by_id, "Conflicting project identifiers")
        if not by_id:
            continue
        require(match is None, "Ambiguous project")
        nfc, slider, expected = PROJECTS[project]
        node = f"/fragment@{nfc}/__overlay__/nq@28"
        require(
            tree.get((node, "compatible")) == b"qcom,nq-nci\0"
            and tree.get((node, "reg")) == struct.pack(">I", 0x28),
            "Unexpected NFC controller",
        )
        for signal, pin in {"ven": 83, "clkreq": 7, "firm": 110, "irq": 111}.items():
            require(
                tree.get((node, "qcom,nq-" + signal))
                == struct.pack(">3I", 0xFFFFFFFF, pin, 0),
                f"Unexpected NFC {signal} wiring",
            )
        require(
            tree.get((f"/fragment@{slider}/__overlay__", "qcom,clk-freq-out"))
            == struct.pack(">I", 400000),
            "Unexpected shared bus rate",
        )
        require(sha(payload) == expected, "Unreviewed project overlay")
        match = index
    require(match is not None, "Project missing")
    return match


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument(
        "--sha256", required=True, help="Trusted SHA-256 of the complete file"
    )
    parser.add_argument("--project", required=True, type=int, choices=PROJECTS)
    args = parser.parse_args()
    try:
        require(args.image.is_file(), "Expected a regular image file")
        with args.image.open("rb") as stream:
            data = stream.read(PARTITION_SIZE + 1)
        index = locate(data, args.sha256, args.project)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    nfc, slider, digest = PROJECTS[args.project]
    print(
        f"project={args.project} entry={index} nfc={nfc} slider={slider} sha256={digest}"
    )
