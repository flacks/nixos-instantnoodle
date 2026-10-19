# Manual diagnostic only. USB host restores the normal boot partition before
# releasing the gate. No normal-root fallback, secret release or enrollment.
{
  nixpkgsSource,
  mobileSource,
  recoveryBootHash,
  recoveryBootDevice,
  recoveryBootBytes,
  recoverySystem,
  avbPublicKey ? null,
}:
{
  config,
  pkgs,
  lib,
  ...
}:
let
  fixture = pkgs.callPackage ../../pkgs/mobile-nixos-root-fixture/physical.nix {
    inherit nixpkgsSource;
    # Use the firewall policy of the system supplying the actual phone kernel.
    checkReversePath = config.networking.firewall.checkReversePath;
  };
  executable = pkgs.callPackage ../../pkgs/mobile-boot-trust-test/exec.nix {
    inherit mobileSource;
  };
  verifier = pkgs.callPackage ../../pkgs/mobile-boot-trust-test/verifier.nix {
    largeStage2 = true;
    phoneSizedBoot = true;
    sealedHandoff = true;
  };
  policy =
    pkgs.runCommand "mobile-physical-root-policy.json"
      {
        nativeBuildInputs = [ pkgs.python3 ];
        # No root closure belongs in the 96 MiB phone boot image. The build-time
        # dependency supplies the digest; split paths avoid runtime Nix references.
        allowedReferences = [ ];
        inherit recoveryBootHash recoveryBootDevice recoverySystem;
        recoveryBootBytes = toString recoveryBootBytes;
        rootImage = fixture.image;
      }
      ''
        python3 - <<'PY' > "$out"
        import json, os
        from pathlib import Path
        image = os.environ['rootImage']
        p = json.loads((Path(image) / 'manifest.json').read_text())
        parts = lambda s: [s[i:i + 16] for i in range(0, len(s), 16)]
        p['generation'] = parts(p['generation'])
        p['image'] = parts(image + '/root.img')
        p['recovery_system'] = parts(os.environ['recoverySystem'])
        p['recovery_hash'] = os.environ['recoveryBootHash']
        p['recovery_device'] = os.environ['recoveryBootDevice']
        p['recovery_bytes'] = int(os.environ['recoveryBootBytes'])
        ${lib.optionalString (avbPublicKey != null) ''
          # In this mode, no unsigned digest/generation can select a root.
          for field in ('generation', 'root_hash', 'data_blocks', 'data_bytes', 'root_digest_source'):
              del p[field]
          p['avb'] = True
          p['rollback_floor'] = 42  # Diagnostic model, not secure storage.
        ''}
        print(json.dumps(p))
        PY
      '';
  task = pkgs.runCommand "mobile-physical-root-task" { } ''
    mkdir -p $out
    cat ${../../pkgs/mobile-boot-trust-test/selection.rb} \
        ${./physical-root-fixture.rb} > $out/task.rb
  '';
in
{
  assertions = [
    {
      assertion = config.mobile.adbd.enable;
      message = "The physical-root diagnostic requires stage-1 USB recovery.";
    }
  ];
  # Physical rejection recovery needs a reset that bypasses panic callbacks.
  # Leave keyboard-triggered SysRq disabled; privileged procfs remains usable.
  mobile.kernel.structuredConfig = [
    (helpers: {
      MAGIC_SYSRQ = helpers.yes;
      MAGIC_SYSRQ_DEFAULT_ENABLE = helpers.freeform "0x0";
    })
  ];
  mobile.boot.stage-1 = {
    extraUtils = lib.mkAfter (
      [
        { package = executable.proof; }
        {
          package = pkgs.cryptsetup;
          binaries = [ "veritysetup" ];
        }
        {
          package = lib.getBin pkgs.lvm2;
          binaries = [ "dmsetup" ];
        }
        {
          package = pkgs.util-linux;
          binaries = [
            "losetup"
            "blockdev"
            "findmnt"
          ];
        }
        { package = fixture.cleanSwitchRoot; }
      ]
      ++ lib.optional (avbPublicKey != null) { package = verifier; }
    );
    contents = [
      {
        object = policy;
        symlink = "/etc/mobile-physical-root-policy.json";
      }
      {
        object = "${config.mobile.outputs.extraUtils}/bin/busybox";
        symlink = "/mobile-physical-busybox";
      }
    ]
    ++ lib.optional (avbPublicKey != null) {
      object = avbPublicKey;
      symlink = "/etc/mobile-physical-owner.avbpubkey";
    };
    tasks = [ task ];
  };
  system.build.mobilePhysicalRootFixture = fixture.image;
  system.build.mobilePhysicalRootPolicy = policy;
}
