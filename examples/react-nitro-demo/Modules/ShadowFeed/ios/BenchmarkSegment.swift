internal import Foundation

final class BenchmarkSegment {
  let name: String
  let start: Double
  let initial: BenchmarkStats
  let initialRenders: Double
  var frames: [[Double]] = []
  var peakMemory = 0.0
  var peakCells = 0
  var totalCells = 0
  var samples = 0
  var latency: Double?
  var targetIndex: Int?
  var success = false
  var visited = Set<Int>()
  var lastStats: BenchmarkStats
  init(_ name: String, start: Double, stats: BenchmarkStats, renders: Double) {
    self.name = name
    self.start = start
    initial = stats
    lastStats = stats
    initialRenders = renders
    peakMemory = stats.footprint
  }

  private func percentile(_ values: [Double], _ fraction: Double) -> Double {
    guard !values.isEmpty else { return 0 }
    return values[min(values.count - 1, Int(ceil(Double(values.count) * fraction)) - 1)]
  }

  private static let rawColumns = [
    "time_s", "frame_ms", "main_cpu_ms", "blank_fraction", "mounted_cells", "cpu_ms",
    "footprint_mb", "probe_ms", "prepared_before_screens", "prepared_after_screens", "unsettled_cells"
  ]

  func result(now: Double, renders: Double) -> [String: Any] {
    let frameTimes = frames.map { $0[1] }.sorted()
    let duration = now - start
    let sum = frameTimes.reduce(0, +)
    return [
      "includes_initial_interval": true,
      "scenario": name,
      "duration_s": duration,
      "success": success,
      "latency_ms": latency as Any? ?? NSNull(),
      "target_index": targetIndex as Any? ?? NSNull(),
      "frames": frames.count,
      "avg_fps": sum > 0 ? Double(frameTimes.count) * 1000 / sum : 0,
      "frame_p50_ms": percentile(frameTimes, 0.5),
      "frame_p95_ms": percentile(frameTimes, 0.95),
      "frame_p99_ms": percentile(frameTimes, 0.99),
      "frames_gt16_7": frameTimes.filter { $0 > 16.7 }.count,
      "frames_gt33": frameTimes.filter { $0 > 33 }.count,
      "missed_vsyncs": frameTimes.reduce(0) { $0 + max(0, Int(($1 / (1000 / 60)).rounded()) - 1) },
      "hitch_ms_per_s": frameTimes.reduce(0) { $0 + max(0, $1 - 1000 / 60) } / max(0.001, duration),
      "main_cpu_ms": (lastStats.main - initial.main) * 1000,
      "cpu_ms": (lastStats.cpu - initial.cpu) * 1000,
      "peak_footprint_mb": peakMemory,
      "main_frame_p95_ms": percentile(frames.map { $0[2] }.sorted(), 0.95),
      "probe_p95_ms": percentile(frames.map { $0[7] }.sorted(), 0.95),
      "unsettled_frames": frames.filter { $0[10] > 0 }.count,
      "blank_frames": frames.filter { $0[3] > 0.02 }.count,
      "max_blank_fraction": frames.map { $0[3] }.max() ?? 0,
      "peak_mounted_cells": peakCells,
      "mean_mounted_cells": samples == 0 ? 0 : Double(totalCells) / Double(samples),
      "max_prepared_before_screens": frames.map { $0[8] }.max() ?? 0,
      "max_prepared_after_screens": frames.map { $0[9] }.max() ?? 0,
      "row_renders": renders - initialRenders,
      "distinct_visible_rows": visited.count,
      "raw_columns": Self.rawColumns,
      "raw_frames": frames
    ]
  }
}
