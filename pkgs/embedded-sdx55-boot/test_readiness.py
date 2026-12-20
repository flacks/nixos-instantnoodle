"""Specific current-owner properties, real voice-generation code and IMS fields."""

import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

import boot
import coordinator
import readiness
import recovery
import test_services as fixture
from test_kernel_control import raw

# Match the package's postPatch dependency installation for source-tree tests.
if "voice_generation" not in sys.modules:
    path = Path(__file__).with_name("voice_generation.py")
    if not path.exists(): path = Path(__file__).parent.parent / "oneplus8-voice-runtime/generation.py"
    spec = importlib.util.spec_from_file_location("voice_generation", path)
    module = importlib.util.module_from_spec(spec)
    sys.modules["voice_generation"] = module
    spec.loader.exec_module(module)


class PropertyWireTests(unittest.TestCase):
    def property(self, signature, text):
        with patch.object(boot, "read_command", return_value=text) as read:
            value = readiness._property(":1.20", "/modem", "modem.Interface", "Property", signature)
        self.assertEqual(read.call_args.args[0], [*readiness.services.BUS, "get-property",
                         ":1.20", "/modem", "modem.Interface", "Property"])
        return value

    def test_actual_busctl_property_shapes_preserve_scalars_and_arrays(self):
        # busctl get-property returns the property's value; call returns a body
        # array. These shapes were captured on the booted target, without IDs.
        for signature, value in (("s", "qcom-soc"), ("i", 11), ("u", 1),
                ("b", False), ("o", "/modem"), ("ao", []),
                ("ao", ["/modem/1", "/modem/2"]),
                ("a(su)", [["mhi_hwip0", 2], ["3", 6]]),
                ("aa{sv}", [{"prefix": {"type": "u", "data": 24}}])):
            with self.subTest(signature=signature, value=value):
                self.assertEqual(self.property(signature, json.dumps(
                    {"type": signature, "data": value})), value)

    def test_malformed_or_mismatched_property_envelopes_are_rejected(self):
        for text in ('', 'null', '[]', '{"type":"s"}',
                '{"type":"s","data":"ok","extra":0}',
                '{"type":"u","data":1}',
                '{"type":"s","type":"s","data":"ok"}',
                '{"type":"s","data":NaN}',
                '{"type":"s","data":"first","data":"second"}'):
            with self.subTest(text=text), self.assertRaises(boot.BootFailure):
                self.property("s", text)

    def test_wrong_property_value_types_are_rejected(self):
        for signature, value in (("s", ["qcom-soc"]), ("s", None),
                ("o", ["/modem"]), ("b", 0), ("b", [False]),
                ("i", True), ("u", False), ("i", "11"),
                ("i", -(1 << 31) - 1), ("i", 1 << 31),
                ("u", -1), ("u", 1 << 32),
                ("ao", "/modem"), ("a(su)", {}), ("aa{sv}", {})):
            with self.subTest(signature=signature, value=value), self.assertRaises(boot.BootFailure):
                self.property(signature, json.dumps({"type": signature, "data": value}))

    def test_method_reply_body_contract_stays_separate(self):
        with patch.object(boot, "read_command", return_value='{"type":"s","data":[":1.20"]}'):
            self.assertEqual(readiness._name(readiness.MM), ":1.20")
        for data in (":1.20", [], [":1.20", ":1.21"]):
            with self.subTest(data=data), patch.object(boot, "read_command", return_value=json.dumps(
                    {"type": "s", "data": data})), self.assertRaises(boot.BootFailure):
                readiness._name(readiness.MM)


class ImsStatusTests(unittest.TestCase):
    STATUS = ("bind: success (value 0)\nregistration: registered\ntechnology: wwan\n"
              "sms-service: available\nvoice-service: available\n")

    def status(self, text=STATUS, code=0):
        with patch.object(boot, "command", return_value=(code, text)) as command:
            ready = readiness._ims()
        self.assertEqual(command.call_count, 1)
        self.assertEqual(command.call_args.args[0], [readiness.IMSA_STATUS, "0"])
        self.assertTrue(command.call_args.kwargs["capture"])
        self.assertTrue(command.call_args.kwargs["quiet_stderr"])
        return ready

    def test_ims_timeout_is_not_registration(self):
        with patch.object(boot, "command", side_effect=subprocess.TimeoutExpired("status", 60)) as run:
            self.assertFalse(readiness._ims())
            self.assertEqual(run.call_count, 1)
        self.assertTrue(self.status())

    def test_one_bound_client_supplies_both_registration_and_services(self):
        self.assertTrue(self.status())
        self.assertTrue(self.status(self.STATUS + "registration-error-code: 0\n"))

    def test_unavailable_registration_or_service_is_not_ready(self):
        for old, new in (("registration: registered", "registration: not-registered"),
                         ("sms-service: available", "sms-service: unavailable"),
                         ("voice-service: available", "voice-service: unavailable")):
            with self.subTest(old=old):
                self.assertFalse(self.status(self.STATUS.replace(old, new)))
        self.assertFalse(self.status(code=1))

    def test_wrong_binding_missing_duplicate_and_unknown_status_are_rejected(self):
        for text in ("", self.STATUS.replace("(value 0)", "(value 1)"),
                     self.STATUS.replace("voice-service: available\n", ""),
                     self.STATUS + "voice-service: available\n",
                     self.STATUS + "release: error-domain=unknown code=1\n",
                     self.STATUS + "unrecognized status\n"):
            with self.subTest(text=text), self.assertRaises(boot.BootFailure):
                self.status(text)


