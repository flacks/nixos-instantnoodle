"""Configure only an unconfigured OnePlus 8 QCA6390 controller's missing address."""
import hashlib
from pathlib import Path
import re
import socket
import struct
import sys
import time


def local_address(machine_id):
    if not re.fullmatch(r"[0-9a-f]{32}", machine_id) or int(machine_id, 16) == 0:
        raise ValueError("A valid persistent machine ID is required")
    address = bytearray(hashlib.sha256(
        b"mobile-nixos/oneplus8/bluetooth\0" + bytes.fromhex(machine_id)
    ).digest()[:6])
    address[0] = (address[0] & 0xFC) | 0x02
    return bytes(address)


def command(sock, opcode, index, payload=b""):
    packet = struct.pack("<HHH", opcode, index, len(payload)) + payload
    # hci_mgmt_cmd() returns zero when it queues an early CMD_STATUS rejection
    # (including READ_INFO for an unconfigured index). Consume that status.
    if sock.send(packet) not in (0, len(packet)):
        raise RuntimeError("Short management command write")
    deadline = time.monotonic() + 5
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("Bluetooth management command timed out")
        sock.settimeout(remaining)
        packet = sock.recv(65541)
        if len(packet) < 6:
            raise RuntimeError("Truncated management header")
        event, response_index, size = struct.unpack_from("<HHH", packet)
        if len(packet) != 6 + size:
            raise RuntimeError("Invalid management response length")
        if event not in (1, 2) or response_index != index:
            continue
        if size < 3:
            raise RuntimeError("Truncated management command result")
        # CMD_COMPLETE and CMD_STATUS both start with opcode u16, status u8.
        response_opcode, status = struct.unpack_from("<HB", packet, 6)
        if response_opcode == opcode:
            return status, packet[9:]


def configure(sock, index, machine_id):
    status, info = command(sock, 0x0004, index)  # READ_INFO
    if status == 0:
        if len(info) < 6 or info[:6] in (b"\0" * 6, b"\xff" * 6):
            raise RuntimeError("Configured controller has an invalid address")
        print("Bluetooth controller already configured; preserving its address")
        return False
    if status != 0x11:  # INVALID_INDEX is expected for an unconfigured controller.
        raise RuntimeError(f"READ_INFO failed: {status:#x}")
    status, info = command(sock, 0x0037, index)  # READ_CONFIG_INFO
    if status or len(info) != 10:
        raise RuntimeError("Cannot read controller configuration requirements")
    manufacturer, supported, missing = struct.unpack("<HII", info)
    if manufacturer != 29 or not supported & 2 or missing != 2:
        raise RuntimeError("Controller requires more than a public address")
    address = local_address(machine_id)
    status, options = command(sock, 0x0039, index, address[::-1])  # SET_PUBLIC_ADDRESS
    if status or len(options) != 4 or struct.unpack("<I", options)[0] != 0:
        raise RuntimeError("Controller rejected address configuration")
    # Reconfiguration removes/re-adds the index asynchronously. Check the actual
    # address through READ_INFO rather than trusting command completion alone.
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        status, info = command(sock, 0x0004, index)
        if status == 0:
            if len(info) < 6 or info[:6] != address[::-1]:
                raise RuntimeError("Controller address readback differs")
            print("Configured Bluetooth with the device-local stable address")
            return True
        if status != 0x11:
            raise RuntimeError(f"Address readback failed: {status:#x}")
        time.sleep(0.2)
    raise TimeoutError("Controller did not finish address configuration")


def main():
    compatible = Path("/proc/device-tree/compatible").read_bytes().split(b"\0")
    if b"oneplus,instantnoodle" not in compatible or b"qcom,sm8250" not in compatible:
        raise RuntimeError("This service is limited to OnePlus 8 / SM8250")
    controllers = []
    for path in Path("/sys/class/bluetooth").glob("hci*"):
        prop = path / "device/of_node/compatible"
        if prop.exists() and b"qcom,qca6390-bt" in prop.read_bytes().split(b"\0"):
            if not re.fullmatch(r"hci[0-9]+", path.name):
                raise RuntimeError("Invalid controller index")
            controllers.append(int(path.name[3:]))
    if len(controllers) != 1:
        raise RuntimeError("Expected exactly one QCA6390 UART controller")
    machine_id = Path("/etc/machine-id").read_text().strip()
    with socket.socket(socket.AF_BLUETOOTH, socket.SOCK_RAW, socket.BTPROTO_HCI) as sock:
        sock.bind((0xFFFF, 3))  # HCI_DEV_NONE, HCI_CHANNEL_CONTROL
        configure(sock, controllers[0], machine_id)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError) as error:
        print(f"Bluetooth address setup failed: {error}", file=sys.stderr)
        sys.exit(1)
