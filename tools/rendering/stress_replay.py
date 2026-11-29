#!/usr/bin/env python3
"""Watch a whole recorded match under rapid random camera movement and report memory.

The renderer memory stress: a four-AI match on a 256x256 Honeycomb Isles map,
played until one colony wins, is replayed in a real game window at 40x with fog
of war off. Every 250 ms the camera jumps to a random point of the minimap and
then to a random zoom between the whole map and the closest zoom, so terrain,
buildings, decor and units of every part of the map stream in and out of HD.
The run ends with the replay. It drives the game through its MCP server
(docs/development/mcp-ui-server.md), so it covers the HUD and replay paths that
tools/rendering/memory_scenario.py's benchmark does not.

    python3 tools/rendering/stress_replay.py --prepare --label master
    python3 tools/rendering/stress_replay.py --label change --compare master

Each game runs with its own user directory (GLOB2_USER_DATA_DIR), so saved
preferences are never touched. The game writes GLOB2_RENDER_MEMORY lines
(RenderMemoryReport fields, including the process footprint on macOS) that this
script turns into peaks and a late-run plateau per renderer. Results go to
artifacts/render-memory/stress/<label>/<renderer>/ (log, screenshots,
summary.json).
"""
import argparse
import base64
import json
import os
from pathlib import Path
import random
import re
import shutil
import statistics
import subprocess
import sys
import time

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS.parent))
sys.path.insert(0, str(TOOLS))
import mcp_stdio  # noqa: E402
import memory_scenario  # noqa: E402

ROOT = TOOLS.parents[1]
OUTPUT = ROOT / 'artifacts/render-memory/stress'
REPLAY = OUTPUT / 'honeycomb-256-full-match.replay'
MIB = 1024 * 1024
RENDERERS = ('programmable-gl', 'sdl-gpu', 'portable-sdl')
PLAYERS = ('castor', 'cortex', 'castor', 'cortex')
# The camera's wheel step and its zoom range (libs/gag/include/MapCamera.h):
# 60 steps out always reach the whole map; up to 40 back in reach 5x.
ZOOM_OUT_STEPS, ZOOM_IN_STEPS = 60, 40
# Reported as peaks and as the plateau of the run's last third.
GAUGES = (
    ('footprint_bytes', 'Process footprint'),
    ('cpu_surface_bytes', 'Decoded pixels held by surfaces'),
    ('cpu_high_resolution_bytes', '  of which HD artwork'),
    ('cpu_prepared_bytes', 'Upload staging'),
    ('device_snapshot_bytes', 'Device restoration snapshots'),
    ('device_retained_bytes', '  of which retained for released pixels'),
    ('device_shared_bytes', '  of which shared with frozen owners (no copy)'),
    ('frozen_pixel_writes', 'Writes into frozen pixels (count, should be 0)'),
    ('hd_sprite_draws', 'HD sprite draws (count)'),
    ('hd_sprite_room_refusals', '  native for lack of device room (count)'),
    ('hd_sprite_evictions', '  HD blocks evicted for room (count)'),
    ('device_resource_bytes', 'Render device resources'),
    ('cpu_compositor_bytes', 'Terrain compositor copies'),
    ('cpu_compositor_pinned_bytes', 'Terrain material snapshots alive'),
    ('cpu_compositor_pinned_generations', '  snapshot generations (count)'),
    ('cpu_terrain_page_bytes', 'Terrain page CPU bytes'),
    ('gpu_backend_texture_bytes', 'Portable renderer textures'),
)


