"""Exercise current generation/publication through actual versioned decoders."""

from dataclasses import FrozenInstanceError
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).parents[1] / "embedded-sdx55-boot"))
import generation
import runtime
from kernel_control import parse_status

DATA = Path(__file__).parent / "testdata"
KERNEL = json.loads((DATA / "kernel-status-v1.json").read_text())["cases"]
PUBLICATIONS = json.loads((DATA / "mailbox-publication-v1.json").read_text())["cases"]


def encoded(value):
    return json.dumps(value).encode("ascii")


class PublicationTests(unittest.TestCase):
    def test_actual_complete_c_getter_receipts(self):
        self.assertGreaterEqual(len(PUBLICATIONS), 8)
        for name, value in PUBLICATIONS.items():
            with self.subTest(name=name):
                receipt = generation.parse_publication(encoded(value))
                self.assertEqual(receipt.generation, value["generation"])
                self.assertEqual(receipt.sequence, value["sequence"])
                self.assertEqual(receipt.invalidated, value["invalidated"])
                with self.assertRaises(FrozenInstanceError):
                    receipt.generation = 99

    def test_malformed_duplicate_oversized_or_non_ascii(self):
        for value in (b"", b"null", b"[]", b"{", b"{\xff}", b" " * 4097,
                      b'{"version":1,"version":1}'):
            with self.subTest(value=value[:30]), self.assertRaises(RuntimeError):
                generation.parse_publication(value)

    def test_exact_schema_types_ranges_and_version(self):
        ready = next(v for v in PUBLICATIONS.values() if not v["invalidated"])
        for key, value in (("version", True), ("version", 2), ("generation_bound", 1),
                           ("generation", True), ("generation", 1.0),
                           ("generation", -1), ("sequence", 1 << 64),
                           ("result", 1 << 31), ("result", -(1 << 31) - 1),
                           ("submitted", 1), ("invalidated", "false"),
                           ("permanent_fault", None), ("address", "not allowed")):
            with self.subTest(key=key, value=value), self.assertRaises(RuntimeError):
                generation.parse_publication(encoded(dict(ready, **{key: value})))
        for key in ready:
            partial = dict(ready)
            del partial[key]
            with self.subTest(missing=key), self.assertRaises(RuntimeError):
                generation.parse_publication(encoded(partial))


class GenerationFixture:
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.status = dict(KERNEL["ready"], start_attempted=True,
                           start_generation=1, start_result=0)
        self.publication = next(dict(v) for v in PUBLICATIONS.values()
                                if v["generation"] == 1 and not v["invalidated"])
        self.write()

    def write(self):
        for path, value in ((generation.PCI / "operational_recovery_status", self.status),
                            (generation.MAILBOX, self.publication)):
            path = self.root / path
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(encoded(value))


