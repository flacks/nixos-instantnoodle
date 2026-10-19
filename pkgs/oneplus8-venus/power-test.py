"""Check the compiled upstream SM8250 codec power topology and OPP votes."""

import struct
import sys
from pathlib import Path

from prepare import fdt_properties


def cells(value):
    return struct.unpack(">" + "I" * (len(value) // 4), value)


props = fdt_properties(Path(sys.argv[1]).read_bytes())
codec = "/soc@0/video-codec@aa00000"
assert props[codec, "power-domain-names"] == b"venus\0vcodec0\0mx\0mmcx\0"
domains = cells(props[codec, "power-domains"])
assert len(domains) == 8
handles = {
    cells(value)[0]: node
    for (node, name), value in props.items()
    if name == "phandle"
}
assert domains[4] == domains[6]
assert b"qcom,sm8250-rpmhpd" in props[handles[domains[4]], "compatible"]
# Generic RPMHPD IDs from dt-bindings/power/qcom,rpmhpd.h.
assert (domains[5], domains[7]) == (8, 6)
expected = {
    240000000: (128, 64),
    338000000: (128, 128),
    366000000: (192, 192),
    444000000: (192, 256),
}
observed = {}
for (node, name), value in props.items():
    if node.startswith(codec + "/opp-table/") and name == "opp-hz":
        rate = int.from_bytes(value, "big")
        assert node == codec + f"/opp-table/opp-{rate}"
        votes = cells(props[node, "required-opps"])
        observed[rate] = tuple(
            cells(props[handles[handle], "opp-level"])[0] for handle in votes
        )
assert observed == expected, observed
print("Compiled SM8250 DT has MX and MMCX votes and all four corrected codec OPPs.")
