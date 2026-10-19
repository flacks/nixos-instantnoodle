"""Pin both the private layouts and the reviewed GPIO ownership paths."""

import hashlib
import sys
from pathlib import Path

EXPECTED = {
    "drivers/pinctrl/core.h": "337cf554cbeb5e803ce18cdb72bc5013379d698da4931151368a6fac8ceb61a4",
    "drivers/pinctrl/core.c": "7995aa2106711422b05163a96b218914c3d93c4e5a3c42482ee64d8306c6b68d",
    "drivers/pinctrl/pinmux.c": "308a216f9fa710e88ee4d7332a8b5d456f9ad98805c5edd9c651959b638ba634",
    "drivers/pinctrl/pinconf.c": "ee7dd47351d8f71c54a2d98c93e21fee2f33f38fdf2d5b72afee9f1eeeb20e2f",
    "drivers/pinctrl/qcom/pinctrl-spmi-gpio.c": "392ba1dd23fecbc4c02efe56bca1be45fe63e643505ed052d83bb473d1bb4af4",
    "drivers/gpio/gpiolib.c": "b29271b572ab9083065d6c759219ee547e5c5aacb410e1a85b7ba4db0749cf7a",
}


def extract(root):
    sources = {}
    for filename, expected in EXPECTED.items():
        data = (root / filename).read_bytes()
        if hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f"Requalify GPIO layout and ownership: {filename}")
        sources[filename] = data.decode()
    gpio = sources["drivers/pinctrl/qcom/pinctrl-spmi-gpio.c"]
    core = sources["drivers/pinctrl/core.h"]
    blocks = []
    for source, name in (
        (core, "pinctrl_dev"),
        (core, "pin_desc"),
        (gpio, "pmic_gpio_pad"),
        (gpio, "pmic_gpio_state"),
    ):
        start = source.index(f"struct {name} {{")
        end = source.index("\n};", start) + 3
        blocks.append(source[start:end])
    return (
        "/* SPDX-License-Identifier: GPL-2.0-only */\n"
        "/* Unchanged layouts: ST-Ericsson 2011; Linux Foundation 2016-2023. */\n"
        "#include <linux/gpio/driver.h>\n"
        "#include <linux/list.h>\n"
        "#include <linux/mutex.h>\n"
        "#include <linux/pinctrl/pinctrl.h>\n"
        "#include <linux/radix-tree.h>\n"
        "#include <linux/regmap.h>\n\n" + "\n\n".join(blocks) + "\n"
    )


if __name__ == "__main__":
    Path(sys.argv[2]).write_text(extract(Path(sys.argv[1])))