class CurrentGenerationTests(GenerationFixture, unittest.TestCase):
    def test_current_mission_and_publication_produce_only_scalar_identity(self):
        self.assertEqual(generation.observe(self.root),
                         dict(version=1, generation=1, mailbox_sequence=1))

    def test_legacy_mode_does_not_read_or_recover_hardware(self):
        with patch.object(generation, "observe", side_effect=AssertionError):
            self.assertIsNone(generation.require_owner({}, self.root))
        for flag in (None, 1, "true"):
            with self.subTest(flag=flag), self.assertRaises(RuntimeError):
                generation.enabled(dict(operational_modem=flag))
        with self.assertRaises(RuntimeError):
            generation.enabled(dict(operational_modem=False, modem={}))

    def test_no_runtime_incomplete_start_closed_or_unready_owner_is_rejected(self):
        changes = (dict(transport_ready=False), dict(start_attempted=False),
                   dict(start_generation=0), dict(start_result=-1), dict(blocked=True))
        for change in changes:
            self.status = dict(KERNEL["ready"], start_attempted=True,
                               start_generation=1, start_result=0)
            self.status.update(change)
            self.write()
            with self.subTest(change=change), self.assertRaises(RuntimeError):
                generation.observe(self.root)
        self.status = KERNEL["no-runtime"]
        self.write()
        with self.assertRaises(RuntimeError):
            generation.observe(self.root)

    def test_wrong_unacknowledged_or_faulted_mailbox_is_rejected(self):
        original = dict(self.publication)
        for change in (dict(generation=2), dict(attempt_generation=2),
                       dict(generation_bound=False), dict(submitted=False),
                       dict(sequence=0), dict(result=-110), dict(invalidated=True),
                       dict(permanent_fault=True)):
            self.publication = dict(original, **change)
            self.write()
            with self.subTest(change=change), self.assertRaises(RuntimeError):
                generation.observe(self.root)

    def test_generation_transition_across_mailbox_read_is_not_ready(self):
        before = parse_status(encoded(self.status))
        after = parse_status(encoded(dict(self.status, generation=2,
                                        context_generation=2, power_up_generation=2,
                                        start_generation=2)))
        # The new publication alone matches the later read. Only the real
        # before/after guard can reject this transition across observation.
        self.publication.update(generation=2, attempt_generation=2, sequence=2)
        self.write()
        with patch.object(generation, "current_status", side_effect=(before, after)):
            with self.assertRaisesRegex(RuntimeError, "generation"):
                generation.observe(self.root)

    def test_runtime_checks_actual_generation_before_using_audio_owner(self):
        config = dict(operational_modem=True, modem=generation.observe(self.root))
        with patch.object(runtime, "require_audio_owner", return_value="audio") as audio:
            self.assertEqual(runtime.require_voice_owner(config, self.root), "audio")
            self.publication["sequence"] = 2
            self.write()
            with self.assertRaisesRegex(RuntimeError, "publication changed"):
                runtime.require_voice_owner(config, self.root)
            self.assertEqual(audio.call_count, 1)

    def test_audio_owner_read_timeout_allows_one_fresh_observation(self):
        config = dict(operational_modem=True, modem=generation.observe(self.root),
                      audio_pd={"pid": "42", "invocation": "a" * 32})
        timeout = subprocess.TimeoutExpired("systemctl", 10)
        same = "MainPID=42\nInvocationID=" + "a" * 32
        for reply, error in ((same, None), (same.replace("a" * 32, "b" * 32), RuntimeError),
                             (timeout, subprocess.TimeoutExpired)):
            with self.subTest(reply=reply), patch.object(
                runtime, "command", side_effect=[timeout, reply]
            ) as read:
                if error:
                    with self.assertRaises(error):
                        runtime.require_voice_owner(config, self.root)
                else:
                    self.assertEqual(runtime.require_voice_owner(config, self.root),
                                     config["audio_pd"])
                self.assertEqual(read.call_count, 2)
                first, second = read.call_args_list
                self.assertEqual(first.args[0][:3], ["systemctl", "show", "oneplus8-audio-pd.service"])
                self.assertEqual(first.args, second.args)
                self.assertEqual(second.kwargs["timeout"], 2)

    def test_generation_change_during_audio_owner_timeout_blocks_retry(self):
        config = dict(operational_modem=True, modem=generation.observe(self.root))

        def timeout(*args, **kwargs):
            self.publication["sequence"] = 2
            self.write()
            raise subprocess.TimeoutExpired("systemctl", 10)

        with patch.object(runtime, "command", side_effect=timeout) as read:
            with self.assertRaisesRegex(RuntimeError, "publication changed"):
                runtime.require_voice_owner(config, self.root)
            read.assert_called_once()

    def test_generation_change_during_second_audio_read_rejects_matching_pid(self):
        config = dict(operational_modem=True, modem=generation.observe(self.root),
                      audio_pd={"pid": "42", "invocation": "a" * 32})

        def observe(argv, *, timeout=10):
            if timeout == 10:
                raise subprocess.TimeoutExpired("systemctl", 10)
            self.publication["sequence"] = 2
            self.write()
            return "MainPID=42\nInvocationID=" + "a" * 32

        with patch.object(runtime, "command", side_effect=observe) as read:
            with self.assertRaisesRegex(RuntimeError, "publication changed"):
                runtime.require_voice_owner(config, self.root)
            self.assertEqual(read.call_count, 2)

    def test_audio_owner_rejection_does_not_retry(self):
        config = dict(operational_modem=True, modem=generation.observe(self.root),
                      audio_pd={"pid": "42", "invocation": "a" * 32})
        with patch.object(runtime, "command", return_value="MainPID=42\nInvocationID=" + "b" * 32) as read:
            with self.assertRaisesRegex(RuntimeError, "AudioPD restarted"):
                runtime.require_voice_owner(config, self.root)
            read.assert_called_once()

    def test_qualification_cannot_invent_identity_types_or_fields(self):
        valid = dict(version=1, generation=1, mailbox_sequence=1)
        for value in (None, {}, dict(valid, generation=True),
                      dict(valid, generation=0), dict(valid, version=True),
                      dict(valid, mailbox_sequence="1"), dict(valid, extra=1)):
            with self.subTest(value=value), self.assertRaises(RuntimeError):
                generation.validate_identity(value)


