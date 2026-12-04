internal import Foundation
internal import ShadowListKit
internal import UIKit

// Opt-in correctness sweep only. No display link or traversal in benchmark launches.
final class FeedVerification: NSObject {
  private static var active: FeedVerification?
  private var link: CADisplayLink?
  private var samples: [String: [String: Double]] = [:]
  private var ticks = 0
  private var steps = 0
  private var errors = Set<String>()
  private let screen: String

  static func start(screen: String) {
    guard ProcessInfo.processInfo.arguments.contains("--verify-feed"), active == nil else { return }
    let run = FeedVerification(screen: screen)
    active = run
    run.link = CADisplayLink(target: run, selector: #selector(run.tick))
    run.link?.preferredFramesPerSecond = 30
    run.link?.add(to: .main, forMode: .common)
  }

  private init(screen: String) {
    self.screen = screen
  }

  private func descendants(_ view: UIView) -> [UIView] {
    [view] + view.subviews.flatMap { descendants($0) }
  }

  @objc private func tick() {
    ticks += 1
    guard ticks % 2 == 0 else { return }
    let windows = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.flatMap(\.windows)
    guard let window = windows.first(where: \.isKeyWindow),
          let scroll = descendants(window)
            .first(where: { $0 is UICollectionView || $0 is FeedListView }) as? UIScrollView,
          scroll.bounds.height > 0, scroll.contentSize.height > scroll.bounds.height else { return }
    scroll.layoutIfNeeded()
    let cells: [UIView] = (scroll as? UICollectionView)?.visibleCells.map { $0 as UIView }
      ?? (scroll as? FeedListView)?.visibleCells.map { $0 as UIView } ?? []
    cells.forEach(recordCell)
    let end = max(0, scroll.contentSize.height - scroll.bounds.height + scroll.adjustedContentInset.bottom)
    if scroll.contentOffset.y >= end - 1 || steps >= 5000 {
      finish(reachedEnd: scroll.contentOffset.y >= end - 1)
      return
    }
    steps += 1
    scroll.setContentOffset(
      CGPoint(x: 0, y: min(end, scroll.contentOffset.y + scroll.bounds.height * 0.65)),
      animated: false
    )
  }

  private func recordCell(_ cell: UIView) {
    let children = descendants(cell)
    let labels = children.compactMap { $0 as? UILabel }
    guard let title = labels.compactMap(\.text).first(where: { $0.hasPrefix("Field note ") }),
          let row = title.split(separator: " ").dropFirst(2).first else { return }
    let body = labels.first { $0.text?.contains("\n") == true || ($0.text != title && !($0.text ?? "").isEmpty) }
    let images = children.compactMap { $0 as? UIImageView }
    let bottom = children.filter { $0 is UILabel || $0 is UIImageView }.map { $0.convert($0.bounds, to: cell).maxY }
      .max() ?? 0
    if bottom > cell.bounds.height + 1 {
      errors.insert("clipped row \(row)")
    }
    if images.contains(where: { !$0.clipsToBounds }) {
      errors.insert("unclipped image row \(row)")
    }
    if images.contains(where: { $0.image == nil }) {
      return
    } // Wait for bundled decoding.
    let photoHeight = images.first { $0.bounds.height > 40 }?.bounds.height ?? 0
    samples[String(row)] = [
      "height": Double(cell.bounds.height),
      "textHeight": Double(body?.bounds.height ?? 0),
      "images": Double(images.count),
      "photoHeight": Double(photoHeight)
    ]
  }

  private func finish(reachedEnd: Bool) {
    link?.invalidate()
    link = nil
    let report: [String: Any] = [
      "screen": screen,
      "rows": samples,
      "count": samples.count,
      "steps": steps,
      "errors": errors.sorted(),
      "reachedEnd": reachedEnd
    ]
    let url = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
      .appendingPathComponent("verification-\(screen).json")
    do { try JSONSerialization.data(withJSONObject: report, options: [.sortedKeys]).write(to: url) }
    catch { NSLog("Feed verification failed: %@", String(describing: error)) }
    NSLog("FEED_VERIFY %@ rows=%d errors=%d steps=%d", screen, samples.count, errors.count, steps)
    Self.active = nil
  }
}
