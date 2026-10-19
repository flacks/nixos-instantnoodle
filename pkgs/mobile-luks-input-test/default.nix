{
  lib,
  runCommand,
  writeShellScriptBin,
  fetchurl,
  mruby,
  mobile-nixos,
  python3,
  cryptsetup,
  coreutils,
  mobileSource,
}:
let
  # The same shellwords source used by Mobile NixOS boot/init/default.nix.
  shellwords = fetchurl {
    name = "shellwords.rb";
    url = "https://raw.githubusercontent.com/ruby/ruby/37457117c941b700b150d76879318c429599d83f/lib/shellwords.rb";
    sha256 = "197g7qvrrijmajixa2h9c4jw26l36y8ig6qjb5d43qg4qykhqfcx";
  };
  applet = runCommand "mobile-luks-input-test-bytecode" { nativeBuildInputs = [ mruby ]; } ''
    mkdir -p $out
    # Keep the provider cases in the same lexical scope as the result handler.
    ${python3}/bin/python3 - <<'PY'
    from pathlib import Path
    text = Path('${./test.rb}').read_text()
    assert text.count('__PROVIDER_TEST__') == 1
    Path('cases.rb').write_text(text.replace('__PROVIDER_TEST__', Path('${./provider.rb}').read_text()))
    PY
    cat ${shellwords} ${./prelude.rb} \
      ${mobileSource}/boot/init/lib/system.rb \
      ${mobileSource}/boot/init/lib/progress.rb \
      ${mobileSource}/boot/init/tasks/luks.rb cases.rb > test.rb
    mrbc -g -o $out/test.mrb test.rb
    mrbc -g -o $out/splash.mrb ${mobileSource}/boot/splash/main.rb
  '';
in
writeShellScriptBin "mobile-luks-input-test" ''
  set -eu
  test "$#" = 0 || exit 2
  export PATH=${
    lib.makeBinPath [
      cryptsetup
      coreutils
      python3
    ]
  }
  ulimit -c 0
  exec ${python3}/bin/python3 -I ${./test.py} \
    ${mobile-nixos.stage-1.script-loader}/bin/loader ${applet}/test.mrb \
    ${applet}/splash.mrb ${./reader.py} ${./provider.py}
''
