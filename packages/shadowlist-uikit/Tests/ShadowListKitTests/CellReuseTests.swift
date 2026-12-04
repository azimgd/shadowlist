import ShadowListKit
import UIKit
import XCTest

@MainActor
final class CellReuseTests: XCTestCase {
  private final class Cell: ShadowListKitListCell {
    override func sizeThatFits(_ size: CGSize) -> CGSize {
      CGSize(width: size.width, height: 100)
    }
  }

  private class Rows: NSObject, ShadowListKitListViewDataSource {
    var count = 2000
    var keyOffset = 0
    var configuredWithoutWindow = 0
    var cells: [Int: ShadowListKitListCell] = [:]
    var binds: [Int: Int] = [:]
    var allocated = Set<ObjectIdentifier>()
    func numberOfItems(in listView: ShadowListKitListView) -> Int {
      count
    }

    func listView(_ listView: ShadowListKitListView, keyForItemAt index: Int) -> String {
      "row-\(index - keyOffset)"
    }

    func listView(_ listView: ShadowListKitListView, cellForItemAt index: Int) -> ShadowListKitListCell {
      let cell = listView.dequeueReusableCell(withIdentifier: "row")
      if cell.window == nil {
        configuredWithoutWindow += 1
      }
      cells[index] = cell
      binds[index, default: 0] += 1
      allocated.insert(ObjectIdentifier(cell))
      return cell
    }
  }

  private final class SizedRows: Rows {
    func listView(_ listView: ShadowListKitListView, sizeForItemAt index: Int, crossSize: CGFloat) -> CGFloat {
      100
    }
  }

  private final class Displays: NSObject, ShadowListKitListViewDelegate {
    var shown: [Int] = []
    var ended: [Int] = []
    func listView(_ listView: ShadowListKitListView, willDisplay cell: ShadowListKitListCell, at index: Int) {
      shown.append(index)
    }

    func listView(_ listView: ShadowListKitListView, didEndDisplaying cell: ShadowListKitListCell, at index: Int) {
      ended.append(index)
    }
  }

  private func items(_ list: ShadowListKitListView) -> [Int] {
    let range = list.visibleRange
    return range.location == NSNotFound ? [] : Array(range.location ..< range.location + range.length)
  }

  private func list(_ rows: Rows) -> ShadowListKitListView {
    let list = ShadowListKitListView()
    list.register(Cell.self, forCellReuseIdentifier: "row")
    list.estimatedItemSize = 100
    list.overscan = 0
    list.mountOverscan = 0
    list.dataSource = rows
    list.reloadData()
    return list
  }

  func testMeasuredCellIsMountedWithoutAnotherBind() throws {
    let rows = Rows()
    let list = list(rows)
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    for index in 0 ..< 4 {
      XCTAssertTrue(try XCTUnwrap(list.cellForItem(at: index)) === rows.cells[index])
      XCTAssertEqual(rows.binds[index], 1)
    }
  }

  func testOutgoingCellsAreReusedBeforeAllocatingIncomingCells() {
    for rows in [Rows(), SizedRows()] {
      let list = list(rows)
      let window = host(list, size: CGSize(width: 300, height: 400))
      defer { window.isHidden = true }
      for index in [100, 0, 1000, 100, 0] {
        list.scrollToItem(at: index, viewPosition: 0, animated: false)
        list.layoutIfNeeded()
        XCTAssertNotNil(list.cellForItem(at: index))
        XCTAssertLessThanOrEqual(rows.allocated.count, 5)
      }
    }
  }

  func testPoolPrefersAnExactRowThenReusesTheFarthestRow() throws {
    let rows = SizedRows()
    let list = list(rows)
    let window = host(list, size: CGSize(width: 300, height: 800))
    defer { window.isHidden = true }
    let first = try XCTUnwrap(list.cellForItem(at: 0))
    let third = try XCTUnwrap(list.cellForItem(at: 3))
    list.frame.size.height = 200
    list.setNeedsLayout()
    list.layoutIfNeeded()
    list.scrollToItem(at: 3, viewPosition: 0, animated: false)
    list.layoutIfNeeded()
    XCTAssertTrue(list.cellForItem(at: 3) === third)
    list.scrollToItem(at: 20, viewPosition: 0, animated: false)
    list.layoutIfNeeded()
    XCTAssertTrue(list.cellForItem(at: 20) === first)
  }

  func testInsertionPreservesTheCellOfAnExistingKey() throws {
    let rows = Rows()
    let list = list(rows)
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    let cell = try XCTUnwrap(list.cellForItem(at: 0))
    rows.keyOffset = 1
    rows.count += 1
    list.reloadData()
    list.layoutIfNeeded()
    XCTAssertTrue(list.cellForItem(at: 1) === cell)
  }

