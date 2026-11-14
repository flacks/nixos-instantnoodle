{
  buildPackages,
  kernel ? null,
  higherInputCurrent ? 1800000,
  makeWrapper,
  moduleNote ? null,
  python3,
  runCommand,
}:
assert builtins.elem higherInputCurrent [
  1800000
  3000000
];
let
  expectedNote =
    if moduleNote != null then
      moduleNote
    else
      assert kernel != null;
      runCommand "oneplus8-charger-module-note"
        {
          nativeBuildInputs = [
            buildPackages.binutils
            buildPackages.python3
            buildPackages.zstd
          ];
        }
        ''
          python3 ${./module_note.py} ${kernel}/lib/modules "$out"
        '';
in
runCommand "oneplus8-charging-policy"
  {
    nativeBuildInputs = [
      buildPackages.binutils
      buildPackages.stdenv.cc
      buildPackages.zstd
      makeWrapper
      python3
    ];
    passthru = {
      features.moduleBoundCharging = true;
      inherit expectedNote;
    };
  }
  ''
    mkdir -p "$out/bin" "$out/libexec/oneplus8-charging-policy" "$out/share/oneplus8-charging-policy" tests
    cp ${./policy.py} "$out/libexec/oneplus8-charging-policy/policy.py"
    cp ${expectedNote} "$out/share/oneplus8-charging-policy/module-note"
    test -s "$out/share/oneplus8-charging-policy/module-note"
    cp ${./policy.py} tests/policy.py
    cp ${./module_note.py} tests/module_note.py
    cp ${./test_policy.py} tests/test_policy.py
    cp ${./test_module_note.py} tests/test_module_note.py
    if ! (cd tests; python3 -W error::ResourceWarning -m unittest discover -q) > "$out/offline-verification.log" 2>&1; then
      cat "$out/offline-verification.log"
      exit 1
    fi
    makeWrapper ${python3}/bin/python3 "$out/bin/oneplus8-charging-policy" \
      --add-flags "$out/libexec/oneplus8-charging-policy/policy.py --higher-input-current ${toString higherInputCurrent} --note $out/share/oneplus8-charging-policy/module-note"
  ''
