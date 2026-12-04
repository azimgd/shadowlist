internal import Foundation
internal import NitroModules
internal import ReactNitroRenderer
internal import ShadowListKit
internal import UIKit

final class HybridShadowFeed: HybridShadowFeedSpec {
  typealias AllowedChildrenType = Never
  let view = FeedListView()
  let layoutNode = LayoutNode()
  var parentReference: (any HybridViewSpec)?
  var gestureRecognizers: [any HybridGestureRecognizerSpec] = []

  func benchmark(command: any Callback<(String, Double), Void>, renders: any Callback<Void, Double>) throws {
    try BenchmarkRun.start(screen: screen(), command: command, renders: renders)
  }

  private var pendingFrame: CGRect?
  private var scheduledUpdate = false
  private var pendingApply: (() -> Void)?
  func screen() throws -> String {
    let args = ProcessInfo.processInfo.arguments
    guard let index = args.firstIndex(of: "--screen"), args.indices.contains(index + 1) else { return "nitro" }
    let screen = args[index + 1]
    FeedVerification.start(screen: screen)
    return screen
  }

  var showsVerticalScrollIndicator: Bool {
    get { view.showsVerticalScrollIndicator }
    set { view.showsVerticalScrollIndicator = newValue }
  }

  var showsHorizontalScrollIndicator: Bool {
    get { view.showsHorizontalScrollIndicator }
    set { view.showsHorizontalScrollIndicator = newValue }
  }

  func setHorizontal(horizontal: Bool) throws {
    view.isHorizontal = horizontal
  }

  func setEstimatedItemSize(size: Double?) throws {
    view.estimatedItemSize = size ?? 260
  }

  func setContentPadding(padding: EdgeInsets) throws {
    view.contentInset = UIEdgeInsets(top: padding.top, left: padding.left, bottom: padding.bottom, right: padding.right)
  }

  func setFrame(frame: Frame) throws {
    let rect = CGRect(x: frame.x, y: frame.y, width: frame.width, height: frame.height)
    guard view.frame != rect else { return }
    pendingFrame = rect
    scheduleUpdate()
  }

  private func scheduleUpdate() {
    guard !scheduledUpdate else { return }
    scheduledUpdate = true
    DispatchQueue.main.async { [weak self] in
      guard let self else { return }
      scheduledUpdate = false
      if let rect = pendingFrame {
        pendingFrame = nil
        view.frame = rect
      }
      let apply = pendingApply
      pendingApply = nil
      apply?()
    }
  }

  func applySnapshot(
    items: [FeedItem],
    animated: Bool,
    renderer: any Callback<FeedRenderArguments, Void>,
    onApplied: any Callback<Void, Void>
  ) throws {
    pendingApply = { [weak self] in
      guard let self else { return }
      view.renderer = renderer
      view.apply(items, animated: animated)
      view.layoutIfNeeded()
      do { try onApplied.callSync(()) } catch { UIErrorHandler.report(error) }
    }
    scheduleUpdate()
  }

  func clearDataSource() throws {
    view.renderer = nil
    DispatchQueue.main.async { [weak self] in
      self?.view.items = []
      self?.view.reloadData()
    }
  }
}
