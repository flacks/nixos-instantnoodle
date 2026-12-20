"""Narrow current-owner readiness observations; no network/profile mutation."""

import importlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import xml.etree.ElementTree as ET

import boot
import firmware
import provider
import recovery
import services

ROOT = Path("/")
QUALIFICATION = Path(os.environ.get("EMBEDDED_SDX55_VOICE_QUALIFICATION", "/run/oneplus8-voice-qualification.json"))
OWNER_UID = 0
IMSA_STATUS = "@imsaStatus@/bin/oneplus8-imsa-bound-status"
MM = "org.freedesktop.ModemManager1"
NM = "org.freedesktop.NetworkManager"
DBUS = "org.freedesktop.DBus"


def _value(argv, signature):
    data = services._json_reply(boot.read_command(argv), signature)
    boot.require(len(data) == 1, "Unexpected readiness reply arity")
    return data[0]


def _call(owner, path, interface, method, signature, *arguments, result):
    argv = [*services.BUS, "call", owner, path, interface, method]
    if signature:
        argv += [signature, *arguments]
    return _value(argv, result)


def _property(owner, path, interface, name, signature):
    # Unlike a method reply, get-property's data is the value itself, including
    # for arrays. Do not unwrap a singleton array or accept a method body here.
    text = boot.read_command([*services.BUS, "get-property", owner, path, interface, name])
    try:
        reply = json.loads(text, object_pairs_hook=recovery._unique,
                           parse_constant=recovery._finite_json)
    except (ValueError, UnicodeError) as error:
        raise boot.BootFailure("Malformed readiness property reply") from error
    boot.require(type(reply) is dict and set(reply) == {"type", "data"}
                 and reply["type"] == signature, "Unexpected readiness property schema")
    kind = {"s": str, "o": str, "i": int, "u": int, "b": bool,
            "ao": list, "a(su)": list, "aa{sv}": list}.get(signature)
    boot.require(kind is not None and type(reply["data"]) is kind,
                 "Invalid readiness property type")
    if signature in ("i", "u"):
        lower, upper = (-(1 << 31), (1 << 31) - 1) if signature == "i" else (0, (1 << 32) - 1)
        boot.require(lower <= reply["data"] <= upper, "Invalid readiness property integer")
    return reply["data"]


def _name(name):
    value = _call(DBUS, "/org/freedesktop/DBus", DBUS, "GetNameOwner", "s", name, result="s")
    boot.require(type(value) is str and bool(re.fullmatch(r":[0-9]+\.[0-9]+", value)),
                 "Invalid readiness bus owner")
    return value


def _typed(value, kind):
    boot.require(type(value) is kind, "Invalid readiness property type")
    return value


def _array(value):
    return _typed(value, list)


