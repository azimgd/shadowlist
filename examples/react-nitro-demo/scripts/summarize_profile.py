"""Reduce xctrace time-profile XML using the app's fast-scenario signposts."""
from collections import Counter
import json
from pathlib import Path
import sys
import xml.etree.ElementTree as E

screen = sys.argv[1]
folder = Path(sys.argv[2]) if len(sys.argv) > 2 else Path('/tmp')

def read(path):
    root = E.parse(path).getroot()
    refs = {e.get('id'): e for e in root.iter() if e.get('id')}
    def resolve(e):
        return refs[e.get('ref')] if e.get('ref') else e
    return root, resolve

root, resolve = read(folder / f'{screen}-signposts.xml')
limits = {}
for row in root.findall('./node[1]/row'):
    cells = [resolve(e) for e in row]
    if cells[11].get('fmt') == 'fast':
        limits[cells[3].get('fmt')] = int(cells[0].text)
assert set(limits) == {'Begin', 'End'}, limits
root, resolve = read(folder / f'{screen}-profile.xml')
inclusive, leaf, stacks = Counter(), Counter(), Counter()
samples, total = 0, 0
for row in root.findall('./node/row'):
    cells = [resolve(e) for e in row]
    if not limits['Begin'] <= int(cells[0].text) <= limits['End'] or 'Main Thread' not in cells[1].get('fmt', ''):
        continue
    frames = [resolve(e).get('name', '?') for e in cells[6]]
    weight = int(cells[5].text) / 1e6
    samples += 1; total += weight
    for name in set(frames): inclusive[name] += weight
    if frames: leaf[frames[0]] += weight
    stacks['\n'.join(frames)] += weight
out = dict(screen=screen, scenario='fast', main_samples=samples, sampled_main_ms=total, interval_ns=limits,
    inclusive_ms=dict(inclusive.most_common()), leaf_ms=dict(leaf.most_common()), stacks_ms=dict(stacks.most_common(20)))
destination = Path(__file__).resolve().parents[1] / 'artifacts/profiles' / f'{screen}-summary.json'
destination.write_text(json.dumps(out, indent=2) + '\n')
print(screen, samples, total)
for name, weight in inclusive.most_common():
    if weight >= 10 and len(name) < 150 and any(t in name for t in ('FeedList', 'ShadowList', 'NativeList', 'BenchmarkViewport', 'hermes::vm::Runtime::', 'UICollectionViewFlow', 'HybridView', 'ListInstance', 'performSyncWork')):
        print(round(weight, 1), name)
