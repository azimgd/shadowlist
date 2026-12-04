"""Sweep the installed build on our dedicated simulator; this is not a benchmark."""
import json
from pathlib import Path
import subprocess
import time

UDID = 'B2615FE6-749C-4B82-B371-8BA47A89790E'
APP = 'com.example.shadowlistnitro'
ARTIFACTS = Path(__file__).resolve().parents[1] / 'artifacts'

def simctl(*args):
    return subprocess.check_output(['xcrun', 'simctl', *args], text=True).strip()

ARTIFACTS.mkdir(exist_ok=True)
reports = {}
for screen in ('nitro', 'shadow'):
    container = Path(simctl('get_app_container', UDID, APP, 'data'))
    report = container / 'Documents' / f'verification-{screen}.json'
    report.unlink(missing_ok=True)
    subprocess.run(['xcrun', 'simctl', 'terminate', UDID, APP], capture_output=True)
    simctl('launch', UDID, APP, '--screen', screen, '--verify-feed')
    deadline = time.monotonic() + 240
    while not report.exists() and time.monotonic() < deadline:
        time.sleep(0.5)
    data = json.loads(report.read_text())
    (ARTIFACTS / report.name).write_text(json.dumps(data, sort_keys=True) + '\n')
    simctl('io', UDID, 'screenshot', str(ARTIFACTS / f'{screen}-end.png'))
    assert data['reachedEnd'] and data['count'] == 2000, (screen, data['count'])
    assert not data['errors'], (screen, data['errors'])
    assert set(data['rows']) == {str(i) for i in range(1, 2001)}
    assert sum(row['images'] == 2 for row in data['rows'].values()) == 666
    assert all(row['images'] in (1, 2) and row['height'] > 0 for row in data['rows'].values())
    reports[screen] = data['rows']
    print(f'{screen}: 2000 rows, 666 photos, no clipped contents, reached end', flush=True)

differences = []
for key, row in reports['nitro'].items():
    other = reports['shadow'][key]
    if any(abs(row[field] - other[field]) > 1 for field in row):
        differences.append(key)
assert not differences, f'Different row geometry: {differences[:20]}'
print('Both lists agree on every row height, text height, image count and photo height (within 1 pt).')
