{
  runCommand,
  callPackage,
  android-tools,
  python3,
  openssl,
  cryptsetup,
  squashfsTools,
}:

# Offline format/policy experiment only. No device access, firmware, real
# credentials, kernel build, or changes to the phone configurations.
runCommand "mobile-boot-trust-test"
  {
    nativeBuildInputs = [
      android-tools
      python3
      openssl
      cryptsetup
      squashfsTools
    ];
  }
  ''
    python3 ${./test.py} ${callPackage ./verifier.nix { }}/bin/verify "$out"
  ''
