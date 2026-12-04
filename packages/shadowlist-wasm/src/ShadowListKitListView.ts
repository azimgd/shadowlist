import { ShadowListKitAnchorState } from './ShadowListKitAnchorState.js';
import {
  ShadowListKitCore,
  awaitShadowListKitLoaded,
  forgetShadowListKitLoaded,
  isShadowListKitLoaded,
  loadShadowListKit,
  requireKey,
} from './ShadowListKitCore.js';
import { ShadowListKitListCell } from './ShadowListKitListCell.js';
import type { ShadowListKitListChanges } from './ShadowListKitListChanges.js';
import { ShadowListKitListData } from './ShadowListKitListData.js';
import { ShadowListKitScrollGesture } from './ShadowListKitScrollGesture.js';
import {
  ShadowListKitSnapAlignment,
  snapAlignmentOrdinal,
} from './ShadowListKitSnapAlignment.js';
import { ShadowListKitStickyPinning } from './ShadowListKitStickyPinning.js';

/*
 * A measured size in whole CSS pixels, like the native kits' sizes. Row edges, the content size
 * and the offset then stay whole and the browser never snaps one of them on its own.
 */
function wholePixels(size: number): number {
  return Math.ceil(size - 0.01);
}

/*
 * The view's border box size along one axis as layout has it, before any transform. A bounding
 * client rect is in screen pixels: under a scaled ancestor, like a dialog that opens with a
 * scale, it would give a row a size its content does not fit. A view without a box has no size.
 */
function layoutSize(view: HTMLElement, horizontal: boolean): number {
  const style = getComputedStyle(view);
  let size = parseFloat(horizontal ? style.width : style.height);
  if (style.boxSizing !== 'border-box') {
    size += horizontal
      ? parseFloat(style.paddingLeft) +
        parseFloat(style.paddingRight) +
        parseFloat(style.borderLeftWidth) +
        parseFloat(style.borderRightWidth)
      : parseFloat(style.paddingTop) +
        parseFloat(style.paddingBottom) +
        parseFloat(style.borderTopWidth) +
        parseFloat(style.borderBottomWidth);
  }
  return Number.isFinite(size) ? size : 0;
}

/*
 * A record no mount plan matches: the mount pass after it runs.
 */
function emptyMountRecord(): Float64Array {
  const record = new Float64Array(ShadowListKitCore.MOUNT_SLOTS);
  record[ShadowListKitCore.MOUNT_LOW] = -1;
  record[ShadowListKitCore.MOUNT_HIGH] = -1;
  record[ShadowListKitCore.MOUNT_STICKY] = -1;
  record[ShadowListKitCore.MOUNT_GEOMETRY] = -1;
  record[ShadowListKitCore.MOUNT_BAND_LOW] = 1;
  return record;
}

/*
 * What the list shows. keyForItem is a stable identity for the item. Sizes, cells and the
 * scroll position follow keys across reloadData. A prepend or an insert above keeps what is on
 * screen in place. An item whose content changed under the same key needs reloadItems.
 *
 * sizeForItem gives sizes without cells, like from a layout computed ahead. Otherwise every item
 * is measured once through its cell. reconfigureCell updates a shown cell for a payload given to
 * reloadItems and returns true, or false to have the item reloaded in full instead.
 * contentVersionForItem changes with an item's content, like a revision or a hash. applyChanges
 * reloads the items whose value changed.
 */
export interface ShadowListKitListViewDataSource {
  numberOfItems(listView: ShadowListKitListView): number;
  keyForItem(listView: ShadowListKitListView, index: number): string;
  cellForItem(
    listView: ShadowListKitListView,
    index: number
  ): ShadowListKitListCell;
  sizeForItem?(
    listView: ShadowListKitListView,
    index: number,
    crossSize: number
  ): number;
  reconfigureCell?(
    listView: ShadowListKitListView,
    cell: ShadowListKitListCell,
    index: number,
    payload: unknown
  ): boolean;
  contentVersionForItem?(
    listView: ShadowListKitListView,
    index: number
  ): number | string;
}

/*
 * Hears what the list does. The scroll events are the native kits' (listViewDidScroll: on the
 * Apple lists, didScroll on Android): didScroll follows every change of the offset.
 * willBeginDragging and didEndDragging follow a finger or the scrollbar moving the list, and
 * willDecelerate says the list goes on moving after. didEndDecelerating follows the list coming to
 * rest, on an item edge when snapToItem is set. didEndScrollingAnimation follows an animated scroll
 * command. didReachStart and didReachEnd fire when the scroll position came within
 * startReachedThreshold or endReachedThreshold of an edge. didChangeAtEnd fires when an inverted
 * list left its end or is back at it, see atEnd. Show a jump to the newest item while atEnd is
 * false.
 */
export interface ShadowListKitListViewDelegate {
  willDisplayCell?(
    listView: ShadowListKitListView,
    cell: ShadowListKitListCell,
    index: number
  ): void;
  didEndDisplayingCell?(
    listView: ShadowListKitListView,
    cell: ShadowListKitListCell,
    index: number
  ): void;
  didScroll?(listView: ShadowListKitListView): void;
  willBeginDragging?(listView: ShadowListKitListView): void;
  didEndDragging?(
    listView: ShadowListKitListView,
    willDecelerate: boolean
  ): void;
  didEndDecelerating?(listView: ShadowListKitListView): void;
  didEndScrollingAnimation?(listView: ShadowListKitListView): void;
  didReachStart?(listView: ShadowListKitListView): void;
  didReachEnd?(listView: ShadowListKitListView): void;
  didChangeAtEnd?(listView: ShadowListKitListView, atEnd: boolean): void;
}

/*
 * Hears which items the list will soon show, to load what their cells need ahead. Prefetched
 * items are the ones in the core's measured range, an overscan past the viewport, outside the
 * mounted ones. The layout pass that brings an item into the range measures the items it will
 * show first, then prefetches the rest before it measures them. Without sizeForItem that is
 * before cellForItem makes their cells. A prefetched item that leaves the measured range before
 * it shows is cancelled.
 */
export interface ShadowListKitListViewPrefetchDataSource {
  prefetchItems(listView: ShadowListKitListView, indices: number[]): void;
  cancelPrefetchingForItems?(
    listView: ShadowListKitListView,
    indices: number[]
  ): void;
}

/*
 * A virtualized list on the shadowlist core, as the custom element <shadowlist-kit-list-view>.
 * Items are placed by the core, which keeps the visible content still while items are measured,
 * inserted or deleted. Measurement, offset corrections and mounting all happen in one layout
 * pass before the browser paints. A scroll frame that stays inside the core's offset band does
 * no core work at all. Sizes are in CSS pixels, which are the native kits' points at zoom 1. The
 * element needs a size from its styles.
 */
export class ShadowListKitListView extends HTMLElement {
  static readonly TAG_NAME = 'shadowlist-kit-list-view';

  dataSource: ShadowListKitListViewDataSource | null = null;
  delegate: ShadowListKitListViewDelegate | null = null;
  prefetchDataSource: ShadowListKitListViewPrefetchDataSource | null = null;

  private readonly properties = {
    inverted: false,
    followAppends: false,
    horizontal: false,
    numberOfColumns: 1,
    estimatedItemSize: 120,
    overscan: 1,
    mountOverscan: 0.5,
    startReachedThreshold: 1,
    endReachedThreshold: 1,
    snapToItem: false,
    snapAlignment:
      ShadowListKitSnapAlignment.START as ShadowListKitSnapAlignment,
    stickyIndices: [] as number[],
    headerView: null as HTMLElement | null,
    footerView: null as HTMLElement | null,
    stickyHeader: false,
    stickyFooter: false,
    emptyView: null as HTMLElement | null,
    nonAnchorKeys: new Set<string>() as ReadonlySet<string>,
    contentCrossSize: 0,
  };

  /*
   * Created on first use and destroyed when the list disconnects. A list connected again gets a
   * new core with the same settings and keys. Rows are measured again. A list that never
   * connects leaves its core to the core's reclaimer, which frees the peer once the list is
   * collected.
   */
  private coreOrNull: ShadowListKitCore | null = null;