def _modem(flow):
    owner = _name(MM)
    pid = _call(DBUS, "/org/freedesktop/DBus", DBUS, "GetConnectionUnixProcessID", "s", owner, result="u")
    current = provider._service(flow.unit("ModemManager.service"))
    provider._usable(current)
    boot.require(type(pid) is int and pid == current.main_pid == current.exec_pid > 0,
                 "ModemManager bus and service process differ")
    paths = boot.read_command(["busctl", "--system", "--list", "--no-pager", "tree", owner]).splitlines()
    matches = []
    for path in paths:
        if not re.fullmatch(r"/org/freedesktop/ModemManager1/Modem/[0-9]+", path):
            continue
        if _property(owner, path, MM + ".Modem", "Plugin", "s") != "qcom-soc":
            continue
        ports = _array(_property(owner, path, MM + ".Modem", "Ports", "a(su)"))
        boot.require(all(type(p) is list and len(p) == 2 and type(p[0]) is str
                         and type(p[1]) is int for p in ports), "Invalid modem port schema")
        if any(p[0] == "mhi_hwip0" for p in ports):
            matches.append(path)
    if not matches:
        return None
    boot.require(len(matches) == 1, "Ambiguous embedded modem object")
    path = matches[0]
    xml = _call(owner, path, DBUS + ".Introspectable", "Introspect", "", result="s")
    boot.require(type(xml) is str and len(xml) <= 65536, "Invalid modem interface description")
    try:
        interfaces = {node.attrib["name"] for node in ET.fromstring(xml).findall("interface")}
    except (ET.ParseError, KeyError) as error:
        raise boot.BootFailure("Invalid modem interface description") from error
    if not {MM + ".Modem." + name for name in ("Messaging", "Voice", "Location", "Modem3gpp")} <= interfaces:
        return None
    state = _typed(_property(owner, path, MM + ".Modem", "State", "i"), int)
    registration = _typed(_property(owner, path, MM + ".Modem.Modem3gpp", "RegistrationState", "u"), int)
    emergency = _typed(_property(owner, path, MM + ".Modem.Voice", "EmergencyOnly", "b"), bool)
    location = _typed(_property(owner, path, MM + ".Modem.Location", "Capabilities", "u"), int)
    if state < 8 or registration not in (1, 5) or emergency or not location & 0x6:
        return None
    return owner, path, pid, current.invocation


def _data(modem):
    """Verify an NM-owned active data interface and its connected MM bearer."""
    owner = _name(NM)
    devices = _array(_call(owner, "/org/freedesktop/NetworkManager", NM, "GetDevices", "", result="ao"))
    base = ROOT / "sys/class/net/mhi_hwip0"
    controller = firmware._owner()
    physical = controller / (controller.name + "_IP_HW0")
    try:
        base_valid = base.resolve(strict=True).is_relative_to(physical)
    except FileNotFoundError:
        base_valid = False
    connected = False
    for device in devices:
        boot.require(type(device) is str and bool(re.fullmatch(
            r"/org/freedesktop/NetworkManager/Devices/[0-9]+", device)), "Invalid NM device path")
        iface = NM + ".Device"
        if _property(owner, device, iface, "DeviceType", "u") != 8:
            continue
        if _property(owner, device, iface, "State", "u") != 100:
            continue
        name = _property(owner, device, iface, "IpInterface", "s")
        boot.require(type(name) is str, "Invalid modem IP interface")
        if not base_valid or not (name == "mhi_hwip0" or re.fullmatch(r"qmapmux[0-9]+(?:\.[0-9]+)?", name)
            and (ROOT / "sys/class/net" / name / "lower_mhi_hwip0").resolve() == base.resolve()):
            continue
        active = _property(owner, device, iface, "ActiveConnection", "o")
        if not isinstance(active, str) or not re.fullmatch(
                r"/org/freedesktop/NetworkManager/ActiveConnection/[0-9]+", active):
            continue
        ai = NM + ".Connection.Active"
        if (_property(owner, active, ai, "State", "u") != 2
                or _property(owner, active, ai, "Type", "s") != "gsm"
                or device not in _array(_property(owner, active, ai, "Devices", "ao"))):
            continue
        configured = False
        for version in (4, 6):
            ip = _property(owner, active, ai, f"Ip{version}Config", "o")
            if ip != "/":
                boot.require(type(ip) is str and bool(re.fullmatch(
                    rf"/org/freedesktop/NetworkManager/IP{version}Config/[0-9]+", ip)), "Invalid IP configuration path")
                configured |= bool(_array(_property(owner, ip, NM + f".IP{version}Config", "AddressData", "aa{sv}")))
        if not configured:
            continue
        bearers = _array(_property(modem[0], modem[1], MM + ".Modem", "Bearers", "ao"))
        for bearer in bearers:
            boot.require(type(bearer) is str and bool(re.fullmatch(
                r"/org/freedesktop/ModemManager1/Bearer/[0-9]+", bearer)), "Invalid bearer path")
            if (_property(modem[0], bearer, MM + ".Bearer", "Connected", "b") is True
                    and _property(modem[0], bearer, MM + ".Bearer", "Interface", "s") == name):
                connected = True
    boot.require(_name(NM) == owner, "NetworkManager changed during data observation")
    if connected:
        return "connected"
    # Phosh persists Data Off by clearing connection.autoconnect. Observe only
    # these fields; never read credentials/APNs or reactivate a saved profile.
    profiles = []
    rows = boot.read_command(["nmcli", "-t", "-f", "UUID,TYPE", "connection", "show"])
    for row in rows.splitlines():
        uuid, separator, kind = row.partition(":")
        boot.require(separator, "Invalid NetworkManager connection listing")
        if kind != "gsm":
            continue
        boot.require(bool(re.fullmatch(r"[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}", uuid)),
                     "Invalid data profile identity")
        value = boot.read_command(["nmcli", "-g", "connection.autoconnect", "connection", "show", "uuid", uuid])
        boot.require(value in ("yes", "no"), "Unknown current data policy")
        profiles.append(value == "yes")
    return "policy-off" if profiles and not any(profiles) else None