  func testRowsThatStayVisibleKeepTheirCellsAcrossAWidthChange() {
    let rows = Rows()
    let displays = Displays()
    let list = list(rows)
    list.estimatedItemSize = 40
    list.delegate = displays
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    list.scrollToItem(at: 500, viewPosition: 0, animated: false)
    list.layoutIfNeeded()
    let before = items(list)
    XCTAssertTrue(before.contains(500))
    let cells = before.map { list.cellForItem(at: $0) }
    let binds = rows.binds
    displays.shown = []
    displays.ended = []
    list.frame.size.width = 280
    list.setNeedsLayout()
    list.layoutIfNeeded()
    let kept = before.filter(items(list).contains)
    XCTAssertTrue(kept.contains(500))
    for index in kept {
      XCTAssertTrue(list.cellForItem(at: index) === cells[index - before[0]])
      XCTAssertEqual(rows.binds[index], binds[index])
      XCTAssertFalse(displays.ended.contains(index))
      XCTAssertFalse(displays.shown.contains(index))
    }
  }

  func testRowsThatStayVisibleKeepTheirCellsAcrossAJump() {
    for rows in [Rows(), SizedRows()] {
      let displays = Displays()
      let list = list(rows)
      list.estimatedItemSize = 40
      list.delegate = displays
      let window = host(list, size: CGSize(width: 300, height: 400))
      defer { window.isHidden = true }
      list.scrollToItem(at: 500, viewPosition: 0, animated: false)
      list.layoutIfNeeded()
      let before = items(list)
      let cells = before.map { list.cellForItem(at: $0) }
      let binds = rows.binds
      displays.shown = []
      displays.ended = []
      list.scrollToItem(at: 502, viewPosition: 0, animated: false)
      list.layoutIfNeeded()
      let after = items(list)
      let kept = before.filter(after.contains)
      XCTAssertTrue(kept.contains(502))
      for index in kept {
        XCTAssertTrue(list.cellForItem(at: index) === cells[index - before[0]])
        XCTAssertEqual(rows.binds[index], binds[index])
        XCTAssertFalse(displays.ended.contains(index))
        XCTAssertFalse(displays.shown.contains(index))
      }
      for index in after where !before.contains(index) {
        XCTAssertEqual(displays.shown.filter { $0 == index }.count, 1)
      }
      for index in before where !after.contains(index) {
        XCTAssertEqual(displays.ended.filter { $0 == index }.count, 1)
      }
    }
  }

  func testEveryRowShownAfterAScrollIsBoundOnce() {
    let rows = Rows()
    let displays = Displays()
    let list = list(rows)
    list.estimatedItemSize = 40
    list.overscan = 1
    list.delegate = displays
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    for offset in stride(from: CGFloat(0), through: 3000, by: 150) {
      list.contentOffset.y = offset
      list.layoutIfNeeded()
    }
    for index in items(list) {
      XCTAssertEqual(rows.binds[index], 1)
      XCTAssertEqual(displays.shown.filter { $0 == index }.count, 1)
      XCTAssertFalse(displays.ended.contains(index))
    }
  }

  func testACellRecycledWhilePinnedLosesItsPinnedLayer() throws {
    let rows = SizedRows()
    let list = list(rows)
    list.stickyIndices = IndexSet([0, 8])
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    list.contentOffset.y = 300
    list.layoutIfNeeded()
    let pinned = try XCTUnwrap(list.cellForItem(at: 0))
    XCTAssertEqual(pinned.layer.zPosition, 1)
    for offset in stride(from: CGFloat(400), through: 2000, by: 100) {
      list.contentOffset.y = offset
      list.layoutIfNeeded()
    }
    XCTAssertFalse(list.cellForItem(at: 0) === pinned)
    XCTAssertEqual(list.cellForItem(at: 8)?.layer.zPosition, 1)
    let reused = items(list).filter { $0 != 8 }.compactMap { list.cellForItem(at: $0) }
    XCTAssertFalse(reused.isEmpty)
    for cell in reused + [pinned] where cell !== list.cellForItem(at: 8) {
      XCTAssertEqual(cell.layer.zPosition, 0)
    }
  }

  func testPooledCellsDetachAndCanBeMountedAgain() throws {
    let rows = SizedRows()
    let list = list(rows)
    let window = host(list, size: CGSize(width: 300, height: 400))
    defer { window.isHidden = true }
    let cell = try XCTUnwrap(list.cellForItem(at: 0))
    rows.count = 0
    list.reloadData()
    list.layoutIfNeeded()
    XCTAssertNil(cell.superview)
    rows.count = 2000
    rows.configuredWithoutWindow = 0
    list.reloadData()
    list.layoutIfNeeded()
    XCTAssertNotNil(list.cellForItem(at: 0)?.superview)
    XCTAssertEqual(rows.configuredWithoutWindow, 0)
    XCTAssertLessThanOrEqual(rows.allocated.count, 5)
  }
}