  private readonly gesture = new ShadowListKitScrollGesture(this);
  private readonly stickyPinning = new ShadowListKitStickyPinning(this);
  private readonly data = new ShadowListKitListData(this);

  /*
   * The element the rows are placed in. Its size along the scroll axis is the content size.
   */
  private readonly content = document.createElement('div');

  /*
   * Mounted cells by key. A cell follows its key across inserts above it.
   */
  readonly mounted = new Map<string, ShadowListKitListCell>();
  private mountGeneration = 0;

  /*
   * What the last mount pass covered, with the band and the inputs of the last mount plan, see
   * ShadowListKitCore.MOUNT_*: the core's shouldSkipMount skips a pass while it holds. mountNext
   * is the record of the plan being made.
   */
  private mountRecord: Float64Array = emptyMountRecord();
  private mountNext: Float64Array = emptyMountRecord();
  private structureVersion = 0;

  /*
   * The offset of the last mount pass. The step since then sets how far ahead rows mount.
   */
  private mountedOffset = 0;

  private readonly cellFactories = new Map<
    string,
    () => ShadowListKitListCell
  >();
  private readonly reusePool = new Map<string, ShadowListKitListCell[]>();

  /*
   * The rows the core keeps measured and their frames, four values each.
   */
  private measuredLow = -1;
  private measuredHigh = -1;
  private measuredFrames = new Float64Array(256);
  private measuredGeometry = -1;
  private readonly scratchFrame = new Float64Array(4);

  /*
   * The geometry version of the core's last pass. Sticky pinning copies its frames again when
   * it changes.
   */
  frameGeometry = 0;

  /*
   * The band of offsets where the core has nothing to do.
   */
  private bandLow = 1;
  private bandHigh = 0;
  private needsFrame = true;

  /*
   * Geometry the core last ran with.
   */
  private windowAlong = 0;
  private windowCross = 0;
  private headerSize = 0;
  private footerSize = 0;
  private emptySize = 0;

  /*
   * Where the rows end and the footer starts along the axis, from the core's last pass.
   */
  private footerStart = 0;
  private templatesChanged = true;
  private contentAlong = 0;

  /*
   * Whether the core's last pass said the list has no rows, which shows the empty view.
   */
  private showsEmpty = false;

  /*
   * The pinning of the header and the footer, see ShadowListKitCore.STICKY_*, and where the span
   * of a pinned footer ends. The content element reaches at least there. templatesStale says the
   * header, the footer or the empty view has to be placed again.
   */
  private readonly stickySlots = new Float64Array(
    ShadowListKitCore.STICKY_SLOTS
  );
  private pinnedFooterEnd = 0;
  private templatesStale = true;

  /*
   * The last offset seen, to tell the reader's scrolling from our own writes.
   */
  private previousOffset = 0;
  private userScrolled = false;

  private inLayoutPass = false;
  private frameScheduled = false;
  private reachedStart = false;
  private reachedEnd = false;
  private atEndState = true;
  private atEndChanged = false;

  private pendingAnchor: ShadowListKitAnchorState | null = null;

  /*
   * The row a cross size change holds at the viewport start. share is how far into the row the
   * viewport starts, as a part of the row's size: a row that wraps to another size keeps the
   * same part of it at the viewport start. lead is the distance of a viewport that starts above
   * the row. landed is the offset the list came to rest at. While the list is still there, the
   * next cross size change holds the same place, which brings a list resized and resized back
   * to where it was.
   */
  private resizeAnchor: {
    key: string;
    lead: number;
    share: number;
    landed: number;
  } | null = null;
  private resizeAnchorAim: number | null = null;

  /*
   * Sees the list's own size and the header, footer and empty view sizes change.
   */
  private readonly resizeObserver = new ResizeObserver((entries) => {
    for (const entry of entries) {
      if (entry.target !== this) this.templatesChanged = true;
    }
    this.invalidateFrame();
  });

  constructor() {
    super();
    const style = this.content.style;
    style.position = 'relative';
    style.overflow = 'clip';
  }

  connectedCallback(): void {
    const style = this.style;
    if (!style.display) style.display = 'block';
    style.position = 'relative';
    style.overflowAnchor = 'none';
    this.applyAxisStyles();
    if (!this.getAttribute('role')) this.setAttribute('role', 'list');
    if (this.content.parentNode !== this) this.prepend(this.content);
    this.addEventListener('scroll', this.onScroll, { passive: true });
    this.gesture.attach();
    this.resizeObserver.observe(this);
    for (const view of [this.headerView, this.footerView, this.emptyView]) {
      if (view) this.resizeObserver.observe(view);
    }
    if (!isShadowListKitLoaded()) {
      /*
       * A failed load reaches the page's error handlers. The list lays out once the module is
       * there, from this load or from one the page makes after it.
       */
      awaitShadowListKitLoaded(this.onLoaded);
      loadShadowListKit().catch(reportError);
      return;
    }
    this.restorePendingAnchor();
    this.invalidateFrame();
  }

  /*
   * The module loaded while the list was connected. A saved position that waited for it lands.
   */
  private onLoaded = (): void => {
    if (!this.isConnected) return;
    this.restorePendingAnchor();
    this.invalidateFrame();
  };

  disconnectedCallback(): void {
    forgetShadowListKitLoaded(this.onLoaded);
    this.removeEventListener('scroll', this.onScroll);
    this.gesture.detach();
    this.resizeObserver.disconnect();
    /*
     * The browser drops the scroll position of a removed element. A list moved in the page
     * lands on the same row when it connects again.
     */
    const anchor = this.coreOrNull?.anchorState(this.previousOffset);
    if (anchor && !this.pendingAnchor) {
      this.pendingAnchor = new ShadowListKitAnchorState(
        anchor.key,
        anchor.offset
      );
    }
    // A callback of a layout pass removed the list. The pass still runs on the core and frees it.
    if (!this.inLayoutPass) this.destroyCore();
  }

  // region Axis

  /*
   * The scroll offset along the axis, in CSS pixels.
   */
  get offset(): number {
    return this.horizontal ? this.scrollLeft : this.scrollTop;
  }

  private get maxOffset(): number {
    return Math.max(0, this.contentAlong - this.windowAlong);
  }

  /*
   * Move to an offset the list asked for itself.
   */
  private writeOffset(target: number): void {
    const value = Math.round(target);
    this.previousOffset = value;
    if (this.horizontal) this.scrollLeft = value;
    else this.scrollTop = value;
  }

  /*
   * Something other than the list moved it since the list last wrote or saw the offset.
   */
  get movedElsewhere(): boolean {
    return (
      Math.abs(this.offset - this.previousOffset) >=
      ShadowListKitCore.OFFSET_MOVED_THRESHOLD
    );
  }

  /*
   * One step of an animated scroll, laid out right away. Only the scroll gesture calls it.
   */
  scrollStep(value: number): void {
    this.writeOffset(Math.min(Math.max(value, 0), this.maxOffset));
    this.layoutPass();
  }

  /*
   * Whether the browser just moved the list back to the end of its content because the viewport
   * grew along the axis. The reader did not scroll: a list resting at its end is still there.
   */
  private get clampedByResize(): boolean {
    const along = this.horizontal ? this.clientWidth : this.clientHeight;
    if (this.windowAlong <= 0 || along <= this.windowAlong) return false;
    const content = this.horizontal ? this.scrollWidth : this.scrollHeight;
    const offset = this.offset;
    return offset < this.previousOffset && offset >= content - along - 1;
  }

  private scrollPhase(): number {
    if (this.gesture.isTracking) return ShadowListKitCore.PHASE_DRAGGING;
    if (this.gesture.isSettling) return ShadowListKitCore.PHASE_SETTLING;
    return ShadowListKitCore.PHASE_IDLE;
  }

