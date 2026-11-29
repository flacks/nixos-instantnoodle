"""Extract the single IMX481 canary mode from the owner's stock ODM module."""

import hashlib
import struct
import sys
from pathlib import Path


def mode_registers(blob):
    digest = "06b0c2174b6724e54f3368709bea61dc81487766050ed64459a30d571779cac7"
    if hashlib.sha256(blob).hexdigest() != digest:
        raise ValueError("Expected the Ofilm IMX481 OnePlus 8 ODM module")
    # Parameter Parser V2 stores typed symbols in section 0 and their data in 1.
    table, count = struct.unpack_from("<II", blob, 152)
    sections = {}
    for index in range(count):
        kind, offset, length = struct.unpack_from("<3Q", blob, table + 24 * index)
        sections[kind] = blob[offset:offset + length]
    symbols = {}
    for key, name, offset, length in struct.iter_unpack("<Q32s16xQQ", sections[0]):
        name = name.split(b"\0", 1)[0].decode("ascii")
        symbols[key] = name, sections[1][offset:offset + length]

    def words(key, name):
        actual_name, data = symbols[key]
        if name != actual_name:
            raise ValueError(f"Expected {name}, got {actual_name}")
        return [word for word, in struct.iter_unpack("<Q", data)]

    driver = words(1, "sensorDriverData")
    init = words(driver[73], "initSettings")
    res = words(driver[44], "resolutionInfo")
    mode = words(res[3], "resolutionData")[:51]
    stream = words(mode[2], "streamConfiguration")[:8]
    if (driver[8:10] != [0x16, 0x481] or mode[:2] != [3, 2]
            or stream != [0, 0x2b, 0, 0, 4656, 3496, 10, 1]
            or mode[3:6] != [550400000, 5120, 3566] or mode[8] != 527360000
            or mode[12] != 4 or mode[16] != 0):
        raise ValueError("Unexpected IMX481 mode identity, timing or CSI layout")

    def registers(key, count):
        settings = words(key, "regSetting")
        if len(settings) != 10 * count:
            raise ValueError("Unexpected register table length")
        for i in range(0, len(settings), 10):
            reg = settings[i:i + 10]
            value, = words(reg[4], "registerData")
            delay, = words(reg[9], "delayUs")
            if (reg[0] != 0 or reg[3] != 1 or reg[5:9] != [2, 1, 0, 1]
                    or delay or reg[2] > 0xffff or value > 0xff):
                raise ValueError("Unsupported IMX481 register operation")
            yield reg[2], value

    for index, expected in ((61, (0x0100, 1)), (63, (0x0100, 0))):
        if list(registers(driver[index], 1)) != [expected]:
            raise ValueError("Unexpected IMX481 streaming control")
    return list(registers(init[2], init[1])) + list(registers(mode[20], mode[19]))


if __name__ == "__main__":
    for address, value in mode_registers(Path(sys.argv[1]).read_bytes()):
        print(f"\t{{ CCI_REG8(0x{address:04x}), 0x{value:02x} }},")
