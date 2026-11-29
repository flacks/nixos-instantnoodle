{ config, lib, ... }:

{
  mobile.oneplus8 = {
    networkRootfs.enable = lib.mkForce false;
    rootfs.useSquashfs = lib.mkForce false;
    volatileState.enable = lib.mkForce false;
  };

  # The physical ext4 partition already spans its complete reviewed GPT extent.
  boot.growPartition = lib.mkForce false;

  # Without swap, cold application pages and pinned graphics buffers leave
  # little reclaimable memory at the desktop watermark. Rotation then evicts
  # active program code, stalling audio and the compositor on repeated reads.
  # Compress cold pages in RAM; never spill private memory onto UFS storage.
  zramSwap = {
    enable = true;
    algorithm = "lz4";
    memoryMax = 2 * 1024 * 1024 * 1024;
    priority = 100;
  };

  # Buffered store scans previously correlated with cold shutdowns near 5 GiB
  # of cache. Preserve the combined 4 GiB Nix/user high-watermark budget while
  # giving the interactive desktop more room before direct reclaim throttles
  # both Phosh and SSH sessions. The hardware shutdown mechanism is unproven.
  systemd.slices."${config.networking.hostName}-nix-workload" = {
    description = "Memory-bounded phone Nix workloads";
    sliceConfig = {
      MemoryAccounting = true;
      MemoryHigh = "1536M";
      MemoryMax = "6G";
    };
  };

  # SSH and graphical sessions share user.slice. Running Firefox reached the
  # 2 GiB high watermark, causing page-cache thrashing that stalled both
  # Phosh and SSH despite ample free RAM. Moving 512 MiB from Nix to the desktop
  # cleared the stalls without restarting applications; retain the hard caps.
  systemd.slices.user.sliceConfig = {
    MemoryAccounting = true;
    MemoryHigh = "2560M";
    MemoryMax = "3G";
  };

  # Root-owned transient services default to system.slice. Keep that ordinary
  # operator path bounded too. The canary contract forbids explicitly selecting
  # -.slice or overriding MemoryHigh/MemoryMax; unrestricted root can always
  # bypass local resource policy and is outside this cooperative trust boundary.
  systemd.slices.system.sliceConfig = {
    MemoryAccounting = true;
    MemoryHigh = "512M";
    MemoryMax = "2G";
  };

  # Containers and capsules use sibling top-level slices rather than
  # system.slice. They are not intended phone workloads, but bound their
  # ordinary defaults so they cannot bypass the aggregate canary budget.
  systemd.slices.machine.sliceConfig = {
    MemoryAccounting = true;
    MemoryHigh = "128M";
    MemoryMax = "1G";
  };
  systemd.slices.capsule.sliceConfig = {
    MemoryAccounting = true;
    MemoryHigh = "128M";
    MemoryMax = "1G";
  };

  systemd.services = {
    adbd = lib.mkIf config.mobile.adbd.enable {
      serviceConfig.Slice = "${config.networking.hostName}-nix-workload.slice";
    };
    nix-daemon.serviceConfig.Slice = "${config.networking.hostName}-nix-workload.slice";
    sshd.serviceConfig.Slice = "${config.networking.hostName}-nix-workload.slice";
  };
}