  /*
   * The scroll axis scrolls, and the cross axis too when contentCrossSize is set. The scrollbar
   * gutter stays, which keeps the cross size from changing when the scrollbar shows. The content
   * keeps its size along the axis. A list connected again would otherwise lose its scroll range,
   * and a horizontal list its scrollbar and with it the cross size.
   */
  private applyAxisStyles(): void {
    const style = this.style;
    const crossScrolls = this.contentCrossSize > 0;
    style.overflowX = this.horizontal || crossScrolls ? 'auto' : 'hidden';
    style.overflowY = !this.horizontal || crossScrolls ? 'auto' : 'hidden';
    style.scrollbarGutter = 'stable';
    const size = Math.max(this.contentAlong, this.pinnedFooterEnd);
    const along = size > 0 ? `${size}px` : '';
    const cross = crossScrolls ? `${this.contentCrossSize}px` : '100%';
    this.content.style.width = this.horizontal ? along : cross;
    this.content.style.height = this.horizontal ? cross : along;
    this.templatesStale = true;
  }

  /*
   * The scroll offset across the axis, in CSS pixels. Zero unless contentCrossSize is set.
   */
  get crossOffset(): number {
    return this.horizontal ? this.scrollTop : this.scrollLeft;
  }

  // endregion

  // region Properties

  /*
   * A chat style list that opens at its end and keeps the end in view while the reader is
   * there. Items stay in data order, oldest first.
   */
  get inverted(): boolean {
    return this.properties.inverted;
  }
  set inverted(value: boolean) {
    this.properties.inverted = value;
    this.sendSettings();
  }

  /*
   * With inverted, items appended while the reader rests at the end scroll into view, like an
   * assistant reply. Off by default, which keeps the visible items in place.
   */
  get followAppends(): boolean {
    return this.properties.followAppends;
  }
  set followAppends(value: boolean) {
    this.properties.followAppends = value;
    this.sendSettings();
  }

  get horizontal(): boolean {
    return this.properties.horizontal;
  }
  set horizontal(value: boolean) {
    this.properties.horizontal = value;
    this.applyAxisStyles();
    this.sendSettings();
  }

  /*
   * Columns of a grid. Item i goes into column i % numberOfColumns and each column stacks its
   * own items.
   */
  get numberOfColumns(): number {
    return this.properties.numberOfColumns;
  }
  set numberOfColumns(value: number) {
    this.properties.numberOfColumns = Math.max(1, Math.floor(value));
    this.sendSettings();
  }

  /*
   * Size along the scroll axis assumed for items not measured yet, in CSS pixels.
   */
  get estimatedItemSize(): number {
    return this.properties.estimatedItemSize;
  }
  set estimatedItemSize(value: number) {
    this.properties.estimatedItemSize = value;
    this.sendSettings();
  }

  /*
   * How far past the viewport items are measured, in viewport sizes. Default 1.
   */
  get overscan(): number {
    return this.properties.overscan;
  }
  set overscan(value: number) {
    this.properties.overscan = value;
    this.sendSettings();
  }

  /*
   * How far past the viewport cells are mounted, in viewport sizes. Default 0.5.
   */
  get mountOverscan(): number {
    return this.properties.mountOverscan;
  }
  set mountOverscan(value: number) {
    this.properties.mountOverscan = value;
    this.invalidateFrame();
  }

  /*
   * Distances to an edge, in viewport sizes, that fire the reached callbacks. Default 1.
   */
  get startReachedThreshold(): number {
    return this.properties.startReachedThreshold;
  }
  set startReachedThreshold(value: number) {
    this.properties.startReachedThreshold = value;
    this.sendSettings();
  }

  get endReachedThreshold(): number {
    return this.properties.endReachedThreshold;
  }
  set endReachedThreshold(value: number) {
    this.properties.endReachedThreshold = value;
    this.sendSettings();
  }

  /*
   * Rest the scroll position on an item edge, the one snapAlignment names.
   */
  get snapToItem(): boolean {
    return this.properties.snapToItem;
  }
  set snapToItem(value: boolean) {
    this.properties.snapToItem = value;
    this.sendSettings();
  }

  get snapAlignment(): ShadowListKitSnapAlignment {
    return this.properties.snapAlignment;
  }
  set snapAlignment(value: ShadowListKitSnapAlignment) {
    this.properties.snapAlignment = value;
    this.sendSettings();
  }

  /*
   * Items that stick to the top of the viewport once scrolled past.
   */
  get stickyIndices(): ReadonlyArray<number> {
    return this.properties.stickyIndices;
  }
  set stickyIndices(value: ReadonlyArray<number>) {
    this.properties.stickyIndices = [...value].sort((a, b) => a - b);
    this.updateStickyRows();
    this.invalidateFrame();
  }

  /*
   * The content's size across the scroll axis, in CSS pixels, or 0 for the list's own. A list
   * whose rows are wider than it, like a grid's, scrolls across too: the rows are laid out at this
   * size, and the browser scrolls both axes. didScroll fires for either.
   */
  get contentCrossSize(): number {
    return this.properties.contentCrossSize;
  }
  set contentCrossSize(value: number) {
    const size = Number.isFinite(value) && value > 0 ? Math.round(value) : 0;
    if (this.properties.contentCrossSize === size) return;
    this.properties.contentCrossSize = size;
    this.applyAxisStyles();
    this.invalidateFrame();
  }

  /*
   * Elements before the first item and after the last. Their size along the scroll axis is
   * their natural size at the list's cross size, followed as it changes.
   */
  get headerView(): HTMLElement | null {
    return this.properties.headerView;
  }
  set headerView(value: HTMLElement | null) {
    this.replaceTemplate(this.properties.headerView, value);
    this.properties.headerView = value;
  }

  get footerView(): HTMLElement | null {
    return this.properties.footerView;
  }
  set footerView(value: HTMLElement | null) {
    this.replaceTemplate(this.properties.footerView, value);
    this.properties.footerView = value;
  }

  /*
   * Pin headerView to the start of the viewport and footerView to its end, over the items. The
   * footer's place pushes a pinned header off at the end of the content, and a pinned footer
   * never rides up over the header's place.
   */
  get stickyHeader(): boolean {
    return this.properties.stickyHeader;
  }
  set stickyHeader(value: boolean) {
    this.properties.stickyHeader = value;
    this.templatesStale = true;
    this.invalidateFrame();
  }

  get stickyFooter(): boolean {
    return this.properties.stickyFooter;
  }
  set stickyFooter(value: boolean) {
    this.properties.stickyFooter = value;
    this.templatesStale = true;
    this.invalidateFrame();
  }

  /*
   * An element shown while the list has no items. It sits right after headerView at its own
   * size, measured like the header's, and footerView follows it. It stays hidden until a layout
   * pass says the list has no rows.
   */
  get emptyView(): HTMLElement | null {
    return this.properties.emptyView;
  }
  set emptyView(value: HTMLElement | null) {
    if (value) value.style.visibility = 'hidden';
    this.replaceTemplate(this.properties.emptyView, value);
    this.properties.emptyView = value;
  }

  /*
   * Keys of items the list never holds the visible content in place by, like a typing indicator
   * or an item that streams in. The nearest other item holds it instead.
   */
  get nonAnchorKeys(): ReadonlySet<string> {
    return this.properties.nonAnchorKeys;
  }
  set nonAnchorKeys(value: ReadonlySet<string>) {
    const keys = new Set(value);
    for (const key of keys) requireKey(key);
    this.properties.nonAnchorKeys = keys;
    this.coreOrNull?.setNonAnchorKeys([...this.properties.nonAnchorKeys]);
    this.invalidateFrame();
  }

  /*
   * Whether an inverted list is at its end. It leaves the end when the reader scrolls away from
   * it or a scroll command lands away from it, and is back when either brings it there. Items
   * appended while it rests there do not leave it. The delegate hears didChangeAtEnd. A list that
   * is not inverted is always at its end.
   */
  get atEnd(): boolean {
    return this.atEndState;
  }

  get core(): ShadowListKitCore {
    return this.coreOrNull ?? this.createCore();
  }

  /*
   * The core when it exists, for work that has nothing to do without one.
   */
  get liveCore(): ShadowListKitCore | null {
    return this.coreOrNull;
  }

  private sendSettings(): void {
    if (this.coreOrNull) this.applySettings(this.coreOrNull);
    this.invalidateFrame();
  }

