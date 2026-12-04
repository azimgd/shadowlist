import ShadowListKit
import UIKit
import XCTest

/*
 * A new width drops every size. The list holds the row at the viewport start, the same part of
 * it, and is back where it began when the first width returns.
 */
@MainActor
final class CrossSizeTests: XCTestCase {
  private final class Rows: NSObject, ShadowListKitListViewDataSource {
    let keys = (0 ..< 200).map { "item-\($0)" }
    func numberOfItems(in listView: ShadowListKitListView) -> Int {
      keys.count
    }

    func listView(_ listView: ShadowListKitListView, keyForItemAt index: Int) -> String {
      keys[index]
    }

    func listView(_ listView: ShadowListKitListView, cellForItemAt index: Int) -> ShadowListKitListCell {
      listView.dequeueReusableCell(withIdentifier: "row")
    }

    // Text that wraps to twice the lines at the narrow width.
    func listView(_ listView: ShadowListKitListView, sizeForItemAt index: Int, crossSize: CGFloat) -> CGFloat {
      crossSize < 400 ? 120 : 60
    }
  }

  func testARowCutMostOfTheWayThroughHoldsThroughAWiderWidthAndBack() {
    let rows = Rows()
    let list = ShadowListKitListView()
    list.register(ShadowListKitListCell.self, forCellReuseIdentifier: "row")
    list.estimatedItemSize = 100
    list.dataSource = rows
    list.reloadData()
    let window = host(list, size: CGSize(width: 300, height: 600))
    defer { window.isHidden = true }

    func visibleDepthInRow() -> CGFloat {
      list.contentOffset.y + list.adjustedContentInset.top - list.rectForItem(at: 20).minY
    }

    list.scrollToItem(at: 20, viewPosition: 0, animated: false)
    list.layoutIfNeeded()
    list.contentOffset.y += 90
    list.layoutIfNeeded()
    XCTAssertEqual(visibleDepthInRow(), 90, accuracy: 0.5)

    // The row is 60 tall here, shorter than the 90 that were above the viewport.
    list.frame.size.width = 600
    list.layoutIfNeeded()
    XCTAssertEqual(visibleDepthInRow(), 45, accuracy: 0.5)

    list.frame.size.width = 300
    list.layoutIfNeeded()
    XCTAssertEqual(visibleDepthInRow(), 90, accuracy: 0.5)
  }
}
