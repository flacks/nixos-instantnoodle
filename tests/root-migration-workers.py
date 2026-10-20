"""Check rendered host-policy boundaries without executing migration workers."""
import ast
from pathlib import Path
import sys
import unittest

MULTIPLE = Path(sys.argv.pop(1))
SINGLE = Path(sys.argv.pop(1))


class PolicyTests(unittest.TestCase):
    def check_policy(self, directory, expected):
        for name in ["copy", "enroll", "provision", "current-password"]:
            text = (directory / (name + ".py")).read_text()
            self.assertNotIn("@allowedHosts", text)
            syntax = ast.parse(text)
            checks = [node for node in ast.walk(syntax)
                      if isinstance(node, ast.Compare)
                      and isinstance(node.left, ast.Subscript)
                      and isinstance(node.left.slice, ast.Constant)
                      and node.left.slice.value == "host"
                      and len(node.ops) == 1 and isinstance(node.ops[0], ast.In)
                      and isinstance(node.comparators[0], (ast.Tuple, ast.Set))]
            self.assertEqual(len(checks), 1, name)
            expression = compile(ast.Expression(checks[0]), name, "eval")
            for host in ["phone-one", "phone-two", "phone", "one", "other-phone", ""]:
                result = eval(expression, {"__builtins__": {}},
                              {"p": {"host": host}, "manifest": {"host": host}})
                self.assertEqual(result, host in expected, (name, host))

    def test_multiple_hosts_require_exact_membership(self):
        self.check_policy(MULTIPLE, {"phone-one", "phone-two"})

    def test_single_host_is_not_substring_membership(self):
        self.check_policy(SINGLE, {"phone-one"})

    def test_all_packaged_scripts_compile_without_running(self):
        for directory in [MULTIPLE, SINGLE]:
            self.assertEqual({p.name for p in directory.iterdir()}, {
                "copy.py", "enroll.py", "provision.py", "current-password.py",
                "recovery-passphrase.py"})
            for path in directory.glob("*.py"):
                compile(path.read_text(), path.name, "exec")


if __name__ == "__main__":
    unittest.main()