  private applySettings(target: ShadowListKitCore): void {
    const properties = this.properties;
    target.setSettings(
      properties.estimatedItemSize,
      properties.overscan,
      properties.startReachedThreshold,
      properties.endReachedThreshold,
      properties.numberOfColumns,
      properties.inverted,
      properties.followAppends,
      properties.horizontal,
      properties.snapToItem,
      snapAlignmentOrdinal(properties.snapAlignment)
    );
  }

  /*
   * A new core with this list's settings, sticky rows, non anchor keys and keys. Every copy of
   * its output here is dropped and the next layout pass runs it.
   */
  private createCore(): ShadowListKitCore {
    const created = new ShadowListKitCore(
      (row, crossSize) => this.measureRow(row, crossSize),
      (rows, crossSizes, sizes) => this.measureRows(rows, crossSizes, sizes),
      () => this.dispatchPrefetch()
    );
    this.coreOrNull = created;
    this.applySettings(created);
    if (this.stickyPinning.stickyRows.length > 0) {
      created.setStickyIndices(this.stickyPinning.stickyRows);
    }
    if (this.nonAnchorKeys.size > 0) {
      created.setNonAnchorKeys([...this.nonAnchorKeys]);
    }
    this.data.seedCore(created);
    this.measuredLow = -1;
    this.measuredHigh = -1;
    this.measuredGeometry = -1;
    this.stickyPinning.invalidateFrames();
    this.bandLow = 1;
    this.bandHigh = 0;
    this.mountRecord = emptyMountRecord();
    this.needsFrame = true;
    ++this.structureVersion;
    return created;
  }

  private destroyCore(): void {
    this.coreOrNull?.destroy();
    this.coreOrNull = null;
  }

  private replaceTemplate(
    previous: HTMLElement | null,
    next: HTMLElement | null
  ): void {
    if (previous) {
      this.resizeObserver.unobserve(previous);
      this.stickyPinning.unpinTemplate(previous);
      previous.remove();
    }
    if (next) {
      next.style.position = 'absolute';
      next.style.left = '0';
      next.style.top = '0';
      this.content.prepend(next);
      if (this.isConnected) this.resizeObserver.observe(next);
    }
    this.templatesChanged = true;
    this.templatesStale = true;
    this.invalidateFrame();
  }

  /*
   * Run the core on the next animation frame even inside the band.
   */
  private invalidateFrame(): void {
    this.needsFrame = true;
    if (this.frameScheduled) return;
    this.frameScheduled = true;
    requestAnimationFrame(() => {
      this.frameScheduled = false;
      // A list disconnected meanwhile dropped its core. The next connect lays out again.
      if (this.isConnected) this.layoutPass();
    });
  }

  // endregion

  // region Cells

  registerCell(identifier: string, factory: () => ShadowListKitListCell): void {
    this.cellFactories.set(identifier, factory);
  }

  dequeueReusableCell<T extends ShadowListKitListCell>(identifier: string): T {
    const cell = this.reusePool.get(identifier)?.pop();
    if (cell) {
      cell.prepareForReuse();
      return cell as T;
    }
    const factory = this.cellFactories.get(identifier);
    const created = factory ? factory() : new ShadowListKitListCell(identifier);
    this.content.append(created.view);
    return created as T;
  }

  recycleCell(cell: ShadowListKitListCell): void {
    // A cell only measured was never displayed.
    const index =
      cell.mountGeneration !== 0 ? cell.index : ShadowListKitListCell.NO_INDEX;
    cell.view.style.visibility = 'hidden';
    this.stickyPinning.release(cell);
    cell.index = ShadowListKitListCell.NO_INDEX;
    cell.mountGeneration = 0;
    if (index >= 0) this.delegate?.didEndDisplayingCell?.(this, cell, index);
    const identifier = cell.reuseIdentifier;
    if (identifier == null) {
      cell.view.remove();
      return;
    }
    let pool = this.reusePool.get(identifier);
    if (!pool) {
      pool = [];
      this.reusePool.set(identifier, pool);
    }
    pool.push(cell);
    // A pooled cell leaves the document, which then neither styles nor lays it out.
    cell.view.remove();
  }

  /*
   * The cell of a row from the data source.
   */
  private makeCell(row: number): ShadowListKitListCell {
    const cell = this.dataSource!.cellForItem(this, row);
    if (cell.view.parentNode !== this.content) {
      this.content.append(cell.view);
    }
    cell.index = row;
    return cell;
  }

  get keys(): ReadonlyArray<string> {
    return this.data.keys;
  }

  get itemCount(): number {
    return this.data.itemCount;
  }

  /*
   * The mounted cell of a row, or null.
   */
  private mountedCell(row: number): ShadowListKitListCell | null {
    const key = this.keys[row];
    return key === undefined ? null : (this.mounted.get(key) ?? null);
  }

  // endregion

  // region Data

  /*
   * Read the item count and keys again. Items keep their sizes and cells by key, and the
   * visible content stays in place. Cells of surviving keys are not configured again.
   * Only the keys between the unchanged items at both ends go to the core.
   */
  reloadData(): void {
    this.data.reloadData();
  }

  /*
   * Items were inserted at these positions of the new data, which the data source already
   * reflects. Only the new keys are read. An insert past the end goes at the end.
   */
  insertItems(indices: ReadonlyArray<number>): void {
    this.data.insertItems(indices);
  }

  /*
   * Items were deleted at these positions of the old data. A delete past the end is dropped.
   */
  deleteItems(indices: ReadonlyArray<number>): void {
    this.data.deleteItems(indices);
  }

  /*
   * The items' content changed under the same keys. Visible cells are configured again and
   * every listed item is measured again. With a payload the data source's reconfigureCell can
   * update a shown cell instead.
   */
  reloadItems(indices: ReadonlyArray<number>, payload: unknown = null): void {
    this.data.reloadItems(indices, payload);
  }

  /*
   * The item at sourceIndex moved to destinationIndex, after the data source reflects it.
   */
  moveItem(sourceIndex: number, destinationIndex: number): void {
    this.data.moveItem(sourceIndex, destinationIndex);
  }

  /*
   * Inserts, deletes, moves and reloads made in updates land together in one layout. Deletes,
   * reloads and move sources are indices in the data before, inserts and move destinations in
   * the data after. A batch that does not add up reloads everything. completion gets finished
   * once the change is laid out.
   */
  performBatchUpdates(
    updates: () => void,
    completion?: (finished: boolean) => void
  ): void {
    this.data.performBatchUpdates(updates, completion);
  }

  /*
   * The data source already shows the new data. Read every key, work out the inserts, deletes
   * and moves against the keys held with the core's diffKeys, reload the items whose content
   * version changed, and return what changed.
   */
  applyChanges(): ShadowListKitListChanges {
    return this.data.applyChanges();
  }

  /*
   * The data changed. Sticky rows follow the data and a waiting saved position lands once its
   * row is there.
   */
  structureChanged(): void {
    ++this.structureVersion;
    if (this.stickyIndices.length > 0) this.updateStickyRows();
    this.restorePendingAnchor();
    this.invalidateFrame();
  }

  private updateStickyRows(): void {
    const rows = this.stickyIndices.filter((index) => index < this.itemCount);
    if (this.stickyPinning.updateStickyRows(rows)) {
      this.mountRecord = emptyMountRecord();
    }
  }

  // endregion

  // region Layout

  private onScroll = (): void => {
    if (this.clampedByResize) this.previousOffset = this.offset;
    if (
      Math.abs(this.offset - this.previousOffset) >=
      ShadowListKitCore.OFFSET_MOVED_THRESHOLD
    ) {
      // The page or the reader moved the list. An animation still running stops there.
      if (this.gesture.isAnimating) this.stopScrolling();
      this.gesture.userScrolled();
    }
    this.layoutPass();
    this.delegate?.didScroll?.(this);
  };

