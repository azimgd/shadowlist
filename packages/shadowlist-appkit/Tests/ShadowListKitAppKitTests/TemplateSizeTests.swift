import AppKit
import ShadowListKitAppKit
import XCTest

/*
 * Header and footer views the list sizes by what they fit: fitted again when their owner asks
 * for a layout or the width changes, and left alone while the list only scrolls.
 */
@MainActor
final class TemplateSizeTests: XCTestCase {
  /*
   * A view sized by its content: as tall as extent, or a tenth of the width it is fitted to.
   */
  private final class Fitted: NSView {
    var extent: CGFloat?
    var fits = 0

    @objc func sizeThatFits(_ size: NSSize) -> NSSize {
      fits += 1
      return NSSize(width: size.width, height: extent ?? size.width / 10)
    }
  }

  private func makeHarness(configure: (ShadowListKitListView) -> Void) -> ListHarness {
    ListHarness(source: SizedTestSource(count: 50), size: NSSize(width: 300, height: 400), configure: configure)
  }

  func testAFittedHeaderAndFooterFollowTheirContentAfterNeedsLayout() {
    let header = Fitted()
    let footer = Fitted()
    header.extent = 50
    footer.extent = 30
    let harness = makeHarness {
      $0.headerView = header
      $0.footerView = footer
    }
    let list = harness.list
    XCTAssertEqual(header.frame.height, 50)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 50)
    XCTAssertEqual(list.contentSize.height, 50 + 50 * 44 + 30)
    header.extent = 80
    footer.extent = 60
    list.needsLayout = true
    list.layoutSubtreeIfNeeded()
    XCTAssertEqual(header.frame.height, 80)
    XCTAssertEqual(footer.frame.height, 60)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 80)
    XCTAssertEqual(list.contentSize.height, 80 + 50 * 44 + 60)
  }

  func testAFittedHeaderIsFittedAgainToANewWidth() {
    let header = Fitted()
    let harness = makeHarness { $0.headerView = header }
    let list = harness.list
    XCTAssertEqual(header.frame.height, 30)
    harness.resize(width: 200)
    XCTAssertEqual(header.frame.height, 20)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 20)
  }

  func testScrollingReadsTheFittedSizeWithoutFittingAgain() {
    let header = Fitted()
    header.extent = 50
    let harness = makeHarness { $0.headerView = header }
    let list = harness.list
    list.layoutSubtreeIfNeeded()
    let fits = header.fits
    for offset in stride(from: CGFloat(10), through: 30, by: 10) {
      list.contentOffset = CGPoint(x: 0, y: offset)
      list.layoutSubtreeIfNeeded()
    }
    XCTAssertEqual(header.fits, fits)
    XCTAssertEqual(header.frame.height, 50)
  }

  func testAHeaderGivenAFrameKeepsIt() {
    let header = Fitted(frame: NSRect(x: 0, y: 0, width: 300, height: 70))
    header.extent = 50
    let harness = makeHarness { $0.headerView = header }
    let list = harness.list
    list.needsLayout = true
    list.layoutSubtreeIfNeeded()
    XCTAssertEqual(header.frame.height, 70)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 70)
    let fitted = Fitted()
    fitted.extent = 50
    list.headerView = fitted
    list.layoutSubtreeIfNeeded()
    XCTAssertEqual(fitted.frame.height, 50)
    fitted.setFrameSize(NSSize(width: fitted.frame.width, height: 90))
    list.needsLayout = true
    list.layoutSubtreeIfNeeded()
    XCTAssertEqual(fitted.frame.height, 90)
    XCTAssertEqual(list.rectForItem(at: 0).minY, 90)
  }
}
