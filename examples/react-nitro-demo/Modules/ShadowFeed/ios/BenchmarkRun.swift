internal import Darwin
internal import Foundation
internal import NitroModules
internal import os
internal import ShadowListKit
internal import UIKit

final class BenchmarkRun: NSObject {
  private static var active: BenchmarkRun?
  private let screen: String
  private let scenario: String
  private let command: any Callback<(String, Double), Void>
  private let renders: any Callback<Void, Double>
  private let thread = mach_thread_self()
  private let signpostLog = OSLog(subsystem: "shadowlist.nitro.bench", category: .pointsOfInterest)
  private var link: CADisplayLink?
  private var scroll: UIScrollView?
  private var segment: BenchmarkSegment!
  private var sequence: [String]
  private var results: [[String: Any]] = []
  private var config: [String: Any] = [:]
  private var lastTick: Double?
  private var lastStats: BenchmarkStats
  private var memory = 0.0
  private var ticks = 0
  private var gapUntil = 0.0
  private var target = 0
  private var leg = -1
  private var legFrom = 0.0
  private var legTo = 0.0
  private var reachedBottom = false
  private var visibleAtStart: [Int] = []

  static func start(
    screen: String,
    command: any Callback<(String, Double), Void>,
    renders: any Callback<Void, Double>
  ) {
    let args = ProcessInfo.processInfo.arguments
    guard let index = args.firstIndex(of: "--benchmark"), args.indices.contains(index + 1) else { return }
    #if DEBUG
      fatalError("Benchmarks require a Release build")
    #else
      active = BenchmarkRun(screen: screen, scenario: args[index + 1], command: command, renders: renders)
    #endif
  }