  /*
   * One pass runs the core when the offset left the band, then mounts. Everything lands before
   * the browser paints.
   */
  private layoutPass(): void {
    if (this.inLayoutPass || !this.isConnected || !isShadowListKitLoaded()) {
      return;
    }
    this.inLayoutPass = true;
    try {
      const geometryChanged = this.readGeometry();
      this.trackUserScroll();
      if (this.windowAlong > 0 && this.windowCross > 0) {
        if (this.needsFrame || geometryChanged || !this.inBand(this.offset)) {
          this.runPasses();
          this.landResizeAnchor();
        }
        this.layoutTemplates();
        this.mountCells();
      }
    } finally {
      this.inLayoutPass = false;
      // The core of a list a callback removed during the pass, which disconnect left to the pass.
      if (!this.isConnected) this.destroyCore();
    }
    this.dispatchReached();
  }

  private inBand(value: number): boolean {
    return this.bandLow <= value && value <= this.bandHigh;
  }

  /*
   * Read the viewport and template sizes. Returns whether any changed since the last pass.
   */
  private readGeometry(): boolean {
    const along = this.horizontal ? this.clientWidth : this.clientHeight;
    const cross =
      this.contentCrossSize > 0
        ? this.contentCrossSize
        : this.horizontal
          ? this.clientHeight
          : this.clientWidth;
    if (cross !== this.windowCross && this.windowCross > 0) {
      this.resetKeepingPosition();
    }
    let header = this.headerSize;
    let footer = this.footerSize;
    let empty = this.emptySize;
    if (this.templatesChanged || cross !== this.windowCross) {
      this.templatesChanged = false;
      header = this.templateSize(this.headerView, cross);
      footer = this.templateSize(this.footerView, cross);
      empty = this.templateSize(this.emptyView, cross);
    }
    const changed =
      along !== this.windowAlong ||
      cross !== this.windowCross ||
      header !== this.headerSize ||
      footer !== this.footerSize ||
      empty !== this.emptySize;
    this.windowAlong = along;
    this.windowCross = cross;
    this.headerSize = header;
    this.footerSize = footer;
    this.emptySize = empty;
    if (changed) this.templatesStale = true;
    return changed;
  }

  private trackUserScroll(): void {
    const current = this.offset;
    if (
      Math.abs(current - this.previousOffset) <
      ShadowListKitCore.OFFSET_MOVED_THRESHOLD
    ) {
      return;
    }
    if (this.scrollPhase() !== ShadowListKitCore.PHASE_IDLE) {
      this.userScrolled = true;
    }
    this.previousOffset = current;
  }

  /*
   * The template's natural size along the scroll axis at the cross size.
   */
  private templateSize(view: HTMLElement | null, cross: number): number {
    if (!view || cross <= 0) return 0;
    if (this.horizontal) {
      view.style.height = `${cross}px`;
      view.style.width = 'max-content';
      return wholePixels(layoutSize(view, true));
    }
    view.style.width = `${cross}px`;
    view.style.height = '';
    return wholePixels(layoutSize(view, false));
  }

  /*
   * Place the header, the empty view and the footer, when one of them has to be placed again.
   * A pinned header or footer sticks through CSS inside the span the host layer gives, which the
   * browser follows on the thread that scrolls. The empty view shows right after the header
   * while the core says the list has no rows.
   */
  private layoutTemplates(): void {
    if (!this.templatesStale) return;
    this.templatesStale = false;
    const header = this.headerView;
    const footer = this.footerView;
    const pinsHeader = this.stickyHeader && header !== null;
    const pinsFooter = this.stickyFooter && footer !== null;
    const slots = this.stickySlots;
    if (pinsHeader || pinsFooter) {
      // The spans hold for every offset.
      slots[ShadowListKitCore.STICKY_OFFSET] = 0;
      slots[ShadowListKitCore.STICKY_WINDOW_SIZE] = this.windowAlong;
      slots[ShadowListKitCore.STICKY_CONTENT_SIZE] = this.contentAlong;
      slots[ShadowListKitCore.STICKY_HEADER_SIZE] = header
        ? this.headerSize
        : 0;
      slots[ShadowListKitCore.STICKY_FOOTER_SIZE] = footer
        ? this.footerSize
        : 0;
      slots[ShadowListKitCore.STICKY_FOOTER_START] = this.footerStart;
      slots[ShadowListKitCore.STICKY_HEADER] = this.stickyHeader ? 1 : 0;
      slots[ShadowListKitCore.STICKY_FOOTER] = this.stickyFooter ? 1 : 0;
      ShadowListKitCore.stickyLayout(slots);
    }
    if (header) {
      if (pinsHeader) {
        this.stickyPinning.pinTemplate(
          header,
          false,
          slots[ShadowListKitCore.STICKY_OUT_HEADER_SPAN_START]!,
          slots[ShadowListKitCore.STICKY_OUT_HEADER_SPAN_END]!,
          this.windowCross
        );
      } else {
        this.stickyPinning.unpinTemplate(header);
        this.placeTemplate(header, 0);
      }
    }
    const empty = this.emptyView;
    if (empty) {
      const visibility = this.showsEmpty ? '' : 'hidden';
      if (empty.style.visibility !== visibility) {
        empty.style.visibility = visibility;
      }
      this.placeTemplate(empty, this.headerSize);
    }
    this.pinnedFooterEnd = pinsFooter
      ? slots[ShadowListKitCore.STICKY_OUT_FOOTER_SPAN_END]!
      : 0;
    if (footer) {
      if (pinsFooter) {
        this.stickyPinning.pinTemplate(
          footer,
          true,
          slots[ShadowListKitCore.STICKY_OUT_FOOTER_SPAN_START]!,
          this.pinnedFooterEnd,
          this.windowCross
        );
      } else {
        this.stickyPinning.unpinTemplate(footer);
        this.placeTemplate(footer, this.footerStart);
      }
    }
    this.sizeContent();
  }

  private placeTemplate(view: HTMLElement, start: number): void {
    const transform = this.horizontal
      ? `translate(${start}px, 0)`
      : `translate(0, ${start}px)`;
    if (view.style.transform !== transform) view.style.transform = transform;
  }

  /*
   * Size the content element along the axis: the content size, and as far as the span of a
   * pinned footer, which ends at the viewport end of a list shorter than it.
   */
  private sizeContent(): void {
    const size = `${Math.max(this.contentAlong, this.pinnedFooterEnd)}px`;
    const style = this.content.style;
    if (this.horizontal) {
      if (style.width !== size) style.width = size;
    } else if (style.height !== size) {
      style.height = size;
    }
  }

  /*
   * Run the core until the measured range has sizes and any correction landed. Everything happens
   * before the browser paints. The reader never sees an estimate or a correction.
   */
  private runPasses(): void {
    const core = this.core;
    const pass = core.pass;
    pass[ShadowListKitCore.PASS_OFFSET] = this.offset;
    pass[ShadowListKitCore.PASS_WINDOW_ALONG] = this.windowAlong;
    pass[ShadowListKitCore.PASS_WINDOW_CROSS] = this.windowCross;
    pass[ShadowListKitCore.PASS_HEADER_SIZE] = this.headerSize;
    pass[ShadowListKitCore.PASS_FOOTER_SIZE] = this.footerSize;
    pass[ShadowListKitCore.PASS_EMPTY_SIZE] = this.emptySize;
    pass[ShadowListKitCore.PASS_PHASE] = this.scrollPhase();
    pass[ShadowListKitCore.PASS_USER_SCROLLED] = this.userScrolled ? 1 : 0;
    pass[ShadowListKitCore.PASS_TRACKING] = this.gesture.isTracking ? 1 : 0;
    // The mount pass's padding and look-ahead, which the core prefetches around before it measures.
    const step = this.offset - this.mountedOffset;
    const pad = this.windowAlong * this.mountOverscan;
    const ahead = Math.max(0, Math.abs(step) * 2 - pad);
    pass[ShadowListKitCore.PASS_PREFETCH] = this.prefetchDataSource ? 1 : 0;
    pass[ShadowListKitCore.PASS_MOUNT_PAD] = pad;
    pass[ShadowListKitCore.PASS_LEADING_INSET] = step < 0 ? ahead : 0;
    pass[ShadowListKitCore.PASS_TRAILING_INSET] = step > 0 ? ahead : 0;
    // The browser keeps its own scroll position, and the PASS_CLAMP_* slots stay off.
    core.runPasses();
    this.userScrolled = false;
    this.needsFrame = false;
    this.applyPassResult(pass);
  }

