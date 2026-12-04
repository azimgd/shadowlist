package com.shadowlist.kit

import android.content.Context
import android.content.res.Configuration
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.RenderNode
import android.graphics.Typeface
import android.os.Build
import android.os.Bundle
import android.os.Parcelable
import android.os.SystemClock
import android.util.AttributeSet
import android.view.Gravity
import android.view.Menu
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.accessibility.AccessibilityEvent
import android.view.accessibility.AccessibilityNodeInfo
import android.widget.TextView
import androidx.core.view.NestedScrollingChild3
import androidx.core.view.NestedScrollingChildHelper
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/*
 * A virtualized list on the shadowlist core. Items are placed by the core, which keeps the
 * visible content still while items are measured, inserted or deleted. Measurement, offset
 * corrections and mounting all happen in one layout pass on the UI thread. A scroll frame
 * that stays inside the core's offset band does no core work at all. Sizes are in pixels, like a
 * view's, and the length settings say so with a Px suffix.
 *
 * Item indices are the public indices. In a list with sections the core places rows: section
 * header rows, items and section footer rows. The list converts between the two at its edges.
 */
open class ShadowListKitListView @JvmOverloads constructor(context: Context, attrs: AttributeSet? = null) :
  ViewGroup(context, attrs),
  NestedScrollingChild3 {

  interface DataSource {
    fun numberOfItems(listView: ShadowListKitListView): Int

    /*
     * A stable identity for the item. Sizes, cells and the scroll position follow keys across
     * reloadData. A prepend or an insert above keeps what is on screen in place.
     * An item whose content changed under the same key needs reloadItems.
     */
    fun keyForItem(listView: ShadowListKitListView, index: Int): String

    fun cellForItem(listView: ShadowListKitListView, index: Int): ShadowListKitListCell

    /*
     * Update a shown cell for a payload given to reloadItems without a new cell. Return false
     * to have the item reloaded in full instead.
     */
    fun reconfigureCell(
      listView: ShadowListKitListView,
      cell: ShadowListKitListCell,
      index: Int,
      payload: Any?
    ): Boolean = false
  }

  /*
   * Implemented by a data source that knows item sizes without a view, like from a layout
   * precomputed off the UI thread. Otherwise every item is measured once through its cell.
   */
  interface Sizing {
    fun sizeForItem(listView: ShadowListKitListView, index: Int, crossSize: Int): Int

    /*
     * The size with its fraction of a pixel, like 21dp at a density of 2.625. The list reads this
     * one and places each row at the pixel rounded from the exact sum of the sizes before it.
     * Thousands of rows then end where their exact sizes add up to. Defaults to sizeForItem.
     */
    fun exactSizeForItem(listView: ShadowListKitListView, index: Int, crossSize: Int): Double =
      sizeForItem(listView, index, crossSize).toDouble()
  }

  /*
   * Implemented by a data source that groups its items in sections. numberOfItems is then not
   * read. Item indices still run across all sections, the same as without sections.
   * A section has a header when titleForHeaderInSection returns a title, an empty one too, and a
   * footer the same way. The list shows the title in a plain cell unless cellForHeaderInSection
   * gives one. Sizes come from sizeForHeaderInSection when it returns 0 or more, otherwise the
   * cell is measured. keyForSection gives the header and footer their identity, by default the
   * key of the section's first item. sectionIndexTitles are shown along the trailing edge and a
   * title scrolls to sectionForSectionIndexTitle, by default the section at its position.
   */
  interface Sections {
    fun numberOfSections(listView: ShadowListKitListView): Int
    fun numberOfItemsInSection(listView: ShadowListKitListView, section: Int): Int
    fun keyForSection(listView: ShadowListKitListView, section: Int): String? = null
    fun titleForHeaderInSection(listView: ShadowListKitListView, section: Int): String? = null
    fun titleForFooterInSection(listView: ShadowListKitListView, section: Int): String? = null
    fun cellForHeaderInSection(listView: ShadowListKitListView, section: Int): ShadowListKitListCell? = null
    fun cellForFooterInSection(listView: ShadowListKitListView, section: Int): ShadowListKitListCell? = null
    fun sizeForHeaderInSection(listView: ShadowListKitListView, section: Int, crossSize: Int): Int = -1
    fun sizeForFooterInSection(listView: ShadowListKitListView, section: Int, crossSize: Int): Int = -1
    fun sectionIndexTitles(listView: ShadowListKitListView): List<String>? = null
    fun sectionForSectionIndexTitle(listView: ShadowListKitListView, title: String, index: Int): Int = index
  }

  /*
   * Implemented by a data source whose items change content under the same key. The value
   * changes with the content, like a revision or a hash. applyChanges reloads the items whose
   * value changed.
   */
  interface ContentVersions {
    fun contentVersionForItem(listView: ShadowListKitListView, index: Int): Long
  }

  /*
   * Hears which items the list will soon show, to load what their cells need ahead. Prefetched
   * items are the ones in the core's measured range, an overscan past the viewport, outside the
   * mounted ones. The layout pass that brings an item into the range measures the items it will
   * show first, then prefetches the rest before it measures them. Without Sizing that is before
   * cellForItem makes their cells. A prefetched item that leaves the measured range before it
   * shows is cancelled.
   */
  interface PrefetchDataSource {
    fun prefetchItems(listView: ShadowListKitListView, indices: IntArray)
    fun cancelPrefetchingForItems(listView: ShadowListKitListView, indices: IntArray) {}
  }

  interface Delegate {
    /*
     * A cell that fades out after a delete ends displaying when its fade ends, with the index its
     * item had before the delete.
     */
    fun willDisplayCell(listView: ShadowListKitListView, cell: ShadowListKitListCell, index: Int) {}
    fun didEndDisplayingCell(listView: ShadowListKitListView, cell: ShadowListKitListCell, index: Int) {}
    fun didSelectItem(listView: ShadowListKitListView, index: Int) {}
    fun didDeselectItem(listView: ShadowListKitListView, index: Int) {}
    fun shouldSelectItem(listView: ShadowListKitListView, index: Int): Boolean = true
    fun shouldHighlightItem(listView: ShadowListKitListView, index: Int): Boolean = true

    /*
     * The scroll events, the same as the Apple lists' listViewDidScroll: family. didScroll follows
     * every change of the offset. willBeginDragging and didEndDragging follow a finger moving the
     * list, and willDecelerate says a fling or a snap settles it after. didEndDecelerating follows
     * that settling, on an item edge when snapToItem is set. didEndScrollingAnimation follows an
     * animated scroll command.
     */
    fun didScroll(listView: ShadowListKitListView) {}
    fun willBeginDragging(listView: ShadowListKitListView) {}
    fun didEndDragging(listView: ShadowListKitListView, willDecelerate: Boolean) {}
    fun didEndDecelerating(listView: ShadowListKitListView) {}
    fun didEndScrollingAnimation(listView: ShadowListKitListView) {}

    /*
     * Whether an item can be picked up when reorderEnabled is set. Every item can by default.
     */
    fun canMoveItem(listView: ShadowListKitListView, index: Int): Boolean = true

    /*
     * A held item was dropped at another index. Move the item in the data. The list reads the
     * data again right after and keeps the dropped item where it was let go.
     */
    fun moveItem(listView: ShadowListKitListView, sourceIndex: Int, destinationIndex: Int) {}

    /*
     * A drop into another list of the same board. Apply both data sources before returning.
     * destinationKey names the item to insert before, empty to append; the index is a fallback.
     */
    fun moveItemToList(
      listView: ShadowListKitListView,
      sourceIndex: Int,
      destinationListId: String,
      destinationIndex: Int,
      destinationKey: String
    ) {}

    /*
     * The scroll position came within startReachedThreshold or endReachedThreshold of an edge.
     */
    fun didReachStart(listView: ShadowListKitListView) {}
    fun didReachEnd(listView: ShadowListKitListView) {}

    /*
     * An inverted list left its end or is back at it, see atEnd. Show a jump to the newest item
     * while atEnd is false.
     */
    fun didChangeAtEnd(listView: ShadowListKitListView, atEnd: Boolean) {}

    /*
     * Actions behind an item swiped from its leading or trailing side, or null for none.
     */
    fun leadingSwipeActionsForItem(
      listView: ShadowListKitListView,
      index: Int
    ): ShadowListKitSwipeActionsConfiguration? = null
    fun trailingSwipeActionsForItem(
      listView: ShadowListKitListView,
      index: Int
    ): ShadowListKitSwipeActionsConfiguration? = null

    /*
     * Fill the menu for touching and holding an item and return true, or false for none. An item
     * that can also be reordered lifts on the hold. Letting go without moving it shows the menu.
     */
    fun contextMenuForItem(listView: ShadowListKitListView, index: Int, menu: Menu): Boolean = false

    /*
     * The reader touched and held an item that shows no menu. An item that can also be reordered
     * lifts on the hold, and letting go without moving it calls this when it has no menu. Return
     * true for a long press the delegate took: the touch then selects and scrolls nothing more.
     */
    fun didLongPressItem(listView: ShadowListKitListView, index: Int): Boolean = false

    /*
     * Whether the separator below an item shows when showsSeparators is set. Separators only
     * go between items of one section.
     */
    fun showsSeparatorAfterItem(listView: ShadowListKitListView, index: Int): Boolean = true

    /*
     * The reader pulled to refresh with refreshEnabled. Set refreshing to false when done.
     */
    fun didBeginRefreshing(listView: ShadowListKitListView) {}
  }

  /*
   * Open for a subclass that is its own data source and delegate and guards the two setters.
   */
  open var dataSource: DataSource? = null
  open var delegate: Delegate? = null
  var prefetchDataSource: PrefetchDataSource? = null

  /*
   * A chat style list that opens at its end and keeps the end in view while the reader is
   * there. Items stay in data order, oldest first.
   */
  var inverted = false
    set(value) {
      field = value
      sendSettings()
    }

  /*
   * With inverted, items appended or growing while the reader rests at the end scroll into
   * view, like an assistant reply. Off by default, which keeps the visible items in place.
   */
  var followAppends = false
    set(value) {
      field = value
      sendSettings()
    }

  var horizontal = false
    set(value) {
      field = value
      sendSettings()
    }

  /*
   * Columns of a grid. Plain span-one rows keep round-robin placement. getItemSpan chooses
   * contiguous item spans; actual section header/footer rows span every column.
   */
  var numberOfColumns = 1
    set(value) {
      field = max(1, value)
      sendSettings()
    }

  /*
   * Size along the scroll axis assumed for items not measured yet, in pixels. Default 120dp.
   */
  var estimatedItemSizePx = 120 * resources.displayMetrics.density
    set(value) {
      field = value
      sendSettings()
    }

  /*
   * How far past the viewport items are measured, in viewport sizes. Default 1.
   */
  var overscan = 1.0
    set(value) {
      field = value
      sendSettings()
    }

  /*
   * How far past the viewport cells are mounted, in viewport sizes. Default 0.5.
   */
  var mountOverscan = 0.5
    set(value) {
      field = value
      invalidateFrame()
    }

  /*
   * Distances to an edge, in viewport sizes, that fire the reached callbacks. Default 1.
   */
  var startReachedThreshold = 1.0
    set(value) {
      field = value
      sendSettings()
    }
  var endReachedThreshold = 1.0
    set(value) {
      field = value
      sendSettings()
    }

  /*
   * Rest the scroll position on an item edge, the one snapAlignment names.
   */
  var snapToItem = false
    set(value) {
      field = value
      sendSettings()
    }
  var snapAlignment = ShadowListKitSnapAlignment.START
    set(value) {
      field = value
      sendSettings()
    }

  /*
   * Touch and hold an item, then drag it to a new place. Other items slide aside, and the list
   * scrolls when the item is held near an edge. Works in grids too. In a list with sections an
   * item stays in its section.
   */
  var reorderEnabled = false
    set(value) {
      field = value
      if (!value) drag.end(false)
    }

  /*
   * Whether the reader scrolls the list: its touch scrolling, flings, edge pulls and nested
   * scrolling. Off, a drag scrolls nothing and the scroll commands still move the list. Taps, swipe
   * actions and reordering stay. On by default.
   */
  var scrollEnabled = true
    set(value) {
      field = value
      if (!userScrolls) stopUserScrolling()
    }

  /*
   * A view around the list owns the scrolling and moves the list with scrollTo, scrollToItem and
   * adjustOffsetBy, like the Mac kit's scrollDriven. The reader's scrolling is off as with
   * scrollEnabled off, and a scroll command lands without an animation. The list still corrects
   * its own offset to keep the visible rows still, and a subclass hears of each pass in didLayOut.
   * Off by default.
   */
  var scrollDriven = false
    set(value) {
      field = value
      if (!userScrolls) stopUserScrolling()
    }

  /*
   * The reader scrolls the list with touch.
   */
  private val userScrolls: Boolean get() = scrollEnabled && !scrollDriven

  private fun stopUserScrolling() {
    gesture.abandon()
    gesture.stop()
  }

  /*
   * Animate insertItems, deleteItems, reloadData, batches and applyChanges through itemAnimator:
   * inserted items fade in, deleted items fade out and items that stay slide from where they were
   * to where they are. The visible content stays anchored the same as without animations. Off by
   * default.
   */
  var animatesChanges = false

  var itemAnimator: ShadowListKitItemAnimator = ShadowListKitDefaultItemAnimator()

  /*
   * Items that stick to the top of the viewport once scrolled past.
   */
  var stickyIndices: IntArray = IntArray(0)
    set(value) {
      field = value.sortedArray()
      updateStickyRows()
      invalidateFrame()
    }

  /*
   * The active sticky row's custom view, by public key/item index/section. A header uses -1 for
   * the item, a plain item uses -1 for the section, and an anonymous empty section has a null key.
   * Null restores the original row. Data updates refresh it; width-only layouts keep its identity.
   */
  var renderStickyHeaderOverlay: ((key: String?, index: Int, section: Int) -> View?)? = null
    set(value) {
      stickyPinning.clearOverlay()
      field = value
      invalidateFrame()
    }

  /*
   * Every section header sticks to the top of the viewport once scrolled past.
   */
  var stickySectionHeaders = false
    set(value) {
      field = value
      updateStickyRows()
      invalidateFrame()
    }

  /*
   * Views before the first item and after the last. Their size along the scroll axis comes
   * from measuring with an unspecified size. Call requestLayout on the list after one changes.
   */
  var headerView: View? = null
    set(value) {
      replaceTemplate(field, value)
      field = value
    }
  var footerView: View? = null
    set(value) {
      replaceTemplate(field, value)
      field = value
    }

  /*
   * Pin headerView to the start of the viewport and footerView to its end, over the items. The
   * footer's place pushes a pinned header off at the end of the content, and a pinned footer
   * never rides up over the header's place.
   */
  var stickyHeader = false
    set(value) {
      field = value
      requestLayout()
    }
  var stickyFooter = false
    set(value) {
      field = value
      requestLayout()
    }

  /*
   * Slide a pinned bar away with the user's scrolling and reveal it on reversal. Offset
   * corrections and commands only rebase the shared state; they never slide either bar.
   */
  var autoHideHeader = false
    set(value) {
      field = value
      requestLayout()
    }
  var autoHideFooter = false
    set(value) {
      field = value
      requestLayout()
    }

  /*
   * A view shown while the list has no items, and no section header or footer rows. It sits right
   * after headerView at its own size, measured like the header's, and footerView follows it. It
   * stays hidden until a layout pass says the list has no rows.
   */
  var emptyView: View? = null
    set(value) {
      value?.visibility = INVISIBLE
      replaceTemplate(field, value)
      field = value
    }

  var viewabilityConfig: ShadowListKitViewabilityConfig? = null
    set(value) {
      field = value
      sendViewabilityConfigs()
    }
  var viewabilityConfigCallbackPairs: List<ShadowListKitViewabilityConfigCallbackPair>? = null
    set(value) {
      field = value?.toList()
      sendViewabilityConfigs()
    }
  var onViewableItemsChanged: ((ShadowListKitViewableItemsChangedInfo) -> Unit)? = null
    set(value) {
      field = value
      sendViewabilityConfigs()
    }

  /*
   * Predict item sizes on the main thread before cells mount. The callback uses public item
   * indices and logical dp. Null leaves the row to the normal sizing path.
   */
  var getItemSizeSpec: ((index: Int) -> ShadowListKitItemSizeSpec?)? = null
    set(value) {
      field = value
      coreOrNull?.setSizeSpecsEnabled(value != null)
      invalidateFrame()
    }
  var measureLookaheadRows = 48
    set(value) {
      field = value.coerceAtLeast(0)
      coreOrNull?.setMeasureLookaheadRows(field)
      invalidateFrame()
    }

  /* Main-thread public item indices, global across sections; section edges do not call it. */
  var getItemSpan: ((index: Int) -> Int)? = null
    set(value) {
      field = value
      ++rowSpansRevision
      invalidateFrame()
    }
  private var rowSpansRevision = 0
  private var rowSpansSentRevision = -1
  private var rowSpansStructureVersion = -1
  private var rowSpansColumns = 0

  /* Keep these keys mounted at ordinary content positions, even outside the viewport. */
  var persistentKeys: Set<String> = emptySet()
    set(value) {
      field = value.toSet()
      coreOrNull?.setPersistentKeys(field.toList())
      ++structureVersion
      invalidateFrame()
    }

  /*
   * Keys the list never holds visible content by, like a typing indicator or a streaming item.
   */
  var nonAnchorKeys: Set<String> = emptySet()
    set(value) {
      field = value.toSet()
      coreOrNull?.setNonAnchorKeys(field.toList())
      invalidateFrame()
    }

  /*
   * Whether an inverted list is at its end. It leaves the end when the reader scrolls away from
   * it or a scroll command lands away from it, and is back when either brings it there. Items
   * appended while it rests there do not leave it. The delegate hears didChangeAtEnd. A list that
   * is not inverted is always at its end.
   */
  var atEnd = true
    private set

  /*
   * A tap selects an item when allowsSelection is set, the default. A tap on a selected item of
   * a list with allowsMultipleSelection deselects it. Selection follows keys.
   */
  var allowsSelection = true
    set(value) {
      field = value
      if (!value) selection.clear()
    }
  var allowsMultipleSelection = false
    set(value) {
      field = value
      selection.setMultiple(value)
      if (!value && selection.count > 1) selection.clear()
    }

  /*
   * Passed to the cells. Turns swipe actions and reordering off.
   */
  var editing: Boolean
    get() = editingState
    set(value) = setEditing(value, false)

  /*
   * Pull to refresh with a spinner the list draws. refreshing shows it spinning.
   */
  var refreshEnabled = false
  var refreshing: Boolean
    get() = refresh.refreshing
    set(value) = refresh.setRefreshing(value)

  /*
   * Lines between items, drawn over the trailing edge of each item's cell. Insets are along the
   * cross axis from its start and end, in pixels. The start inset defaults to 16dp, the thickness
   * to one pixel.
   */
  var showsSeparators = false
    set(value) {
      field = value
      invalidate()
    }
  var separatorColor = Color.argb(0x4a, 0x3c, 0x3c, 0x43)
    set(value) {
      field = value
      separatorPaint.color = value
      invalidate()
    }
  var separatorInsetStartPx = (16 * resources.displayMetrics.density).roundToInt()
    set(value) {
      field = value
      invalidate()
    }
  var separatorInsetEndPx = 0
    set(value) {
      field = value
      invalidate()
    }
  var separatorThicknessPx = 1
    set(value) {
      field = max(1, value)
      invalidate()
    }

  /*
   * Created on first use and destroyed when the list detaches. A list attached again gets a
   * new core with the same settings, keys and sections. Rows are measured again. A list that
   * never attaches leaves its core to ShadowListKitCore's reclaimer, which frees the peer once the list is
   * collected.
   */
  internal var coreOrNull: ShadowListKitCore? = null
    private set
  internal val core: ShadowListKitCore
    get() = coreOrNull ?: createCore()

  /*
   * The core when it exists, for work that has nothing to do without one.
   */
  internal val liveCore: ShadowListKitCore? get() = coreOrNull

  /*
   * Created on first use. View's constructor can ask for nested scrolling state before the
   * fields here exist.
   */
  private var nestedHelper: NestedScrollingChildHelper? = null
  private val nested: NestedScrollingChildHelper
    get() = nestedHelper ?: NestedScrollingChildHelper(this).also {
      it.isNestedScrollingEnabled = true
      nestedHelper = it
    }

  /*
   * The selection, the batch being collected and the content versions, kept across cores.
   */
  internal val state = ShadowListKitListState()
  internal val changes = ShadowListKitChangeAnimator(this)
  internal val gesture = ShadowListKitScrollGesture(this)
  internal val drag = ShadowListKitDragController(this)
  internal var dragBoard: ShadowListKitDragBoard? = null
  var dragBoardId: String? = null
    set(value) {
      if (field == value) return
      drag.end(false)
      dragBoard?.leave(this)
      field = value
      ShadowListKitDragBoard.join(this)
    }
  var dragListId: String? = null
    set(value) {
      if (field == value) return
      drag.end(false)
      dragBoard?.leave(this)
      field = value
      ShadowListKitDragBoard.join(this)
    }
  var dragListLabel: String? = null
  internal val swipe = ShadowListKitSwipeController(this)
  private val itemContextMenu = ShadowListKitContextMenu()
  internal val refresh = ShadowListKitRefreshIndicator(this)
  private val sectionIndex = ShadowListKitSectionIndex(this)
  internal val selection = ShadowListKitSelection(this)
  private val stickyPinning = ShadowListKitStickyPinning(this)
  private val accessibility = ShadowListKitAccessibility(this)

  private val data = ShadowListKitListData(this)

  /*
   * Row keys in data order, the same list the core holds, and the item count. Both live in
   * ShadowListKitListData.
   */
  internal val keys: ArrayList<String> get() = data.keys
  internal val itemCount: Int get() = data.itemCount

  /*
   * Mounted cells by key. A cell follows its key across inserts above it.
   */
  internal val mounted = HashMap<String, ShadowListKitListCell>()
  private var mountGeneration = 0L

  /*
   * What the last mount pass covered, with the band and the inputs of the last mount plan, see
   * ShadowListKitCore.MOUNT_*: the core's shouldSkipMount skips a pass while it holds. mountNext
   * is the record of the plan being made. The band was found over the measured range kept
   * beside it.
   */
  private var mountRecord = emptyMountRecord()
  private var mountNext = DoubleArray(ShadowListKitCore.MOUNT_SLOTS)
  private var mountBandMeasuredLow = -1
  private var mountBandMeasuredHigh = -1
  private var structureVersion = 0

  /*
   * What the rows a driven list mounted ahead cover along the axis, see mountAhead, and the offset
   * it planned them at.
   */
  private var coverLow = Double.POSITIVE_INFINITY
  private var coverHigh = Double.NEGATIVE_INFINITY
  private var aheadOffset = 0.0
  private var aheadFrames = DoubleArray(128)

  /*
   * A driven list's children drawn into a RenderNode of their own, see drawContent. contentStale:
   * a child came, went, showed or hid since. The header's and the footer's visibility it drew
   * with, and the children that drew again since.
   */
  private var contentNode: RenderNode? = null
  internal var contentStale = true
  private var contentHeaderVisibility = -1
  private var contentFooterVisibility = -1
  private val dirtyChildren = ArrayList<View>()
  private var refreshNode: RenderNode? = null

  /*
   * The layout passes, the runs of the core and the mount passes since the list was made, for
   * tests.
   */
  internal var layoutPassCount = 0
    private set
  internal var corePassCount = 0
    private set
  internal var mountPassCount = 0
    private set
  internal var contentRecordCount = 0
    private set

  private val cellFactories = HashMap<String, (Context) -> ShadowListKitListCell>()
  private val reusePool = HashMap<String, ArrayList<ShadowListKitListCell>>()

  /*
   * The rows the core keeps measured and their frames, four values each.
   */
  private var measuredLow = -1
  private var measuredHigh = -1
  private var measuredFrames = DoubleArray(256)
  private var measuredGeometry = -1.0
  private val scratchFrame = DoubleArray(4)

  /*
   * The geometry version of the core's last pass. Sticky pinning copies its frames again when
   * it changes.
   */
  internal var frameGeometry = 0.0
    private set

  /*
   * Child positions of the views drawn last, in the order they draw, see dispatchDraw.
   * liftedSorted holds the same positions ascending.
   */
  private val lifted = IntArray(4)
  private val liftedSorted = IntArray(4)
  private var liftedCount = 0

  /*
   * The band of offsets where the core has nothing to do.
   */
  private var bandLow = 1.0
  private var bandHigh = 0.0
  private var needsFrame = true

  /*
   * Geometry the core last ran with.
   */
  internal var windowAlong = 0
    private set
  internal var windowCross = 0
    private set
  private var headerSize = 0
  private var footerSize = 0
  private var emptySize = 0
  internal var contentAlong = 0
    private set

  /*
   * Where the footer starts along the axis, from the core's last pass.
   */
  private var footerStart = 0.0

  /*
   * The last offset seen, to tell the user's scrolling from our own writes.
   */
  private var previousOffset = 0
  private var userScrolled = false

  /*
   * What the core's last offset had past the whole pixel the list scrolled to. Rows are placed
   * that much further along, the same as at the core's exact offset.
   */
  private var offsetFraction = 0.0

  private var inLayoutPass = false

  /*
   * A pass asked for during a pass, or an offset a delegate wrote while the cells mounted, lays
   * out once more after it. A scroll during a pass reports didScroll once the pass ends, with the
   * cells of the new offset in place.
   */
  private var layoutPassRequested = false
  private var didScrollPending = false

  /*
   * The core runs and the cells mount from the keys a pass began with. A data change a callback
   * makes during the pass waits here for its end, and so does dropping the core of a list that
   * left its window meanwhile.
   */
  private val changesAfterPass = ArrayList<() -> Unit>()

  /*
   * The window lays the list out, and whether a layout was asked for meanwhile, after the pass.
   */
  private var laysOut = false
  private var layoutRequestedInLayout = false
  private var destroysCoreAfterPass = false
  private var settleScheduled = false
  private var reachedStart = false
  private var reachedEnd = false
  private var atEndChanged = false

  /*
   * Whether the core's last pass said the list has no rows, which shows the empty view.
   */
  private var showsEmpty = false

  private var viewabilityCallbacks = emptyList<ShadowListKitViewabilityConfigCallbackPair>()
  private val viewabilityTokens = ArrayList<MutableMap<String, ShadowListKitViewToken>>()
  private var viewabilityUpdating = false
  private var viewabilityNeedsUpdate = false
  private var viewabilityTickPosted = false
  private var viewabilityGeneration = 0L
  private val viewabilityTick = Runnable {
    viewabilityTickPosted = false
    updateViewability()
  }

  /*
   * The pinning of the header and the footer, see ShadowListKitCore.STICKY_*.
   */
  private val stickySlots = DoubleArray(ShadowListKitCore.STICKY_SLOTS)

  private var editingState = false

  private var pendingAnchor: ShadowListKitAnchorState? = null
  private val decorations = ArrayList<ShadowListKitItemDecoration>()
  private val separatorPaint = Paint().apply { color = separatorColor }
  private val separatorRect = RectF()

  internal val density = resources.displayMetrics.density

  init {
    clipChildren = true
    isChildrenDrawingOrderEnabled = true
    isVerticalScrollBarEnabled = true
    setWillNotDraw(false)
  }

  override fun onDetachedFromWindow() {
    super.onDetachedFromWindow()
    itemContextMenu.close()
    stickyPinning.clearOverlay()
    ++viewabilityGeneration
    removeCallbacks(viewabilityTick)
    viewabilityTickPosted = false
    viewabilityTokens.forEach { it.clear() }
    gesture.reset()
    gesture.releaseTracker()
    drag.reset()
    dragBoard?.leave(this)
    swipe.reset()
    swipe.releaseTracker()
    refresh.reset()
    selection.cancelHighlight()
    // The next core starts without sizes. It lands on the row this one shows at the viewport start.
    if (pendingAnchor == null) pendingAnchor = anchorState
    if (inLayoutPass) destroysCoreAfterPass = true else destroyCore()
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) contentNode?.discardDisplayList()
    contentStale = true
  }

  override fun onAttachedToWindow() {
    super.onAttachedToWindow()
    ShadowListKitDragBoard.join(this)
  }

  // region Axis

  internal fun along(x: Float, y: Float): Float = if (horizontal) x else y
  internal fun cross(x: Float, y: Float): Float = if (horizontal) y else x

  /*
   * The padding before the rows along and across the scroll axis. Rows start there.
   */
  internal val leadingPadding: Int get() = if (horizontal) paddingLeft else paddingTop
  internal val crossPadding: Int get() = if (horizontal) paddingTop else paddingLeft
  private val trailingPadding: Int get() = if (horizontal) paddingRight else paddingBottom

  /*
   * The scroll offset along the axis, in pixels.
   */
  internal val offset: Int get() = if (horizontal) scrollX else scrollY

  /*
   * The offset the rows are placed at, with the fraction of a pixel the core's last pass left.
   */
  internal val exactOffset: Double get() = offset + offsetFraction

  internal val maxOffset: Int get() = max(0, contentAlong - windowAlong)

  /*
   * A point in the list's own coordinates as a position in the content the core places rows
   * in, along and across the scroll axis.
   */
  internal fun contentAlongAt(x: Float, y: Float): Float = along(x, y) + exactOffset.toFloat() - leadingPadding
  internal fun contentCrossAt(x: Float, y: Float): Float = cross(x, y) - crossPadding

  /*
   * A point in the list's own coordinates as a position in the padded window along the axis.
   */
  internal fun windowAlongAt(x: Float, y: Float): Float = along(x, y) - leadingPadding

  /*
   * Move to an offset the list asked for itself. Only a move made for the user, like the drag
   * auto scroll, counts as the user's scrolling.
   */
  internal fun writeOffset(value: Int, byUser: Boolean = false) {
    updateStickyLayout(byUser && value != offset, value + offsetFraction)
    previousOffset = value
    if (byUser) {
      userScrolled = true
      coreOrNull?.recordInteraction(android.os.SystemClock.uptimeMillis().toDouble())
    }
    if (horizontal) super.scrollTo(value, 0) else super.scrollTo(0, value)
  }

  /*
   * The bench and other callers move the list through scrollTo. Keep them inside the content.
   */
  override fun scrollTo(x: Int, y: Int) {
    val along = if (horizontal) x else y
    val clamped = if (gesture.isTracking) along else min(max(along, 0), maxOffset)
    if (horizontal) super.scrollTo(clamped, 0) else super.scrollTo(0, clamped)
  }

  private fun scrollPhase(): Int = when {
    gesture.isTracking -> ShadowListKitCore.PHASE_DRAGGING
    gesture.isSettling -> ShadowListKitCore.PHASE_SETTLING
    else -> ShadowListKitCore.PHASE_IDLE
  }

  // endregion

  // region Properties

  private fun sendSettings() {
    coreOrNull?.let(::applySettings)
    invalidateFrame()
  }

  private fun applySettings(target: ShadowListKitCore) {
    target.setSettings(
      estimatedItemSizePx.toDouble(), overscan, startReachedThreshold, endReachedThreshold,
      numberOfColumns, inverted, followAppends, horizontal, snapToItem, snapAlignment.ordinal
    )
  }

  /*
   * A new core with this list's settings, sticky rows, non anchor keys, sections and keys. Every
   * copy of its output here is dropped and the next layout pass runs it.
   */
  private fun sendViewabilityConfigs() {
    ++viewabilityGeneration
    removeCallbacks(viewabilityTick)
    viewabilityTickPosted = false
    viewabilityCallbacks = viewabilityConfigCallbackPairs ?: onViewableItemsChanged?.let {
      listOf(ShadowListKitViewabilityConfigCallbackPair(viewabilityConfig ?: ShadowListKitViewabilityConfig(), it))
    } ?: emptyList()
    while (viewabilityTokens.size > viewabilityCallbacks.size) viewabilityTokens.removeAt(viewabilityTokens.lastIndex)
    while (viewabilityTokens.size < viewabilityCallbacks.size) viewabilityTokens.add(HashMap())
    val changed = coreOrNull?.setViewabilityConfigs(
      viewabilityCallbacks.map {
        it.viewabilityConfig
      },
      android.os.SystemClock.uptimeMillis().toDouble()
    )
    changed?.forEach { viewabilityTokens[it] = HashMap() }
    updateViewability()
  }

  fun recordInteraction() {
    if (viewabilityCallbacks.none { it.viewabilityConfig.waitForInteraction }) return
    core.recordInteraction(android.os.SystemClock.uptimeMillis().toDouble())
    updateViewability()
  }

  private fun updateViewability() {
    if (viewabilityUpdating) {
      viewabilityNeedsUpdate = true
      return
    }
    if (!isAttachedToWindow || viewabilityCallbacks.isEmpty()) return
    val active = coreOrNull ?: return
    viewabilityUpdating = true
    viewabilityNeedsUpdate = false
    val generation = viewabilityGeneration
    try {
      val reports = active.updateViewability(
        exactOffset,
        windowAlong.toDouble(),
        android.os.SystemClock.uptimeMillis().toDouble()
      )
      val events = ArrayList<Pair<Int, ShadowListKitViewableItemsChangedInfo>>()
      for (report in reports) {
        if (report.config !in viewabilityTokens.indices) continue
        val current = HashMap<String, ShadowListKitViewToken>()
        val viewable = ArrayList<ShadowListKitViewToken>()
        val changed = ArrayList<ShadowListKitViewToken>()
        for (key in report.viewable) {
          val row = active.indexOfKey(key)
          if (row < 0) continue
          val index = itemForRow(row)
          if (index < 0) continue
          val publicKey = dataSource?.keyForItem(this, index) ?: continue
          val section = if (dataSource is Sections) sectionForItem(index) else -1
          val token = ShadowListKitViewToken(publicKey, index, true, section)
          current[key] = token
          viewable.add(token)
        }
        for (key in report.added) current[key]?.let { changed.add(it) }
        for (key in report.removed) {
          viewabilityTokens[report.config][key]?.let {
            changed.add(it.copy(isViewable = false))
          }
        }
        viewabilityTokens[report.config] = current
        if (changed.isNotEmpty()) {
          events.add(
            report.config to ShadowListKitViewableItemsChangedInfo(
              viewable.sortedBy {
                it.index
              },
              changed.toList()
            )
          )
        }
      }
      for ((config, info) in events) {
        if (generation != viewabilityGeneration || !isAttachedToWindow) break
        viewabilityCallbacks.getOrNull(config)?.onViewableItemsChanged?.invoke(info)
      }
    } finally {
      viewabilityUpdating = false
    }
    if (viewabilityNeedsUpdate || generation != viewabilityGeneration) {
      updateViewability()
    } else if (active === coreOrNull && active.isViewabilityWaiting() && !viewabilityTickPosted && isAttachedToWindow) {
      viewabilityTickPosted = true
      postOnAnimation(viewabilityTick)
    }
  }

  private fun itemSizeSpecForRow(row: Int): ShadowListKitItemSizeSpec? {
    val index = itemForRow(row)
    if (index < 0) return null
    return getItemSizeSpec?.invoke(index)?.pixels(resources.displayMetrics.density.toDouble())
  }

  private fun createCore(): ShadowListKitCore {
    val created = ShadowListKitCore(::measureRow, ::dispatchPrefetch, ::itemSizeSpecForRow)
    coreOrNull = created
    applySettings(created)
    created.setSizeSpecsEnabled(getItemSizeSpec != null)
    created.setMeasureLookaheadRows(measureLookaheadRows)
    created.setViewabilityConfigs(
      viewabilityCallbacks.map {
        it.viewabilityConfig
      },
      android.os.SystemClock.uptimeMillis().toDouble()
    )
    if (stickyPinning.stickyRows.isNotEmpty()) created.setStickyIndices(stickyPinning.stickyRows)
    if (nonAnchorKeys.isNotEmpty()) created.setNonAnchorKeys(nonAnchorKeys.toList())
    if (persistentKeys.isNotEmpty()) created.setPersistentKeys(persistentKeys.toList())
    created.setSections(data.itemCount, data.sectionCounts, data.sectionFlags)
    if (keys.isNotEmpty()) state.seedCore(created)
    pendingAnchor?.let {
      if (keys.isNotEmpty() && created.restoreAnchorState(it.key, it.offset.toDouble())) pendingAnchor = null
    }
    measuredLow = -1
    measuredHigh = -1
    measuredGeometry = -1.0
    stickyPinning.invalidateFrames()
    bandLow = 1.0
    bandHigh = 0.0
    mountRecord = emptyMountRecord()
    needsFrame = true
    ++structureVersion
    return created
  }

  private fun destroyCore() {
    coreOrNull?.destroy()
    coreOrNull = null
  }

  private fun replaceTemplate(previous: View?, next: View?) {
    if (previous != null) removeView(previous)
    if (next != null) addView(next, 0)
    invalidateFrame()
  }

  /*
   * Run the core on the next layout pass even inside the band.
   */
  internal fun invalidateFrame() {
    needsFrame = true
    if (inLayoutPass) layoutPassRequested = true
    requestLayout()
  }

  /*
   * The one path of both ways to set editing. Open for a subclass that follows it.
   */
  open fun setEditing(editing: Boolean, animated: Boolean) {
    if (editing) {
      drag.end(false)
      swipe.close(animated)
    }
    for (cell in mounted.values) if (cell.editing != editing) cell.setEditing(editing, animated)
    editingState = editing
  }

  fun addItemDecoration(decoration: ShadowListKitItemDecoration) {
    decorations.add(decoration)
    invalidate()
  }

  fun removeItemDecoration(decoration: ShadowListKitItemDecoration) {
    decorations.remove(decoration)
    invalidate()
  }

  // endregion

  // region Cells

  fun registerCell(identifier: String, factory: (Context) -> ShadowListKitListCell) {
    cellFactories[identifier] = factory
  }

  @Suppress("UNCHECKED_CAST")
  fun <T : ShadowListKitListCell> dequeueReusableCell(identifier: String): T {
    val pool = reusePool[identifier]
    if (pool != null && pool.isNotEmpty()) {
      val cell = pool.removeAt(pool.size - 1)
      cell.prepareForReuse()
      return cell as T
    }
    val factory = cellFactories[identifier] ?: { context: Context -> ShadowListKitListCell(context, identifier) }
    val cell = factory(context)
    cell.visibility = INVISIBLE
    addViewInLayout(cell, -1, generateDefaultLayoutParams(), true)
    return cell as T
  }

  internal fun recycleCell(cell: ShadowListKitListCell) {
    stickyPinning.recyclingCell(cell)
    // A cell only measured was never displayed.
    val index = if (cell.mountGeneration != 0L) cell.index else ShadowListKitListCell.NO_INDEX
    cell.mountGeneration = 0L
    swipe.cellWillRecycle(cell)
    itemContextMenu.cellWillRecycle(cell)
    cell.clearSwipeAccessibility()
    drag.cellWillRecycle(cell)
    cell.cancelAnimations()
    // A drop cancelled part way leaves its lift: the next row would show raised and scaled.
    cell.alpha = 1f
    cell.translationX = 0f
    cell.translationY = 0f
    cell.translationZ = 0f
    cell.scaleX = 1f
    cell.scaleY = 1f
    setCellShown(cell, false)
    cell.index = ShadowListKitListCell.NO_INDEX
    cell.row = ShadowListKitListCell.NO_INDEX
    if (cell.highlighted) cell.setHighlighted(false, false)
    if (cell.isSelected) cell.setSelected(false, false)
    if (index >= 0) delegate?.didEndDisplayingCell(this, cell, index)
    val identifier = cell.reuseIdentifier
    if (identifier == null) {
      removeViewInLayout(cell)
      return
    }
    reusePool.getOrPut(identifier) { ArrayList() }.add(cell)
  }

  /*
   * The cell of a row: an item's from the data source, or a section header or footer.
   */
  private fun makeCell(row: Int): ShadowListKitListCell {
    val item = itemForRow(row)
    // A list whose data source was taken away shows its rows blank until reloadData empties it.
    val cell = if (item >= 0) {
      dataSource?.cellForItem(this, item) ?: ShadowListKitListCell(context, null).also { it.visibility = INVISIBLE }
    } else {
      sectionCell(row)
    }
    if (cell.parent !== this) {
      addViewInLayout(cell, -1, generateDefaultLayoutParams(), true)
    }
    cell.row = row
    cell.index = item
    return cell
  }

  private fun sectionCell(row: Int): ShadowListKitListCell {
    val place = placeOfRow(row)
    val section = place shr ShadowListKitCore.ROW_KIND_BITS
    val footer = (place and ShadowListKitCore.ROW_KIND_MASK) == ShadowListKitCore.ROW_FOOTER
    val sections = dataSource as? Sections
    val custom = if (footer) {
      sections?.cellForFooterInSection(
        this,
        section
      )
    } else {
      sections?.cellForHeaderInSection(this, section)
    }
    if (custom != null) return custom
    val identifier = if (footer) ShadowListKitSectionTitleCell.FOOTER else ShadowListKitSectionTitleCell.HEADER
    if (identifier !in cellFactories) registerCell(identifier) { ShadowListKitSectionTitleCell(it, identifier) }
    val cell = dequeueReusableCell<ShadowListKitSectionTitleCell>(identifier)
    val title = if (footer) {
      sections?.titleForFooterInSection(this, section)
    } else {
      sections?.titleForHeaderInSection(this, section)
    }
    cell.title = title ?: ""
    return cell
  }

  internal fun keyAt(index: Int): String? = keys.getOrNull(index)

  /*
   * The mounted cell of a row, or null.
   */
  internal fun mountedCell(row: Int): ShadowListKitListCell? = keyAt(row)?.let { mounted[it] }

  override fun generateDefaultLayoutParams(): LayoutParams =
    LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT)

  // endregion

  // region Data

  /*
   * Read the item count and keys again. Items keep their sizes and cells by key, and the
   * visible content stays in place. Cells of surviving keys are not configured again.
   * Only the keys between the unchanged items at both ends go to the core.
   */
  fun reloadData() = data.reloadData()

  /*
   * Items were inserted at these positions of the new data, which the data source already
   * reflects. Only the new keys are read. A list with sections reads everything again. An
   * insert past the end goes at the end.
   */
  fun insertItems(indices: IntArray) = data.insertItems(indices)

  /*
   * Items were deleted at these positions of the old data. A delete past the end is dropped.
   */
  fun deleteItems(indices: IntArray) = data.deleteItems(indices)

  /*
   * The items' content changed under the same keys. Visible cells are configured again and
   * every listed item is measured again. With a payload the data source's reconfigureCell can
   * update a shown cell instead.
   */
  @JvmOverloads
  fun reloadItems(indices: IntArray, payload: Any? = null) = data.reloadItems(indices, payload)

  /*
   * The item at sourceIndex moved to destinationIndex, after the data source reflects it.
   */
  fun moveItem(sourceIndex: Int, destinationIndex: Int) = data.moveItem(sourceIndex, destinationIndex)

  /*
   * Inserts, deletes, moves and reloads made in updates land together in one layout and one
   * animation. Deletes, reloads and move sources are indices in the data before, inserts and
   * move destinations in the data after. A batch that does not add up reloads everything.
   * completion gets finished once the change is laid out and, with the default item animator,
   * its animation ended. A custom item animator's animations are not waited for.
   */
  @JvmOverloads
  fun performBatchUpdates(updates: () -> Unit, completion: ((finished: Boolean) -> Unit)? = null) =
    data.performBatchUpdates(updates, completion)

  /*
   * The data source already shows the new data. Read every key, work out the inserts, deletes
   * and moves against the keys the state holds with the core's diffKeys, reload the items whose
   * content version changed, and return what changed. Animates like any change with
   * animatesChanges.
   */
  fun applyChanges(): ShadowListKitListChanges = data.applyChanges()

  /*
   * The data changed. Sticky rows follow the sections and a waiting saved position lands once
   * its row is there. The state already dropped deleted rows from the selection.
   */
  internal fun structureChanged() {
    stickyPinning.invalidateOverlay()
    ++structureVersion
    // An open row closes. One swiped all the way stays out while its delete runs.
    swipe.cell?.let { if (!swipe.isSwipedOut(it)) swipe.close(false) }
    if (stickyIndices.isNotEmpty() || stickySectionHeaders) updateStickyRows()
    restorePendingAnchor()
    invalidateFrame()
  }

  // endregion

  // region Sections

  internal fun itemForRow(row: Int): Int {
    val items = data.rowItems ?: return if (row in keys.indices) row else -1
    return if (row in items.indices) items[row] else -1
  }

  /*
   * Section shl ShadowListKitCore.ROW_KIND_BITS or a ROW_* kind, or -1, from the places copied
   * with the sections.
   */
  internal fun placeOfRow(row: Int): Int {
    val places = data.rowPlaces ?: return if (row in keys.indices) ShadowListKitCore.ROW_ITEM else -1
    return if (row in places.indices) places[row] else -1
  }

  internal fun rowForItem(item: Int): Int {
    if (item < 0 || item >= itemCount) return -1
    return if (isSectioned) core.rowForItem(item) else item
  }

  internal val isSectioned: Boolean get() = data.sectionCounts != null

  val numberOfSections: Int get() = data.sectionCounts?.size ?: 1

  /*
   * The section of an item, or -1.
   */
  fun sectionForItem(index: Int): Int {
    if (index < 0 || index >= itemCount) return -1
    return if (isSectioned) core.sectionForItem(index) else 0
  }

  /*
   * The item index a section's items start at, or -1.
   */
  fun firstItemIndexInSection(section: Int): Int {
    if (!isSectioned) return if (section == 0) 0 else -1
    return core.firstItemInSection(section)
  }

  /*
   * The frame of a section's header or footer in content coordinates, or null without one.
   */
  fun rectForHeaderInSection(section: Int): RectF? {
    if (!isSectioned) return null
    return rowRectF(core.headerRow(section))
  }

  fun rectForFooterInSection(section: Int): RectF? {
    if (!isSectioned) return null
    return rowRectF(core.footerRow(section))
  }

  fun scrollToSection(section: Int, animated: Boolean = false) {
    val row = if (isSectioned) {
      core.firstRowInSection(section)
    } else if (section == 0 && keys.isNotEmpty()) {
      0
    } else {
      -1
    }
    if (row >= 0) scrollToRow(row, 0.0, animated)
  }

  /*
   * New sticky rows mount and pin again, wherever the offset is: the band of the last mount plan
   * was found without them.
   */
  private fun updateStickyRows() {
    if (stickyPinning.updateStickyRows(stickyIndices, stickySectionHeaders)) mountRecord = emptyMountRecord()
  }

  internal fun reloadSectionIndex() {
    val sections = dataSource as? Sections
    val titles = if (horizontal) null else sections?.sectionIndexTitles(this)
    sectionIndex.titles = titles ?: emptyList()
    sectionIndex.onSelect = { index ->
      val title = sectionIndex.titles.getOrNull(index)
      if (title != null && sections != null) scrollToSection(sections.sectionForSectionIndexTitle(this, title, index))
    }
    invalidate()
  }

  // endregion

  // region Layout

  override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
    setMeasuredDimension(
      getDefaultSize(suggestedMinimumWidth, widthMeasureSpec),
      getDefaultSize(suggestedMinimumHeight, heightMeasureSpec)
    )
  }

  override fun onLayout(changed: Boolean, left: Int, top: Int, right: Int, bottom: Int) {
    laysOut = true
    try {
      layoutPass()
    } finally {
      laysOut = false
    }
    // A view forgets a layout asked for during its own layout once that layout ends. Ask again after it.
    if (layoutRequestedInLayout) {
      layoutRequestedInLayout = false
      post { requestLayout() }
    }
  }

  /*
   * Children asking for layout while the pass binds them get measured by the pass itself.
   * Asking the whole window for a traversal would only repeat it.
   */
  override fun requestLayout() {
    if (inLayoutPass) return
    if (laysOut) layoutRequestedInLayout = true
    super.requestLayout()
  }

  override fun onConfigurationChanged(newConfig: android.content.res.Configuration) {
    super.onConfigurationChanged(newConfig)
    coreOrNull?.invalidateSizeSpecs()
    invalidateFrame()
  }

  override fun onScrollChanged(l: Int, t: Int, oldl: Int, oldt: Int) {
    super.onScrollChanged(l, t, oldl, oldt)
    if (inLayoutPass) {
      didScrollPending = true
      return
    }
    layoutPass()
    delegate?.didScroll(this)
  }

  /*
   * One pass runs the core when the offset left the band, then mounts. Everything lands
   * before the frame is drawn. A thrown delegate call still ends the pass.
   */
  internal fun layoutPass() {
    if (inLayoutPass) {
      layoutPassRequested = true
      return
    }
    inLayoutPass = true
    try {
      ++layoutPassCount
      val geometryChanged = readGeometry()
      trackUserScroll()
      if (windowAlong > 0 && windowCross > 0) {
        if (needsFrame || geometryChanged || !inBand(exactOffset)) {
          runPasses()
        }
        val mountedOffset = exactOffset
        layoutTemplates()
        mountCells()
        stickyPinning.layoutSticky()
        if (hasHeldRow) drag.update()
        changes.run()
        swipe.layout()
        if (exactOffset != mountedOffset) layoutPassRequested = true
      }
    } finally {
      inLayoutPass = false
      if (destroysCoreAfterPass) {
        destroysCoreAfterPass = false
        if (!isAttachedToWindow) destroyCore()
      }
    }
    runChangesAfterPass()
    if (didScrollPending) {
      didScrollPending = false
      delegate?.didScroll(this)
    }
    if (layoutPassRequested) {
      layoutPassRequested = false
      requestLayout()
    }
    dispatchReached()
    updateViewability()
    didLayOut()
  }

  /*
   * Whether a data change waits for the end of the pass that runs now. It then runs right after
   * the pass, before the delegate hears of it.
   */
  internal fun deferToPassEnd(change: () -> Unit): Boolean {
    if (!inLayoutPass) return false
    changesAfterPass.add(change)
    return true
  }

  internal val isInLayoutPass: Boolean get() = inLayoutPass

  private fun runChangesAfterPass() {
    while (changesAfterPass.isNotEmpty() && !inLayoutPass) changesAfterPass.removeAt(0)()
  }

  /*
   * Called after every layout pass, once the rows it measured and the cells it mounted are in
   * place and before the frame is drawn. A subclass reconciles views of its own with the rows
   * here. A data change in response waits for a later pass. A host posts it to run after this one.
   */
  protected open fun didLayOut() {}

  private fun inBand(value: Double): Boolean = bandLow <= value && value <= bandHigh

  /*
   * Read the viewport and template sizes. Returns whether any changed since the last pass.
   */
  private fun readGeometry(): Boolean {
    // Padding works like content insets: the window the core sees is inside it.
    val innerWidth = (width - paddingLeft - paddingRight).coerceAtLeast(0)
    val innerHeight = (height - paddingTop - paddingBottom).coerceAtLeast(0)
    val along = if (horizontal) innerWidth else innerHeight
    val cross = if (horizontal) innerHeight else innerWidth
    if (cross != windowCross && windowCross > 0) resetKeepingPosition()
    val header = templateSize(headerView, cross)
    val footer = templateSize(footerView, cross)
    val empty = templateSize(emptyView, cross)
    val changed = along != windowAlong || cross != windowCross || header != headerSize || footer != footerSize ||
      empty != emptySize
    windowAlong = along
    windowCross = cross
    headerSize = header
    footerSize = footer
    emptySize = empty
    return changed
  }

  private fun trackUserScroll() {
    val current = offset
    if (abs(current - previousOffset) < ShadowListKitCore.OFFSET_MOVED_THRESHOLD) return
    val byUser = scrollPhase() != ShadowListKitCore.PHASE_IDLE
    if (byUser) {
      userScrolled = true
      coreOrNull?.recordInteraction(android.os.SystemClock.uptimeMillis().toDouble())
    }
    updateStickyLayout(byUser)
    previousOffset = current
  }

  internal fun templateSize(view: View?, cross: Int): Int {
    if (view == null || cross <= 0) return 0
    val crossSpec = MeasureSpec.makeMeasureSpec(cross, MeasureSpec.EXACTLY)
    val alongSpec = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED)
    if (view.isLayoutRequested || (if (horizontal) view.measuredHeight else view.measuredWidth) != cross) {
      if (horizontal) view.measure(alongSpec, crossSpec) else view.measure(crossSpec, alongSpec)
    }
    return if (horizontal) view.measuredWidth else view.measuredHeight
  }

  /*
   * Place the header, the empty view and the footer. They round their edges from the exact offset
   * like the rows, which they meet without a gap. A pinned header or footer moves by the host
   * layer's translation on every pass and draws over the rows. The empty view shows right after
   * the header while the core says the list has no rows.
   */
  private fun layoutTemplates() {
    val header = headerView
    val footer = footerView
    updateStickyLayout(false)
    val headerStart = stickySlots[ShadowListKitCore.STICKY_OUT_HEADER_TRANSLATION]
    val footerPlace = footerStart + stickySlots[ShadowListKitCore.STICKY_OUT_FOOTER_TRANSLATION]
    header?.let { placeTemplate(it, headerStart, headerSize) }
    emptyView?.let {
      val visibility = if (showsEmpty) VISIBLE else INVISIBLE
      if (it.visibility != visibility) {
        it.visibility = visibility
        contentStale = true
      }
      placeTemplate(it, headerSize.toDouble(), emptySize)
    }
    footer?.let { placeTemplate(it, footerPlace, footerSize) }
  }

  private fun updateStickyLayout(accumulate: Boolean, atOffset: Double = exactOffset) {
    val active = coreOrNull ?: return
    val slots = stickySlots
    slots[ShadowListKitCore.STICKY_OFFSET] = atOffset
    slots[ShadowListKitCore.STICKY_WINDOW_SIZE] = windowAlong.toDouble()
    slots[ShadowListKitCore.STICKY_CONTENT_SIZE] = contentAlong.toDouble()
    slots[ShadowListKitCore.STICKY_HEADER_SIZE] = if (headerView != null) headerSize.toDouble() else 0.0
    slots[ShadowListKitCore.STICKY_FOOTER_SIZE] = if (footerView != null) footerSize.toDouble() else 0.0
    slots[ShadowListKitCore.STICKY_FOOTER_START] = footerStart
    slots[ShadowListKitCore.STICKY_HEADER] = if (stickyHeader) 1.0 else 0.0
    slots[ShadowListKitCore.STICKY_FOOTER] = if (stickyFooter) 1.0 else 0.0
    slots[ShadowListKitCore.STICKY_AUTO_HIDE_HEADER] = if (autoHideHeader) 1.0 else 0.0
    slots[ShadowListKitCore.STICKY_AUTO_HIDE_FOOTER] = if (autoHideFooter) 1.0 else 0.0
    slots[ShadowListKitCore.STICKY_ACCUMULATE] = if (accumulate) 1.0 else 0.0
    active.stickyLayout(slots)
  }

  /*
   * Whether a pinned header or footer covers a point of the content, and with it the rows there.
   */
  private fun isUnderPinnedTemplate(contentX: Float, contentY: Float): Boolean {
    fun covers(view: View?): Boolean = view != null && contentX >= view.left && contentX < view.right &&
      contentY >= view.top && contentY < view.bottom
    return covers(stickyPinning.overlayView) || ((stickyHeader || autoHideHeader) && covers(headerView)) ||
      ((stickyFooter || autoHideFooter) && covers(footerView))
  }

  private fun placeTemplate(view: View, start: Double, size: Int) {
    val low = (start - offsetFraction).roundToInt()
    val high = (start + size - offsetFraction).roundToInt()
    val left = paddingLeft
    val top = paddingTop
    if (horizontal) {
      layoutIfMoved(view, left + low, top, left + high, top + windowCross)
    } else {
      layoutIfMoved(view, left, top + low, left + windowCross, top + high)
    }
  }

  private fun layoutIfMoved(view: View, left: Int, top: Int, right: Int, bottom: Int) {
    if (view.left != left || view.top != top || view.right != right || view.bottom != bottom ||
      view.isLayoutRequested
    ) {
      view.layout(left, top, right, bottom)
    }
  }

  private fun sendRowSpans(active: ShadowListKitCore): Boolean {
    if (rowSpansColumns == numberOfColumns && rowSpansSentRevision == rowSpansRevision &&
      rowSpansStructureVersion == structureVersion
    ) {
      return true
    }
    val provider = getItemSpan
    val revision = rowSpansRevision
    val structure = structureVersion
    val columns = numberOfColumns
    val spans = if (provider == null && (data.rowItems == null || columns <= 1)) IntArray(0) else IntArray(keys.size)
    for (row in spans.indices) {
      val item = itemForRow(row)
      spans[row] = if (item < 0) columns else (provider?.invoke(item) ?: 1).coerceAtLeast(1)
      if (revision != rowSpansRevision || structure != structureVersion || columns != numberOfColumns ||
        active !== coreOrNull
      ) {
        invalidateFrame()
        return false
      }
    }
    active.setRowSpans(spans)
    rowSpansColumns = columns
    rowSpansSentRevision = revision
    rowSpansStructureVersion = structure
    return true
  }

  /*
   * Run the core until the measured range has sizes and any correction landed. Everything happens
   * before the frame is drawn. The reader never sees an estimate or a correction.
   */
  private fun runPasses() {
    if (!sendRowSpans(core)) return
    val pass = core.pass
    pass[ShadowListKitCore.PASS_OFFSET] = exactOffset
    pass[ShadowListKitCore.PASS_WINDOW_ALONG] = windowAlong.toDouble()
    pass[ShadowListKitCore.PASS_WINDOW_CROSS] = windowCross.toDouble()
    pass[ShadowListKitCore.PASS_HEADER_SIZE] = headerSize.toDouble()
    pass[ShadowListKitCore.PASS_FOOTER_SIZE] = footerSize.toDouble()
    pass[ShadowListKitCore.PASS_EMPTY_SIZE] = emptySize.toDouble()
    pass[ShadowListKitCore.PASS_PHASE] = scrollPhase().toDouble()
    pass[ShadowListKitCore.PASS_USER_SCROLLED] = if (userScrolled) 1.0 else 0.0
    pass[ShadowListKitCore.PASS_TRACKING] = if (gesture.isTracking) 1.0 else 0.0
    // The mount pass's padding, which the core prefetches around before it measures.
    pass[ShadowListKitCore.PASS_PREFETCH] = if (prefetchDataSource != null) 1.0 else 0.0
    pass[ShadowListKitCore.PASS_MOUNT_PAD] = windowAlong * mountOverscan
    pass[ShadowListKitCore.PASS_LEADING_INSET] = leadingPadding.toDouble()
    pass[ShadowListKitCore.PASS_TRAILING_INSET] = trailingPadding.toDouble()
    /*
     * Content that shrank under a resting view leaves it past the new end, and an offset a host
     * moved before the start is outside the content too. The list moves its own offset, and the
     * driver brings it back whenever no finger holds it there, before the frame is drawn.
     */
    pass[ShadowListKitCore.PASS_CLAMP_START] = 1.0
    pass[ShadowListKitCore.PASS_CLAMP_END] = 1.0
    pass[ShadowListKitCore.PASS_CLAMP_SLACK] = 0.0
    // A callback of the run can ask for another frame, which the run's end must not take back.
    needsFrame = false
    try {
      core.runPasses()
    } catch (thrown: Throwable) {
      needsFrame = true
      throw thrown
    }
    ++corePassCount
    userScrolled = false
    applyPassResult(pass)
  }

  /*
   * The content size goes first. The offset write is then inside the scroll range. The driver
   * hands an edge it reached over once, and says after every pass whether the list is at its end.
   */
  private fun applyPassResult(pass: DoubleArray) {
    contentAlong = pass[ShadowListKitCore.PASS_OUT_CONTENT].roundToInt()
    reachedStart = reachedStart || pass[ShadowListKitCore.PASS_OUT_REACHED_START] != 0.0
    reachedEnd = reachedEnd || pass[ShadowListKitCore.PASS_OUT_REACHED_END] != 0.0
    val passAtEnd = pass[ShadowListKitCore.PASS_OUT_AT_END] != 0.0
    if (passAtEnd != atEnd) {
      atEnd = passAtEnd
      atEndChanged = !atEndChanged
    }
    showsEmpty = pass[ShadowListKitCore.PASS_OUT_SHOWS_EMPTY] != 0.0
    val exactTarget = pass[ShadowListKitCore.PASS_OUT_OFFSET]
    val target = exactTarget.roundToInt()
    if (target != offset) writeOffset(target)
    // Sizes with fractions correct by fractions. The scroll position only moves by whole pixels.
    offsetFraction = exactTarget - target
    bandLow = pass[ShadowListKitCore.PASS_OUT_BAND_LOW]
    bandHigh = pass[ShadowListKitCore.PASS_OUT_BAND_HIGH]
    frameGeometry = pass[ShadowListKitCore.PASS_OUT_GEOMETRY]
    footerStart = pass[ShadowListKitCore.PASS_OUT_FOOTER_START]
    copyMeasured(pass)
    if (pass[ShadowListKitCore.PASS_OUT_SETTLING] != 0.0) scheduleSettleFrame()
  }

  /*
   * Keep the measured range's frames on this side. Mount passes inside the band read only these.
   */
  private fun copyMeasured(pass: DoubleArray) {
    val low = pass[ShadowListKitCore.PASS_OUT_MEASURED_LOW].toInt()
    val high = pass[ShadowListKitCore.PASS_OUT_MEASURED_HIGH].toInt()
    val geometry = pass[ShadowListKitCore.PASS_OUT_GEOMETRY]
    if (low == measuredLow && high == measuredHigh && geometry == measuredGeometry) return
    measuredLow = low
    measuredHigh = high
    measuredGeometry = geometry
    if (low < 0) return
    val needed = (high - low + 1) * 4
    if (measuredFrames.size < needed) measuredFrames = DoubleArray(needed * 2)
    core.copyRowRects(low, high, measuredFrames)
  }

  /*
   * A correction waits for one more report, or the end moved under a list the driver brought back
   * to it. Give it the next display frame, once.
   */
  private fun scheduleSettleFrame() {
    needsFrame = true
    if (settleScheduled) return
    settleScheduled = true
    postOnAnimation {
      settleScheduled = false
      // A list detached meanwhile dropped its core. The next attach lays out again.
      if (isAttachedToWindow) layoutPass()
    }
  }

  /*
   * Drop all sizes after a cross size change and hold the first visible row.
   */
  private fun resetKeepingPosition() {
    core.resetKeepingPosition()
    measuredLow = -1
    measuredHigh = -1
    measuredGeometry = -1.0
    bandLow = 1.0
    bandHigh = 0.0
    needsFrame = true
    ++structureVersion
  }

  // endregion

  // region Mounting

  private fun measuredLeading(index: Int): Double {
    val at = (index - measuredLow) * 4
    return if (horizontal) measuredFrames[at] else measuredFrames[at + 1]
  }

  private fun measuredExtent(index: Int): Double {
    val at = (index - measuredLow) * 4
    return if (horizontal) measuredFrames[at + 2] else measuredFrames[at + 3]
  }

  /*
   * ListDriver::overlaps and ListDriver::shouldMount over the copied frames, with the core's
   * names. Every row of a plain list mounts. A masonry grid can hold rows inside the index range
   * that are out of view.
   */
  private fun overlaps(index: Int, viewLow: Double, viewHigh: Double): Boolean {
    val start = measuredLeading(index)
    return start + measuredExtent(index) > viewLow && start < viewHigh
  }

  private fun shouldMount(index: Int, viewLow: Double, viewHigh: Double): Boolean =
    numberOfColumns == 1 || overlaps(index, viewLow, viewHigh)

  /*
   * Mount the cells of rows near the viewport and recycle the rest. Rows are matched by key,
   * which keeps the content of a cell that only moved. The range follows the core's
   * ListDriver::planMount with the padding as insets, run here over the copied frames. A scroll
   * frame inside the band of the last plan makes no JNI call. The core test
   * list_driver_mount_plan_reaches_into_the_insets holds the rule this matches.
   */
  private fun mountCells() {
    if (measuredLow < 0 || keys.isEmpty()) {
      unmountAll()
      return
    }
    // Rows under the padding show when clipToPadding is off. They are mounted too.
    val pad = windowAlong * mountOverscan
    if (mountsAhead) {
      mountAhead(pad)
      return
    }
    coverLow = Double.POSITIVE_INFINITY
    coverHigh = Double.NEGATIVE_INFINITY
    if (mountPlanHolds(pad)) return
    val viewLow = exactOffset - pad - leadingPadding
    val viewHigh = exactOffset + windowAlong + pad + trailingPadding
    var low = -1
    var high = -1
    /*
     * The band where the same rows mount, as ListDriver::planMount finds it: a row overlaps the
     * view at a new offset while start - after < offset < end + before. Each end stays a hair
     * inside.
     */
    val before = pad + leadingPadding
    val after = windowAlong + pad + trailingPadding
    var bandLow = Double.NEGATIVE_INFINITY
    var bandHigh = Double.POSITIVE_INFINITY
    for (index in measuredLow..measuredHigh) {
      val start = measuredLeading(index)
      val end = start + measuredExtent(index)
      if (!overlaps(index, viewLow, viewHigh)) {
        if (end <= viewLow) {
          bandLow = max(bandLow, end + before + MOUNT_BAND_EDGE)
        } else {
          bandHigh = min(bandHigh, start - after - MOUNT_BAND_EDGE)
        }
        continue
      }
      bandLow = max(bandLow, start - after + MOUNT_BAND_EDGE)
      bandHigh = min(bandHigh, end + before - MOUNT_BAND_EDGE)
      if (low < 0) low = index
      high = index
    }
    val sticky = stickyPinning.activeStickyIndex(exactOffset)
    val pinning = stickyPinning.stickyRows.isNotEmpty()
    if (recordMount(
        low,
        high,
        sticky,
        if (pinning) exactOffset else bandLow,
        if (pinning) exactOffset else bandHigh,
        pad
      )
    ) {
      return
    }
    mountPlan(low, high, sticky, viewLow, viewHigh)
    prefetchAround(low, high)
  }

  /*
   * Keep what this mount plan covers as the record, with its band and what it was made with.
   * Returns whether the core's shouldSkipMount skips its pass: one that covers what the last one
   * did.
   */
  private fun recordMount(low: Int, high: Int, sticky: Int, bandLow: Double, bandHigh: Double, pad: Double): Boolean {
    val next = mountNext
    next[ShadowListKitCore.MOUNT_LOW] = low.toDouble()
    next[ShadowListKitCore.MOUNT_HIGH] = high.toDouble()
    next[ShadowListKitCore.MOUNT_STICKY] = sticky.toDouble()
    next[ShadowListKitCore.MOUNT_GEOMETRY] = measuredGeometry
    next[ShadowListKitCore.MOUNT_STRUCTURE] = structureVersion.toDouble()
    next[ShadowListKitCore.MOUNT_SHIFT] = offsetFraction
    next[ShadowListKitCore.MOUNT_BAND_LOW] = min(bandLow, exactOffset)
    next[ShadowListKitCore.MOUNT_BAND_HIGH] = max(bandHigh, exactOffset)
    next[ShadowListKitCore.MOUNT_WINDOW_ALONG] = windowAlong.toDouble()
    next[ShadowListKitCore.MOUNT_PAD] = pad
    next[ShadowListKitCore.MOUNT_LEADING_INSET] = leadingPadding.toDouble()
    next[ShadowListKitCore.MOUNT_TRAILING_INSET] = trailingPadding.toDouble()
    val skipped = ShadowListKitCore.shouldSkipMount(mountRecord, next, exactOffset, numberOfColumns, hasHeldRow)
    mountNext = mountRecord
    mountRecord = next
    mountBandMeasuredLow = measuredLow
    mountBandMeasuredHigh = measuredHigh
    return skipped
  }

  /*
   * A record no mount plan matches: the mount pass after it runs.
   */
  private fun emptyMountRecord(): DoubleArray {
    val record = DoubleArray(ShadowListKitCore.MOUNT_SLOTS)
    record[ShadowListKitCore.MOUNT_LOW] = -1.0
    record[ShadowListKitCore.MOUNT_HIGH] = -1.0
    record[ShadowListKitCore.MOUNT_STICKY] = -1.0
    record[ShadowListKitCore.MOUNT_GEOMETRY] = -1.0
    record[ShadowListKitCore.MOUNT_BAND_LOW] = 1.0
    return record
  }

  /*
   * Whether the offset is still inside the band of the last mount plan, found over the same
   * measured range, and nothing else a plan reads changed. The plan is then not made again, and
   * a scroll frame makes no JNI call for it.
   */
  private fun mountPlanHolds(pad: Double): Boolean =
    exactOffset in mountRecord[ShadowListKitCore.MOUNT_BAND_LOW]..mountRecord[ShadowListKitCore.MOUNT_BAND_HIGH] &&
      mountBandMeasuredLow == measuredLow && mountBandMeasuredHigh == measuredHigh &&
      measuredGeometry == mountRecord[ShadowListKitCore.MOUNT_GEOMETRY] && mountInputsHold(pad)

  /*
   * Whether the window, the padding, the insets, the offset's fraction and the data are those of
   * the last mount plan, and no row is held.
   */
  private fun mountInputsHold(pad: Double): Boolean =
    mountRecord[ShadowListKitCore.MOUNT_WINDOW_ALONG] == windowAlong.toDouble() &&
      mountRecord[ShadowListKitCore.MOUNT_PAD] == pad &&
      mountRecord[ShadowListKitCore.MOUNT_LEADING_INSET] == leadingPadding.toDouble() &&
      mountRecord[ShadowListKitCore.MOUNT_TRAILING_INSET] == trailingPadding.toDouble() &&
      mountRecord[ShadowListKitCore.MOUNT_SHIFT] == offsetFraction &&
      mountRecord[ShadowListKitCore.MOUNT_STRUCTURE] == structureVersion.toDouble() && !hasHeldRow

  /*
   * A driven list of one column without sticky rows mounts ahead.
   */
  private val mountsAhead: Boolean
    get() = scrollDriven && numberOfColumns == 1 && stickyPinning.stickyRows.isEmpty()

  /*
   * A host moves a driven list every frame it draws. The list mounts DRIVEN_MOUNT_AHEAD viewports
   * past the padding on the side the offset moves to and plans again only once the rows it mounted
   * stop covering the viewport and the padding, or anything else a plan read changed. A frame then
   * mounts the rows of several frames at once, and the frames between record nothing
   * (drawContent). The rows of one column follow each other. The rows a plan mounted cover from
   * the start of the first to the end of the last, and past the content's ends.
   */
  private fun mountAhead(pad: Double) {
    mountRecord[ShadowListKitCore.MOUNT_BAND_LOW] = 1.0
    mountRecord[ShadowListKitCore.MOUNT_BAND_HIGH] = 0.0
    val viewLow = exactOffset - pad - leadingPadding
    val viewHigh = exactOffset + windowAlong + pad + trailingPadding
    if (coverLow <= viewLow && viewHigh <= coverHigh && aheadPlanHolds(pad)) return
    // A move longer than the rows ahead plans every pass anyway. Rows mounted ahead then only draw twice.
    var ahead = windowAlong * DRIVEN_MOUNT_AHEAD
    if (abs(exactOffset - aheadOffset) > ahead) ahead = 0.0
    val forward = exactOffset >= aheadOffset
    val planLow = if (forward) viewLow else viewLow - ahead
    val planHigh = if (forward) viewHigh + ahead else viewHigh
    var low = -1
    var high = -1
    for (index in measuredLow..measuredHigh) {
      if (overlaps(index, planLow, planHigh)) {
        if (low < 0) low = index
        high = index
      } else if (low >= 0) {
        break
      }
    }
    coverLow = when {
      low < 0 -> Double.POSITIVE_INFINITY
      low == 0 -> Double.NEGATIVE_INFINITY
      else -> measuredLeading(low)
    }
    coverHigh = when {
      high < 0 -> Double.NEGATIVE_INFINITY
      high == keys.size - 1 -> Double.POSITIVE_INFINITY
      else -> measuredLeading(high) + measuredExtent(high)
    }
    aheadOffset = exactOffset
    if (low >= 0) {
      val count = (high - low + 1) * 2
      if (aheadFrames.size < count) aheadFrames = DoubleArray(count * 2)
      for (index in low..high) {
        aheadFrames[(index - low) * 2] = measuredLeading(index)
        aheadFrames[(index - low) * 2 + 1] = measuredExtent(index)
      }
    }
    if (recordMount(low, high, -1, exactOffset, exactOffset, pad)) return
    mountPlan(low, high, -1, planLow, planHigh)
    prefetchAround(low, high)
  }

  private fun aheadPlanHolds(pad: Double): Boolean =
    mountInputsHold(pad) && (measuredGeometry == mountRecord[ShadowListKitCore.MOUNT_GEOMETRY] || mountedFramesHold())

  /*
   * Rows measured past the mounted ones move the core's geometry too. The plan holds while every
   * mounted row kept its frame.
   */
  private fun mountedFramesHold(): Boolean {
    val mountedLow = mountRecord[ShadowListKitCore.MOUNT_LOW].toInt()
    val mountedHigh = mountRecord[ShadowListKitCore.MOUNT_HIGH].toInt()
    if (mountedLow < 0 || mountedLow < measuredLow || mountedHigh > measuredHigh) return false
    for (index in mountedLow..mountedHigh) {
      if (measuredLeading(index) != aheadFrames[(index - mountedLow) * 2] ||
        measuredExtent(index) != aheadFrames[(index - mountedLow) * 2 + 1]
      ) {
        return false
      }
    }
    mountRecord[ShadowListKitCore.MOUNT_GEOMETRY] = measuredGeometry
    return true
  }

  private fun mountPlan(low: Int, high: Int, sticky: Int, viewLow: Double, viewHigh: Double) {
    ++mountPassCount
    val generation = ++mountGeneration
    if (low >= 0) {
      for (index in low..high) {
        if (!shouldMount(index, viewLow, viewHigh)) continue
        mountRow(index, generation)
      }
    }
    if (sticky in keys.indices) mountRow(sticky, generation)
    for (index in core.persistentIndices()) mountRow(index, generation)
    // The held row stays mounted wherever the finger takes it.
    val held = drag.heldIndex
    if (held in keys.indices) mountRow(held, generation)
    recycleStaleCells(generation)
  }

  private fun mountRow(index: Int, generation: Long) {
    val key = keys[index]
    var cell = mounted[key]
    val appearing = cell == null || cell.mountGeneration == 0L
    if (cell == null) {
      cell = makeCell(index)
      mounted[key] = cell
    }
    cell.row = index
    cell.index = itemForRow(index)
    cell.mountGeneration = generation
    placeCell(cell, index)
    if (appearing) {
      setCellShown(cell, true)
      applyState(cell, key)
      // A reload recycled the held row's cell. The new one takes its place under the finger.
      if (index == drag.heldIndex) drag.adoptHeldCell(cell)
      if (cell.index >= 0) delegate?.willDisplayCell(this, cell, cell.index)
    }
  }

  /*
   * Shows or hides a mounted or recycled cell. From API 29 the flag changes without the visibility
   * dispatch through the cell's views, which cost more than the rest of a mount pass. The list then
   * draws again, and a shown cell with it. The cell's views still hear that they show or hide,
   * which starts and stops what they animate. A cell holding focus changes the usual way, which
   * moves the focus.
   */
  private fun setCellShown(cell: ShadowListKitListCell, shown: Boolean) {
    val visibility = if (shown) VISIBLE else INVISIBLE
    if (cell.visibility == visibility) return
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q || cell.hasFocus()) {
      cell.visibility = visibility
      return
    }
    cell.setTransitionVisibility(visibility)
    if (isAttachedToWindow && (!shown || (windowVisibility == VISIBLE && isShown))) tellShown(cell, shown)
    if (shown) cell.invalidate()
    contentStale = true
    invalidate()
  }

  /*
   * What the window tells a view whose visibility changed, for a cell and the views shown in it.
   */
  private fun tellShown(view: View, shown: Boolean) {
    view.onVisibilityAggregated(shown)
    if (view !is ViewGroup) return
    for (at in 0 until view.childCount) {
      val child = view.getChildAt(at)
      if (child.visibility == VISIBLE) tellShown(child, shown)
    }
  }

  /*
   * A cell coming on screen shows its row's selection and the list's editing state.
   */
  private fun applyState(cell: ShadowListKitListCell, key: String) {
    val selected = cell.index >= 0 && selection.isSelected(key)
    if (cell.isSelected != selected) cell.setSelected(selected, false)
    if (cell.editing != editingState) cell.setEditing(editingState, false)
  }

  private fun recycleStaleCells(generation: Long) {
    val entries = mounted.entries.iterator()
    while (entries.hasNext()) {
      val entry = entries.next()
      val cell = entry.value
      if (cell.mountGeneration != generation) {
        // A cell measured ahead keeps its configuration until its row comes into view.
        if (cell.mountGeneration == 0L && keptAfterMeasure(cell, entry.key)) continue
        entries.remove()
        // A deleted row's cell fades out first, then goes back to the pool. One swiped out does not.
        if (swipe.isSwipedOut(cell) || !changes.fadeOut(entry.key, cell)) recycleCell(cell)
      }
    }
  }

  private fun keptAfterMeasure(cell: ShadowListKitListCell, key: String): Boolean =
    measuredLow >= 0 && cell.row in measuredLow..measuredHigh && keys.getOrNull(cell.row) == key

  private fun unmountAll() {
    for (cell in mounted.values) recycleCell(cell)
    mounted.clear()
    mountRecord = emptyMountRecord()
    coverLow = Double.POSITIVE_INFINITY
    coverHigh = Double.NEGATIVE_INFINITY
  }

  /*
   * The row's frame from the measured copy, or from the core for rows outside it.
   */
  private fun rowRect(index: Int, out: DoubleArray): Boolean {
    if (index in measuredLow..measuredHigh && measuredLow >= 0) {
      System.arraycopy(measuredFrames, (index - measuredLow) * 4, out, 0, 4)
      return true
    }
    return core.rowRect(index, out)
  }

  internal fun placeCell(cell: ShadowListKitListCell, index: Int) {
    if (!rowRect(index, scratchFrame)) return
    placeView(cell, scratchFrame[0], scratchFrame[1], scratchFrame[2], scratchFrame[3])
  }

  /*
   * Place a view at a frame. Edges round to whole pixels from the exact frame and offset. Rows
   * meet without gaps and keep their place on screen when the core moves them and the offset
   * together. A view that only moved is offset without a layout.
   */
  internal fun placeView(view: View, x: Double, y: Double, w: Double, h: Double) {
    val shiftX = if (horizontal) offsetFraction else 0.0
    val shiftY = if (horizontal) 0.0 else offsetFraction
    val left = (x - shiftX).roundToInt() + paddingLeft
    val top = (y - shiftY).roundToInt() + paddingTop
    val right = (x + w - shiftX).roundToInt() + paddingLeft
    val bottom = (y + h - shiftY).roundToInt() + paddingTop
    val width = right - left
    val height = bottom - top
    if (view.isLayoutRequested || view.width != width || view.height != height) {
      view.measure(
        MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY),
        MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY)
      )
      view.layout(left, top, right, bottom)
      return
    }
    if (view.left != left) view.offsetLeftAndRight(left - view.left)
    if (view.top != top) view.offsetTopAndBottom(top - view.top)
  }

  internal fun addSwipeActionsView(view: View) {
    addViewInLayout(view, 0, generateDefaultLayoutParams(), true)
    invalidate()
  }

  internal fun removeSwipeActionsView(view: View) {
    removeViewInLayout(view)
    invalidate()
  }

  // endregion

  // region Prefetching

  /*
   * Tell the prefetch data source about items the measured range brought in that are not
   * mounted, and the ones that left it unseen. runPasses already told it about the rows it
   * brought in before it measured them, which is before their cells exist. This finds what the
   * mount changed, one JNI call per mount pass and none on band frames.
   */
  private fun prefetchAround(low: Int, high: Int) {
    if (prefetchDataSource == null) return
    core.updatePrefetch(low, high)
    dispatchPrefetch()
  }

  /*
   * Hand the prefetch changes in the core's prefetchOut to the prefetch data source.
   */
  private fun dispatchPrefetch() {
    val prefetch = prefetchDataSource ?: return
    val packed = core.prefetchOut
    val prefetchCount = packed[0]
    val cancelCount = packed[1 + prefetchCount]
    if (prefetchCount > 0) prefetch.prefetchItems(this, packed.copyOfRange(1, 1 + prefetchCount))
    if (cancelCount > 0) {
      prefetch.cancelPrefetchingForItems(this, packed.copyOfRange(2 + prefetchCount, 2 + prefetchCount + cancelCount))
    }
  }

  // endregion

  // region Measurement

  /*
   * Called by the core for every row in its measured range that has no size yet.
   */
  private fun measureRow(row: Int, crossSize: Double): Double {
    // Without a data source there is nothing to measure. The row keeps its size and is asked again.
    if (dataSource == null) return Double.NaN
    val cross = crossSize.roundToInt()
    val item = itemForRow(row)
    if (item >= 0) {
      val sizing = dataSource as? Sizing
      if (sizing != null) return sizing.exactSizeForItem(this, item, cross)
    } else {
      val sections = dataSource as? Sections
      val place = placeOfRow(row)
      if (sections != null && place >= 0) {
        val section = place shr ShadowListKitCore.ROW_KIND_BITS
        val size = if ((place and ShadowListKitCore.ROW_KIND_MASK) ==
          ShadowListKitCore.ROW_FOOTER
        ) {
          sections.sizeForFooterInSection(this, section, cross)
        } else {
          sections.sizeForHeaderInSection(this, section, cross)
        }
        if (size >= 0) return size.toDouble()
      }
    }
    return measureCell(row, cross).toDouble()
  }

  /*
   * Measure a row through its cell. The cell is mounted right after when the row is in view,
   * which rarely wastes the configure work.
   */
  private fun measureCell(row: Int, cross: Int): Int {
    val key = keys[row]
    val cell = mounted[key] ?: makeCell(row).also {
      it.mountGeneration = 0L
      mounted[key] = it
    }
    val crossSpec = MeasureSpec.makeMeasureSpec(cross, MeasureSpec.EXACTLY)
    val alongSpec = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED)
    if (horizontal) cell.measure(alongSpec, crossSpec) else cell.measure(crossSpec, alongSpec)
    return if (horizontal) cell.measuredWidth else cell.measuredHeight
  }

  // endregion

  // region Drawing order

  /*
   * A pinned header view and footer view, the pinned header and the held row draw above the other
   * rows, in that order: the held row draws last. Their child positions are found once per draw.
   * Decorations draw below and above the rows, and the refresh spinner and section index over
   * everything.
   */
  override fun dispatchDraw(canvas: Canvas) {
    for (decoration in decorations) decoration.onDraw(canvas, this)
    liftedCount = 0
    if (stickyHeader || autoHideHeader) lift(headerView)
    if (stickyFooter || autoHideFooter) lift(footerView)
    lift(stickyPinning.overlayView ?: stickyPinning.stickyCell)
    lift(drag.heldCell)
    lifted.copyInto(liftedSorted, 0, 0, liftedCount)
    liftedSorted.sort(0, liftedCount)
    if (!drawContent(canvas)) super.dispatchDraw(canvas)
    for (decoration in decorations) decoration.onDrawOver(canvas, this)
    if (refresh.draw(canvas)) postInvalidateOnAnimation()
    sectionIndex.draw(canvas)
  }

  /*
   * A driven list moves its offset every frame its host draws, and a new offset records the list's
   * display list again, a draw of every child in it. From API 29 its children draw into a
   * RenderNode of their own instead, recorded again only when a child came, went, showed or hid.
   * A frame that only moved records the list around that node. A child that drew again since is
   * brought up to date on its own. A lifted row, separators, an open swipe and a layout transition
   * draw the usual way. Returns false when the children were not drawn.
   */
  private fun drawContent(canvas: Canvas): Boolean {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q || !scrollDriven || !canvas.isHardwareAccelerated ||
      liftedCount > 0 || showsSeparators || swipe.isOpen || layoutTransition != null
    ) {
      contentStale = true
      dirtyChildren.clear()
      return false
    }
    val node = contentNode ?: RenderNode("ShadowListKitContent").also {
      it.setClipToBounds(false)
      contentNode = it
    }
    if (contentStale || !node.hasDisplayList() || contentChanged()) recordContent(node) else refreshDirtyChildren()
    val save = canvas.save()
    if (clipToPadding) {
      canvas.clipRect(
        scrollX + paddingLeft,
        scrollY + paddingTop,
        scrollX + width - paddingRight,
        scrollY + height - paddingBottom
      )
    }
    canvas.drawRenderNode(node)
    canvas.restoreToCount(save)
    return true
  }

  private fun contentChanged(): Boolean = (headerView?.visibility ?: -1) != contentHeaderVisibility ||
    (footerView?.visibility ?: -1) != contentFooterVisibility

  private fun recordContent(node: RenderNode) {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) return
    ++contentRecordCount
    contentStale = false
    dirtyChildren.clear()
    contentHeaderVisibility = headerView?.visibility ?: -1
    contentFooterVisibility = footerView?.visibility ?: -1
    /*
     * A child the recording canvas does not hold is left out (View.draw rejects it), and the cells
     * sit where the content puts them. The node spans the list and every child shown.
     */
    var left = scrollX
    var top = scrollY
    var right = scrollX + max(1, width)
    var bottom = scrollY + max(1, height)
    for (at in 0 until childCount) {
      val child = getChildAt(at)
      if (child.visibility != VISIBLE && child.animation == null) continue
      left = min(left, child.left)
      top = min(top, child.top)
      right = max(right, child.right)
      bottom = max(bottom, child.bottom)
    }
    node.setPosition(left, top, right, bottom)
    val content = node.beginRecording(right - left, bottom - top)
    try {
      content.translate(-left.toFloat(), -top.toFloat())
      content.enableZ()
      val time = drawingTime
      for (at in 0 until childCount) {
        val child = getChildAt(at)
        if (child.visibility == VISIBLE || child.animation != null) drawChild(content, child, time)
      }
      content.disableZ()
    } finally {
      node.endRecording()
    }
  }

  /*
   * A child that drew again since draws into its own display list, which the content node shows.
   * Drawing it anywhere does that. The list draws it into a node it drops.
   */
  private fun refreshDirtyChildren() {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q || dirtyChildren.isEmpty()) return
    val node = refreshNode ?: RenderNode("ShadowListKitRefresh").also { refreshNode = it }
    // The canvas holds the children it draws, which View.draw would otherwise reject unrecorded.
    var left = Int.MAX_VALUE
    var top = Int.MAX_VALUE
    var right = Int.MIN_VALUE
    var bottom = Int.MIN_VALUE
    for (child in dirtyChildren) {
      left = min(left, child.left)
      top = min(top, child.top)
      right = max(right, child.right)
      bottom = max(bottom, child.bottom)
    }
    val canvas = node.beginRecording(max(1, right - left), max(1, bottom - top))
    try {
      canvas.translate(-left.toFloat(), -top.toFloat())
      val time = drawingTime
      for (child in dirtyChildren) {
        if (child.parent === this && child.visibility == VISIBLE && child.isDirty) drawChild(canvas, child, time)
      }
    } finally {
      node.endRecording()
      node.discardDisplayList()
      dirtyChildren.clear()
    }
  }

  /*
   * A child or a view in it drew again, not a child that only moved. The content node draws it as
   * it is now.
   */
  override fun onDescendantInvalidated(child: View, target: View) {
    super.onDescendantInvalidated(child, target)
    if (contentNode != null && child.isDirty && child !in dirtyChildren) dirtyChildren.add(child)
  }

  override fun onViewAdded(child: View) {
    super.onViewAdded(child)
    contentStale = true
  }

  override fun onViewRemoved(child: View) {
    super.onViewRemoved(child)
    contentStale = true
  }

  /*
   * Draw a child above the others, after the ones lifted before it.
   */
  private fun lift(view: View?) {
    val position = view?.let { indexOfChild(it) } ?: -1
    if (position < 0) return
    for (at in 0 until liftedCount) if (lifted[at] == position) return
    lifted[liftedCount++] = position
  }

  override fun getChildDrawingOrder(childCount: Int, drawingPosition: Int): Int {
    if (liftedCount == 0) return drawingPosition
    val rest = childCount - liftedCount
    if (drawingPosition >= rest) return lifted[drawingPosition - rest]
    var position = drawingPosition
    for (at in 0 until liftedCount) if (liftedSorted[at] <= position) ++position
    return position
  }

  // endregion

  // region Separators

  /*
   * Each item's separator draws right after the item, which keeps a pinned header above the
   * separators of the rows under it.
   */
  override fun drawChild(canvas: Canvas, child: View, drawingTime: Long): Boolean {
    val more = super.drawChild(canvas, child, drawingTime)
    if (showsSeparators && child is ShadowListKitListCell && child.visibility == VISIBLE && child.index >= 0) {
      drawSeparator(canvas, child)
    }
    return more
  }

  private fun drawSeparator(canvas: Canvas, cell: ShadowListKitListCell) {
    val row = cell.row
    if (numberOfColumns > 1 || row < 0) return
    val follows = data.rowSeparators?.let { row < it.size && it[row] } ?: (row + 1 < keys.size)
    if (!follows || delegate?.showsSeparatorAfterItem(this, cell.index) == false) return
    val x = cell.left + cell.translationX
    val y = cell.top + cell.translationY
    // The line never runs backwards when the insets are wider than the cell.
    if (horizontal) {
      val length = max(0, cell.height - separatorInsetStartPx - separatorInsetEndPx)
      separatorRect.set(
        x + cell.width - separatorThicknessPx,
        y + separatorInsetStartPx,
        x + cell.width,
        y + separatorInsetStartPx + length
      )
    } else {
      val length = max(0, cell.width - separatorInsetStartPx - separatorInsetEndPx)
      separatorRect.set(
        x + separatorInsetStartPx,
        y + cell.height - separatorThicknessPx,
        x + separatorInsetStartPx + length,
        y + cell.height
      )
    }
    separatorPaint.alpha = (Color.alpha(separatorColor) * cell.alpha).roundToInt()
    canvas.drawRect(separatorRect, separatorPaint)
  }

  // endregion

  // region Events

  private fun dispatchReached() {
    if (reachedStart) {
      reachedStart = false
      delegate?.didReachStart(this)
    }
    if (reachedEnd) {
      reachedEnd = false
      delegate?.didReachEnd(this)
    }
    if (atEndChanged) {
      atEndChanged = false
      delegate?.didChangeAtEnd(this, atEnd)
    }
  }

  /*
   * The visible cell under a point in the list's own coordinates. A pinned header covers the
   * items under it, and so do a pinned header view and footer view.
   */
  internal fun cellAt(x: Float, y: Float): ShadowListKitListCell? {
    val contentX = x + scrollX
    val contentY = y + scrollY
    if (isUnderPinnedTemplate(contentX, contentY)) return null
    fun hit(cell: ShadowListKitListCell): Boolean = cell.visibility == VISIBLE && cell.row >= 0 &&
      contentX >= cell.left && contentX < cell.right && contentY >= cell.top && contentY < cell.bottom
    stickyPinning.stickyCell?.let { if (hit(it)) return it }
    for (cell in mounted.values) {
      if (hit(cell)) return cell
    }
    return null
  }

  /*
   * The visible item cell under a point, not a section header or footer.
   */
  internal fun itemCellAt(x: Float, y: Float): ShadowListKitListCell? = cellAt(x, y)?.takeIf { it.index >= 0 }

  /*
   * The visible item cell a touch at a point selects and highlights. A touch on a view of the cell
   * that takes clicks itself, like a button, belongs to that view.
   */
  internal fun selectableCellAt(x: Float, y: Float): ShadowListKitListCell? = itemCellAt(x, y)?.takeIf {
    !hasClickableAt(it, x + scrollX - it.left - it.translationX, y + scrollY - it.top - it.translationY)
  }

  private fun hasClickableAt(parent: ViewGroup, x: Float, y: Float): Boolean {
    for (at in parent.childCount - 1 downTo 0) {
      val child = parent.getChildAt(at)
      if (child.visibility != VISIBLE) continue
      val childX = x + parent.scrollX - child.left - child.translationX
      val childY = y + parent.scrollY - child.top - child.translationY
      if (childX < 0 || childY < 0 || childX >= child.width || childY >= child.height) continue
      if (child.isClickable && child.isEnabled) return true
      if (child is ViewGroup && hasClickableAt(child, childX, childY)) return true
    }
    return false
  }

  internal fun handleTap(x: Float, y: Float) {
    if (swipe.isOpen || swipe.closingTouch || hasHeldRow) return
    val cell = selectableCellAt(x, y) ?: return
    if (allowsSelection) selection.userSelected(cell)
  }

  /*
   * Show a row's context menu. Returns whether the delegate gave one.
   */
  internal fun showMenu(cell: ShadowListKitListCell): Boolean {
    val provider = delegate ?: return false
    if (!isCurrentActionCell(cell) || swipe.isOpen || swipe.closingTouch) return false
    val row = cell.row
    val index = cell.index
    val generation = cell.mountGeneration
    val key = keys.getOrNull(row)
    return itemContextMenu.show(cell, { provider.contextMenuForItem(this, index, it) }, {
      delegate === provider && isCurrentActionCell(cell) && cell.row == row && cell.index == index &&
        cell.mountGeneration == generation && keys.getOrNull(row) == key && !swipe.isOpen && !swipe.closingTouch
    })
  }

  internal fun isCurrentActionCell(cell: ShadowListKitListCell): Boolean =
    isAttachedToWindow && cell.parent === this && cell.isShown && cell.row >= 0 && cell.index >= 0 &&
      keys.getOrNull(cell.row)?.let { mounted[it] === cell } == true && itemForRow(cell.row) == cell.index

  /*
   * Tell the delegate of a hold on an item without a menu. Returns whether it took the long press.
   */
  internal fun longPressCell(cell: ShadowListKitListCell): Boolean {
    val delegate = delegate ?: return false
    if (cell.index < 0 || swipe.isOpen || swipe.closingTouch) return false
    if (!delegate.didLongPressItem(this, cell.index)) return false
    selection.cancelHighlight()
    return true
  }

  internal val hasMenus: Boolean get() = delegate != null

  // endregion

  // region Selection

  val selectedIndices: IntArray get() = selection.selectedIndices

  /*
   * Select an item without delegate calls.
   */
  fun selectItem(index: Int, animated: Boolean = false) = selection.selectItem(index, animated)

  fun deselectItem(index: Int, animated: Boolean = false) = selection.deselectItem(index, animated)

  // endregion

  // region Scroll events

  override fun dispatchTouchEvent(event: MotionEvent): Boolean {
    if (sectionIndex.handle(event)) return true
    // A hold that showed a menu or went to the delegate owns the rest of its touch. No row swipes with it.
    if (drag.holdTaken) return drag.handle(event)
    if (swipe.handle(event)) return true
    if (drag.handle(event)) return true
    gesture.observe(event)
    return super.dispatchTouchEvent(event)
  }

  /*
   * A drag took over the touch. Rows that saw its start get a cancel.
   */
  internal fun cancelChildTouches() {
    val now = SystemClock.uptimeMillis()
    val cancel = MotionEvent.obtain(now, now, MotionEvent.ACTION_CANCEL, 0f, 0f, 0)
    super.dispatchTouchEvent(cancel)
    cancel.recycle()
    parent?.requestDisallowInterceptTouchEvent(true)
  }

  /*
   * A swipe or a menu took over the touch. The scroll gesture, the hold and the highlight let go.
   */
  internal fun abandonScrollGesture() {
    gesture.abandon()
    drag.cancelPress()
    selection.cancelHighlight()
  }

  /*
   * A touch that closed an open row never reaches the rows. The list keeps it to scroll.
   */
  override fun onInterceptTouchEvent(event: MotionEvent): Boolean =
    (userScrolls && gesture.intercept(event)) || swipe.closingTouch

  /*
   * Without the reader's scrolling the list still takes a touch no row took, for its taps, swipe
   * actions and reordering, and scrolls nothing with it. A parent that pans intercepts the moves.
   */
  override fun onTouchEvent(event: MotionEvent): Boolean = if (userScrolls) gesture.touch(event) else true

  override fun computeScroll() = gesture.computeScroll()

  /*
   * A lift without settling, a fling or a snap, or an animated scroll ended. The core needs an
   * idle frame to let a held correction go, and an animated command lands on its row.
   */
  internal fun scrollingEnded() {
    core.land()
    invalidateFrame()
  }

  internal fun draggingEnded(willDecelerate: Boolean) {
    delegate?.didEndDragging(this, willDecelerate)
  }

  internal fun deceleratingEnded() {
    scrollingEnded()
    delegate?.didEndDecelerating(this)
  }

  internal fun scrollAnimationEnded() {
    scrollingEnded()
    delegate?.didEndScrollingAnimation(this)
  }

  internal fun gestureBegan() {
    core.cancelLanding()
    dropPendingAnchor()
  }

  /*
   * A finger started moving the list. The highlight goes and an open row closes.
   */
  internal fun scrollTrackingStarted() {
    recordInteraction()
    selection.cancelHighlight()
    drag.cancelPress()
    if (swipe.isOpen) swipe.close(true)
    delegate?.willBeginDragging(this)
  }

  /*
   * Where a fling that would stop at target rests instead.
   */
  internal fun snapTarget(target: Int): Int =
    if (snapToItem) core.nearestSnapOffset(target.toDouble()).roundToInt() else target

  /*
   * Whether a drag past the start pulls the refresh spinner.
   */
  internal val canPullToRefresh: Boolean get() = refreshEnabled && !refresh.refreshing && offset <= 0

  internal fun refreshReleased() {
    if (refresh.release()) delegate?.didBeginRefreshing(this)
  }

  override fun computeVerticalScrollRange(): Int =
    if (horizontal) height else max(contentAlong + paddingTop + paddingBottom, height)
  override fun computeVerticalScrollOffset(): Int = scrollY
  override fun computeVerticalScrollExtent(): Int = height
  override fun computeHorizontalScrollRange(): Int =
    if (horizontal) max(contentAlong + paddingLeft + paddingRight, width) else width
  override fun computeHorizontalScrollOffset(): Int = scrollX
  override fun computeHorizontalScrollExtent(): Int = width

  // endregion

  // region Edges

  override fun draw(canvas: Canvas) {
    super.draw(canvas)
    if (gesture.drawEdges(canvas)) postInvalidateOnAnimation()
  }

  // endregion

  // region Nested scrolling

  override fun setNestedScrollingEnabled(enabled: Boolean) {
    nested.isNestedScrollingEnabled = enabled
  }

  override fun isNestedScrollingEnabled(): Boolean = nested.isNestedScrollingEnabled
  override fun startNestedScroll(axes: Int): Boolean = nested.startNestedScroll(axes)
  override fun startNestedScroll(axes: Int, type: Int): Boolean = nested.startNestedScroll(axes, type)
  override fun stopNestedScroll() = nested.stopNestedScroll()
  override fun stopNestedScroll(type: Int) = nested.stopNestedScroll(type)
  override fun hasNestedScrollingParent(): Boolean = nested.hasNestedScrollingParent()
  override fun hasNestedScrollingParent(type: Int): Boolean = nested.hasNestedScrollingParent(type)

  override fun dispatchNestedScroll(
    dxConsumed: Int,
    dyConsumed: Int,
    dxUnconsumed: Int,
    dyUnconsumed: Int,
    offsetInWindow: IntArray?
  ): Boolean = nested.dispatchNestedScroll(dxConsumed, dyConsumed, dxUnconsumed, dyUnconsumed, offsetInWindow)

  override fun dispatchNestedScroll(
    dxConsumed: Int,
    dyConsumed: Int,
    dxUnconsumed: Int,
    dyUnconsumed: Int,
    offsetInWindow: IntArray?,
    type: Int
  ): Boolean = nested.dispatchNestedScroll(dxConsumed, dyConsumed, dxUnconsumed, dyUnconsumed, offsetInWindow, type)

  override fun dispatchNestedScroll(
    dxConsumed: Int,
    dyConsumed: Int,
    dxUnconsumed: Int,
    dyUnconsumed: Int,
    offsetInWindow: IntArray?,
    type: Int,
    consumed: IntArray
  ) = nested.dispatchNestedScroll(dxConsumed, dyConsumed, dxUnconsumed, dyUnconsumed, offsetInWindow, type, consumed)

  override fun dispatchNestedPreScroll(dx: Int, dy: Int, consumed: IntArray?, offsetInWindow: IntArray?): Boolean =
    nested.dispatchNestedPreScroll(dx, dy, consumed, offsetInWindow)

  override fun dispatchNestedPreScroll(
    dx: Int,
    dy: Int,
    consumed: IntArray?,
    offsetInWindow: IntArray?,
    type: Int
  ): Boolean = nested.dispatchNestedPreScroll(dx, dy, consumed, offsetInWindow, type)

  override fun dispatchNestedFling(velocityX: Float, velocityY: Float, consumed: Boolean): Boolean =
    nested.dispatchNestedFling(velocityX, velocityY, consumed)

  override fun dispatchNestedPreFling(velocityX: Float, velocityY: Float): Boolean =
    nested.dispatchNestedPreFling(velocityX, velocityY)

  // endregion

  // region Queries

  fun cellForItem(index: Int): ShadowListKitListCell? = mountedCell(rowForItem(index))?.takeIf {
    it.visibility == VISIBLE
  }

  val visibleCells: List<ShadowListKitListCell>
    get() {
      val low = offset + leadingPadding
      val high = low + windowAlong
      return mounted.values
        .filter {
          it.visibility == VISIBLE && it.index >= 0 &&
            (if (horizontal) it.right > low && it.left < high else it.bottom > low && it.top < high)
        }
        .sortedBy { it.row }
    }

  /*
   * Size of the content along the scroll axis, header and footer included, in pixels.
   */
  val contentSize: Int get() = contentAlong

  /*
   * The items overlapping the viewport, low to high, or null before the first layout. Section
   * header and footer rows do not count.
   */
  val visibleRange: IntRange?
    get() {
      // A list without a core has not laid out. Asking would create a peer only to answer null.
      val packed = liveCore?.visibleRange() ?: return null
      if (packed < 0) return null
      var low = -1
      var high = -1
      for (row in (packed shr 32).toInt()..(packed and 0xffffffffL).toInt()) {
        val item = itemForRow(row)
        if (item < 0) continue
        if (low < 0) low = item
        high = item
      }
      return if (low < 0) null else low..high
    }

  /*
   * The item's frame in content coordinates: from the start of the content, header included,
   * without the list's padding or scroll offset. Estimated when the item was not measured yet.
   */
  fun rectForItem(index: Int): RectF? = rowRectF(rowForItem(index))

  private fun rowRectF(row: Int): RectF? {
    if (row < 0) return null
    val out = DoubleArray(4)
    if (!core.rowRect(row, out)) return null
    val left = out[0].toFloat()
    val top = out[1].toFloat()
    return RectF(left, top, left + out[2].toFloat(), top + out[3].toFloat())
  }

  // endregion

  // region Saved position

  /*
   * The item at the viewport start by key and how far the viewport is into it, or null before
   * the first layout.
   */
  val anchorState: ShadowListKitAnchorState?
    get() {
      val current = coreOrNull ?: return pendingAnchor
      val out = DoubleArray(1)
      val key = current.anchorState(exactOffset, out) ?: return pendingAnchor
      return ShadowListKitAnchorState(key, out[0].toFloat())
    }

  /*
   * Land the saved item the same distance in again, now or once a reload brings its key.
   */
  fun restoreAnchorState(state: ShadowListKitAnchorState) {
    pendingAnchor = state
    restorePendingAnchor()
  }

  /*
   * Land the saved row once the data has it. Until then the position waits, and the user
   * scrolling or a scroll command drops it, see dropPendingAnchor.
   */
  private fun restorePendingAnchor() {
    val state = pendingAnchor ?: return
    if (keys.isEmpty() || !core.restoreAnchorState(state.key, state.offset.toDouble())) return
    pendingAnchor = null
    stopScrolling()
    runCommandNow()
  }

  /*
   * Forget a saved position still waiting for its key. The user or a command moved the list
   * since, and a later reload must not pull the viewport back to it.
   */
  private fun dropPendingAnchor() {
    pendingAnchor = null
  }

  override fun onSaveInstanceState(): Parcelable? {
    val superState = super.onSaveInstanceState()
    val anchor = anchorState ?: return superState
    return Bundle().apply {
      putParcelable(STATE_SUPER, superState)
      putParcelable(STATE_ANCHOR, anchor)
    }
  }

  @Suppress("DEPRECATION")
  override fun onRestoreInstanceState(state: Parcelable?) {
    if (state !is Bundle) {
      super.onRestoreInstanceState(state)
      return
    }
    state.classLoader = ShadowListKitAnchorState::class.java.classLoader
    super.onRestoreInstanceState(state.getParcelable(STATE_SUPER))
    state.getParcelable<ShadowListKitAnchorState>(STATE_ANCHOR)?.let(::restoreAnchorState)
  }

  // endregion

  // region Accessibility

  override fun getAccessibilityClassName(): CharSequence = accessibility.className

  override fun onInitializeAccessibilityNodeInfo(info: AccessibilityNodeInfo) {
    super.onInitializeAccessibilityNodeInfo(info)
    accessibility.initializeNodeInfo(info)
  }

  override fun onInitializeAccessibilityEvent(event: AccessibilityEvent) {
    super.onInitializeAccessibilityEvent(event)
    accessibility.initializeEvent(event)
  }

  override fun performAccessibilityAction(action: Int, arguments: Bundle?): Boolean =
    accessibility.performAction(action, arguments) ?: super.performAccessibilityAction(action, arguments)

  // endregion

  // region Scroll commands

  /*
   * Bring an item into view. viewPosition is where it rests in the viewport, from 0 at the start
   * to 1 at the end. The core keeps correcting until the item lands, even across estimates.
   */
  fun scrollToItem(index: Int, viewPosition: Double = 0.0, animated: Boolean = false) {
    val row = rowForItem(index)
    if (row >= 0) scrollToRow(row, viewPosition, animated)
  }

  private fun scrollToRow(row: Int, viewPosition: Double, animated: Boolean) {
    if (row !in keys.indices) return
    dropPendingAnchor()
    val target = if (animated &&
      !scrollDriven
    ) {
      core.animatedTargetOffset(row, viewPosition, windowAlong.toDouble(), maxOffset.toDouble())
    } else {
      Double.NaN
    }
    if (!target.isNaN()) {
      // Animate to the estimate, then let the core land exactly when the animation ends.
      animateCommand(target.roundToInt(), ShadowListKitCore.LANDING_ROW, row, viewPosition)
      return
    }
    stopScrolling()
    core.scrollToRow(row, viewPosition)
    runCommandNow()
  }

  fun scrollToStart(animated: Boolean = false) {
    dropPendingAnchor()
    if (animated && !scrollDriven) {
      // The header shows at the very start, which landing on row 0 would scroll past.
      animateCommand(0, ShadowListKitCore.LANDING_START)
      return
    }
    stopScrolling()
    core.scrollToStart()
    runCommandNow()
  }

  fun scrollToEnd(animated: Boolean = false) {
    dropPendingAnchor()
    if (animated && !scrollDriven) {
      animateCommand(maxOffset, ShadowListKitCore.LANDING_END)
      return
    }
    stopScrolling()
    core.scrollToEnd()
    runCommandNow()
  }

  /*
   * Move the offset by delta pixels, fractions included, and lay out now. scrollTo holds the
   * offset inside the content size first, which counts estimates for rows not measured yet. Here
   * the layout pass measures the rows at the new offset and then holds it inside the content
   * they make. For a view that moves the list itself, like one that keeps a window of rows and
   * corrects the offset after it moves the window.
   */
  fun adjustOffsetBy(delta: Double) {
    if (delta == 0.0) return
    val target = exactOffset + delta
    val whole = target.roundToInt()
    /*
     * A driven list that stays inside the content, with nothing waiting, lays out once: that pass
     * runs the core only when the offset left the core's band. A new whole pixel lays out through
     * onScrollChanged.
     */
    val onePass = scrollDriven && !needsFrame && isLaidOut && !isLayoutRequested && whole in 0..maxOffset
    offsetFraction = target - whole
    if (whole != offset) {
      writeOffset(whole)
    } else if (onePass) {
      layoutPass()
    }
    if (!onePass) runCommandNow()
  }

  fun closeSwipeActions(animated: Boolean = true) = swipe.close(animated)

  private fun animateCommand(target: Int, landing: Int, index: Int = 0, viewPosition: Double = 0.0) {
    core.setLanding(landing, index, viewPosition)
    gesture.animateTo(target) {
      when (landing) {
        ShadowListKitCore.LANDING_START -> 0

        ShadowListKitCore.LANDING_END -> maxOffset

        else -> {
          val current = core.animatedTargetOffset(index, viewPosition, windowAlong.toDouble(), maxOffset.toDouble())
          if (current.isNaN()) target else current.roundToInt()
        }
      }
    }
  }

  /*
   * Stop momentum and any animated command still on its way. Otherwise they keep writing
   * the offset over a command that runs now.
   */
  private fun stopScrolling() {
    dropPendingAnchor()
    gesture.stop()
    core.cancelLanding()
  }

  internal fun runCommandNow() {
    needsFrame = true
    if (inLayoutPass) {
      layoutPassRequested = true
      return
    }
    if (isLaidOut && !isLayoutRequested) layoutPass() else requestLayout()
  }

  /* Apply a committed batch to the current bounds before returning to its caller. */
  internal fun layoutBatch(action: () -> Unit) {
    needsFrame = true
    if (isLaidOut && !inLayoutPass) {
      layoutPass()
      action()
    } else {
      runCommandNow()
      afterLayout(action)
    }
  }

  /*
   * Run action after the layout pass a request is waiting for, or now when none waits.
   */
  internal fun afterLayout(action: () -> Unit) {
    if (!isLayoutRequested && !inLayoutPass) {
      action()
      return
    }
    viewTreeObserver.addOnGlobalLayoutListener(object : android.view.ViewTreeObserver.OnGlobalLayoutListener {
      override fun onGlobalLayout() {
        viewTreeObserver.removeOnGlobalLayoutListener(this)
        action()
      }
    })
  }

  // endregion

  // region Drag

  /*
   * A hold on any row lifts it, the one swiped open too. The open row closes.
   */
  internal fun beginDragAt(x: Float, y: Float): Boolean = reorderEnabled && !editingState && drag.begin(x, y)

  internal val hasHeldRow: Boolean get() = drag.hasHeldRow
  internal val heldCell: ShadowListKitListCell? get() = drag.heldCell

  /*
   * The held row was dropped. Move it in the data and keep it where it was let go. Returns
   * whether an item moved. In a list with sections it stays in its section.
   */
  internal fun commitMove(fromRow: Int, toRow: Int): Boolean {
    val from = itemForRow(fromRow)
    val to = if (isSectioned) core.itemForDrop(fromRow, toRow) else toRow
    if (from < 0 || to < 0 || from == to) return false
    val currentDelegate = delegate ?: return false
    val key = dataSource?.keyForItem(this, from) ?: return false
    // The drop animates the rows itself, a change the delegate applies while it moves the item too.
    val animates = animatesChanges
    animatesChanges = false
    core.setDropHint(ShadowListKitCore.DROP_MOVED, key)
    try {
      currentDelegate.moveItem(this, from, to)
      reloadData()
      animatesChanges = animates
      layoutPass()
      return true
    } finally {
      core.setDropHint(ShadowListKitCore.DROP_NONE, "")
      animatesChanges = animates
    }
  }

  // endregion

  private companion object {
    const val STATE_SUPER = "ShadowListKitListView.super"
    const val STATE_ANCHOR = "ShadowListKitListView.anchor"

    // How far inside each end the mount band stays, where rounding cannot tell it from the edge.
    const val MOUNT_BAND_EDGE = 1e-6

    // How far past the padding a driven list mounts on the side its offset moves to, in viewport sizes.
    const val DRIVEN_MOUNT_AHEAD = 0.2
  }
}

