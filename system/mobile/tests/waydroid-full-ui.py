#!/usr/bin/env python3
"""Exercise the package's real launch callbacks with a fake Android platform."""

import ast
from pathlib import Path
from types import SimpleNamespace
import sys
import unittest
from unittest.mock import Mock


class FullUiLaunchTests(unittest.TestCase):
    def setUp(self):
        source = ast.parse(Path(sys.argv[1]).read_text())
        callbacks = ast.Module(
            body=[
                node
                for node in source.body
                if isinstance(node, ast.FunctionDef)
                and node.name in {"launch", "intent"}
            ],
            type_ignores=[],
        )
        self.platform = Mock()
        self.platform.getprop.return_value = "false"
        self.namespace = {
            "IPlatform": SimpleNamespace(get_service=lambda args: self.platform),
            "maybeLaunchLater": lambda args, callback: callback(),
            "logging": Mock(),
            "focusSharedWindow": Mock(),
        }
        exec(compile(callbacks, "app_manager.py", "exec"), self.namespace)
        self.args = SimpleNamespace(
            PACKAGE="test.app", ACTION="android.intent.action.VIEW", URI="test://item"
        )

    def test_app_launch_keeps_shared_display_and_launches_requested_app(self):
        self.namespace["launch"](self.args)
        self.platform.setprop.assert_called_once_with("waydroid.active_apps", "Waydroid")
        self.platform.launchApp.assert_called_once_with("test.app")
        self.assertEqual(self.platform.method_calls[0][0], "setprop")
        self.namespace["focusSharedWindow"].assert_called_once_with()

    def test_app_intent_keeps_shared_display(self):
        self.platform.launchIntent.return_value = "test.app"
        self.namespace["intent"](self.args)
        self.platform.launchIntent.assert_called_once_with(self.args.ACTION, self.args.URI)
        self.namespace["focusSharedWindow"].assert_called_once_with()
        self.platform.setprop.assert_called_once_with("waydroid.active_apps", "Waydroid")

    def test_system_intent_keeps_shared_display(self):
        self.platform.launchIntent.return_value = "android"
        self.namespace["intent"](self.args)
        self.platform.setprop.assert_called_once_with("waydroid.active_apps", "Waydroid")

    def test_unhandled_intent_does_not_change_display(self):
        self.platform.launchIntent.return_value = ""
        self.namespace["intent"](self.args)
        self.platform.setprop.assert_not_called()
        self.namespace["focusSharedWindow"].assert_not_called()


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
