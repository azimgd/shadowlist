"""Alternating fresh-process trials. Only the dedicated simulator is touched."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import statistics
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
UDID = 'B2615FE6-749C-4B82-B371-8BA47A89790E'
APP = 'com.example.shadowlistnitro'
ART = ROOT / 'artifacts'

def sim(*args, **kwargs):
    return subprocess.check_output(['xcrun', 'simctl', *args], text=True, **kwargs).strip()

def aggregate():
    runs = [json.loads(p.read_text()) for p in sorted((ART / 'raw').glob('*/*.json'))]
    focused = {(r['label'], r['screen']) for r in runs if r['scenario'] == 'updates'}
    groups = {}
    for run in runs:
        if run.get('superseded'):
            continue
        for segment in run['segments']:
            if run['scenario'] == 'all' and (run['label'], run['screen']) in focused and segment['scenario'] in ('single_update', 'refresh_equal', 'full_refresh'):
                segment['excluded_from_aggregate'] = 'Superseded by focused deterministic update cohort.'
            if segment.get('excluded_from_aggregate'):
                continue
            key = (run['label'], run['screen'], segment['scenario'])
            groups.setdefault(key, []).append(segment)
    summary = []
    for (label, screen, scenario), segments in groups.items():
        entry = dict(label=label, screen=screen, scenario=scenario, runs=len(segments), successes=sum(s['success'] for s in segments))
        for key in segments[0]:
            values = [s[key] for s in segments if isinstance(s[key], (int, float)) and not isinstance(s[key], bool)]
            if values:
                quartiles = statistics.quantiles(values, n=4) if len(values) > 1 else values * 3
                entry[key] = dict(median=statistics.median(values), min=min(values), max=max(values), p25=quartiles[0], p75=quartiles[2])
        summary.append(entry)
    environment = dict(mac_model=subprocess.check_output(['sysctl', '-n', 'hw.model'], text=True).strip(),
        chip=subprocess.check_output(['sysctl', '-n', 'machdep.cpu.brand_string'], text=True).strip(),
        memory_bytes=int(subprocess.check_output(['sysctl', '-n', 'hw.memsize'], text=True)),
        os=platform.platform(), simulator='iPhone Duo / iOS 27.1', udid=UDID, device=False,
        sdk='React Nitro 0.0.1-alpha.16', configuration='Release', target_fps=60)
    (ART / 'results.json').write_text(json.dumps(dict(environment=environment, raw_runs=runs, aggregates=summary, calibration=[json.loads(p.read_text()) for p in sorted((ART / 'calibration').glob('*.json'))], notes={'calibration': 'Smoke/calibration runs excluded from aggregates; first fast endpoint check failed and was repaired before baseline.', 'baseline_v2': 'After shared parity work and corrected full harness; height observer installed on every bind.', 'callback_once_v2': 'Same corrected harness; only adapter change: install the height observer once per native cell.', 'phase3_recycle_measure_v1': 'Early item recycling before measurement/mount, detached reuse pool, single-column measured-growth cutoff. Same app harness/config as callback_once_v2; five alternating pairs.', 'phase3_pool_locality_v2': 'Intermediate Phase 3 cohort: v1 plus exact-row preference and farthest-row recycling within each existing pool; no extra cells/window. Five alternating pairs.', 'phase3_attached_reuse_v3': 'Final production code: v2 plus restoring cell attachment before prepareForReuse/data-source configuration. Five N/S pairs; unrelated host build load observed and retained.', 'phase3_confirmation_v3': 'Same v3 production binary/source, five further S/N pairs. Primary final cohort chosen before running, not by outcome. Shared host load remains a limitation; both v3 cohorts retained.', 'diagnostics': 'phase3/ holds separate cell/visible-entry audits, patches and profiles. They are excluded from timing aggregates.', 'source_hash_scope': 'Phase 3 includes UIKit and core sources plus app Swift/TS; historical hashes covered app Swift/TS only.', 'cold_frames': 'Zero intervals means CADisplayLink became available at first content; frame percentiles are not available for cold launch.', 'superseded': 'Original cohorts omitted the first command-to-callback interval and used subview-order update targets. All v2 stages were rerun; original raw runs are retained but excluded.', 'memory': 'Sampled phys_footprint in MiB, every six display-link callbacks; not an allocation count.'}), separators=(',', ':')) + '\n')

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--label', default='baseline')
    parser.add_argument('--runs', type=int, default=5)
    parser.add_argument('--scenario', default='all')
    parser.add_argument('--first', choices=['nitro', 'shadow'], default='nitro')
    args = parser.parse_args()
    directory = ART / 'raw' / args.label
    directory.mkdir(parents=True, exist_ok=True)
    paths = sorted((ROOT / 'Modules/ShadowFeed/ios').glob('*.swift')) + sorted((ROOT / 'src').glob('*.ts*'))
    paths += sorted((ROOT.parents[1] / 'packages/shadowlist-uikit/Sources').rglob('*.mm')) + sorted((ROOT.parents[1] / 'packages/shadowlist-uikit/Sources').rglob('*.h'))
    paths += sorted((ROOT.parents[1] / 'packages/shadowlist-core').rglob('*.cpp')) + sorted((ROOT.parents[1] / 'packages/shadowlist-core').rglob('*.hpp'))
    digest = hashlib.sha256(b''.join(p.read_bytes() for p in paths)).hexdigest()
    for trial in range(1, args.runs + 1):
        for screen in ([args.first, 'shadow' if args.first == 'nitro' else 'nitro']):
            destination = directory / f'{args.scenario}-{trial:02d}-{screen}.json'
            if destination.exists():
                previous = json.loads(destination.read_text())
                if previous['source_sha256'] != digest or not all(s['success'] for s in previous['segments']):
                    raise RuntimeError('Existing trial failed or uses different source; choose a new label.')
                continue
            container = Path(sim('get_app_container', UDID, APP, 'data'))
            report = container / 'Documents/benchmark.json'
            report.unlink(missing_ok=True)
            subprocess.run(['xcrun', 'simctl', 'terminate', UDID, APP], capture_output=True)
            time.sleep(2)
            environment = dict(os.environ, SIMCTL_CHILD_BENCH_LAUNCH_EPOCH=str(time.time()))
            sim('launch', UDID, APP, '--screen', screen, '--benchmark', args.scenario, env=environment)
            deadline = time.monotonic() + 120
            while not report.exists() and time.monotonic() < deadline:
                time.sleep(0.25)
            if not report.exists():
                raise RuntimeError(f'Timeout: {screen} {args.scenario}; no benchmark result')
            data = json.loads(report.read_text())
            for segment in data['segments']:
                frames = segment['raw_frames']
                if segment.get('includes_initial_interval') and segment['scenario'] != 'cold':
                    assert abs(sum(f[1] for f in frames) / 1000 - segment['duration_s']) < 0.00001, 'Unaccounted frame interval'
                    assert abs(sum(f[2] for f in frames) - segment['main_cpu_ms']) < 0.001, 'Unaccounted main CPU interval'
                    assert abs(sum(f[5] for f in frames) - segment['cpu_ms']) < 0.001, 'Unaccounted process CPU interval'
                if args.scenario in ('all', 'updates') and segment['scenario'] == 'single_update':
                    assert segment['target_index'] == 1999, 'Update target differs from the fixed script'
            data.update(label=args.label, trial=trial, source_sha256=digest, launch_epoch=float(environment['SIMCTL_CHILD_BENCH_LAUNCH_EPOCH']))
            if args.scenario == 'updates':
                for segment in data['segments']:
                    if segment['scenario'] in ('cold', 'jump_end'):
                        segment['excluded_from_aggregate'] = 'Setup phase for focused update trials; excluded to avoid double-counting cold/jump cohorts.'
            destination.write_text(json.dumps(data, separators=(',', ':')) + '\n')
            aggregate()
            print(args.label, trial, screen, [(s['scenario'], s['success'], round(s['avg_fps'], 1), round(s['cpu_ms'], 1), s['row_renders']) for s in data['segments']], flush=True)
            if not all(s['success'] for s in data['segments']):
                raise RuntimeError('Scenario correctness failed; inspect saved raw result before continuing.')
