"""Extract the private ADC layout only from the qualified production source."""

import hashlib
import sys
from pathlib import Path

EXPECTED = "f70143e7f5cee6fe67cfed927a32d4a6b1a83979885658dc9380ab21632bff9c"


def extract(data):
    if hashlib.sha256(data).hexdigest() != EXPECTED:
        raise ValueError("ADC5 source changed; requalify the private layout first")
    source = data.decode()
    start = source.index("enum adc5_cal_method {")
    end = source.index("\n};", source.index("struct adc5_chip {")) + 3
    return (
        "/* SPDX-License-Identifier: GPL-2.0 */\n"
        "/* Extracted unchanged from qcom-spmi-adc5.c; Linux Foundation 2018, 2020. */\n"
        "#include <linux/completion.h>\n"
        "#include <linux/iio/adc/qcom-vadc-common.h>\n"
        "#include <linux/iio/iio.h>\n"
        "#include <linux/mutex.h>\n"
        "#include <linux/regmap.h>\n\n" + source[start:end] + "\n"
    )


if __name__ == "__main__":
    Path(sys.argv[2]).write_text(extract(Path(sys.argv[1]).read_bytes()))