class ReadinessTests(unittest.TestCase):
    def setUp(self):
        fixture.ServiceTests.setUp(self)
        self.status_path.write_bytes(raw(self.ready))
        self.flow = coordinator.Flow(1, *recovery._identity(), 1, "a" * 32, 0, "", "qualify",
                                     len(coordinator.START_ORDER), self.now_us * 1000 + 180_000_000_000, 0, 0)
        self.mm = "/org/freedesktop/ModemManager1/Modem/0"
        self.device = "/org/freedesktop/NetworkManager/Devices/1"
        self.active = "/org/freedesktop/NetworkManager/ActiveConnection/1"
        self.ip = "/org/freedesktop/NetworkManager/IP4Config/1"
        self.bearer = "/org/freedesktop/ModemManager1/Bearer/1"
        self.commands, self.name_reads, self.changed_owner = [], 0, False
        self.mm_pid, self.auto, self.ims_voice, self.interfaces = 42, "yes", "available", True
        self.properties = {
            (":1.20", self.mm, "Plugin"): "qcom-soc",
            (":1.20", self.mm, "Ports"): [["mhi_hwip0", 2], ["3", 6]],
            (":1.20", self.mm, "State"): 11,
            (":1.20", self.mm, "RegistrationState"): 1,
            (":1.20", self.mm, "EmergencyOnly"): False,
            (":1.20", self.mm, "Capabilities"): 4,
            (":1.20", self.mm, "Bearers"): [self.bearer],
            (":1.20", self.bearer, "Connected"): True,
            (":1.20", self.bearer, "Interface"): "qmapmux0.0",
            (":1.21", self.device, "DeviceType"): 8,
            (":1.21", self.device, "State"): 100,
            (":1.21", self.device, "IpInterface"): "qmapmux0.0",
            (":1.21", self.device, "ActiveConnection"): self.active,
            (":1.21", self.active, "State"): 2,
            (":1.21", self.active, "Type"): "gsm",
            (":1.21", self.active, "Devices"): [self.device],
            (":1.21", self.active, "Ip4Config"): self.ip,
            (":1.21", self.active, "Ip6Config"): "/",
            (":1.21", self.ip, "AddressData"): [{"address": "192.0.2.2", "prefix": 24}],
        }
        sysfs = self.root / "sys/bus/pci/devices"
        sysfs.mkdir(parents=True)
        (sysfs / "0002:01:00.0").symlink_to(self.pci)
        publication = self.root / "sys/module/oneplus8_voice_mailbox/parameters/publication"
        publication.parent.mkdir(parents=True)
        publication.write_text(json.dumps(dict(version=1, generation_bound=True,
            attempt_generation=1, generation=1, sequence=1, result=0, submitted=True,
            invalidated=False, permanent_fault=False)))
        net = self.root / "sys/class/net"
        net.mkdir(parents=True)
        actual = self.controller / "mhi0_IP_HW0/net/mhi_hwip0"
        actual.mkdir(parents=True)
        (net / "mhi_hwip0").symlink_to(actual)
        (net / "qmapmux0.0").mkdir()
        (net / "qmapmux0.0/lower_mhi_hwip0").symlink_to(net / "mhi_hwip0")
        self.qualification = self.root / "voice.json"
        self.config = dict(boot=self.flow.boot_id, kernel=self.flow.kernel, operational_modem=True,
            modem=dict(version=1, generation=1, mailbox_sequence=1),
            audio_pd=dict(pid="43", invocation="c" * 32))
        self.qualification.write_text(json.dumps(self.config))
        self.qualification.chmod(0o600)
        for module, name, value in ((readiness, "ROOT", self.root),
                (readiness, "QUALIFICATION", self.qualification),
                (readiness, "OWNER_UID", os.getuid())):
            stub = patch.object(module, name, value);stub.start();self.addCleanup(stub.stop)

    def read_command(self, argv):
        self.commands.append(list(argv))
        if argv[0] == "nmcli":
            if "UUID,TYPE" in argv: return "11111111-1111-1111-1111-111111111111:gsm"
            self.assertIn("connection.autoconnect", argv)
            return self.auto
        if argv[0] == "systemctl":
            audio = argv[2] == "oneplus8-audio-pd.service"
            state = dict(self.service, InvocationID=("c" if audio else "b") * 32,
                MainPID="43" if audio else "42", ExecMainPID="43" if audio else "42",
                ActiveState="active", SubState="running", ExecMainStartTimestampMonotonic="1000",
                ControlGroup="/system.slice/" + argv[2])
            return "\n".join(k + "=" + v for k,v in state.items())
        if "tree" in argv: return self.mm
        def reply(kind, value): return json.dumps({"type": kind, "data": [value]})
        if "get-property" in argv:
            index = argv.index("get-property")
            owner, path, interface, name = argv[index+1:]
            value = self.properties[(owner, path, name)]
            signatures = {"Plugin":"s","Ports":"a(su)","State":"i" if owner==":1.20" else "u",
                "RegistrationState":"u","EmergencyOnly":"b","Capabilities":"u","Bearers":"ao",
                "Connected":"b","Interface":"s","DeviceType":"u","IpInterface":"s",
                "ActiveConnection":"o","Type":"s","Devices":"ao","Ip4Config":"o","Ip6Config":"o",
                "AddressData":"aa{sv}"}
            return json.dumps({"type": signatures[name], "data": value})
        if "GetNameOwner" in argv:
            if argv[-1] == readiness.MM:
                self.name_reads += 1
                return reply("s", ":1.99" if self.changed_owner and self.name_reads > 1 else ":1.20")
            return reply("s", ":1.21")
        if "GetConnectionUnixProcessID" in argv: return reply("u", self.mm_pid)
        if "Introspect" in argv:
            names = ("Messaging", "Voice", "Location", "Modem3gpp") if self.interfaces else ("Voice",)
            return reply("s", "<node>"+"".join('<interface name="'+readiness.MM+'.Modem.'+n+'"/>' for n in names)+"</node>")
        if "GetDevices" in argv: return reply("ao", [self.device])
        self.fail("Unexpected broad or mutating observation: " + repr(argv))

    def command(self, argv, timeout, capture=False, pass_fds=(), quiet_stderr=False):
        self.commands.append(list(argv))
        self.assertEqual(argv, [readiness.IMSA_STATUS, "0"])
        self.assertTrue(quiet_stderr)
        return 0, ImsStatusTests.STATUS.replace("voice-service: available",
                                              "voice-service: " + self.ims_voice)

    def test_current_data_ims_voice_and_location_are_all_required(self):
        self.assertEqual(readiness.observe(self.flow), dict(version=1, generation=1,
            data="connected", sms=True, ims=True, voice=True, location=True))
        self.assertFalse(any("GetAll" in c or "GetManagedObjects" in c for c in self.commands))

    def test_live_ims_cannot_mask_a_missing_nm_owned_data_connection(self):
        self.properties[(":1.21", self.device, "State")] = 20
        self.assertIsNone(readiness.observe(self.flow))

    def test_dotted_qmap_name_requires_the_current_modem_parent_and_matching_bearer(self):
        lower = self.root / "sys/class/net/qmapmux0.0/lower_mhi_hwip0"
        lower.unlink()
        lower.symlink_to(self.root / "unrelated-modem")
        self.assertIsNone(readiness.observe(self.flow))
        lower.unlink()
        lower.symlink_to(self.root / "sys/class/net/mhi_hwip0")
        self.properties[(":1.20", self.bearer, "Interface")] = "qmapmux0.1"
        self.assertIsNone(readiness.observe(self.flow))

    def test_direct_modem_and_legacy_undotted_qmap_names_remain_supported(self):
        for name in ("mhi_hwip0", "qmapmux0"):
            with self.subTest(name=name):
                if name == "qmapmux0":
                    (self.root / "sys/class/net/qmapmux0.0").rename(self.root / "sys/class/net/qmapmux0")
                self.properties[(":1.21", self.device, "IpInterface")] = name
                self.properties[(":1.20", self.bearer, "Interface")] = name
                self.assertEqual(readiness.observe(self.flow)["data"], "connected")

    def test_method_wrapped_property_array_is_not_a_modem_port_list(self):
        self.properties[(":1.20", self.mm, "Ports")] = [self.properties[(":1.20", self.mm, "Ports")]]
        with self.assertRaises(boot.BootFailure):
            readiness.observe(self.flow)

    def test_data_off_policy_is_observed_without_activating_or_editing_a_profile(self):
        self.properties[(":1.21", self.device, "State")] = 20
        self.auto = "no"
        self.assertEqual(readiness.observe(self.flow)["data"], "policy-off")
        self.assertFalse(any("up" in c or "modify" in c for c in self.commands))

    def test_missing_sms_or_location_interface_is_not_ready(self):
        self.interfaces = False
        self.assertIsNone(readiness.observe(self.flow))

    def test_ims_voice_unavailable_is_not_ready(self):
        self.ims_voice = "unavailable"
        self.assertIsNone(readiness.observe(self.flow))

    def test_changed_modem_bus_process_is_rejected(self):
        self.mm_pid = 99
        with self.assertRaises(boot.BootFailure): readiness.observe(self.flow)

    def test_voice_qualification_cannot_be_replayed_for_a_different_modem(self):
        self.config["modem"]["generation"] = 2
        self.qualification.write_text(json.dumps(self.config))
        with self.assertRaises((boot.BootFailure, RuntimeError)): readiness.observe(self.flow)

    def test_modem_owner_is_rechecked_after_all_observations(self):
        self.changed_owner = True
        with self.assertRaises(boot.BootFailure): readiness.observe(self.flow)


if __name__ == "__main__": unittest.main()