/*
 * The cell of a section header or footer the data source gives only a title for.
 */
internal class ShadowListKitSectionTitleCell(context: Context, identifier: String) :
  ShadowListKitListCell(context, identifier) {
  companion object {
    const val HEADER = "ShadowListKitSectionHeader"
    const val FOOTER = "ShadowListKitSectionFooter"
    private const val INSET_HORIZONTAL_DP = 16
    private const val INSET_VERTICAL_DP = 6
    private const val MIN_HEIGHT_DP = 28
  }

  private val label = TextView(context)

  var title: CharSequence
    get() = label.text
    set(value) {
      label.text = value
    }

  init {
    val density = resources.displayMetrics.density
    val night = (resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES
    val footer = identifier == FOOTER
    label.setTextColor(if (night) 0xFF98989F.toInt() else 0xFF6D6D72.toInt())
    label.textSize = if (footer) 13f else 15f
    if (!footer) label.setTypeface(label.typeface, Typeface.BOLD)
    val horizontalInset = (INSET_HORIZONTAL_DP * density).roundToInt()
    val verticalInset = (INSET_VERTICAL_DP * density).roundToInt()
    label.setPadding(horizontalInset, verticalInset, horizontalInset, verticalInset)
    label.minHeight = (MIN_HEIGHT_DP * density).roundToInt()
    label.gravity = Gravity.CENTER_VERTICAL
    if (!footer) setBackgroundColor(if (night) 0xFF1C1C1E.toInt() else 0xFFF2F2F7.toInt())
    addView(label, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
  }
}
