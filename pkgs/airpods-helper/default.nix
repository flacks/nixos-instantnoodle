{
  dbus,
  fetchFromGitHub,
  lib,
  libcap,
  pipewire,
  pkg-config,
  rustPlatform,
  systemd,
}:

rustPlatform.buildRustPackage (finalAttrs: {
  pname = "airpods-helper";
  version = "0.3.0-rc.1";

  src = fetchFromGitHub {
    owner = "superninjv";
    repo = "airpods-helper";
    tag = "v${finalAttrs.version}";
    hash = "sha256-Zb+CYX7TXQ3shrn3rr4eXu+VtXg5HAvS+0wrTo1lxLg=";
  };

  cargoHash = "sha256-Tcf0P/aT3C3pQXSp7DSsqGZGZlGzaazfX5FQchqu22c=";

  patches = [ ./passive-monitor.patch ];

  nativeBuildInputs = [
    pkg-config
    dbus
  ];
  buildInputs = [ dbus ];

  postPatch = ''
    mkdir -p daemon/tests
    cp ${./test-monitor.rs} daemon/tests/monitor.rs
    substituteInPlace daemon/src/eq.rs \
      --replace-fail '/usr/share/airpods-helper/eq-presets' \
                     "$out/share/airpods-helper/eq-presets" \
      --replace-fail 'Command::new("pw-cli")' \
                     'Command::new("${lib.getExe' pipewire "pw-cli"}")'

    substituteInPlace cli/src/main.rs \
      --replace-fail 'let candidates = [' 'let candidates = [
        Some("/run/wrappers/bin/airpods-daemon".to_string()),' \
      --replace-fail 'SysCommand::new("getcap")' \
                     'SysCommand::new("${lib.getExe' libcap "getcap"}")' \
      --replace-fail 'SysCommand::new("pw-cli")' \
                     'SysCommand::new("${lib.getExe' pipewire "pw-cli"}")' \
      --replace-fail 'SysCommand::new("systemctl")' \
                     'SysCommand::new("${lib.getExe' systemd "systemctl"}")'
  '';

  cargoBuildFlags = [ "--workspace" ];
  cargoTestFlags = [ "--workspace" ];

  preCheck = ''
    dbus-daemon --config-file=${dbus}/share/dbus-1/session.conf \
      --fork --print-address=1 --print-pid=1 > monitor-test-bus
    export DBUS_SYSTEM_BUS_ADDRESS="$(head -n1 monitor-test-bus)"
    export AIRPODS_MONITOR_TEST_BUS=1
  '';
  postCheck = ''
    kill "$(tail -n1 monitor-test-bus)"
  '';

  postInstall = ''
    install -Dm644 config.example.toml \
      "$out/share/doc/airpods-helper/config.example.toml"
    install -Dm644 eq-presets/*.toml \
      -t "$out/share/airpods-helper/eq-presets"
  '';

  meta = {
    description = "AirPods control daemon and D-Bus API for Linux";
    homepage = "https://github.com/superninjv/airpods-helper";
    license = lib.licenses.mit;
    mainProgram = "airpods-cli";
    platforms = lib.platforms.linux;
  };
})
