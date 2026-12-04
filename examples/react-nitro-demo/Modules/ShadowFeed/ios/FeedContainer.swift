internal import NitroModules
internal import ReactNitroRenderer
internal import UIKit

// A renderer root per recycled cell, with the same View contract as Nitro List.
final class FeedContainer: HybridViewSpec {
  typealias AllowedChildrenType = any View
  let view = UIView()
  let layoutNode = LayoutNode()
  var parentReference: (any HybridViewSpec)?
  var onSizeChanged: (() -> Void)?
  func setFrame(frame: Frame) throws {
    let size = CGSize(width: frame.width, height: frame.height)
    let changed = view.bounds.height != size.height
    view.bounds.size = size
    view.center = CGPoint(x: frame.x + frame.width / 2, y: frame.y + frame.height / 2)
    if changed {
      onSizeChanged?()
    }
  }

  var gestureRecognizers: [any HybridGestureRecognizerSpec] = []
}
