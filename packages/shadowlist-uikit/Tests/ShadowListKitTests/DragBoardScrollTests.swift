import ShadowListKit
import UIKit
import XCTest

@MainActor
final class DragBoardScrollTests: XCTestCase {
  private final class Rows: NSObject, ShadowListKitListViewDataSource {
    let name: String
    init(_ name: String) {
      self.name = name
    }

    func numberOfItems(in listView: ShadowListKitListView) -> Int {
      100
    }

    func listView(_ listView: ShadowListKitListView, keyForItemAt index: Int) -> String {
      "\(name)-\(index)"
    }

    func listView(_ listView: ShadowListKitListView, cellForItemAt index: Int) -> ShadowListKitListCell {
      listView.dequeueReusableCell(withIdentifier: "row")
    }

    func listView(_ listView: ShadowListKitListView, sizeForItemAt index: Int, crossSize: CGFloat) -> CGFloat {
      50
    }
  }

  private func list(_ rows: Rows, frame: CGRect) -> ShadowListKitListView {
    let list = ShadowListKitListView(frame: frame)
    list.contentInsetAdjustmentBehavior = .never
    list.register(ShadowListKitListCell.self, forCellReuseIdentifier: "row")
    list.dataSource = rows
    list.reorderEnabled = true
    list.dragBoardId = "board"
    list.dragListId = rows.name
    list.reloadData()
    return list
  }

  /*
   * A row held over the middle of another list scrolls it only near its edges, which start
   * after the leading inset.
   */
  func testARowHeldOverTheMiddleOfAnInsetListDoesNotScrollIt() {
    let homeRows = Rows("home")
    let targetRows = Rows("target")
    let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 400, height: 400))
    let home = list(homeRows, frame: CGRect(x: 0, y: 0, width: 200, height: 400))
    let target = list(targetRows, frame: CGRect(x: 200, y: 0, width: 200, height: 400))
    target.contentInset.top = 100
    window.addSubview(home)
    window.addSubview(target)
    window.isHidden = false
    defer { window.isHidden = true }
    home.layoutIfNeeded()
    target.layoutIfNeeded()
    target.setContentOffset(CGPoint(x: 0, y: 1000), animated: false)
    target.layoutIfNeeded()
    home.shadowListKit_beginDrag(at: CGPoint(x: 100, y: 125))
    // 250 points down the target: 150 past its inset, clear of both 90 point edge zones.
    for x in stride(from: CGFloat(140), through: 300, by: 40) {
      home.shadowListKit_moveDrag(to: CGPoint(x: x, y: 250))
      RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.05))
    }
    RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.5))
    XCTAssertEqual(target.contentOffset.y, 1000)
    // 130 points down is 30 past the inset, inside the leading edge zone.
    home.shadowListKit_moveDrag(to: CGPoint(x: 300, y: 130))
    RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.5))
    XCTAssertLessThan(target.contentOffset.y, 1000)
    home.shadowListKit_endDrag()
  }
}
