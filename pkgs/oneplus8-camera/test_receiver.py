"""Exercise the actual CAMSS frequency and SM8250 rate-selection functions."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def function(source, signature):
    start = source.index(signature)
    body = source.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def check(source, compiler):
    camss = (source / "camss.c").read_text()
    phy = (source / "camss-csiphy-3ph-1-0.c").read_text()
    macros = "\n".join(
        line
        for line in camss.splitlines()
        if re.match(r"#define CAMSS_.*(?:DIVIDEND|DIVISOR)", line)
    )
    harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
typedef int64_t s64;
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
struct media_entity { int unused; };
struct media_pad { int unused; };
static struct media_pad pad;
static bool sensor_present = true;
static s64 explicit_frequency;
static struct media_pad *camss_find_sensor_pad(struct media_entity *e)
{
    (void)e;
    return sensor_present ? &pad : NULL;
}
static s64 v4l2_get_link_freq(struct media_pad *p, unsigned mul, unsigned div)
{
    (void)p;
    return explicit_frequency ? explicit_frequency : 480000000LL * mul / div;
}
"""
    harness += macros + "\n" + function(camss, "s64 camss_get_link_freq(")
    harness += "\n" + function(phy, "int csiphy_sm8250_cphy_rate_index(")
    harness += r"""
int main(void)
{
    struct media_entity e = {0};
    const s64 stock_bit_rates[] = {5700000000LL, 7980000000LL, 10260000000LL};

    assert(camss_get_link_freq(&e, 10, 4, false) == 600000000);
    assert(camss_get_link_freq(&e, 10, 3, true) == 350000000);
    explicit_frequency = 421203125;
    assert(camss_get_link_freq(&e, 10, 3, true) == explicit_frequency);
    sensor_present = false;
    assert(camss_get_link_freq(&e, 10, 3, true) == -ENODEV);
    assert(csiphy_sm8250_cphy_rate_index(-1) == -EINVAL);
    assert(csiphy_sm8250_cphy_rate_index(0) == -EINVAL);
    assert(csiphy_sm8250_cphy_rate_index(421203125) == 0);
    for (unsigned i = 0; i < ARRAY_SIZE(stock_bit_rates); i++) {
        /* Inverse of the documented per-trio bit rate = frequency * 32/7. */
        s64 limit = stock_bit_rates[i] * 7 / 32;
        assert(csiphy_sm8250_cphy_rate_index(limit) == (int)i);
        assert(csiphy_sm8250_cphy_rate_index(limit - 1) == (int)i);
        assert(csiphy_sm8250_cphy_rate_index(limit + 1) ==
               (i == 2 ? -ERANGE : (int)i + 1));
    }
    assert(csiphy_sm8250_cphy_rate_index(LLONG_MAX) == -ERANGE);
    puts("CAMSS D-PHY/C-PHY frequency and SM8250 rate boundaries passed");
}
"""
    with tempfile.TemporaryDirectory(prefix="oneplus8-cphy-check-") as tmp:
        tmp = Path(tmp)
        (tmp / "check.c").write_text(harness)
        subprocess.run(
            [
                compiler,
                "-Wall",
                "-Wextra",
                "-Werror",
                str(tmp / "check.c"),
                "-o",
                str(tmp / "check"),
            ],
            check=True,
        )
        subprocess.run([str(tmp / "check")], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--cc", default="cc")
    args = parser.parse_args()
    check(args.source, args.cc)
