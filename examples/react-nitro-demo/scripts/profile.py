"""Diagnostic runs, excluded from results.json. Requires Xcode Instruments."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import time
from bench import ART, APP, UDID, sim

parser = argparse.ArgumentParser()
parser.add_argument('--label', default='profile')
parser.add_argument('--allocations', action='store_true')
args = parser.parse_args()
folder = ART / 'profiles'
folder.mkdir(parents=True, exist_ok=True)
for screen in ('nitro', 'shadow'):
    report = Path(sim('get_app_container', UDID, APP, 'data')) / 'Documents/benchmark.json'
    subprocess.run(['xcrun', 'simctl', 'terminate', UDID, APP], capture_output=True)
    report.unlink(missing_ok=True)
    launch = sim('launch', UDID, APP, '--screen', screen, '--benchmark', 'all', env=dict(os.environ, SIMCTL_CHILD_BENCH_LAUNCH_EPOCH=str(time.time())))
    pid = launch.rsplit(':', 1)[1].strip()
    time.sleep(3)
    destination = folder / f'{args.label}-{screen}.trace'
    command = ['xcrun', 'xctrace', 'record', '--device', UDID, '--template', 'Time Profiler', '--instrument', 'os_signpost', '--attach', pid, '--time-limit', '50s', '--output', str(destination), '--no-prompt']
    if args.allocations:
        command += ['--instrument', 'Allocations']
    with (folder / f'{args.label}-{screen}.log').open('w') as log:
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
    if report.exists():
        (folder / f'{args.label}-{screen}.json').write_text(report.read_text())
    for tool, suffix, flags in [('heap', 'heap', ['-s', '--noContent']), ('vmmap', 'vmmap', ['-summary'])]:
        with (folder / f'{args.label}-{screen}-{suffix}.txt').open('w') as output:
            subprocess.run(['/usr/bin/' + tool, *flags, pid], stdout=output, stderr=subprocess.STDOUT)
    print(destination, flush=True)