def prepare(glob2):
    """Generate the standard map and record a whole match, played until one colony wins."""
    OUTPUT.mkdir(parents=True, exist_ok=True)
    map_file = OUTPUT / 'honeycomb-256.map.gz'
    work = OUTPUT / 'prepare'
    shutil.rmtree(work, ignore_errors=True)
    subprocess.run([glob2, 'map', 'generate', 'honeycomb-isle', '--width', '256', '--height', '256',
                    '--teams', '4', '--seed', '7', '--output', map_file], cwd=ROOT, check=True,
                   stdout=subprocess.DEVNULL)
    command = [glob2, 'game', 'run', '--map-file', map_file, '--game-seed', '11', '--ticks', '150000',
               '--win-probability', '0', '--write-replay', '--output-dir', work]
    for player in PLAYERS:
        command += ['--player', player]
    subprocess.run(command, cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    (work / 'game.replay').replace(REPLAY)
    shutil.rmtree(work, ignore_errors=True)


class Game:
    """The MCP client of one game window."""

    def __init__(self, port, pid=None):
        self.bridge = mcp_stdio.Bridge(f'http://127.0.0.1:{port}/mcp', timeout=30)
        self.token = None
        self.calls = 0
        self.pid = pid
        self.focus_retries = 0

    def raise_window(self):
        """Bring the game back in front; the MCP server cancels input while it lacks focus."""
        if sys.platform == 'darwin' and self.pid:
            subprocess.run(['osascript', '-e', 'tell application "System Events" to set frontmost of '
                            f'(first process whose unix id is {self.pid}) to true'], capture_output=True)

    def wait_ready(self, process, timeout=120):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise RuntimeError(f'Game exited during startup (exit {process.returncode})')
            try:
                self.bridge.ready(deadline=time.monotonic() + 5)
                return
            except (ConnectionRefusedError, TimeoutError, OSError):
                time.sleep(0.5)
        raise TimeoutError('The game never answered on its MCP port')

    def call(self, name, attempts=10, **arguments):
        if self.token is not None and name not in ('ui_status', 'ui_acquire_control'):
            arguments.setdefault('token', self.token)
        for attempt in range(attempts):
            self.calls += 1
            reply = self.bridge.forward({'jsonrpc': '2.0', 'id': self.calls, 'method': 'tools/call',
                                         'params': {'name': name, 'arguments': arguments}})
            if not reply or 'error' in reply:
                raise RuntimeError(f'{name}: {reply}')
            result = reply.get('result', {})
            content = result.get('structuredContent', {})
            if not result.get('isError'):
                return content, result
            # Another window took focus: the server cancelled this input but kept our lease.
            if 'focus' in str(content) and attempt + 1 < attempts:
                self.focus_retries += 1
                self.raise_window()
                time.sleep(0.5)
                continue
            raise RuntimeError(f'{name}: {content or result}')

    def acquire(self, attempts=20):
        """Take control, retrying while the window has not settled (focus changes cancel input)."""
        for _ in range(attempts):
            try:
                content, _ = self.call('ui_acquire_control')
                if content.get('token'):
                    self.token = content['token']
                    return
            except RuntimeError:
                pass
            time.sleep(1)
        raise RuntimeError('Could not take control of the game window')

    def controls(self):
        content, _ = self.call('ui_inspect')
        return list(iterate_controls(content.get('inspection', {})))

    def control(self, key):
        for surface, control in self.controls():
            if control.get('key') == key:
                return surface, control
        return None, None

    def act(self, key, action, value=None):
        surface, control = self.control(key)
        if control is None:
            return False
        arguments = dict(surface=surface, key=key, revision=control['revision'], action=action, inspect=False)
        if value is not None:
            arguments['value'] = value
        self.call('ui_act', **arguments)
        return True

    def screenshot(self, path):
        _, result = self.call('ui_screenshot')
        for item in result.get('content', []):
            if item.get('type') == 'image':
                path.write_bytes(base64.b64decode(item['data']))
                return True
        return False


def iterate_controls(inspection):
    """(surface instance, control) for every control of an inspection, depth first."""
    for surface in inspection.get('surfaces', []):
        stack = list(reversed(surface.get('controls', [])))
        while stack:
            control = stack.pop()
            yield surface.get('instance'), control
            stack.extend(reversed(control.get('children', [])))


def bounds(controls, key):
    for _, control in controls:
        if control.get('key') == key and control.get('bounds'):
            box = control['bounds']
            return box['x'], box['y'], box['w'], box['h']
    raise RuntimeError(f'The game shows no {key} canvas')


def set_speed(game, label):
    """Step the replay speed until the HUD shows `label` (for example 40x)."""
    _, control = game.control('game/speed')
    if control is None:
        raise RuntimeError('The replay shows no speed control')
    for value in range(int(control.get('min', 0)), int(control.get('max', 0)) + 1):
        if control.get('value_label') == label:
            return
        game.act('game/speed', 'set_value', value)
        _, control = game.control('game/speed')
    if control.get('value_label') != label:
        raise RuntimeError(f'No replay speed is labelled {label}')


def parse_memory(line):
    """Fields of one GLOB2_RENDER_MEMORY line as integers, or None."""
    if not line.startswith('GLOB2_RENDER_MEMORY '):
        return None
    return {key: int(value) for key, value in re.findall(r'(\w+)=(\d+)', line)}


def summarize(log_text, footprints):
    """Peaks, and the median of the run's last third (the plateau), per gauge."""
    records = [record for record in map(parse_memory, log_text.splitlines()) if record]
    summary = {'samples': len(records), 'peaks': {}, 'plateau': {}}
    for key, _ in GAUGES:
        values = [record[key] for record in records if key in record]
        if key == 'footprint_bytes':
            values += footprints
        if not values:
            continue
        summary['peaks'][key] = max(values)
        summary['plateau'][key] = int(statistics.median(values[len(values) * 2 // 3:]))
    peaks = [record.get('peak_footprint_bytes', 0) for record in records]
    if peaks and max(peaks):
        summary['peaks']['footprint_bytes'] = max(summary['peaks'].get('footprint_bytes', 0), max(peaks))
    if records:
        summary['image_decoded_bytes'] = records[-1].get('image_decoded_bytes', 0)
        summary['peak_rss_bytes'] = records[-1].get('peak_rss_bytes', 0)
    return summary


def process_footprint(pid):
    """The process's memory where the game cannot report its own footprint (Linux: resident set)."""
    value = memory_scenario.process_memory(pid)
    return value.get('VmRSS') if value else None


def run_renderer(args, renderer, port, directory):
    directory.mkdir(parents=True, exist_ok=True)
    profile = directory / 'profile'
    shutil.rmtree(profile, ignore_errors=True)
    profile.mkdir()
    environment = dict(os.environ, GLOB2_USER_DATA_DIR=str(profile),
                       GLOB2_RENDER_MEMORY_MS=str(args.report_ms), GLOB2_RENDER_MEMORY_SPRITES='10')
    command = [str(args.binary), 'replay', str(args.replay), '--renderer', renderer, '--window-size',
               args.window_size, '--no-fullscreen', '--mute', '--mcp-port', str(port)]
    log = directory / 'game.log'
    rng = random.Random(args.seed)
    footprints, started, ended = [], time.monotonic(), None
    jumps = skipped = 0
    game = None
    with log.open('w') as output:
        process = subprocess.Popen(command, cwd=ROOT, env=environment, stdout=output, stderr=subprocess.STDOUT)
        try:
            game = Game(port, process.pid)
            game.wait_ready(process)
            game.raise_window()
            game.acquire()
            # The spectator panel holds the fog switch; the replay may already be playing.
            for _ in range(20):
                if game.control('spectator/fog')[1] is not None:
                    break
                time.sleep(0.5)
            _, fog = game.control('spectator/fog')
            if fog and fog.get('value'):
                game.act('spectator/fog', 'set_value', False)
            set_speed(game, args.speed)
            controls = game.controls()
            mx, my, mw, mh = bounds(controls, 'game/minimap')
            vx, vy, vw, vh = bounds(controls, 'game/map')
            started = time.monotonic()
            next_check = next_shot = 0.0
            while process.poll() is None and time.monotonic() - started < args.max_seconds:
                step = time.monotonic()
                elapsed = step - started
                if elapsed >= next_check:
                    next_check = elapsed + 2
                    try:
                        if game.control('continue')[1] is not None:  # The replay-ended dialog.
                            ended = elapsed
                            break
                    except RuntimeError as error:
                        print(f'{renderer}: end check skipped: {error}', file=sys.stderr)
                    footprint = process_footprint(process.pid)
                    if footprint:
                        footprints.append(footprint)
                if args.screenshot_seconds and elapsed >= next_shot:
                    next_shot = elapsed + args.screenshot_seconds
                    try:
                        game.screenshot(directory / f'shot_{int(elapsed):04d}.png')
                    except RuntimeError as error:
                        print(f'{renderer}: screenshot skipped: {error}', file=sys.stderr)
                # A random spot of the map, then a random absolute zoom. The
                # camera path is drawn before any input, so a skipped step
                # leaves the rest of the path unchanged.
                spot = (mx + rng.randrange(mw), my + rng.randrange(mh))
                x, y = vx + vw // 8 + rng.randrange(vw * 3 // 4), vy + vh // 8 + rng.randrange(vh * 3 // 4)
                steps = rng.randint(0, ZOOM_IN_STEPS)
                renew = rng.random() < 0.02
                try:
                    game.call('ui_click', x=spot[0], y=spot[1])
                    game.call('ui_scroll', x=x, y=y, dy=-ZOOM_OUT_STEPS)
                    if steps:
                        game.call('ui_scroll', x=x, y=y, dy=steps)
                    if renew:
                        game.call('ui_renew_control')
                    jumps += 1
                except RuntimeError as error:
                    if process.poll() is not None:
                        break
                    skipped += 1
                    print(f'{renderer}: camera step skipped: {error}', file=sys.stderr)
                time.sleep(max(0.0, args.step_ms / 1000 - (time.monotonic() - step)))
            try:
                game.screenshot(directory / 'final.png')
            except RuntimeError as error:
                print(f'{renderer}: final screenshot skipped: {error}', file=sys.stderr)
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(30)
                except subprocess.TimeoutExpired:
                    process.kill()
    summary = summarize(log.read_text(errors='replace'), footprints)
    summary.update(renderer=renderer, seconds=round((ended or time.monotonic() - started), 1),
                   replay_finished=ended is not None, camera_jumps=jumps, skipped_steps=skipped,
                   focus_retries=game.focus_retries if game else 0, command=[str(part) for part in command])
    if not args.keep_profile:
        shutil.rmtree(profile, ignore_errors=True)
    return summary


def table(results, baseline=None):
    def mib(value, key=''):
        if value is None:
            return 'n/a'
        # Counts, not bytes, print as they are.
        return f'{value:,}' if key.endswith(('_generations', '_writes', '_draws', '_refusals', '_evictions')) else f'{value / MIB:,.0f}'
    lines = []
    for renderer, summary in results.items():
        before = (baseline or {}).get(renderer)
        header = [f'{renderer}, MiB'] + (['before peak', 'before plateau'] if before else []) + ['peak', 'plateau']
        lines += ['| ' + ' | '.join(header) + ' |', '|' + '---|' * len(header)]
        for key, name in GAUGES:
            cells = [name]
            if before:
                cells += [mib(before['peaks'].get(key), key), mib(before['plateau'].get(key), key)]
            cells += [mib(summary['peaks'].get(key), key), mib(summary['plateau'].get(key), key)]
            lines.append('| ' + ' | '.join(cells) + ' |')
        note = 'replay finished' if summary.get('replay_finished') else 'stopped at --max-seconds'
        lines += [f'\n{summary.get("samples", 0)} reports over {summary.get("seconds")} s ({note}); '
                  f'{summary.get("camera_jumps", 0)} camera jumps, {summary.get("skipped_steps", 0)} skipped\n']
    return '\n'.join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--label', required=True, help='Result name under artifacts/render-memory/stress/')
    parser.add_argument('--compare', help='Label of an earlier result to print beside this one')
    parser.add_argument('--prepare', action='store_true', help='Record the standard match first if it is missing')
    parser.add_argument('--replay', default=str(REPLAY), help='Replay to watch')
    parser.add_argument('--binary', help='glob2 to run (default: newest perf build)')
    parser.add_argument('--renderers', default=','.join(RENDERERS), help='Comma-separated renderers to run in turn')
    parser.add_argument('--speed', default='40x', help='Replay speed, as the HUD labels it')
    parser.add_argument('--step-ms', type=int, default=250, help='Time between camera jumps')
    parser.add_argument('--seed', type=int, default=5, help='Camera path seed')
    parser.add_argument('--report-ms', type=int, default=2000, help='GLOB2_RENDER_MEMORY_MS for the game')
    parser.add_argument('--screenshot-seconds', type=float, default=30, help='Screenshot period, 0 for none')
    parser.add_argument('--max-seconds', type=float, default=600, help='Stop a renderer that runs longer')
    parser.add_argument('--window-size', default='1280x720')
    parser.add_argument('--port', type=int, default=27470, help='MCP port of the first game; later ones count up')
    parser.add_argument('--keep-profile', action='store_true', help="Keep each game's user directory")
    args = parser.parse_args()
    args.binary = Path(args.binary) if args.binary else memory_scenario.newest('src/glob2')
    if args.prepare and not Path(args.replay).exists():
        prepare(args.binary)
    if not Path(args.replay).exists():
        raise SystemExit(f'{args.replay} is missing; pass --prepare to record the standard match')
    directory = OUTPUT / args.label
    directory.mkdir(parents=True, exist_ok=True)
    results = {}
    for index, renderer in enumerate(filter(None, args.renderers.split(','))):
        try:
            results[renderer] = run_renderer(args, renderer, args.port + index, directory / renderer)
        except Exception as error:  # One renderer's failure must not discard the others.
            print(f'{renderer}: failed: {error}', file=sys.stderr)
            continue
        print(f'{renderer}: peak footprint {results[renderer]["peaks"].get("footprint_bytes", 0) / MIB:,.0f} MiB',
              file=sys.stderr)
        # Saved after each renderer, so a later failure keeps finished results.
        (directory / 'summary.json').write_text(json.dumps(
            {'binary': str(args.binary), 'replay': str(args.replay), 'speed': args.speed, 'step_ms': args.step_ms,
             'seed': args.seed, 'renderers': results}, indent=2) + '\n')
    if not results:
        raise SystemExit('No renderer finished')
    baseline = None
    if args.compare:
        baseline = json.loads((OUTPUT / args.compare / 'summary.json').read_text())['renderers']
    print(table(results, baseline))
    print(f'Details: {directory.relative_to(ROOT)}/summary.json')
    return 0


if __name__ == '__main__':
    sys.exit(main())