def _ims():
    # This firmware requires binding 0 on the same client as both reads.
    # Separate unbound qmicli requests return InvalidOperation even with IMS up.
    try:
        code, output = boot.command([IMSA_STATUS, "0"], 60, capture=True, quiet_stderr=True)
    except subprocess.TimeoutExpired:
        return False
    if code:
        return False
    boot.require(type(output) is str and len(output) <= 2048, "Invalid IMS status output")
    required = {"bind", "registration", "sms-service", "voice-service"}
    fields = {}
    for line in output.splitlines():
        name, separator, value = line.partition(": ")
        boot.require(separator and name in required | {"technology", "registration-error-code"}
                     and name not in fields and value, "Incomplete or duplicate IMS status fields")
        fields[name] = value
    boot.require(required <= fields.keys() and fields["bind"] == "success (value 0)",
                 "Missing bound IMS status fields")
    return (fields["registration"] == "registered"
            and fields["sms-service"] == fields["voice-service"] == "available")


def _voice(flow):
    descriptor = os.open(QUALIFICATION, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
    with os.fdopen(descriptor, "rb") as source:
        info = os.fstat(source.fileno())
        boot.require(stat.S_ISREG(info.st_mode) and info.st_uid == OWNER_UID
                     and not info.st_mode & 0o022, "Unsafe voice qualification")
        raw = source.read(65537)
    boot.require(len(raw) <= 65536, "Oversized voice qualification")
    value = json.loads(raw, object_pairs_hook=recovery._unique, parse_constant=recovery._finite_json)
    boot.require(type(value) is dict and value.get("boot") == flow.boot_id
                 and value.get("kernel") == flow.kernel and value.get("operational_modem") is True,
                 "Voice qualification belongs to another boot or mode")
    generation = importlib.import_module("voice_generation")
    try:
        generation.require_owner(value, ROOT)
    except RuntimeError as error:
        raise boot.BootFailure("Voice generation qualification is unavailable") from error
    boot.require(value["modem"]["generation"] == flow.generation,
                 "Voice qualification belongs to another modem generation")
    audio = provider._service("oneplus8-audio-pd.service")
    boot.require(audio.main_pid > 0 and value.get("audio_pd") == {
        "pid": str(audio.main_pid), "invocation": audio.invocation}, "AudioPD owner changed")


def observe(flow):
    provider._context(flow.generation)
    modem = _modem(flow)
    if modem is None:
        return None
    data = _data(modem)
    if data is None or not _ims():
        return None
    _voice(flow)
    boot.require(_name(MM) == modem[0], "Modem owner changed before readiness")
    boot.require(_modem(flow) == modem, "Modem owner changed before readiness")
    provider._context(flow.generation)
    return dict(version=1, generation=flow.generation, data=data, sms=True,
                ims=True, voice=True, location=True)