  /*
   * The content size goes first. The offset write is then inside the scroll range. The driver
   * says after every pass whether the list is at its end.
   */
  private applyPassResult(pass: Float64Array): void {
    this.contentAlong = pass[ShadowListKitCore.PASS_OUT_CONTENT]!;
    this.sizeContent();
    this.templatesStale = true;
    const target = Math.round(pass[ShadowListKitCore.PASS_OUT_OFFSET]!);
    if (target !== Math.round(this.offset)) {
      this.gesture.offsetCorrected(target - this.offset);
      this.writeOffset(target);
    }
    this.bandLow = pass[ShadowListKitCore.PASS_OUT_BAND_LOW]!;
    this.bandHigh = pass[ShadowListKitCore.PASS_OUT_BAND_HIGH]!;
    this.reachedStart ||= pass[ShadowListKitCore.PASS_OUT_REACHED_START] !== 0;
    this.reachedEnd ||= pass[ShadowListKitCore.PASS_OUT_REACHED_END] !== 0;
    const atEnd = pass[ShadowListKitCore.PASS_OUT_AT_END] !== 0;
    if (atEnd !== this.atEndState) {
      this.atEndState = atEnd;
      this.atEndChanged = !this.atEndChanged;
    }
    this.showsEmpty = pass[ShadowListKitCore.PASS_OUT_SHOWS_EMPTY] !== 0;
    this.frameGeometry = pass[ShadowListKitCore.PASS_OUT_GEOMETRY]!;
    this.footerStart = pass[ShadowListKitCore.PASS_OUT_FOOTER_START]!;
    this.copyMeasured(pass);
    // A correction waits for one more report on the next animation frame.
    if (pass[ShadowListKitCore.PASS_OUT_SETTLING] !== 0) this.invalidateFrame();
  }

  /*
   * Keep the measured range's frames on this side. Mount passes inside the band read only these.
   */
  private copyMeasured(pass: Float64Array): void {
    const low = pass[ShadowListKitCore.PASS_OUT_MEASURED_LOW]!;
    const high = pass[ShadowListKitCore.PASS_OUT_MEASURED_HIGH]!;
    const geometry = pass[ShadowListKitCore.PASS_OUT_GEOMETRY]!;
    if (
      low === this.measuredLow &&
      high === this.measuredHigh &&
      geometry === this.measuredGeometry
    ) {
      return;
    }
    this.measuredLow = low;
    this.measuredHigh = high;
    this.measuredGeometry = geometry;
    if (low < 0) return;
    const needed = (high - low + 1) * 4;
    if (this.measuredFrames.length < needed) {
      this.measuredFrames = new Float64Array(needed * 2);
    }
    this.core.copyRowRects(low, high, this.measuredFrames);
  }

  /*
   * Drop all sizes after a cross size change and hold the row at the viewport start, the same
   * part of it at the viewport start. The core's own reset holds the first row of its last
   * pass, which can sit a few rows above. A live window resize resets on every frame and would
   * walk back through the list. An inverted list resting at its end stays at the end: the rows
   * below the one at the viewport start change size too, and holding that row would leave the
   * end behind.
   */
  private resetKeepingPosition(): void {
    const core = this.core;
    const holdsEnd = this.inverted && this.atEndState;
    const anchor = holdsEnd ? null : this.holdResizeAnchor();
    core.resetKeepingPosition();
    this.resizeAnchorAim = null;
    if (holdsEnd) {
      this.resizeAnchor = null;
      core.scrollToEnd();
    } else if (anchor) {
      // The row has no size at the new cross size yet. The pass that measures it aims again.
      this.resizeAnchorAim = anchor.aim;
      core.restoreAnchorState(anchor.key, anchor.aim);
    }
    for (const cell of this.mounted.values()) cell.resetPlacement();
    this.measuredLow = -1;
    this.measuredHigh = -1;
    this.measuredGeometry = -1;
    this.bandLow = 1;
    this.bandHigh = 0;
    this.needsFrame = true;
    this.templatesChanged = true;
    ++this.structureVersion;
  }

  /*
   * The row at the viewport start and the place in it to hold through a cross size change.
   * aim is that place as a distance into the row at the size it has now. Offsets are whole
   * pixels, so a place read back from the list on every change would drift by the rounding. A
   * list that has not moved since the last change keeps the place held then.
   */
  private holdResizeAnchor(): { key: string; aim: number } | null {
    const core = this.core;
    const frame = this.scratchFrame;
    const held = this.resizeAnchor;
    // A reset before the passes of the last one ran has nothing new to read.
    const kept =
      held &&
      (this.resizeAnchorAim !== null ||
        Math.round(this.offset) === held.landed);
    if (!kept) {
      this.resizeAnchor = null;
      const anchor = core.anchorState(this.offset);
      const index = anchor ? core.indexOfKey(anchor.key) : -1;
      if (!anchor || index < 0 || !core.rowRect(index, frame)) return null;
      const size = this.horizontal ? frame[2]! : frame[3]!;
      const into = Math.max(anchor.offset, 0);
      this.resizeAnchor = {
        key: anchor.key,
        lead: Math.min(anchor.offset, 0),
        share: size > 0 ? into / size : 0,
        landed: Math.round(this.offset),
      };
      return { key: anchor.key, aim: anchor.offset };
    }
    if (this.resizeAnchorAim !== null) {
      return { key: held.key, aim: this.resizeAnchorAim };
    }
    const index = core.indexOfKey(held.key);
    if (index < 0 || !core.rowRect(index, frame)) {
      this.resizeAnchor = null;
      return null;
    }
    const size = this.horizontal ? frame[2]! : frame[3]!;
    return { key: held.key, aim: held.lead + held.share * size };
  }

  /*
   * The passes after a cross size change measured the held row. Aim at the same part of it at
   * its new size and run again, before the browser paints.
   */
  private landResizeAnchor(): void {
    const held = this.resizeAnchor;
    const aimed = this.resizeAnchorAim;
    if (!held || aimed === null) return;
    this.resizeAnchorAim = null;
    const core = this.core;
    const frame = this.scratchFrame;
    const index = core.indexOfKey(held.key);
    if (index >= 0 && core.rowRect(index, frame)) {
      const size = this.horizontal ? frame[2]! : frame[3]!;
      const aim = held.lead + held.share * size;
      if (Math.abs(aim - aimed) >= 0.5) {
        core.restoreAnchorState(held.key, aim);
        this.runPasses();
      }
    }
    held.landed = Math.round(this.offset);
  }

  // endregion

  // region Mounting

  /*
   * Mount the cells of rows near the viewport and recycle the rest. Rows are matched by key,
   * which keeps the content of a cell that only moved. The range is the core's
   * ListDriver::planMount, one wasm call per scroll frame.
   *
   * The browser scrolls on its own thread and can show the next step before this pass lands.
   * Ahead of the scroll the plan reaches two of the last steps, up to the measured range, given
   * to planMount as an inset on the side the list moves toward.
   */
  private mountCells(): void {
    if (this.measuredLow < 0 || this.keys.length === 0) {
      this.unmountAll();
      return;
    }
    const offset = this.offset;
    const step = offset - this.mountedOffset;
    this.mountedOffset = offset;
    const pad = this.windowAlong * this.mountOverscan;
    const ahead = Math.max(0, Math.abs(step) * 2 - pad);
    const leadingInset = step < 0 ? ahead : 0;
    const trailingInset = step > 0 ? ahead : 0;
    const plan = this.core.planMount(
      offset,
      this.windowAlong,
      pad,
      leadingInset,
      trailingInset
    );
    const low = plan[ShadowListKitCore.PLAN_LOW]!;
    const high = plan[ShadowListKitCore.PLAN_HIGH]!;
    const sticky = plan[ShadowListKitCore.PLAN_STICKY]!;
    if (this.recordMount(plan, offset, pad, leadingInset, trailingInset))
      return;
    this.mountPlan(
      low,
      high,
      sticky,
      plan[ShadowListKitCore.PLAN_VIEW_LOW]!,
      plan[ShadowListKitCore.PLAN_VIEW_HIGH]!
    );
    this.prefetchAround(low, high);
  }

