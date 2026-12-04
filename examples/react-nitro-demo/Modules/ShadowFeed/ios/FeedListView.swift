internal import NitroLayout
internal import NitroModules
internal import ReactNitroRenderer
internal import ShadowListKit
internal import UIKit

typealias FeedRenderArguments =
  Callback_void_double___ReactNitroRenderer__HybridViewSpec_cxx_swift__String_double.Arguments

final class FeedListView: ShadowListKitListView, ShadowListKitListViewDataSource {
  var items: [FeedItem] = []
  var renderer: (any Callback<FeedRenderArguments, Void>)?
  private weak var bindingCell: FeedCell?
  private var invalidated = IndexSet()
  private var nextCellID = 1.0

  override init(frame: CGRect) {
    super.init(frame: frame)
    dataSource = self
    contentInsetAdjustmentBehavior = .never
    // Match the observed viewport-only React preparation of the SDK List.
    overscan = 0
    mountOverscan = 0
    register(FeedCell.self, forCellReuseIdentifier: "text")
    register(FeedCell.self, forCellReuseIdentifier: "photo")
  }

  @available(*, unavailable)
  required init?(coder: NSCoder) {
    fatalError("init(coder:) is unavailable")
  }

  func apply(_ next: [FeedItem], animated: Bool) {
    let sameKeys = items.count == next.count && zip(items, next).allSatisfy { $0.id == $1.id }
    let changed = IndexSet(next.indices
      .filter {
        !sameKeys || items[$0].version != next[$0].version || items[$0].width != next[$0].width || items[$0]
          .height != next[$0].height
      })
    items = next
    animatesChanges = animated
    if !sameKeys {
      reloadData()
    } else if !changed.isEmpty {
      reloadItems(at: changed, payload: true)
    }
  }

  func numberOfItems(in listView: ShadowListKitListView) -> Int {
    items.count
  }

  func listView(_ listView: ShadowListKitListView, keyForItemAt index: Int) -> String {
    items[index].id
  }

  func listView(
    _ listView: ShadowListKitListView,
    reconfigureCell cell: ShadowListKitListCell,
    at index: Int,
    payload: Any?
  ) -> Bool {
    bind(cell as! FeedCell, at: index)
    return true
  }

  func listView(_ listView: ShadowListKitListView, cellForItemAt index: Int) -> ShadowListKitListCell {
    let cell = dequeueReusableCell(withIdentifier: items[index].type) as! FeedCell
    if cell.cellID == 0 {
      cell.cellID = nextCellID
      nextCellID += 1
      observeSize(cell)
    }
    bind(cell, at: index)
    return cell
  }

  private func bind(_ cell: FeedCell, at index: Int) {
    let item = items[index]
    let width = bounds.width - contentInset.left - contentInset.right
    guard cell.itemID != item.id || cell.version != item.version || cell.boundIndex != index || cell
      .boundWidth != width else { return }
    cell.itemID = item.id
    cell.version = item.version
    cell.boundIndex = index
    cell.boundWidth = width
    bindingCell = cell
    defer { bindingCell = nil }
    NLSetWidth(cell.container.layoutNode.ref, Float(width))
    NLSetHeight(cell.container.layoutNode.ref, .nan)
    cell.container.view.frame.size.width = width
    do { try renderer?.callSync((cell.cellID, cell.container, item.id, Double(index))) }
    catch { UIErrorHandler.report(error) }
  }

  private func observeSize(_ cell: FeedCell) {
    cell.container.onSizeChanged = { [weak self, weak cell] in
      guard let self, let cell, bindingCell !== cell, cell.index != NSNotFound,
            abs(cell.bounds.height - cell.container.view.bounds.height) > 0.5 else { return }
      let scheduled = !invalidated.isEmpty
      invalidated.insert(cell.index)
      guard !scheduled else { return }
      DispatchQueue.main.async { [weak self] in
        guard let self else { return }
        let indices = invalidated
        invalidated.removeAll()
        reloadItems(at: indices, payload: true)
      }
    }
  }
}
