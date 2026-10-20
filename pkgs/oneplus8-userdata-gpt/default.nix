{ pkgs, policies }:
let
  lib = pkgs.lib;
  fields = [
    "backupSha256"
    "diskGuid"
    "linuxGuid"
    "primarySha256"
    "userdataGiB"
    "userdataGuid"
  ];
  matches = pattern: value: builtins.isString value && builtins.match pattern value != null;
  uuid = matches "[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}";
  digest = matches "[0-9a-f]{64}";
  valid =
    name: policy:
    matches "[a-z][a-z0-9-]{0,23}" name
    && builtins.isAttrs policy
    && builtins.attrNames policy == fields
    && builtins.isInt policy.userdataGiB
    && builtins.elem policy.userdataGiB [
      16
      32
    ]
    && lib.all uuid [
      policy.userdataGuid
      policy.linuxGuid
      policy.diskGuid
    ]
    && policy.userdataGuid != policy.linuxGuid
    && lib.all digest [
      policy.primarySha256
      policy.backupSha256
    ];
  grouped =
    value:
    let
      text = toString value;
      length = builtins.stringLength text;
      split = length - 3;
    in
    if length <= 3 then
      text
    else
      grouped (builtins.substring 0 split text) + "_" + builtins.substring split 3 text;
  render =
    hostName: policy:
    let
      userdataSectors = policy.userdataGiB * 262144;
      userdataEnd = 4150184 + userdataSectors - 1;
      linuxStart = builtins.div (userdataEnd + 256) 256 * 256;
      source = pkgs.replaceVars ./builder.py.in {
        inherit hostName;
        inherit (policy)
          userdataGuid
          linuxGuid
          diskGuid
          primarySha256
          backupSha256
          ;
        userdataGiB = toString policy.userdataGiB;
        userdataEnd = grouped userdataEnd;
        linuxStart = grouped linuxStart;
        userdataSectors = grouped userdataSectors;
        displayName = lib.toUpper (builtins.substring 0 1 hostName) + builtins.substring 1 (-1) hostName;
        upperName = lib.toUpper hostName;
      };
      name = "${hostName}-build-userdata-${toString policy.userdataGiB}g-gpt";
    in
    ''
      install -m0555 ${source} "$out/${name}"
    '';
in
assert lib.assertMsg (
  builtins.isAttrs policies
  && policies != { }
  && lib.all (name: valid name policies.${name}) (builtins.attrNames policies)
) "GPT builders require explicit valid capture identities and a historical 16/32 GiB policy";
pkgs.runCommand "oneplus8-userdata-gpt-builders" { nativeBuildInputs = [ pkgs.python3 ]; } ''
  mkdir "$out"
  ${lib.concatStrings (lib.mapAttrsToList render policies)}
  python3 - "$out" <<'PY'
  import ast
  import pathlib
  import sys
  for path in pathlib.Path(sys.argv[1]).iterdir():
      ast.parse(path.read_text(), filename=str(path))
  PY
''
