{
  runCommand,
  python3,
  android-tools,
  openssl,
  dtc,
  bootImage,
}:
runCommand "mobile-phone-boot-public-fixtures"
  {
    nativeBuildInputs = [
      python3
      android-tools
      openssl
      dtc
    ];
  }
  ''
    python3 -I ${./phone-build.py} "$out" ${bootImage} ${./android-v2.py}
  ''
