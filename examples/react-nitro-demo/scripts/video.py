"""Separate recording trials; align the start of the common 15 s + 24 s script."""
import json
import os
from pathlib import Path
import signal
import subprocess
import time
from bench import ART, APP, UDID, sim

folder = ART / 'recordings'
folder.mkdir(parents=True, exist_ok=True)
starts = []
for screen in ('nitro', 'shadow'):
    report = Path(sim('get_app_container', UDID, APP, 'data')) / 'Documents/benchmark.json'
    subprocess.run(['xcrun', 'simctl', 'terminate', UDID, APP], capture_output=True)
    report.unlink(missing_ok=True)
    recorder = subprocess.Popen(['xcrun', 'simctl', 'io', UDID, 'recordVideo', '--codec=h264', '--force', str(folder / f'{screen}.mov')], stderr=subprocess.PIPE, text=True)
    while 'Recording started' not in recorder.stderr.readline():
        if recorder.poll() is not None:
            raise RuntimeError('simctl recording failed')
    recorded = time.time()
    launched = time.time()
    sim('launch', UDID, APP, '--screen', screen, '--benchmark', 'video', env=dict(os.environ, SIMCTL_CHILD_BENCH_LAUNCH_EPOCH=str(launched)))
    deadline = time.monotonic() + 90
    while not report.exists() and time.monotonic() < deadline:
        time.sleep(0.25)
    recorder.send_signal(signal.SIGINT)
    recorder.communicate(timeout=30)
    data = json.loads(report.read_text())
    assert all(s['success'] for s in data['segments']), screen
    start = launched - recorded + data['segments'][0]['latency_ms'] / 1000 + 0.3667
    starts.append(start)
    data.update(record_start_epoch=recorded, launch_epoch=launched, trim_start_s=start)
    (folder / f'{screen}.json').write_text(json.dumps(data, separators=(',', ':')) + '\n')
    print(screen, 'recorded; trim start', round(start, 3), flush=True)

banner = folder / 'labels.png'
subprocess.run(['swift', '-', str(banner)], input="""
import AppKit
let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 932, pixelsHigh: 36, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: bitmap)
NSColor.white.setFill()
NSRect(x: 0, y: 0, width: 932, height: 36).fill()
let attributes: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: 23, weight: .semibold), .foregroundColor: NSColor.black]
for (i, title) in ["React Nitro List", "ShadowList"].enumerated() {
  let text = title as NSString
  text.draw(at: NSPoint(x: CGFloat(i * 466) + (466 - text.size(withAttributes: attributes).width) / 2, y: 4), withAttributes: attributes)
}
try bitmap.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: CommandLine.arguments.last!))
""", text=True, check=True)
filters = [f"[{i}:v]trim=start={start}:duration=39.4,setpts=PTS-STARTPTS,fps=30,scale=466:678,pad=466:714:0:36:color=white[v{i}]" for i, start in enumerate(starts)]
filters += ['[v0][v1]hstack=inputs=2:shortest=1[stack]', '[stack][2:v]overlay=0:0:shortest=1[out]']
subprocess.run(['/opt/homebrew/bin/ffmpeg', '-y', '-i', str(folder / 'nitro.mov'), '-i', str(folder / 'shadow.mov'), '-loop', '1', '-i', str(banner), '-filter_complex', ';'.join(filters), '-map', '[out]', '-c:v', 'libx264', '-preset', 'medium', '-crf', '27', '-maxrate', '2M', '-bufsize', '4M', '-pix_fmt', 'yuv420p', '-movflags', '+faststart', '-t', '39.4', '-an', str(ART / 'comparison.mp4')], check=True)
assert (ART / 'comparison.mp4').stat().st_size < 14_000_000
for screen in ('nitro', 'shadow'):
    (folder / f'{screen}.mov').unlink()
