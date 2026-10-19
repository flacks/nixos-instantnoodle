{
  lib,
  python3,
  cryptsetup,
  writeShellApplication,
}:
writeShellApplication {
  name = "oneplus8-enroll-recovery-passphrase";
  runtimeInputs = [ cryptsetup ];
  text = ''
    exec ${python3}/bin/python3 -I ${./recovery-passphrase.py} "$@"
  '';
  meta = {
    description = "Add and verify an independent user-entered LUKS2 recovery password";
    platforms = lib.platforms.linux;
    mainProgram = "oneplus8-enroll-recovery-passphrase";
  };
}
