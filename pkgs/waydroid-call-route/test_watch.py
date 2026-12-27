"""PipeWire changes invalidate a snapshot. Never retain the graph here."""
from io import BytesIO
import unittest

from watch import changes


class Watch(unittest.TestCase):
    def test_dumps_do_not_trigger_other_dumps(self):
        client = b'[{"id":3,"type":"PipeWire:Interface:Client"}]\n[{"id":3,"info":null}]\n'
        self.assertEqual(list(changes(BytesIO(client * 3))), [])

    def test_one_refresh_per_relevant_batch_and_tracked_removal(self):
        data = b"""[
  {"id":1, "type":"PipeWire:Interface:Node", "info":{"props":{"node.name":"bluez_output.mock"}}},
  {"id":2, "type":"PipeWire:Interface:Link", "info":{"state":"active", "output-node-id":1, "input-node-id":5}}
]
[{"id":2, "info":null}]
[{"id":2, "type":"PipeWire:Interface:Client"}]
[{"id":2, "info":null}]
[{"id":1, "info":null}]
[{"id":3, "type":"PipeWire:Interface:Metadata","props":{"metadata.name":"default"}}]
[{"id":4, "type":"PipeWire:Interface:Metadata","props":{"metadata.name":"settings"}}]
"""
        self.assertEqual(len(list(changes(BytesIO(data)))), 4)

    def test_duplicate_and_unrelated_node_updates_are_idle(self):
        node = b'[{"id":1,"type":"PipeWire:Interface:Node","info":{"state":"idle","props":{"node.name":"bluez_input.mock"}}}]\n'
        data = node * 3 + node.replace(b"idle", b"running") + node.replace(b"bluez_input.", b"other.")
        self.assertEqual(len(list(changes(BytesIO(data)))), 3)

    def test_incomplete_batch_not_a_refresh(self):
        with self.assertRaises(ValueError):
            list(changes(BytesIO(b'[\n  {"id": 3}\n')))
