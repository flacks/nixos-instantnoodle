#!/usr/bin/env python3
"""Verify the QRTR LPA is packaged only on a phone with eUICC enabled."""

from operator_flake import evaluate, parser_for

parser = parser_for(__doc__)
parser.add_argument("--enabled", required=True, metavar="CONFIG", help="Phone configured for the QRTR LPA")
parser.add_argument("--disabled", required=True, metavar="CONFIG", help="Phone without the QRTR LPA")
args = parser.parse_args()

expression = """c:
  let lpas = builtins.filter (p: (p.pname or "") == "lpac") c.environment.systemPackages;
  in {
    enabled = c.mobile.oneplus8.euicc.enable;
    count = builtins.length lpas;
    flags = if lpas == [] then [] else (builtins.head lpas).cmakeFlags;
  }"""

for host, expected in ((args.enabled, True), (args.disabled, False)):
    config = evaluate(args, host, expression)
    assert config["enabled"] == expected, host
    assert config["count"] == int(expected), host
    assert ("-DLPAC_WITH_APDU_QMI_QRTR:BOOL=TRUE" in config["flags"]) == expected, host

print("PASS: QRTR LPA staged only on the enabled phone")
