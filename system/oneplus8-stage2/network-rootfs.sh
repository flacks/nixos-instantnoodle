#!/bin/sh
set -eu
exec </dev/tty1 >/dev/tty1 2>&1

server=http://172.16.42.2:8088
image=/run/rootfs.img
checksum=/run/rootfs.sha256
label=@ROOTFS_LABEL@

netif=
for candidate in rndis0 usb0 eth0; do
  if test -e "/sys/class/net/$candidate"; then
    netif=$candidate
    break
  fi
done
if test -z "$netif"; then
  echo "No USB network interface appeared" >&2
  exit 1
fi
ip link set "$netif" up
ip addr add 172.16.42.1/24 dev "$netif" 2>/dev/null || true

# Mobile NixOS sizes the stage-1 /run tmpfs at roughly one quarter of RAM.
# The Phosh squashfs is larger than that default, while the phone has
# enough physical RAM for a larger sparse tmpfs quota. Raising the limit does
# not reserve memory; it only permits the checksum-verified image to finish.
mount -o remount,size=4G /run
rm -f "$image" "$checksum"

echo "Fetching write-free stage-2 rootfs from the USB host..."
wget -O "$image" "$server/rootfs.img"
wget -O "$checksum" "$server/rootfs.sha256"
(
  cd /run
  sha256sum -c "$(basename "$checksum")"
)

loop=$(losetup -f)
losetup -r "$loop" "$image"
echo "Rootfs loop device: $loop"
if ! blkid "$loop" | grep -q 'TYPE="squashfs"'; then
  echo "Downloaded rootfs is not squashfs" >&2
  exit 1
fi

# The generated artifact is a raw squashfs. A normal installation writes it
# into a GPT partition carrying the configured label; create the equivalent ephemeral
# lookup path without writing any phone storage.
mkdir -p /dev/disk/by-partlabel
ln -sf "$loop" "/dev/disk/by-partlabel/$label"
echo "Network rootfs ready: /dev/disk/by-partlabel/$label -> $loop"
