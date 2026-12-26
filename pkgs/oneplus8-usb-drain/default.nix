{
  makeWrapper,
  python3,
  runCommand,
  systemd,
}:
runCommand "oneplus8-usb-drain"
  {
    nativeBuildInputs = [
      makeWrapper
      python3
    ];
  }
  ''
    cp ${./monitor.py} monitor.py
    cp ${./test_monitor.py} test_monitor.py
    python3 -B -m unittest -q
    install -Dm444 monitor.py "$out/libexec/monitor.py"
    makeWrapper ${python3}/bin/python3 "$out/bin/oneplus8-usb-drain" \
      --add-flags "-I -B $out/libexec/monitor.py" \
      --set PATH "${systemd}/bin"
  ''