  /*
   * Keep what this mount plan covers as the record, with its band and what it was made with.
   * Returns whether the core's shouldSkipMount skips its pass: one that covers what the last one
   * did.
   */
  private recordMount(
    plan: Float64Array,
    offset: number,
    pad: number,
    leadingInset: number,
    trailingInset: number
  ): boolean {
    const next = this.mountNext;
    next[ShadowListKitCore.MOUNT_LOW] = plan[ShadowListKitCore.PLAN_LOW]!;
    next[ShadowListKitCore.MOUNT_HIGH] = plan[ShadowListKitCore.PLAN_HIGH]!;
    next[ShadowListKitCore.MOUNT_STICKY] = plan[ShadowListKitCore.PLAN_STICKY]!;
    next[ShadowListKitCore.MOUNT_GEOMETRY] = this.measuredGeometry;
    next[ShadowListKitCore.MOUNT_STRUCTURE] = this.structureVersion;
    next[ShadowListKitCore.MOUNT_SHIFT] = 0;
    next[ShadowListKitCore.MOUNT_BAND_LOW] =
      plan[ShadowListKitCore.PLAN_BAND_LOW]!;
    next[ShadowListKitCore.MOUNT_BAND_HIGH] =
      plan[ShadowListKitCore.PLAN_BAND_HIGH]!;
    next[ShadowListKitCore.MOUNT_WINDOW_ALONG] = this.windowAlong;
    next[ShadowListKitCore.MOUNT_PAD] = pad;
    next[ShadowListKitCore.MOUNT_LEADING_INSET] = leadingInset;
    next[ShadowListKitCore.MOUNT_TRAILING_INSET] = trailingInset;
    const skipped = ShadowListKitCore.shouldSkipMount(
      this.mountRecord,
      next,
      offset,
      this.numberOfColumns,
      false
    );
    this.mountNext = this.mountRecord;
    this.mountRecord = next;
    return skipped;
  }

  private mountPlan(
    low: number,
    high: number,
    sticky: number,
    viewLow: number,
    viewHigh: number
  ): void {
    const generation = ++this.mountGeneration;
    const listRole = this.getAttribute('role') === 'list';
    if (low >= 0) {
      for (let index = low; index <= high; ++index) {
        // A masonry grid can hold rows inside the index range that are out of view.
        if (!this.core.shouldMount(index, viewLow, viewHigh)) continue;
        this.mountRow(index, generation, listRole);
      }
    }
    if (sticky >= 0 && sticky < this.keys.length) {
      this.mountRow(sticky, generation, listRole);
    }
    this.recycleStaleCells(generation);
  }

  private mountRow(index: number, generation: number, listRole: boolean): void {
    const key = this.keys[index]!;
    let cell = this.mounted.get(key);
    const appearing = !cell || cell.mountGeneration === 0;
    if (!cell) {
      cell = this.makeCell(index);
      this.mounted.set(key, cell);
    }
    cell.index = index;
    cell.mountGeneration = generation;
    this.placeCell(cell, index);
    if (listRole) this.applyAccessibility(cell);
    if (appearing) {
      cell.view.style.visibility = '';
      this.delegate?.willDisplayCell?.(this, cell, index);
    }
  }

  private recycleStaleCells(generation: number): void {
    for (const [key, cell] of this.mounted) {
      if (cell.mountGeneration === generation) continue;
      this.mounted.delete(key);
      this.recycleCell(cell);
    }
  }

  private unmountAll(): void {
    for (const cell of this.mounted.values()) this.recycleCell(cell);
    this.mounted.clear();
    this.mountRecord = emptyMountRecord();
  }

  /*
   * The row's frame from the measured range copy, or from the core for rows outside it.
   */
  private rowRect(index: number, out: Float64Array): boolean {
    if (
      this.measuredLow >= 0 &&
      index >= this.measuredLow &&
      index <= this.measuredHigh
    ) {
      const at = (index - this.measuredLow) * 4;
      out.set(this.measuredFrames.subarray(at, at + 4));
      return true;
    }
    return this.core.rowRect(index, out);
  }

  /*
   * Place a row's cell at its frame. A sticky row goes in its section and sticks through CSS.
   */
  private placeCell(cell: ShadowListKitListCell, index: number): void {
    const frame = this.scratchFrame;
    if (!this.rowRect(index, frame)) return;
    if (this.stickyPinning.placeSticky(cell, index, frame)) return;
    this.placeView(cell, frame[0]!, frame[1]!, frame[2]!, frame[3]!);
  }

  /*
   * Where the rows end along the scroll axis, before the footer.
   */
  get rowsEnd(): number {
    return this.footerStart;
  }

  /*
   * Place a cell at a frame. A cell that only moved changes only its transform.
   */
  private placeView(
    cell: ShadowListKitListCell,
    x: number,
    y: number,
    w: number,
    h: number
  ): void {
    const style = cell.view.style;
    if (cell.placedWidth !== w || cell.placedHeight !== h) {
      style.width = `${w}px`;
      style.height = `${h}px`;
      cell.placedWidth = w;
      cell.placedHeight = h;
    }
    if (cell.placedX !== x || cell.placedY !== y) {
      style.transform = `translate(${x}px, ${y}px)`;
      cell.placedX = x;
      cell.placedY = y;
    }
  }

  // endregion

  // region Prefetching

  /*
   * Tell the prefetch data source about items the measured range brought in that are not
   * mounted, and the ones that left it unseen. runPasses already told it about the rows it
   * brought in before it measured them, which is before their cells exist. This finds what the
   * mount changed, one wasm call per mount pass and none on band frames.
   */
  private prefetchAround(low: number, high: number): void {
    if (!this.prefetchDataSource) return;
    this.core.updatePrefetch(low, high);
    this.dispatchPrefetch();
  }

  /*
   * Hand the core's prefetched and cancelled items to the prefetch data source.
   */
  private dispatchPrefetch(): void {
    const prefetch = this.prefetchDataSource;
    if (!prefetch) return;
    const core = this.core;
    if (core.prefetched) prefetch.prefetchItems(this, core.prefetched);
    if (core.cancelled)
      prefetch.cancelPrefetchingForItems?.(this, core.cancelled);
  }

  // endregion

  // region Measurement

  /*
   * Called by the core for every row in its measured range that has no size yet.
   */
  private measureRow(row: number, crossSize: number): number {
    const sizing = this.dataSource?.sizeForItem;
    if (sizing) {
      return wholePixels(sizing.call(this.dataSource, this, row, crossSize));
    }
    return this.measureCell(row, crossSize);
  }

  /*
   * Called by the core with every row a pass needs sized. Cells are measured at the cross size,
   * their size along the axis left to their content: every style is written first and every
   * size read after, which lets the browser lay out once for all of them. The cells are mounted
   * right after when their rows are in view, which rarely wastes the configure work.
   */
  private measureRows(
    rows: ReadonlyArray<number>,
    crossSizes: ReadonlyArray<number>,
    sizes: number[]
  ): void {
    const sizing = this.dataSource?.sizeForItem;
    if (sizing) {
      for (let at = 0; at < rows.length; ++at) {
        sizes[at] = wholePixels(
          sizing.call(this.dataSource, this, rows[at]!, crossSizes[at]!)
        );
      }
      return;
    }
    const cells = rows.map((row, at) =>
      this.styleForMeasure(row, crossSizes[at]!)
    );
    for (let at = 0; at < cells.length; ++at) {
      sizes[at] = wholePixels(layoutSize(cells[at]!.view, this.horizontal));
    }
  }

  /*
   * A row's cell sized at the cross size with its size along the axis left to its content.
   */
  private styleForMeasure(row: number, cross: number): ShadowListKitListCell {
    const key = this.keys[row]!;
    let cell = this.mounted.get(key);
    if (!cell) {
      cell = this.makeCell(row);
      cell.mountGeneration = 0;
      this.mounted.set(key, cell);
    }
    cell.resetPlacement();
    const style = cell.view.style;
    if (this.horizontal) {
      style.height = `${cross}px`;
      style.width = 'max-content';
    } else {
      style.width = `${cross}px`;
      style.height = '';
    }
    return cell;
  }

