{
  lib,
  pkgs,
  writeShellScriptBin,
  writeText,
  bubblewrap,
  python3,
  coreutils,
  openssh,
  dropbear,
  iproute2,
  bash,
  mobileSource,
}:
let
  evaluate =
    settings:
    (lib.evalModules {
      specialArgs = { inherit pkgs; };
      modules = [
        {
          options = {
            assertions = lib.mkOption {
              type = lib.types.listOf lib.types.raw;
              default = [ ];
            };
            mobile.device.name = lib.mkOption { default = "ssh-test"; };
            mobile.boot.stage-1 = {
              networking.enable = lib.mkOption { default = true; };
              networking.IP = lib.mkOption { default = "127.0.0.1"; };
              tasks = lib.mkOption { default = [ ]; };
              contents = lib.mkOption { default = [ ]; };
              extraUtils = lib.mkOption { default = [ ]; };
              bootConfig = lib.mkOption { default = { }; };
            };
          };
        }
        (mobileSource + "/modules/initrd-ssh.nix")
        { mobile.boot.stage-1.ssh = settings; }
      ];
    }).config;
  valid = c: lib.all (a: a.assertion) c.assertions;
  secured = evaluate {
    enable = true;
    port = 2222;
    authorizedKeys = [ "ssh-ed25519 fixture-key-installed-at-runtime" ];
  };
  noKeys = evaluate { enable = true; };
  mixed = evaluate {
    enable = true;
    authorizedKeys = [ "fixture" ];
    allowUnauthenticated = true;
  };
  explicitDevelopment = evaluate {
    enable = true;
    allowUnauthenticated = true;
  };
  script =
    (lib.findFirst (c: c.symlink == "/stage1-sshd") null secured.mobile.boot.stage-1.contents).object;
  manifest = writeText "initrd-ssh-test-manifest.json" (
    builtins.toJSON {
      configChecks = 4;
      inherit script;
      dropbear = "${dropbear}/bin/dropbear";
      ssh = "${openssh}/bin/ssh";
      keygen = "${openssh}/bin/ssh-keygen";
    }
  );
in
assert valid secured;
assert !(valid noKeys);
assert !(valid mixed);
assert valid explicitDevelopment;
writeShellScriptBin "mobile-initrd-ssh-test" ''
  set -eu
  test "$#" = 0 || exit 2
  # Dropbear's root login calls setgroups(), forbidden in an unprivileged user
  # namespace. Keep root identity while isolating storage, processes and network.
  test "$(${coreutils}/bin/id -u)" = 0 || {
    echo "Run this isolated login test as root (setgroups is required)." >&2
    exit 2
  }
  exec ${bubblewrap}/bin/bwrap --unshare-pid --unshare-net --unshare-ipc \
    --unshare-uts --unshare-cgroup --die-with-parent \
    --cap-add CAP_NET_ADMIN --cap-add CAP_SETUID --cap-add CAP_SETGID \
    --ro-bind /nix/store /nix/store \
    --proc /proc --dev /dev --tmpfs /run --tmpfs /root --tmpfs /etc \
    --dir /bin --symlink ${bash}/bin/bash /bin/sh --dir /var \
    --symlink /run /var/run --dir /var/log \
    --setenv PATH ${
      lib.makeBinPath [
        coreutils
        openssh
        dropbear
        iproute2
        bash
      ]
    } \
    -- ${python3}/bin/python ${./test.py} ${manifest}
''
