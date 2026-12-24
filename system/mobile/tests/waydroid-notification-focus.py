"""Exercise the packaged bridge's Binder and Phosh callbacks without a live bus."""
import ast
from pathlib import Path
from types import SimpleNamespace
import subprocess
import sys
import threading
import unittest
from unittest.mock import Mock


class Activation(unittest.TestCase):
    def setUp(self):
        source = ast.parse(Path(sys.argv[1]).read_text())
        source.body = [n for n in source.body if not isinstance(n, (ast.Import, ast.ImportFrom))]
        self.signals = {}
        self.work = []
        self.proxy = Mock()
        self.proxy.Notify.return_value = 17
        self.proxy.connect_to_signal.side_effect = self.connect
        self.launch = Mock()
        self.binder = Mock(ID_NONE=0)
        self.ns = dict(INotifications=self.binder, sys=SimpleNamespace(argv=["/app/waydroid.py"]),
                       dbus=Mock(Interface=Mock(return_value=self.proxy), DBusException=RuntimeError),
                       logging=Mock(),
                       threading=SimpleNamespace(Lock=threading.Lock, Thread=self.thread),
                       subprocess=SimpleNamespace(DEVNULL=subprocess.DEVNULL,
                                                  SubprocessError=subprocess.SubprocessError,
                                                  run=self.launch))
        exec(compile(source, "notification_manager.py", "exec"), self.ns)
        self.args = SimpleNamespace()
        self.ns["start"](self.args, None)
        self.binder.add_service.side_effect = lambda *_: self.ns.update(stopping=True)
        self.work.pop()()
        self.ns["stopping"] = False
        _, register, self.notify, self.close = self.binder.add_service.call_args.args
        self.listener = Mock()
        register(self.listener)
        self.invoke = self.signals["ActionInvoked"]
        self.token = self.signals["ActivationToken"]

    def connect(self, name, callback):
        self.signals[name] = callback
        return Mock()

    def thread(self, target, **_):
        return SimpleNamespace(start=lambda: self.work.append(target))

    def post(self, replace=0, actions=("default", "read")):
        return self.notify(replace, "test", "example.app", "", "",
                           [SimpleNamespace(id=i, label="") for i in actions],
                           None, "", True, 0, False, False, 1)

    def test_click_forwards_original_action_then_presents_off_the_event_loop(self):
        self.post()
        self.token(17, "once")
        self.invoke(17, "default")
        self.listener.onActionInvoked.assert_called_once_with(17, "default", "once")
        self.launch.assert_not_called()
        self.signals["NotificationClosed"](17, 2)
        self.work.pop()()
        self.assertEqual(self.launch.call_args.args[0], ["/app/waydroid.py", "show-full-ui"])
        self.assertEqual(self.launch.call_args.kwargs["timeout"], 10)

    def test_custom_action_does_not_focus(self):
        self.post()
        self.invoke(17, "read")
        self.listener.onActionInvoked.assert_called_once_with(17, "read", "")
        self.assertFalse(self.work)

    def test_foreign_closed_and_failed_notifications_do_not_trigger(self):
        self.token(17, "foreign")
        self.invoke(17, "default")
        self.post(replace=74)
        self.assertEqual(self.proxy.Notify.call_args.args[1], 0)
        self.invoke(17, "missing")
        self.signals["NotificationClosed"](17, 1)
        self.invoke(17, "default")
        self.close(17)
        self.proxy.CloseNotification.assert_not_called()
        self.proxy.Notify.return_value = 0
        self.post()
        self.invoke(0, "default")
        self.listener.onActionInvoked.assert_not_called()
        self.assertFalse(self.work)

    def test_replacement_forgets_old_actions_tokens_and_ids(self):
        self.post()
        self.token(17, "stale")
        self.post(17, ("read",))
        self.invoke(17, "default")
        self.invoke(17, "read")
        self.listener.onActionInvoked.assert_called_once_with(17, "read", "")
        self.proxy.Notify.return_value = 18
        self.post(17)
        self.invoke(17, "default")
        self.close(18)
        self.invoke(18, "default")
        self.proxy.CloseNotification.assert_called_once_with(18)
        self.assertFalse(self.work)

    def test_stopping_or_losing_binder_listener_invalidates_requests(self):
        self.post()
        self.ns["stop"](self.args)
        self.invoke(17, "default")
        self.assertFalse(self.ns["bus_signals"])
        self.ns["stopping"] = False
        self.listener.addDeathHandler.call_args.args[0](self.listener)
        self.invoke(17, "default")
        self.listener.onActionInvoked.assert_not_called()
        self.assertFalse(self.work)

    def test_overlapping_clicks_share_one_focus_and_timeout_can_retry(self):
        self.post()
        self.invoke(17, "default")
        self.invoke(17, "default")
        self.assertEqual(self.listener.onActionInvoked.call_count, 2)
        self.assertEqual(len(self.work), 1)
        self.launch.side_effect = subprocess.TimeoutExpired("test", 10)
        self.work.pop()()
        self.invoke(17, "default")
        self.assertEqual(len(self.work), 1)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
