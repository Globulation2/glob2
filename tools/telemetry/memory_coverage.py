#!/usr/bin/env python3
"""Memory attribution coverage from performance telemetry exports.

    python3 tools/telemetry/memory_coverage.py perf.txt [more.txt ...] \\
        [--skip-seconds 30] [--out artifacts/memory-coverage] [--teams 8]

Reads the `GLOB2_PERF_SAMPLE` memory gauges a run printed (`GLOB2_TEAM_TIMELINE=1`,
or `glob2 game run --telemetry team-timeline`), one memory sample per window,
and checks the coverage targets of docs/development/performance-telemetry.md:

| measure | target |
| --- | --- |
| coverage (attributed / footprint) in >= 95% of samples | >= 90% |
| worst sample's coverage | >= 80% |
| unattributed heap growth (linear fit) | < max(1% of mean footprint, 32 MiB) per hour |
| memory.unattributed_negative | 0 |
| largest owner's share of attributed memory | reported; over 30% must be split |

Samples in the first `--skip-seconds` of a session (asset loading) are left out.
Prints a Markdown summary per session and writes it, and a PNG of owners over
time when matplotlib is installed, under `--out`. Exits 1 when a target is
missed, 2 when a file has no memory samples. Development tooling only.
"""
from __future__ import annotations

import argparse
import re
import statistics
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path

MiB = 1024 * 1024
# Gauges that are not owners: OS totals and figures derived from them.
NOT_OWNERS = {
    'memory.process.footprint', 'memory.process.peak', 'memory.process.heap_in_use',
    'memory.process.non_heap', 'memory.process.file_backed', 'memory.gpu.driver',
    'memory.attributed', 'memory.unattributed', 'memory.unattributed.heap',
    'memory.unattributed_negative',
}
FIELD = re.compile(r'(\w[\w.]*)=("[^"]*"|\S+)')


def fields(line: str) -> dict[str, str]:
    return {k: v.strip('"') for k, v in FIELD.findall(line)}


@dataclass
class Session:
    name: str
    roles: dict[str, str] = field(default_factory=dict)
    units: dict[str, str] = field(default_factory=dict)
    # elapsed end (ns) -> scope -> value
    samples: dict[int, dict[str, float]] = field(default_factory=lambda: defaultdict(dict))
    negative: int = 0


def read(path: Path) -> list[Session]:
    sessions: dict[str, Session] = {}
    with path.open(errors='replace') as stream:
        for line in stream:
            if not line.startswith('GLOB2_PERF_'):
                continue
            record = line.split(' ', 1)[0]
            values = fields(line)
            scope = values.get('scope', '')
            if not scope.startswith('memory.'):
                continue
            session = sessions.setdefault(values.get('session', '0'),
                                          Session(f"{path.name}#{values.get('session', '0')}"))
            if record == 'GLOB2_PERF_SCHEMA':
                session.units[scope] = values.get('unit', '')
                if 'memory_role' in values:
                    session.roles[scope] = values['memory_role']
            elif record == 'GLOB2_PERF_SAMPLE':
                if scope == 'memory.unattributed_negative':
                    session.negative += int(values.get('calls', '0'))
                    continue
                if values.get('unit') not in ('bytes', None) or 'max_value' not in values:
                    continue
                end = int(values['elapsed_ns'])
                session.samples[end][scope] = float(values['max_value'])
    return [s for s in sessions.values() if s.samples]


def owners(session: Session) -> list[str]:
    seen = {scope for sample in session.samples.values() for scope in sample}
    if session.roles:
        return sorted(s for s in seen if session.roles.get(s) in ('owner', 'gpu'))
    return sorted(s for s in seen if s not in NOT_OWNERS)


def linear_slope(xs: list[float], ys: list[float]) -> float:
    if len(xs) < 2 or len(set(xs)) < 2:
        return 0.0
    return statistics.linear_regression(xs, ys).slope


