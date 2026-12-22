import base64
import importlib.util
from pathlib import Path
import sys
import unittest
import json

sys.dont_write_bytecode = True

path = Path(__file__).with_name('bridge.py')
spec = importlib.util.spec_from_file_location('media_bridge', path)
bridge = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = bridge
spec.loader.exec_module(bridge)
import transport


def entry(index, state):
    return {'id': 'a' * 32 + '_s' + str(index), 'label': 'Test player',
            'state': state, 'actions': 4 | 2 | 16 | 32,
            'title': 'Test title', 'artist': 'Test artist', 'album': '',
            'duration': 100000, 'position': 1000, 'updated': 0, 'speed': 1.0}


class SessionTests(unittest.TestCase):
    def test_playing_session_wins_over_paused_session(self):
        sessions = bridge.Sessions()
        sessions.update({'sessions': [entry(1, 2), entry(2, 3)]})
        self.assertIsNotNone(sessions.selected, 'A playing Android session must become an MPRIS player')
        self.assertEqual(sessions.selected['id'], entry(2, 3)['id'])

    def test_session_destroyed_removes_commands(self):
        sessions = bridge.Sessions()
        sessions.update({'sessions': [entry(1, 3)]})
        self.assertEqual(sessions.command('pause'), {'id': entry(1, 3)['id'], 'command': 'pause'})
        sessions.update({'sessions': []})
        self.assertIsNone(sessions.command('pause'))

    def test_invalid_snapshot_does_not_partially_replace_current_session(self):
        sessions = bridge.Sessions()
        sessions.update({'sessions': [entry(1, 3)]})
        invalid = entry(2, 3)
        invalid['title'] = 'x' * 10000
        with self.assertRaises(ValueError):
            sessions.update({'sessions': [invalid]})
        self.assertEqual(sessions.selected['id'], entry(1, 3)['id'])

    def test_unsupported_and_unknown_commands_are_not_forwarded(self):
        sessions = bridge.Sessions()
        current = entry(1, 3)
        current['actions'] = 2
        sessions.update({'sessions': [current]})
        self.assertIsNone(sessions.command('next'))
        self.assertIsNone(sessions.command('run'))
        self.assertEqual(sessions.command('pause')['id'], current['id'])

    def test_cjk_frame_keeps_the_shared_wire_bound(self):
        values = [entry(i + 1, 2) for i in range(16)]
        for value in values:
            for key in ['label', 'package', 'title', 'artist', 'album']:
                value[key] = '界' * 230
        line = bridge.encode_snapshot(values)
        self.assertLess(len(line), 65536)
        self.assertEqual(json.loads(line)['sessions'], values)

    def test_thumbnail_survives_helper_and_publisher_validation(self):
        value = entry(1, 2)
        value['art'] = base64.b64encode(b'\xff\xd8\xfftest\xff\xd9').decode()
        _, values = transport.validate_helper({'sessions': [value], 'pid': 42}, 'a' * 32)
        selected = bridge.Sessions()
        selected.update(json.loads(bridge.encode_snapshot(values)))
        self.assertEqual(selected.selected['art'], value['art'])
        selected.update({'sessions': [value, entry(2, 3)]})
        self.assertNotIn('art', selected.selected)
        self.assertIsNotNone(selected.command('pause'))

    def test_bad_art_does_not_hide_controls_or_become_a_uri(self):
        value = entry(1, 3)
        for art in ['file:///bad', 'https://example.org', 'A' * 24001, 123, {}, '!!!!', 'dGVzdA==']:
            clean, = bridge.validate({'sessions': [dict(value, art=art)]})
            self.assertNotIn('art', clean)
            self.assertEqual(clean['actions'], value['actions'])

    def test_large_helper_pid_is_valid_but_generation_must_match(self):
        frame = {'pid': 100000, 'sessions': [entry(1, 3)]}
        self.assertEqual(transport.validate_helper(frame, 'a' * 32)[0], 100000)
        with self.assertRaises(ValueError):
            transport.validate_helper(frame, 'b' * 32)
        for invalid in [0, -1, True, 2**31]:
            frame['pid'] = invalid
            with self.assertRaises(ValueError):
                transport.validate_helper(frame, 'a' * 32)


if __name__ == '__main__':
    unittest.main()
