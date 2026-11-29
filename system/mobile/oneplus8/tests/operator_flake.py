"""Select operator configurations by their flake output names for integration tests."""

import argparse
import json
import subprocess


def parser_for(description):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--flake", default=".", help="Operator flake exporting nixosConfigurations (default: current directory)")
    parser.add_argument("--override-input", nargs=2, action="append", default=[], metavar=("INPUT", "REF"))
    return parser


def evaluate(args, name, expression, *, system=False, extra_flags=()):
    # An output name is data, including dots, spaces and Nix interpolation syntax.
    key = json.dumps(name, ensure_ascii=False).replace("${", r"\${")
    selected = f"(builtins.getAttr {key} systems)"
    if not system:
        selected += ".config"
    command = ["nix", "eval", "--json", "--no-write-lock-file", *extra_flags]
    for input_name, ref in args.override_input:
        command.extend(["--override-input", input_name, ref])
    command.extend([f"{args.flake}#nixosConfigurations", "--apply", f"systems: ({expression}) {selected}"])
    return json.loads(subprocess.check_output(command, text=True))
