{ pkgs }:
let
  fragment = import ../system/mobile/oneplus8/operational-switch-check.nix;
  fixtures = pkgs.runCommand "operational-mode-fixtures" { } ''
    mkdir -p "$out"/{ready,legacy,pci-only,unknown,missing}
    printf 'Y\n' > "$out/ready/operational_recovery"
    printf 'Y\n' > "$out/ready/operational_pmic_reset"
    printf 'N\n' > "$out/legacy/operational_recovery"
    printf 'N\n' > "$out/legacy/operational_pmic_reset"
    printf 'Y\n' > "$out/pci-only/operational_recovery"
    printf 'N\n' > "$out/pci-only/operational_pmic_reset"
    printf 'unexpected\n' > "$out/unknown/operational_recovery"
    printf 'Y\n' > "$out/unknown/operational_pmic_reset"
  '';
  names = [
    "ready"
    "legacy"
    "pci-only"
    "unknown"
    "missing"
  ];
  scripts = pkgs.lib.genAttrs names (
    name:
    pkgs.writeText "operational-check-${name}.sh" (fragment {
      inherit (pkgs) lib;
      parameters = "${fixtures}/${name}";
    })
  );
  manifest = pkgs.writeText "operational-switch-fixtures.json" (builtins.toJSON scripts);
in
{
  operational-switch-check =
    pkgs.runCommand "operational-switch-check"
      {
        nativeBuildInputs = [
          pkgs.python3
          pkgs.bash
        ];
      }
      ''
        python3 -B ${./operational-switch-check.py} ${manifest} ${fixtures}
        touch "$out"
      '';
}
