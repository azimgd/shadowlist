internal import ShadowListKit
internal import UIKit

// One inspection path for both hosts. No forced layout during sampling.
struct BenchmarkViewport {
  var blank = 1.0
  var cells = 0
  var unsettled = 0
  var ids: [Int] = []
  var titles: [String] = []
  var preparedBefore = 0.0
  var preparedAfter = 0.0
  static func descendants(_ view: UIView) -> [UIView] {
    [view] + view.subviews.flatMap { descendants($0) }
  }

  static func find() -> UIScrollView? {
    let windows = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.flatMap(\.windows)
    guard let root = windows.first(where: \.isKeyWindow) else { return nil }
    return descendants(root).first { $0 is UICollectionView || $0 is FeedListView } as? UIScrollView
  }

  init(_ scroll: UIScrollView) {
    let mounted = scroll.subviews.filter { view in
      guard !view.isHidden else { return false }
      if let cell = view as? UICollectionViewCell,
         let list = scroll as? UICollectionView
      {
        return list.indexPath(for: cell) != nil
      }
      return view is ShadowListKitListCell
    }
    cells = mounted.count
    var intervals: [(CGFloat, CGFloat)] = []
    for cell in mounted {
      let rect = cell.convert(cell.bounds, to: scroll)
      preparedBefore = max(preparedBefore, Double((scroll.bounds.minY - rect.minY) / max(1, scroll.bounds.height)))
      preparedAfter = max(preparedAfter, Double((rect.maxY - scroll.bounds.maxY) / max(1, scroll.bounds.height)))
      guard rect.intersects(scroll.bounds) else { continue }
      let content = Self.descendants(cell)
      let labels = content.compactMap { $0 as? UILabel }
      guard let title = labels.compactMap(\.text).first(where: { $0.hasPrefix("Field note ") }),
            let number = title.split(separator: " ").dropFirst(2).first, let id = Int(number) else { continue }
      let index = (scroll as? UICollectionView)
        .flatMap { collection in (cell as? UICollectionViewCell).flatMap { collection.indexPath(for: $0)?.item } }
        ?? (cell as? ShadowListKitListCell)?.index
      guard index == id - 1, labels.count >= 2,
            !content.compactMap({ $0 as? UIImageView }).contains(where: { $0.image == nil }) else { continue }
      let root = (cell as? UICollectionViewCell)?.contentView.subviews.first ?? (cell as? FeedCell)?.container.view
      if let root, abs(root.bounds.height - cell.bounds.height) > 1 {
        unsettled += 1
      }
      ids.append(id)
      titles.append(title)
      intervals.append((max(rect.minY, scroll.bounds.minY), min(rect.maxY, scroll.bounds.maxY)))
    }
    var end = scroll.bounds.minY
    var covered: CGFloat = 0
    for (low, high) in intervals.sorted(by: { $0.0 < $1.0 }) {
      covered += max(0, high - max(low, end))
      end = max(end, high)
    }
    blank = Double(max(0, 1 - covered / max(1, scroll.bounds.height)))
  }
}