class RetiredRouteTests(GenerationFixture, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.status.update(
            generation=2, context_generation=2, power_up_generation=2,
            start_generation=2, source_generation=1, retired_generation=1,
            dma_fenced=True, old_retired=True, retirement_verified=True,
        )
        self.publication.update(generation=2, attempt_generation=2, sequence=2)
        self.write()
        self.previous = dict(
            boot="same-boot", dirty=True, clean=False,
            modem=dict(version=1, generation=1, mailbox_sequence=1),
        )
        self.config = dict(
            boot="same-boot", operational_modem=True,
            modem=dict(version=1, generation=2, mailbox_sequence=2),
        )

    def require_retired(self):
        return generation.require_retired_route(self.previous, self.config, self.root)

    def test_retired_predecessor_is_admitted_without_changing_its_evidence(self):
        before = {p.relative_to(self.root): p.read_bytes()
                  for p in self.root.rglob("*") if p.is_file()}
        self.assertIsNone(self.require_retired())
        after = {p.relative_to(self.root): p.read_bytes()
                 for p in self.root.rglob("*") if p.is_file()}
        self.assertEqual(after, before)
        self.assertTrue(self.previous["dirty"])
        self.assertFalse(self.previous["clean"])

    def test_dma_retirement_must_be_complete(self):
        for flag in ("dma_fenced", "old_retired", "retirement_verified"):
            with self.subTest(flag=flag):
                self.status[flag] = False
                self.write()
                with self.assertRaises(RuntimeError):
                    self.require_retired()
                self.status[flag] = True

    def test_retirement_must_cover_the_previous_generation(self):
        for changes in (dict(retired_generation=0), dict(source_generation=0)):
            original = dict(self.status)
            self.status.update(changes)
            self.write()
            with self.subTest(changes=changes), self.assertRaises(RuntimeError):
                self.require_retired()
            self.status = original

    def test_same_generation_or_foreign_boot_is_not_a_retired_route(self):
        for changes in (
            dict(boot="another-boot"), dict(modem=self.config["modem"]),
            dict(modem=None), dict(dirty=False), dict(clean=True), dict(dirty=1), dict(clean=0),
        ):
            original = dict(self.previous)
            self.previous.update(changes)
            with self.subTest(changes=changes), self.assertRaises(RuntimeError):
                self.require_retired()
            self.previous = original

    def test_new_runtime_must_have_the_current_acknowledged_publication(self):
        for change in (dict(sequence=3), dict(invalidated=True)):
            original = dict(self.publication)
            self.publication.update(change)
            self.write()
            with self.subTest(change=change), self.assertRaises(RuntimeError):
                self.require_retired()
            self.publication = original

    def test_current_generation_cannot_authorize_its_own_retirement(self):
        self.previous["modem"] = dict(self.config["modem"])
        self.status.update(source_generation=2, retired_generation=2)
        self.write()
        with self.assertRaises(RuntimeError):
            self.require_retired()

    def test_generation_change_after_publication_check_is_rejected(self):
        current = parse_status(encoded(self.status))
        following = parse_status(encoded(dict(
            self.status, generation=3, context_generation=3,
            power_up_generation=3, start_generation=3,
        )))
        with patch.object(generation, "current_status", side_effect=(current, current, following)):
            with self.assertRaises(RuntimeError):
                self.require_retired()


unittest.main()