def analyse(session: Session, skip_seconds: float, teams: int | None) -> tuple[str, bool, dict]:
    times = sorted(session.samples)
    start = times[0]
    kept = [t for t in times if t - start >= skip_seconds * 1e9]
    if not kept:
        kept = times
    rows = [session.samples[t] for t in kept]
    coverage = [r['memory.attributed'] / r['memory.process.footprint']
                for r in rows if r.get('memory.process.footprint') and 'memory.attributed' in r]
    hours = [(t - start) / 3.6e12 for t in kept]
    heap = [r.get('memory.unattributed.heap') for r in rows]
    growth_points = [(h, v) for h, v in zip(hours, heap) if v is not None]
    growth = linear_slope([h for h, _ in growth_points], [v for _, v in growth_points])
    footprint_mean = statistics.fmean(r['memory.process.footprint'] for r in rows
                                      if r.get('memory.process.footprint')) if coverage else 0
    growth_limit = max(0.01 * footprint_mean, 32 * MiB)
    names = owners(session)
    attributed_mean = statistics.fmean(r.get('memory.attributed', 0) for r in rows) or 1
    shares = sorted(((statistics.fmean(r.get(n, 0) for r in rows) / attributed_mean, n) for n in names),
                    reverse=True)
    p5 = sorted(coverage)[max(0, int(0.05 * len(coverage)) - 1)] if coverage else 0
    checks = {
        'coverage_p5': (p5, p5 >= 0.90),
        'coverage_worst': (min(coverage, default=0), min(coverage, default=0) >= 0.80),
        'unattributed_heap_growth_mib_per_hour': (growth / MiB, growth < growth_limit),
        'unattributed_negative': (session.negative, session.negative == 0),
        'largest_owner_share': (shares[0][0] if shares else 0, not shares or shares[0][0] <= 0.30),
    }
    ok = all(passed for _, passed in checks.values())
    lines = [f'### {session.name}', '',
             f'{len(rows)} samples after the first {skip_seconds:g} s, '
             f'mean footprint {footprint_mean / MiB:.0f} MiB.', '',
             '| measure | value | target | met |', '| --- | --- | --- | --- |',
             f"| coverage p5 | {p5:.1%} | >= 90% | {'yes' if checks['coverage_p5'][1] else 'no'} |",
             f"| coverage median | {statistics.median(coverage) if coverage else 0:.1%} | | |",
             f"| coverage worst | {checks['coverage_worst'][0]:.1%} | >= 80% | {'yes' if checks['coverage_worst'][1] else 'no'} |",
             f"| unattributed heap growth | {growth / MiB:.1f} MiB/h | < {growth_limit / MiB:.0f} MiB/h | "
             f"{'yes' if checks['unattributed_heap_growth_mib_per_hour'][1] else 'no'} |",
             f"| unattributed_negative | {session.negative} | 0 | {'yes' if checks['unattributed_negative'][1] else 'no'} |",
             f"| largest owner share | {checks['largest_owner_share'][0]:.1%} | <= 30% | "
             f"{'yes' if checks['largest_owner_share'][1] else 'no'} |", '',
             '| top owners | mean MiB | share of attributed |' + (' per team MiB |' if teams else ''),
             '| --- | --- | --- |' + (' --- |' if teams else '')]
    for share, name in shares[:5]:
        mean = statistics.fmean(r.get(name, 0) for r in rows)
        lines.append(f'| `{name}` | {mean / MiB:.1f} | {share:.1%} |' +
                     (f' {mean / MiB / teams:.2f} |' if teams else ''))
    return '\n'.join(lines) + '\n', ok, {'times': hours, 'rows': rows, 'owners': names}


def plot(path: Path, data: dict, title: str) -> bool:
    try:
        import matplotlib
        matplotlib.use('Agg')
        import matplotlib.pyplot as plt
    except ImportError:
        return False
    figure, axis = plt.subplots(figsize=(10, 5))
    hours = data['times']
    rows = data['rows']
    for name in data['owners']:
        axis.plot(hours, [r.get(name, 0) / MiB for r in rows], label=name.removeprefix('memory.'))
    axis.plot(hours, [r.get('memory.process.footprint', 0) / MiB for r in rows], 'k', label='footprint')
    axis.set_xlabel('hours')
    axis.set_ylabel('MiB')
    axis.set_title(title)
    axis.legend(fontsize=6, ncol=3)
    figure.tight_layout()
    figure.savefig(path, dpi=120)
    plt.close(figure)
    return True


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('files', nargs='+', type=Path)
    parser.add_argument('--skip-seconds', type=float, default=30)
    parser.add_argument('--teams', type=int, help='report owners per team for this many teams')
    parser.add_argument('--out', type=Path, help='directory for summary.md and owner PNGs')
    args = parser.parse_args(argv)
    summary, ok = [], True
    for path in args.files:
        sessions = read(path)
        if not sessions:
            print(f'{path}: no memory samples', file=sys.stderr)
            return 2
        for session in sessions:
            text, passed, data = analyse(session, args.skip_seconds, args.teams)
            ok &= passed
            summary.append(text)
            if args.out:
                args.out.mkdir(parents=True, exist_ok=True)
                plot(args.out / (re.sub(r'\W+', '_', session.name) + '.png'), data, session.name)
    text = '\n'.join(summary)
    print(text)
    if args.out:
        (args.out / 'summary.md').write_text(text)
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
