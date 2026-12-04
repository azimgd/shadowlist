internal import ReactNitroRenderer
internal import ShadowListKit
internal import UIKit

final class FeedCell: ShadowListKitListCell {
  let container: FeedContainer
  var cellID: Double = 0
  var itemID = ""
  var version = -1.0
  var boundIndex = -1
  var boundWidth = -1.0
  override init(reuseIdentifier: String?) {
    do {
      container = try FeedContainer()
    } catch {
      fatalError("Could not create the feed cell's renderer root: \(error)")
    }
    super.init(reuseIdentifier: reuseIdentifier)
    addSubview(container.view)
  }

  override func sizeThatFits(_ size: CGSize) -> CGSize {
    CGSize(width: size.width, height: container.view.bounds.height)
  }
}
