"""Contracts of the renderer memory stress driver (tools/rendering/stress_replay.py)."""
import importlib.util
from pathlib import Path
import sys
import unittest
import unittest.mock

TOOL = Path(__file__).resolve().parents[1] / 'tools/rendering/stress_replay.py'
spec = importlib.util.spec_from_file_location('stress_replay', TOOL)
stress = importlib.util.module_from_spec(spec)
sys.modules['stress_replay'] = stress
spec.loader.exec_module(stress)

MIB = 1024 * 1024


def inspection(*controls):
    return {'surfaces': [{'instance': 2, 'controls': list(controls)}]}


class ControlTests(unittest.TestCase):
    def test_controls_are_walked_depth_first_with_their_surface(self):
        tree = inspection({'key': 'game/panel', 'children': [{'key': 'spectator/fog', 'children': []}]},
                          {'key': 'game/minimap', 'bounds': {'x': 1, 'y': 2, 'w': 3, 'h': 4}})
        found = [(surface, control['key']) for surface, control in stress.iterate_controls(tree)]
        self.assertEqual(found, [(2, 'game/panel'), (2, 'spectator/fog'), (2, 'game/minimap')])

    def test_bounds_come_from_the_named_canvas(self):
        controls = list(stress.iterate_controls(inspection(
            {'key': 'game/map', 'bounds': {'x': 0, 'y': 16, 'w': 1078, 'h': 674}})))
        self.assertEqual(stress.bounds(controls, 'game/map'), (0, 16, 1078, 674))
        with self.assertRaises(RuntimeError):
            stress.bounds(controls, 'game/minimap')


class FakeGame:
    """game/speed as a stepper whose labels follow Settings' speed table."""
    labels = {-3: '0.25x', 0: '1x', 7: '8x', 9: '40x', 10: 'Maximum'}

    def __init__(self, value):
        self.value = value
        self.writes = []

    def control(self, key):
        return 2, {'key': key, 'min': -3, 'max': 10, 'value': self.value,
                   'value_label': self.labels.get(self.value, f'step{self.value}'), 'revision': 1}

    def act(self, key, action, value=None):
        self.writes.append(value)
        self.value = value
        return True


class SpeedTests(unittest.TestCase):
    def test_speed_steps_until_the_label_matches(self):
        game = FakeGame(10)
        stress.set_speed(game, '40x')
        self.assertEqual(game.value, 9)

    def test_matching_speed_writes_nothing(self):
        game = FakeGame(9)
        stress.set_speed(game, '40x')
        self.assertEqual(game.writes, [])

    def test_unknown_speed_is_an_error(self):
        with self.assertRaises(RuntimeError):
            stress.set_speed(FakeGame(0), '3x')


class FakeBridge:
    """Replies with the queued results in turn, recording each request's arguments."""

    def __init__(self, *results):
        self.results = list(results)
        self.requests = []

    def forward(self, message):
        self.requests.append(message['params']['arguments'])
        return {'jsonrpc': '2.0', 'id': message['id'], 'result': self.results.pop(0)}


class CallTests(unittest.TestCase):
    def game(self, *results):
        game = stress.Game(1)
        game.bridge = FakeBridge(*results)
        game.token = 'lease'
        game.raise_window = lambda: None
        return game

    def test_focus_loss_retries_the_same_input(self):
        cancelled = {'isError': True, 'structuredContent': {'error': 'Input cancelled on window focus loss; '
                                                                     'controller lease retained'}}
        game = self.game(cancelled, {'structuredContent': {'ok': True}})
        with unittest.mock.patch.object(stress.time, 'sleep'):
            content, _ = game.call('ui_click', x=3, y=4)
        self.assertEqual(content, {'ok': True})
        self.assertEqual(game.focus_retries, 1)
        self.assertEqual(game.bridge.requests, [{'x': 3, 'y': 4, 'token': 'lease'}] * 2)

    def test_other_tool_errors_are_not_retried(self):
        game = self.game({'isError': True, 'structuredContent': {'error': 'Unknown control'}})
        with self.assertRaises(RuntimeError):
            game.call('ui_act', key='missing')
        self.assertEqual(len(game.bridge.requests), 1)


class SummaryTests(unittest.TestCase):
    def test_counts_print_as_counts_not_mebibytes(self):
        summary = {'peaks': {'hd_sprite_room_refusals': 30, 'hd_sprite_draws': 5106336},
                   'plateau': {'hd_sprite_room_refusals': 29, 'hd_sprite_draws': 3970329},
                   'samples': 1, 'seconds': 1.0, 'replay_finished': True}
        text = stress.table({'sdl-gpu': summary})
        self.assertIn('|   native for lack of device room (count) | 30 | 29 |', text)
        self.assertIn('| HD sprite draws (count) | 5,106,336 | 3,970,329 |', text)

    def test_only_memory_lines_parse(self):
        self.assertIsNone(stress.parse_memory('GLOB2_RENDER_MEMORY_SPRITE sprite=data/gfx/unit frames=3'))
        self.assertEqual(stress.parse_memory('GLOB2_RENDER_MEMORY session=1 footprint_bytes=7')['footprint_bytes'], 7)

    def test_peaks_and_the_plateau_of_the_last_third(self):
        lines = [f'GLOB2_RENDER_MEMORY session=1 cpu_surface_bytes={value * MIB} footprint_bytes={value * MIB}'
                 for value in (100, 900, 200, 300, 400, 500)]
        lines.insert(1, 'unrelated output')
        summary = stress.summarize('\n'.join(lines), [])
        self.assertEqual(summary['samples'], 6)
        self.assertEqual(summary['peaks']['cpu_surface_bytes'], 900 * MIB)
        self.assertEqual(summary['plateau']['cpu_surface_bytes'], 450 * MIB)

    def test_the_footprint_ledger_peak_wins_over_sparse_samples(self):
        text = ('GLOB2_RENDER_MEMORY footprint_bytes=100 peak_footprint_bytes=900\n'
                'GLOB2_RENDER_MEMORY footprint_bytes=200 peak_footprint_bytes=900')
        self.assertEqual(stress.summarize(text, [])['peaks']['footprint_bytes'], 900)

    def test_sampled_process_memory_counts_where_the_game_reports_none(self):
        text = 'GLOB2_RENDER_MEMORY cpu_surface_bytes=1'
        self.assertEqual(stress.summarize(text, [5 * MIB, 7 * MIB])['peaks']['footprint_bytes'], 7 * MIB)

    def test_table_puts_the_baseline_first(self):
        summary = {'peaks': {'footprint_bytes': 2048 * MIB}, 'plateau': {'footprint_bytes': 1024 * MIB},
                   'samples': 3, 'seconds': 110.0, 'replay_finished': True}
        before = {'peaks': {'footprint_bytes': 4096 * MIB}, 'plateau': {}}
        text = stress.table({'sdl-gpu': summary}, {'sdl-gpu': before})
        self.assertIn('| sdl-gpu, MiB | before peak | before plateau | peak | plateau |', text)
        self.assertIn('| Process footprint | 4,096 | n/a | 2,048 | 1,024 |', text)
        self.assertIn('replay finished', text)


if __name__ == '__main__':
    unittest.main()
