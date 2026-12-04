import ShadowListKit
import UIKit
import XCTest

@MainActor
final class TemplateSizeTests: XCTestCase {
  private final class Rows: NSObject, ShadowListKitListViewDataSource {
    func numberOfItems(in listView: ShadowListKitListView) -> Int {
      50
    }

    func listView(_ listView: ShadowListKitListView, keyForItemAt index: Int) -> String {
      "row-\(index)"
    }

    func listView(_ listView: ShadowListKitListView, cellForItemAt index: Int) -> ShadowListKitListCell {
      listView.dequeueReusableCell(withIdentifier: "row")
    }

    func listView(_ listView: ShadowListKitListView, sizeForItemAt index: Int, crossSize: CGFloat) -> CGFloat {
      40
    }
  }

  /*
   * A view sized by its content: as tall as extent, or a tenth of the width it is fitted to.
   */
  private final class Fitted: UIView {
    var extent: CGFloat?
    var fits = 0
    override func sizeThatFits(_ size: CGSize) -> CGSize {
      fits += 1
      return CGSize(width: size.width, height: extent ?? size.width / 10)
    }
  }

  private func list(_ rows: Rows) -> ShadowListKitListView {
    let list = ShadowListKitListView()
    list.contentInsetAdjustmentBehavior = .never
    list.register(ShadowListKitListCell.self, forCellReuseIdentifier: "row")
    list.dataSource = rows
    list.reloadData()
    return list
  }

  func testAFittedHeaderAndFooterFollowTheirContentAfterSetNeedsLayout() {
    let rows = Rows()
    let list = list(rows)
    let header = Fitted()
    let footer = Fitted()
    header.extent = 50
    footer.extent = 30
    list.headerView = header
    list.footerView = footer
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    XCTAssertEqual(header.frame.height, 50)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 50)
    XCTAssertEqual(list.contentSize.height, 50 + 50 * 40 + 30)
    header.extent = 80
    footer.extent = 60
    list.setNeedsLayout()
    list.layoutIfNeeded()
    XCTAssertEqual(header.frame.height, 80)
    XCTAssertEqual(footer.frame.height, 60)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 80)
    XCTAssertEqual(list.contentSize.height, 80 + 50 * 40 + 60)
  }

  func testAFittedHeaderIsFittedAgainToANewWidth() {
    let rows = Rows()
    let list = list(rows)
    let header = Fitted()
    list.headerView = header
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    XCTAssertEqual(header.frame.height, 30)
    list.frame.size.width = 200
    list.layoutIfNeeded()
    XCTAssertEqual(header.frame.height, 20)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 20)
  }

  func testScrollingReadsTheFittedSizeWithoutFittingAgain() {
    let rows = Rows()
    let list = list(rows)
    let header = Fitted()
    header.extent = 50
    list.headerView = header
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    list.layoutIfNeeded()
    let fits = header.fits
    for offset in stride(from: CGFloat(10), through: 30, by: 10) {
      list.setContentOffset(CGPoint(x: 0, y: offset), animated: false)
      list.layoutIfNeeded()
    }
    XCTAssertEqual(header.fits, fits)
    XCTAssertEqual(header.frame.height, 50)
  }

  func testAHeaderGivenAFrameKeepsIt() {
    let rows = Rows()
    let list = list(rows)
    let header = Fitted(frame: CGRect(x: 0, y: 0, width: 300, height: 70))
    header.extent = 50
    list.headerView = header
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    list.setNeedsLayout()
    list.layoutIfNeeded()
    XCTAssertEqual(header.frame.height, 70)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 70)
    let fitted = Fitted()
    fitted.extent = 50
    list.headerView = fitted
    list.layoutIfNeeded()
    XCTAssertEqual(fitted.frame.height, 50)
    fitted.frame.size.height = 90
    list.setNeedsLayout()
    list.layoutIfNeeded()
    XCTAssertEqual(fitted.frame.height, 90)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 90)
  }
}