  private measureCell(row: number, cross: number): number {
    const view = this.styleForMeasure(row, cross).view;
    return wholePixels(layoutSize(view, this.horizontal));
  }

  // endregion

  // region Events

  private dispatchReached(): void {
    if (this.reachedStart) {
      this.reachedStart = false;
      this.delegate?.didReachStart?.(this);
    }
    if (this.reachedEnd) {
      this.reachedEnd = false;
      this.delegate?.didReachEnd?.(this);
    }
    if (this.atEndChanged) {
      this.atEndChanged = false;
      this.delegate?.didChangeAtEnd?.(this, this.atEndState);
    }
  }

  // endregion

  // region Scroll events

  /*
   * A scroll came to rest, or an animated command ended when command is true. The core needs an
   * idle frame to let a held correction go, and an animated command lands on its row.
   */
  scrollingEnded(command: boolean): void {
    this.liveCore?.land();
    this.invalidateFrame();
    if (command) {
      this.delegate?.didEndScrollingAnimation?.(this);
    } else {
      this.delegate?.didEndDecelerating?.(this);
    }
  }

  /*
   * A finger or the scrollbar took hold of the list, and let go of it.
   */
  draggingBegan(): void {
    this.delegate?.willBeginDragging?.(this);
  }

  draggingEnded(willDecelerate: boolean): void {
    this.delegate?.didEndDragging?.(this, willDecelerate);
  }

  gestureBegan(): void {
    this.liveCore?.cancelLanding();
    this.dropPendingAnchor();
  }

  /*
   * Where a scroll that rests at target moves on to.
   */
  snapTarget(target: number): number {
    return this.snapToItem ? this.core.nearestSnapOffset(target) : target;
  }

  // endregion

  // region Queries

  cellForItem(index: number): ShadowListKitListCell | null {
    const cell = this.mountedCell(index);
    return cell && cell.mountGeneration !== 0 ? cell : null;
  }

  get visibleCells(): ShadowListKitListCell[] {
    const low = this.offset;
    const high = low + this.windowAlong;
    const cells: ShadowListKitListCell[] = [];
    for (const cell of this.mounted.values()) {
      if (cell.mountGeneration === 0 || cell.index < 0) continue;
      const start = this.horizontal ? cell.placedX : cell.placedY;
      const extent = this.horizontal ? cell.placedWidth : cell.placedHeight;
      if (start + extent > low && start < high) cells.push(cell);
    }
    return cells.sort((a, b) => a.index - b.index);
  }

  /*
   * Size of the content along the scroll axis, header and footer included, in CSS pixels.
   */
  get contentSize(): number {
    return this.contentAlong;
  }

  /*
   * The items overlapping the viewport, low to high, or null before the first layout.
   */
  get visibleRange(): { low: number; high: number } | null {
    // A list without a core has not laid out. Asking would create a peer only to answer null.
    return this.liveCore?.visibleRange() ?? null;
  }

  /*
   * The item's frame in content coordinates: from the start of the content, header included,
   * without the list's scroll offset. Estimated when the item was not measured yet.
   */
  rectForItem(index: number): DOMRect | null {
    if (index < 0 || index >= this.keys.length) return null;
    const out = new Float64Array(4);
    if (!this.core.rowRect(index, out)) return null;
    return new DOMRect(out[0], out[1], out[2], out[3]);
  }

  // endregion

  // region Saved position

  /*
   * The item at the viewport start by key and how far the viewport is into it, or null before
   * the first layout.
   */
  get anchorState(): ShadowListKitAnchorState | null {
    const anchor = this.coreOrNull?.anchorState(this.offset);
    if (!anchor) return this.pendingAnchor;
    return new ShadowListKitAnchorState(anchor.key, anchor.offset);
  }

  /*
   * Land the saved item the same distance in again, now or once a reload brings its key.
   */
  restoreAnchorState(state: ShadowListKitAnchorState): void {
    this.pendingAnchor = state;
    this.restorePendingAnchor();
  }

  /*
   * Land the saved row once the data has it. Until then the position waits, and the user
   * scrolling or a scroll command drops it, see dropPendingAnchor.
   */
  private restorePendingAnchor(): void {
    const state = this.pendingAnchor;
    if (!state || this.keys.length === 0 || !isShadowListKitLoaded()) return;
    if (!this.core.restoreAnchorState(state.key, state.offset)) return;
    this.pendingAnchor = null;
    this.stopScrolling();
    this.runCommandNow();
  }

  /*
   * Forget a saved position still waiting for its key. The user or a command moved the list
   * since, and a later reload must not pull the viewport back to it.
   */
  private dropPendingAnchor(): void {
    this.pendingAnchor = null;
  }

  // endregion

  // region Accessibility

  /*
   * A cell reads as an item of the whole list, like "item 12 of 1000". A list given another role
   * before it connects, such as a grid's rowgroup, leaves its cells' roles and positions to the
   * cells. A cell given its own role keeps it without the list's positions.
   */
  private applyAccessibility(cell: ShadowListKitListCell): void {
    const position = cell.index + 1;
    const size = this.itemCount;
    if (
      cell.accessiblePosition === position &&
      cell.accessibleSetSize === size
    ) {
      return;
    }
    const view = cell.view;
    const role = view.getAttribute('role');
    if (!role) view.setAttribute('role', 'listitem');
    else if (role !== 'listitem') return;
    if (cell.accessiblePosition !== position) {
      view.setAttribute('aria-posinset', String(position));
      cell.accessiblePosition = position;
    }
    if (cell.accessibleSetSize !== size) {
      view.setAttribute('aria-setsize', String(size));
      cell.accessibleSetSize = size;
    }
  }

  // endregion

  // region Scroll commands

  /*
   * Bring an item into view. viewPosition is where it rests in the viewport, from 0 at the start
   * to 1 at the end. The core keeps correcting until the item lands, even across estimates.
   */
  scrollToItem(index: number, viewPosition = 0, animated = false): void {
    if (index < 0 || index >= this.keys.length) return;
    this.dropPendingAnchor();
    const target = () =>
      this.core.animatedTargetOffset(
        index,
        viewPosition,
        this.windowAlong,
        this.maxOffset
      );
    if (animated && !Number.isNaN(target())) {
      // Animate to the estimate, then let the core land exactly when the animation ends.
      this.animateCommand(
        target,
        ShadowListKitCore.LANDING_ROW,
        index,
        viewPosition
      );
      return;
    }
    this.stopScrolling();
    this.core.scrollToRow(index, viewPosition);
    this.runCommandNow();
  }

  scrollToStart(animated = false): void {
    this.dropPendingAnchor();
    if (animated) {
      // The header shows at the very start, which landing on row 0 would scroll past.
      this.animateCommand(() => 0, ShadowListKitCore.LANDING_START);
      return;
    }
    this.stopScrolling();
    this.core.scrollToStart();
    this.runCommandNow();
  }

  scrollToEnd(animated = false): void {
    this.dropPendingAnchor();
    if (animated) {
      this.animateCommand(() => this.maxOffset, ShadowListKitCore.LANDING_END);
      return;
    }
    this.stopScrolling();
    this.core.scrollToEnd();
    this.runCommandNow();
  }

  private animateCommand(
    target: () => number,
    landing: number,
    index = 0,
    viewPosition = 0
  ): void {
    this.core.setLanding(landing, index, viewPosition);
    this.gesture.animateTo(target);
  }

  /*
   * Stop any animated command still on its way. Otherwise it keeps writing the offset over a
   * command that runs now.
   */
  private stopScrolling(): void {
    this.dropPendingAnchor();
    this.gesture.stop();
    this.core.cancelLanding();
  }

  runCommandNow(): void {
    this.needsFrame = true;
    if (this.isConnected) this.layoutPass();
  }

  // endregion
}

if (
  typeof customElements !== 'undefined' &&
  !customElements.get(ShadowListKitListView.TAG_NAME)
) {
  customElements.define(ShadowListKitListView.TAG_NAME, ShadowListKitListView);
}