  private init(
    screen: String,
    scenario: String,
    command: any Callback<(String, Double), Void>,
    renders: any Callback<Void, Double>
  ) {
    self.screen = screen
    self.scenario = scenario
    self.command = command
    self.renders = renders
    sequence = scenario == "all" ? [
      "slow",
      "fast",
      "jump_middle",
      "jump_end",
      "single_update",
      "refresh_equal",
      "full_refresh"
    ]
      : scenario == "updates" ? ["jump_end", "single_update", "refresh_equal", "full_refresh"]
      : scenario == "video" ? ["slow", "fast"] : scenario == "cold" ? [] : [scenario]
    lastStats = BenchmarkStats(cpu: 0, main: 0, footprint: 0)
    super.init()
    lastStats = BenchmarkStats.read(thread: thread, memory: true)
    memory = lastStats.footprint
    let now = CACurrentMediaTime()
    let request = Double(ProcessInfo.processInfo.environment["BENCH_LAUNCH_EPOCH"] ?? "") ?? Date()
      .timeIntervalSince1970
    segment = BenchmarkSegment(
      "cold",
      start: now - (Date().timeIntervalSince1970 - request),
      stats: BenchmarkStats(cpu: 0, main: 0, footprint: 0),
      renders: 0
    )
    link = CADisplayLink(target: self, selector: #selector(tick))
    link?.preferredFrameRateRange = CAFrameRateRange(minimum: 60, maximum: 60, preferred: 60)
    link?.add(to: .main, forMode: .common)
    os_signpost(.begin, log: signpostLog, name: "Scenario", "%{public}@", "cold")
  }

  deinit { mach_port_deallocate(mach_task_self_, thread) }
  private func renderCount() -> Double {
    (try? renders.callSync(())) ?? -1
  }

  @objc private func tick(_ sender: CADisplayLink) {
    let now = CACurrentMediaTime()
    if scroll == nil {
      scroll = BenchmarkViewport.find()
    }
    guard let scroll, scroll.bounds.height > 0 else {
      if now - segment.start > 15 {
        finish(now)
      }
      return
    }
    if gapUntil > 0 {
      if now < gapUntil {
        return
      }
      gapUntil = 0
      beginNext(now, scroll)
      return
    }
    let probeStart = CACurrentMediaTime()
    let state = BenchmarkViewport(scroll)
    recordFrame(now: now, state: state, probeStart: probeStart)
    advance(now: now, scroll: scroll, state: state)
  }

  private func recordFrame(now: Double, state: BenchmarkViewport, probeStart: Double) {
    ticks += 1
    let stats = BenchmarkStats.read(thread: thread, memory: ticks % 6 == 0 || segment.name == "cold")
    if stats.footprint > 0 {
      memory = stats.footprint
    }
    segment.peakMemory = max(segment.peakMemory, memory)
    segment.peakCells = max(segment.peakCells, state.cells)
    segment.totalCells += state.cells
    segment.samples += 1
    if let lastTick {
      segment.frames.append([
        now - segment.start,
        (now - lastTick) * 1000,
        (stats.main - lastStats.main) * 1000,
        state.blank,
        Double(state.cells),
        (stats.cpu - lastStats.cpu) * 1000,
        memory,
        (CACurrentMediaTime() - probeStart) * 1000,
        state.preparedBefore,
        state.preparedAfter,
        Double(state.unsettled)
      ])
    }
    lastTick = now
    lastStats = stats
    segment.lastStats = stats
    segment.visited.formUnion(state.ids)
  }

  private func advance(now: Double, scroll: UIScrollView, state: BenchmarkViewport) {
    let elapsed = now - segment.start
    switch segment.name {
    case "cold":
      checkFirstContent(now: now, elapsed: elapsed, scroll: scroll, state: state)
    case "slow":
      if elapsed >= 15 {
        segment.success = true
        finish(now)
        return
      }
      scroll.setContentOffset(CGPoint(x: 0, y: min(end(scroll), elapsed * scroll.bounds.height)), animated: false)
    case "fast":
      advanceFastScroll(now: now, elapsed: elapsed, scroll: scroll, state: state)
    case "jump_middle", "jump_end":
      checkResponse(now: now, elapsed: elapsed, state: state, ready: state.ids.contains(target + 1))
    case "single_update", "full_refresh":
      checkResponse(now: now, elapsed: elapsed, state: state, ready: hasUpdatedTitles(state))
    case "refresh_equal":
      checkEqualRefresh(now: now, elapsed: elapsed, state: state)
    default: finish(now)
    }
  }

  private func checkFirstContent(now: Double, elapsed: Double, scroll: UIScrollView, state: BenchmarkViewport) {
    if state.ids.contains(1), state.blank < 0.02, state.unsettled == 0 {
      segment.success = true
      segment.latency = elapsed * 1000
      captureConfig(scroll)
      finish(now)
    } else if elapsed > 15 {
      finish(now)
    }
  }

  private func checkEqualRefresh(now: Double, elapsed: Double, state: BenchmarkViewport) {
    guard elapsed >= 1 else { return }
    segment.success = renderCount() == segment.initialRenders && state.ids.sorted() == visibleAtStart
    finish(now)
  }

  private func hasUpdatedTitles(_ state: BenchmarkViewport) -> Bool {
    if segment.name == "single_update" {
      return state.titles.contains { $0.contains("Field note \(target + 1) / ") && $0.contains("[single]") }
    }
    return !state.titles.isEmpty && state.titles.allSatisfy { $0.contains("[refresh]") }
  }

  private func checkResponse(now: Double, elapsed: Double, state: BenchmarkViewport, ready: Bool) {
    if ready, state.blank < 0.02, state.unsettled == 0, segment.latency == nil {
      segment.latency = elapsed * 1000
      segment.success = true
    }
    if elapsed >= 1 {
      finish(now)
    }
  }

  private func advanceFastScroll(now: Double, elapsed: Double, scroll: UIScrollView, state: BenchmarkViewport) {
    if elapsed >= 24 {
      scroll.setContentOffset(.zero, animated: false)
      segment.success = reachedBottom && state.ids.contains(1)
      finish(now)
      return
    }
    let nextLeg = min(11, Int(elapsed / 2))
    if nextLeg != leg {
      if leg == 5 {
        reachedBottom = reachedBottom || state.ids.contains(2000)
      }
      leg = nextLeg
      legFrom = scroll.contentOffset.y
      legTo = nextLeg < 6 ? end(scroll) * Double(nextLeg + 1) / 6 : end(scroll) * Double(11 - nextLeg) / 6
    }
    // Twelve identical-duration synthetic flings with UIScrollView's exponential decay.
    let legElapsed = elapsed - Double(leg) * 2
    let decay = -1000 * Darwin.log(Double(scroll.decelerationRate.rawValue))
    let progress = legElapsed >= 1.75 ? 1 : (1 - exp(-decay * legElapsed)) / (1 - exp(-decay * 1.75))
    if leg == 5 {
      legTo = end(scroll)
    }
    scroll.setContentOffset(
      CGPoint(x: 0, y: min(end(scroll), max(0, legFrom + (legTo - legFrom) * progress))),
      animated: false
    )
    if state.ids.contains(2000) {
      reachedBottom = true
    }
  }

  private func end(_ scroll: UIScrollView) -> Double {
    max(0, scroll.contentSize.height - scroll.bounds.height)
  }

  private func beginNext(_ now: Double, _ scroll: UIScrollView) {
    guard !sequence.isEmpty else { save()
      return
    }
    let name = sequence.removeFirst()
    lastTick = now
    lastStats = BenchmarkStats.read(thread: thread, memory: true)
    memory = lastStats.footprint
    segment = BenchmarkSegment(name, start: now, stats: lastStats, renders: renderCount())
    os_signpost(.begin, log: signpostLog, name: "Scenario", "%{public}@", name)
    let state = BenchmarkViewport(scroll)
    target = max(0, (state.ids.max() ?? 1) - 1)
    visibleAtStart = state.ids.sorted()
    do {
      switch name {
      case "slow", "fast": scroll.setContentOffset(.zero, animated: false)
        leg = -1
        reachedBottom = false
      case "jump_middle", "jump_end":
        target = name == "jump_middle" ? 1000 : 1999
        if let list = scroll as? ShadowListKitListView {
          list.scrollToItem(at: target, viewPosition: 0, animated: false)
        } else if let list = scroll as? UICollectionView {
          list.scrollToItem(
            at: IndexPath(item: target, section: 0),
            at: .top,
            animated: false
          )
        }
      case "single_update": try command.callSync(("single", Double(target)))
      case "full_refresh": try command.callSync(("refresh", Double(target)))
      case "refresh_equal": try command.callSync(("equal", Double(target)))
      default: break
      }
      segment.targetIndex = target
    } catch { NSLog("Benchmark command failed: %@", String(describing: error)) }
  }

  private func finish(_ now: Double) {
    os_signpost(.end, log: signpostLog, name: "Scenario", "%{public}@", segment.name)
    results.append(segment.result(now: now, renders: renderCount()))
    if sequence.isEmpty {
      save()
    } else {
      gapUntil = now + 0.35
    }
  }

  private func captureConfig(_ scroll: UIScrollView) {
    config = [
      "host": String(describing: type(of: scroll)),
      "viewport_width": scroll.bounds.width,
      "viewport_height": scroll.bounds.height,
      "deceleration_rate": scroll.decelerationRate.rawValue,
      "inset_adjustment": scroll.contentInsetAdjustmentBehavior.rawValue,
      "content_inset_top": scroll.contentInset.top,
      "content_inset_bottom": scroll.contentInset.bottom
    ]
    if let list = scroll as? UICollectionView, let layout = list.collectionViewLayout as? UICollectionViewFlowLayout {
      config["estimated_size"] = layout.estimatedItemSize.height
      config["prefetch_enabled"] = list.isPrefetchingEnabled
      config["prefetch_data_source"] = list.prefetchDataSource != nil
      config["self_sizing_invalidation"] = list.selfSizingInvalidation.rawValue
    } else if let list = scroll as? FeedListView {
      config["estimated_size"] = list.estimatedItemSize
      config["overscan"] = list
        .overscan
      config["mount_overscan"] = list.mountOverscan
    }
  }

  private func save() {
    link?.invalidate()
    link = nil
    let report: [String: Any] = [
      "screen": screen,
      "scenario": scenario,
      "config": config,
      "segments": results,
      "process_id": getpid(),
      "recording": scenario == "video",
      "version": "phase2"
    ]
    let url = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
      .appendingPathComponent("benchmark.json")
    do { try JSONSerialization.data(withJSONObject: report, options: [.sortedKeys]).write(to: url, options: .atomic) }
    catch { NSLog("Benchmark save failed: %@", String(describing: error)) }
    Self.active = nil
  }
}
