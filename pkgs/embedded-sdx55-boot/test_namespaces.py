"""Immutable unit identities isolate delayed commands across modem recovery."""

import unittest

import boot
import services
import test_services as fixture
from test_kernel_control import raw


class NamespaceTests(unittest.TestCase):
    command = fixture.ServiceTests.command
    read_command = fixture.ServiceTests.read_command

    def setUp(self):
        fixture.ServiceTests.setUp(self)

    def test_units_have_exact_bounded_generation_and_stack_identity(self):
        self.assertEqual(services.unit("oneplus8-ims.service", 2, "a" * 32),
                         "oneplus8-ims@g2-" + "a" * 32 + ".service")
        for generation, nonce in ((True, "a" * 32), (0, "a" * 32),
                                  (2**64, "a" * 32), (1, "../bad")):
            with self.assertRaises(boot.BootFailure):
                services.unit("oneplus8-ims.service", generation, nonce)
        for name in ("oneplus8-ims@g01-" + "a" * 32 + ".service",
                     "oneplus8-audio-pd@g1-" + "a" * 32 + ".service"):
            with self.assertRaises(boot.BootFailure):
                services.admit(name, "start", 1)

    def test_current_generation_is_bound_to_the_actual_instance_name(self):
        self.unit = services.unit("oneplus8-ims.service", 2, "a" * 32)
        with self.assertRaises(boot.BootFailure):
            services.admit(self.unit, "start", 1)
        self.unit = services.unit("oneplus8-ims.service", 1, "a" * 32)
        ticket = services.admit(self.unit, "start", 1)
        self.assertEqual(ticket.attempt.unit, self.unit)

    def test_retired_instance_stop_can_replace_its_own_pending_start(self):
        self.unit = services.unit("oneplus8-ims.service", 1, "a" * 32)
        fixture.ServiceTests.retired(self)
        self.job = [12, "/org/freedesktop/systemd1/job/12"]
        ticket = services.admit(self.unit, "stop", 2)
        self.assertEqual(ticket.previous_job, 12)
        services.dispatch(ticket, self.journal, self.lock.fileno())
        call = next(c for c in self.commands if "StopUnit" in c)
        self.assertEqual(call[-1], "replace")
        # A replacement's different name can never be targeted by that call.
        replacement = services.unit("oneplus8-ims.service", 2, "b" * 32)
        self.assertNotIn(replacement, call)

    def test_retirement_does_not_admit_a_stop_of_the_new_instance(self):
        fixture.ServiceTests.retired(self)
        self.unit = services.unit("oneplus8-ims.service", 2, "b" * 32)
        with self.assertRaises(boot.BootFailure):
            services.admit(self.unit, "stop", 2)


if __name__ == "__main__":
    unittest.main()
