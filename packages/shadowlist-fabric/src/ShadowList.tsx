import {
  useRef,
  useMemo,
  useCallback,
  useState,
  forwardRef,
  type ComponentRef,
  type Ref,
  type ReactElement,
} from 'react';
import {
  Platform,
  StyleSheet,
  View,
  type StyleProp,
  type ViewStyle,
} from 'react-native';
import ShadowListView, {
  type AtEndChangeEvent,
  type ContentSizeChangeEvent,
  type NativeScrollEvent,
} from './ShadowListViewNativeComponent';
import ShadowListTemplateView from './ShadowListTemplateViewNativeComponent';
import { useShadowListDefaults } from './ShadowListDefaults';
import type {
  ScrollEvent,
  Separators,
  ShadowListProps,
  ShadowListCommands,
  ViewabilityConfigCallbackPair,
} from './types';
import {
  CellRenderer,
  SNAP_ALIGNMENT,
  SHADOWLIST_OVERSCAN,
  SHADOWLIST_OVERSCAN_LEADING,
  useMountedRange,
  useRefreshDefer,
  useDragReorder,
  useDragBoardChecks,
  usePersistentKeys,
  useViewability,
  useImperativeCommands,
  useRowSizeSpecs,
  useStableReactElement,
  useRowSelection,
  usePrefetch,
  useAnchorState,
  useKeyboardDismissResponder,
  useKeySelection,
  useRenderTraceStart,
  useRenderTrace,
  slTrace,
  slTraceEnabled,
  nativeTagOf,
  defaultKeyExtractor,
  renderComponent,
  createRowIndexStore,
  type RowIndexStore,
  type CommandSource,
} from './virtualizer';
import { useListStore, type ListStore } from './virtualizer/nativeStore';
import { usePlainSource, type RowSource } from './virtualizer/rowSource';
import { useRowSpans } from './virtualizer/useRowSpans';
import {
  SeparatorStore,
  separatorComponentOf,
  sharedSeparatorOf,
} from './virtualizer/separators';
import {
  contentPadding,
  crossPadding,
  footerPaddingStyles,
  headerPaddingStyles,
  rowPaddingStyles,
} from './virtualizer/contentPadding';

export { initialMountedRange, type MountedRange } from './virtualizer';

/*
 * Shared empty arrays. An inline [] is a new object on every render, which forces a deep
 * props diff.
 */
const EMPTY_STRINGS: ReadonlyArray<string> = [];
const EMPTY_NUMBERS: ReadonlyArray<number> = [];
const NO_SEPARATORS: Separators = {
  highlight: () => {},
  unhighlight: () => {},
  updateProps: () => {},
};

/*
 * Default extra rows on each side of the mounted rows that prefetchDataSource hears about.
 */
const PREFETCH_ROWS = 10;

/*
 * A number prop native reads as an Int32, cut to a whole number the way native does. A
 * value that is not finite takes fallback.
 */
function int32Of(value: number, fallback: number): number {
  return Number.isFinite(value) ? Math.trunc(value) : fallback;
}

type ScrollHandler = ((event: ScrollEvent) => void) | undefined;

/*
 * A scroll event handler that hears contentInset in the event, which native leaves 0 since it
 * lays the inset out as padding.
 */
function withScrollInset(
  handler: ScrollHandler,
  inset: NativeScrollEvent['contentInset'] | null
): ScrollHandler {
  if (!handler || !inset) return handler;
  return (event) => {
    (
      event.nativeEvent as { contentInset: NativeScrollEvent['contentInset'] }
    ).contentInset = inset;
    handler(event);
  };
}

/*
 * The named deceleration rates.
 */
const DECELERATION_RATES = {
  normal: Platform.OS === 'ios' ? 0.998 : 0.985,
  fast: Platform.OS === 'ios' ? 0.99 : 0.9,
};

/*
 * ShadowList's props with its rows given as a source instead of data. SectionList and TreeList
 * render this with their own sources and never build an array of every row.
 */
export interface ShadowListBaseProps<ItemT> extends Omit<
  ShadowListProps<ItemT>,
  'data' | 'keyExtractor'
> {
  source: RowSource<ItemT>;
  store: ListStore | null;
}

/*
 * The JS side of the native ShadowListView. It mounts only the rows near the screen and
 * passes native scroll, drag and refresh events to the hooks below.
 */
function ShadowListBaseInner<ItemT>(
  {
    source: sourceProp,
    store,
    renderItem,
    style,
    itemStyle,
    inverted = false,
    followAppends = false,
    onAtEndChange,
    horizontal = false,
    stickyHeader = false,
    stickyFooter = false,
    autoHideHeader = false,
    autoHideFooter = false,
    reorderEnabled = false,
    onMoveItem,
    dragBoardId,
    dragListId,
    dragListLabel,
    onMoveItemToList,
    numberOfColumns: numberOfColumnsProp = 1,
    overscan = 1,
    mountOverscanRows: mountOverscanRowsProp = SHADOWLIST_OVERSCAN,
    mountOverscanRowsLeading:
      mountOverscanRowsLeadingProp = SHADOWLIST_OVERSCAN_LEADING,
    getItemSizeSpec,
    getItemSpan,
    measureLookaheadRows = 48,
    persistentKeys,
    nonAnchorKeys,
    stickyIndices: stickyIndicesProp,
    renderStickyHeaderOverlay,
    initialScrollIndex,
    scrollIndex: scrollIndexProp,
    trackItemSizes = false,
    extraData,
    refreshing = false,
    onRefresh,
    refreshColor,
    progressViewOffset = 0,
    initialNumToRender = 20,
    onStartReached,
    onEndReached,
    onStartReachedThreshold = 1,
    onEndReachedThreshold = 1,
    onScroll,
    onScrollBeginDrag,
    onScrollEndDrag,
    onMomentumScrollBegin,
    onMomentumScrollEnd,
    onContentSizeChange,
    scrollEventThrottle = 0,
    onScrollToIndexFailed,
    scrollEnabled = true,
    showsVerticalScrollIndicator: showsVerticalScrollIndicatorProp,
    showsHorizontalScrollIndicator: showsHorizontalScrollIndicatorProp,
    bounces = true,
    decelerationRate,
    scrollsToTop = true,
    keyboardDismissMode = 'none',
    keyboardShouldPersistTaps,
    nestedScrollEnabled = false,
    contentContainerStyle,
    contentInset,
    snapToItem = false,
    snapAlignment = 'start',
    viewabilityConfig,
    onViewableItemsChanged,
    viewabilityConfigCallbackPairs,
    allowsMultipleSelection = false,
    selectedKeys,
    onSelectionChange,
    shouldSelectItem,
    enableSelectionOnKeyPress = false,
    onActivateItem,
    leadingSwipeActionsForItem,
    trailingSwipeActionsForItem,
    contextMenuForItem,
    prefetchDataSource,
    prefetchRows = PREFETCH_ROWS,
    ItemSeparatorComponent,
    ListHeaderComponent,
    ListHeaderComponentStyle,
    ListFooterComponent,
    ListFooterComponentStyle,
    ListEmptyComponent,
    columnWrapperStyle,
    accessible,
    accessibilityLabel,
    accessibilityRole,
    accessibilityHint,
    testID,
  }: ShadowListBaseProps<ItemT>,
  ref: Ref<ShadowListCommands>
) {
  const shadowlistViewRef = useRef<ComponentRef<typeof ShadowListView> | null>(
    null
  );

  const traceRenderStartRef = useRenderTraceStart();

  const defaults = useShadowListDefaults();
  const showsVerticalScrollIndicator =
    showsVerticalScrollIndicatorProp ??
    defaults.showsVerticalScrollIndicator ??
    true;
  const showsHorizontalScrollIndicator =
    showsHorizontalScrollIndicatorProp ??
    defaults.showsHorizontalScrollIndicator ??
    true;

  /*
   * Native reads these as whole numbers. JS uses the same whole numbers, or a fraction would
   * mount rows native never places.
   */
  const numberOfColumns = int32Of(numberOfColumnsProp, 1);
  const mountOverscanRows = int32Of(mountOverscanRowsProp, SHADOWLIST_OVERSCAN);
  const mountOverscanRowsLeading = int32Of(
    mountOverscanRowsLeadingProp,
    SHADOWLIST_OVERSCAN_LEADING
  );
  const stickyIndices = useMemo(
    () =>
      stickyIndicesProp?.every(Number.isInteger)
        ? stickyIndicesProp
        : stickyIndicesProp?.map((index) => int32Of(index, -1)),
    [stickyIndicesProp]
  );

  /*
   * initialScrollIndex only counts on mount. scrollIndex scrolls
   * whenever it changes and wins when both are set.
   */
  const [initialIndex] = useState(
    initialScrollIndex == null ? undefined : int32Of(initialScrollIndex, -1)
  );
  const scrollIndex =
    (scrollIndexProp == null ? undefined : int32Of(scrollIndexProp, -1)) ??
    (initialIndex != null && initialIndex >= 0 ? initialIndex : -2);

  /*
   * Wrap the edge handlers once. The trace then sees every native call and the
   * handler doesn't change whenever the caller's does.
   */
  const edgeHandlersRef = useRef({
    onStartReached,
    onEndReached,
    onAtEndChange,
  });
  edgeHandlersRef.current = { onStartReached, onEndReached, onAtEndChange };
  const handleStartReached = useCallback(() => {
    if (slTraceEnabled()) {
      slTrace(`reached start id=${nativeTagOf(shadowlistViewRef.current)}`);
    }
    edgeHandlersRef.current.onStartReached?.();
  }, []);
  const handleEndReached = useCallback(() => {
    if (slTraceEnabled()) {
      slTrace(`reached end id=${nativeTagOf(shadowlistViewRef.current)}`);
    }
    edgeHandlersRef.current.onEndReached?.();
  }, []);
  const handleAtEndChange = useCallback(
    (event: { nativeEvent: AtEndChangeEvent }) => {
      if (slTraceEnabled()) {
        slTrace(
          `at end ${event.nativeEvent.atEnd ? 1 : 0} id=${nativeTagOf(shadowlistViewRef.current)}`
        );
      }
      edgeHandlersRef.current.onAtEndChange?.(event.nativeEvent.atEnd);
    },
    []
  );

  /*
   * During a refresh, hold new data until the spinner is gone so rows don't jump under
   * the user. source is what we actually render.
   */
  const {
    data: source,
    handleRefreshSettle,
    handleRefreshPulled,
  } = useRefreshDefer({
    data: sourceProp,
    refreshing,
    onRefresh,
    inverted,
    horizontal,
    viewRef: shadowlistViewRef,
  });

  const handleRefresh = useCallback(() => {
    if (slTraceEnabled()) {
      slTrace(`refresh pull id=${nativeTagOf(shadowlistViewRef.current)}`);
    }
    onRefresh?.();
    handleRefreshPulled();
  }, [onRefresh, handleRefreshPulled]);
  const rowCount = source.count;
  const { rowSpans, rowSpansVersion } = useRowSpans(
    source,
    getItemSpan,
    numberOfColumns,
    extraData
  );

  /*
   * Shared with every row. A row that skipped a move still answers a late index read.
   * Written in render, before the rows render, like each row's own index.
   */
  const rowIndexRef = useRef<RowIndexStore | null>(null);
  if (rowIndexRef.current === null) rowIndexRef.current = createRowIndexStore();
  const rowIndex = rowIndexRef.current;
  rowIndex.source = source;

  /*
   * Never mount fewer rows ahead during a fling than at rest. A fling needs them most.
   */
  const mountOverscanRowsAhead = Math.max(
    mountOverscanRows,
    mountOverscanRowsLeading
  );
  const {
    mountedIndices,
    mountedRangeProps,
    handleMountedRangeChange,
    seedAroundIndex,
    releaseSeed,
    settleSeed,
  } = useMountedRange({
    count: rowCount,
    indexOfKey: source.indexOfKey,
    initialNumToRender,
    inverted,
    followAppends,
    scrollIndex,
    mountOverscanRows,
    mountOverscanRowsLeading: mountOverscanRowsAhead,
  });

  const {
    renderIndices: draggedIndices,
    handleDragStart,
    handleDragEnd,
  } = useDragReorder({
    source,
    mountedIndices,
    reorderEnabled,
    onMoveItem,
    listId: dragListId,
    onMoveItemToList,
  });
  useDragBoardChecks(dragBoardId, dragListId);

  const renderIndices = usePersistentKeys({
    source,
    persistentKeys,
    renderIndices: draggedIndices,
  });

  /*
   * One viewability pair per config, the single config and callback included.
   */
  const viewabilityPairs = useMemo<
    ReadonlyArray<ViewabilityConfigCallbackPair<ItemT>>
  >(() => {
    if (viewabilityConfigCallbackPairs) return viewabilityConfigCallbackPairs;
    if (!onViewableItemsChanged) return [];
    return [
      { viewabilityConfig: viewabilityConfig ?? {}, onViewableItemsChanged },
    ];
  }, [
    viewabilityConfigCallbackPairs,
    viewabilityConfig,
    onViewableItemsChanged,
  ]);

  const {
    activeStickyIndex,
    getRowColumn,
    viewableRules,
    viewableTimings,
    viewabilityInteracted,
    handleViewabilityChange,
    recordInteraction,
    visibleRangeRef,
  } = useViewability({
    source,
    pairs: viewabilityPairs,
    rowSpansVersion,
    numberOfColumns,
  });

  /*
   * Row sizes by key when trackItemSizes is on, null when off. A ref, since only
   * imperative calls read it.
   */
  const itemSizesRef = useRef<Map<string, number> | null>(null);
  if (trackItemSizes) {
    if (itemSizesRef.current === null) itemSizesRef.current = new Map();
  } else if (itemSizesRef.current !== null) {
    /*
     * Tracking was turned off. Drop the map. The layout callbacks are gone too, and
     * nothing would keep it up to date.
     */
    itemSizesRef.current = null;
  }

  /*
   * A horizontal list styled height: 'auto' takes the height of its tallest mounted row. Its
   * rows keep their own height instead of filling the list's, and it drops the default flex.
   */
  const autoHeight =
    horizontal &&
    numberOfColumns === 1 &&
    StyleSheet.flatten(style)?.height === 'auto';
  const autoHeightRef = useRef(autoHeight);
  autoHeightRef.current = autoHeight;
  const rowHeightsRef = useRef(new Map<string, number>());
  /*
   * The tallest mounted row. The rows are only scanned again when that row shrinks or
   * unmounts.
   */
  const tallestRowRef = useRef<{ key: string | null; height: number }>({
    key: null,
    height: 0,
  });
  const [tallestRowHeight, setTallestRowHeight] = useState(0);
  const measureTallestRow = useCallback(() => {
    const tallest = { key: null as string | null, height: 0 };
    for (const [key, height] of rowHeightsRef.current) {
      if (height > tallest.height) {
        tallest.key = key;
        tallest.height = height;
      }
    }
    tallestRowRef.current = tallest;
    setTallestRowHeight(tallest.height);
  }, []);

  const handleCellLayout = useCallback(
    (key: string, width: number, height: number) => {
      itemSizesRef.current?.set(key, horizontal ? width : height);
      if (autoHeightRef.current) {
        rowHeightsRef.current.set(key, height);
        const tallest = tallestRowRef.current;
        if (height >= tallest.height) {
          tallestRowRef.current = { key, height };
          setTallestRowHeight(height);
        } else if (key === tallest.key) {
          measureTallestRow();
        }
      }
    },
    [horizontal, measureTallestRow]
  );

  const handleCellRelease = useCallback(
    (key: string) => {
      itemSizesRef.current?.delete(key);
      if (
        rowHeightsRef.current.delete(key) &&
        key === tallestRowRef.current.key
      ) {
        measureTallestRow();
      }
    },
    [measureTallestRow]
  );
  const tracksCells = trackItemSizes || autoHeight;

  /*
   * shouldSelectItem by index and by key, read when a row asks to be selected.
   */
  const selectableRef = useRef({ source, shouldSelectItem });
  selectableRef.current = { source, shouldSelectItem };
  const canSelectIndex = useCallback((index: number) => {
    const { source: currentSource, shouldSelectItem: shouldSelect } =
      selectableRef.current;
    const item = currentSource.itemAt(index);
    return item !== undefined && (shouldSelect?.({ item, index }) ?? true);
  }, []);
  const canSelect = useCallback(
    (key: string) => {
      const index = selectableRef.current.source.indexOfKey(key);
      return index >= 0 && canSelectIndex(index);
    },
    [canSelectIndex]
  );

  const { selectedKeySet, selection, selectionStateRef, selectedIndices } =
    useRowSelection({
      source,
      store,
      selectedKeys,
      allowsMultipleSelection,
      onSelectionChange,
      canSelect,
    });

  const keySelectionEnabled =
    enableSelectionOnKeyPress && Platform.OS === 'macos';
  const keySelectionProps = useKeySelection({
    enabled: keySelectionEnabled,
    source,
    selectionStateRef,
    selection,
    canSelectIndex,
    onActivateItem,
    visibleRangeRef,
    seedAroundIndex,
    viewRef: shadowlistViewRef,
  });

  const { nativePrefetchRows, handlePrefetchChange } = usePrefetch({
    source,
    prefetchDataSource,
    prefetchRows,
  });
  const mountedHigh = mountedIndices[mountedIndices.length - 1] ?? -1;

  /*
   * The content length along the scroll axis, for onScrollToIndexFailed's average row length.
   * Native only sends it while onContentSizeChange is set. Otherwise the average is 0.
   */
  const contentLengthRef = useRef(0);
  const onContentSizeChangeRef = useRef(onContentSizeChange);
  onContentSizeChangeRef.current = onContentSizeChange;
  const handleContentSizeChange = useCallback(
    (event: { nativeEvent: ContentSizeChangeEvent }) => {
      const { width, height } = event.nativeEvent;
      contentLengthRef.current = horizontal ? width : height;
      onContentSizeChangeRef.current?.(width, height);
    },
    [horizontal]
  );

  const { handleAnchorState, requestAnchorState, restoreAnchorState } =
    useAnchorState({
      viewRef: shadowlistViewRef,
      source,
      seedAroundIndex,
    });

  const commandSourceRef = useRef<CommandSource | null>(null);
  const commandSource: CommandSource = {
    count: rowCount,
    indexOfItem: source.indexOfItem,
    highestMountedIndex: mountedHigh,
    contentLength: contentLengthRef.current,
    onScrollToIndexFailed,
    seedAroundIndex,
    releaseSeed,
    recordInteraction,
    selectIndex: (index: number) => {
      const key = source.keyAt(index);
      if (key !== undefined) selection.select(key);
    },
    deselectIndex: (index: number) => {
      const key = source.keyAt(index);
      if (key !== undefined) selection.deselect(key);
    },
    getSelectedIndices: selectedIndices,
    requestAnchorState,
    restoreAnchorState,
  };
  commandSourceRef.current = commandSource;

  useImperativeCommands(
    ref,
    shadowlistViewRef,
    itemSizesRef,
    commandSourceRef as { current: CommandSource }
  );

  /*
   * Padding from contentContainerStyle and contentInset. Along the scroll axis it goes into the
   * header and footer, across it into every row and template.
   */
  const padding = useMemo(
    () => contentPadding(contentContainerStyle, contentInset, horizontal),
    [contentContainerStyle, contentInset, horizontal]
  );
  const columnPaddings = useMemo(
    () =>
      rowPaddingStyles(
        numberOfColumns,
        padding.crossStart,
        padding.crossEnd,
        columnWrapperStyle,
        horizontal
      ),
    [
      numberOfColumns,
      padding.crossStart,
      padding.crossEnd,
      columnWrapperStyle,
      horizontal,
    ]
  );

  const hasMixedSpans = useMemo(
    () => rowSpans.some((span) => span > 1),
    [rowSpans]
  );
  const rowColumnsEventEnabled = hasMixedSpans && columnPaddings !== null;

  const nativeColumnPaddings = useMemo(
    () =>
      rowColumnsEventEnabled
        ? columnPaddings!.flatMap((paddingStyle) =>
            horizontal
              ? [
                  paddingStyle.paddingTop as number,
                  paddingStyle.paddingBottom as number,
                ]
              : [
                  paddingStyle.paddingLeft as number,
                  paddingStyle.paddingRight as number,
                ]
          )
        : [],
    [rowColumnsEventEnabled, columnPaddings, horizontal]
  );

  /* Core resolves the starting column. Styles only join its covered edge paddings. */
  const cellColumnStyles = useMemo<StyleProp<ViewStyle>[][]>(() => {
    const result: StyleProp<ViewStyle>[][] = [];
    const spans = hasMixedSpans ? new Set([1, ...rowSpans]) : [1];
    for (const span of spans) {
      const dimension: StyleProp<ViewStyle> = horizontal
        ? autoHeight
          ? null
          : numberOfColumns > 1
            ? { height: `${(100 * span) / numberOfColumns}%` }
            : styles.cellHorizontal
        : numberOfColumns > 1
          ? { width: `${(100 * span) / numberOfColumns}%` }
          : styles.cellVertical;
      const base: StyleProp<ViewStyle>[] = itemStyle
        ? [styles.cell, dimension, itemStyle]
        : [styles.cell, dimension];
      if (!columnPaddings) {
        result[span - 1] = [base];
        continue;
      }
      result[span - 1] = columnPaddings.map((leading, column) => {
        const trailing =
          columnPaddings[Math.min(column + span - 1, numberOfColumns - 1)]!;
        return [
          ...base,
          horizontal
            ? {
                paddingTop: leading.paddingTop,
                paddingBottom: trailing.paddingBottom,
              }
            : {
                paddingLeft: leading.paddingLeft,
                paddingRight: trailing.paddingRight,
              },
        ];
      });
    }
    return result;
  }, [
    hasMixedSpans,
    rowSpans,
    horizontal,
    autoHeight,
    numberOfColumns,
    itemStyle,
    columnPaddings,
  ]);

  /*
   * Precomputed sizes for rows near the screen. Native knows their real heights before
   * React renders them. Nothing when there is no getItemSizeSpec, which turns the
   * feature off on both sides. While a scroll command is on its way this spans the rows
   * between here and its target: the core needs their real heights to land on the target.
   */
  const { rowSizeSpecs, sizeSpecsVersion } = useRowSizeSpecs({
    source,
    getItemSizeSpec,
    mountedIndices,
    lookaheadRows: measureLookaheadRows,
    store,
  });

  /*
   * extraData rebuilds every mounted row when it changes. The rows compare
   * renderItem, and a new one makes them render again.
   */
  const renderItemWithExtraData = useMemo(
    () =>
      extraData === undefined
        ? renderItem
        : (info: Parameters<typeof renderItem>[0]) => renderItem(info),
    [renderItem, extraData]
  );

  const header = useMemo(
    () => renderComponent(ListHeaderComponent),
    [ListHeaderComponent]
  );

  const footer = useMemo(
    () => renderComponent(ListFooterComponent),
    [ListFooterComponent]
  );

  const empty = useMemo(
    () => renderComponent(ListEmptyComponent),
    [ListEmptyComponent]
  );

  const crossPaddingStyle = useMemo(
    () => crossPadding(padding.crossStart, padding.crossEnd, horizontal),
    [horizontal, padding.crossStart, padding.crossEnd]
  );

  /*
   * Content padding goes around the header and footer, like a ScrollView's content container.
   * Their own style then sits on a view inside. Without padding it goes on
   * the template itself and costs no extra view.
   */
  const headerPadding = useMemo(
    () => headerPaddingStyles(crossPaddingStyle, padding.leading, horizontal),
    [crossPaddingStyle, padding.leading, horizontal]
  );

  const footerPadding = useMemo(
    () => footerPaddingStyles(crossPaddingStyle, padding.trailing, horizontal),
    [crossPaddingStyle, padding.trailing, horizontal]
  );

  /*
   * The separator is inside every row. An inline React element would rebuild every mounted
   * row on each caller render. useStableReactElement keeps the previous one while it looks the same.
   * A separator component renders per row with its own props instead.
   */
  const SeparatorComponent = separatorComponentOf(ItemSeparatorComponent);
  const separator = useStableReactElement(
    useMemo(
      () => renderComponent(sharedSeparatorOf(ItemSeparatorComponent)),
      [ItemSeparatorComponent]
    )
  );
  const separatorStoreRef = useRef<SeparatorStore | null>(null);
  if (separatorStoreRef.current === null) {
    separatorStoreRef.current = new SeparatorStore();
  }
  const separatorStore = separatorStoreRef.current;

  /*
   * Rows that stick. A sectioned source has native work them out from its keys, and the prop
   * stays empty. Otherwise they come from the source or the stickyIndices prop.
   */
  const stickyRows = source.nativeSticky
    ? EMPTY_NUMBERS
    : (source.stickyIndices ?? stickyIndices ?? EMPTY_NUMBERS);
  /*
   * Without renderStickyHeaderOverlay a stickyIndices row pins as itself: the overlay draws
   * the row again. That copy has no separators to highlight.
   */
  const renderStickyRow = useCallback(
    (activeIndex: number) => {
      const item = source.itemAt(activeIndex);
      const rowKey = source.keyAt(activeIndex);
      if (item === undefined || rowKey === undefined) return null;
      return renderItemWithExtraData({
        item,
        index: activeIndex,
        separators: NO_SEPARATORS,
        selected: selectedKeySet.has(rowKey),
        select: () => selection.select(rowKey),
        deselect: () => selection.deselect(rowKey),
      });
    },
    [source, renderItemWithExtraData, selectedKeySet, selection]
  );
  const renderStickyOverlay =
    renderStickyHeaderOverlay ??
    (stickyIndices !== undefined ? renderStickyRow : undefined);
  const stickyEnabled = Boolean(
    (source.nativeSticky || stickyRows.length > 0) && renderStickyOverlay
  );

  const stickyOverlay = useMemo(
    () =>
      stickyEnabled && activeStickyIndex >= 0 && renderStickyOverlay
        ? renderStickyOverlay(activeStickyIndex)
        : null,
    [stickyEnabled, activeStickyIndex, renderStickyOverlay]
  );

  const {
    handleScrollBeginDrag,
    onStartShouldSetResponderCapture,
    onStartShouldSetResponder,
    onResponderRelease,
  } = useKeyboardDismissResponder({
    keyboardDismissMode,
    keyboardShouldPersistTaps,
    onScrollBeginDrag,
    recordInteraction,
  });

  /*
   * A drag takes the view from an animated scroll command still on its way. The rows mounted
   * at its target unmount.
   */
  const handleDragBegin = useCallback(
    (event: ScrollEvent) => {
      releaseSeed();
      handleScrollBeginDrag(event);
    },
    [releaseSeed, handleScrollBeginDrag]
  );

  /*
   * The list came to rest. An animated scroll to the end kept its rows mounted until now, since
   * the view follows rows added while it settles.
   */
  const handleMomentumEnd = useCallback(
    (event: ScrollEvent) => {
      settleSeed();
      onMomentumScrollEnd?.(event);
    },
    [settleSeed, onMomentumScrollEnd]
  );

  const scrollInset = useMemo(
    () =>
      contentInset
        ? {
            top: contentInset.top ?? 0,
            left: contentInset.left ?? 0,
            bottom: contentInset.bottom ?? 0,
            right: contentInset.right ?? 0,
          }
        : null,
    [contentInset]
  );
  const scrollHandlers = useMemo(
    () => ({
      onScroll: withScrollInset(onScroll, scrollInset),
      onScrollBeginDrag: withScrollInset(handleDragBegin, scrollInset),
      onScrollEndDrag: withScrollInset(onScrollEndDrag, scrollInset),
      onMomentumScrollBegin: withScrollInset(
        onMomentumScrollBegin,
        scrollInset
      ),
      onMomentumScrollEnd: withScrollInset(handleMomentumEnd, scrollInset),
    }),
    [
      onScroll,
      handleDragBegin,
      onScrollEndDrag,
      onMomentumScrollBegin,
      handleMomentumEnd,
      scrollInset,
    ]
  );

  const nativeDecelerationRate =
    typeof decelerationRate === 'number'
      ? decelerationRate
      : decelerationRate
        ? DECELERATION_RATES[decelerationRate]
        : 0;

  useRenderTrace({
    startRef: traceRenderStartRef,
    viewRef: shadowlistViewRef,
    source,
    renderIndices,
    refreshing,
  });

  const viewableEventEnabled =
    viewabilityPairs.length > 0 || stickyEnabled || keySelectionEnabled;

  return (
    <ShadowListView
      ref={shadowlistViewRef}
      /*
       * Native reads the header and footer size from their layout frame. In a column they
       * stretch across and a horizontal list would see a screen wide header. A row sizes them
       * by their content instead.
       */
      style={
        autoHeight
          ? [style, styles.containerHorizontal, { height: tallestRowHeight }]
          : [styles.container, style, horizontal && styles.containerHorizontal]
      }
      accessible={accessible}
      accessibilityLabel={accessibilityLabel}
      accessibilityRole={accessibilityRole}
      accessibilityHint={accessibilityHint}
      testID={testID}
      onStartShouldSetResponderCapture={onStartShouldSetResponderCapture}
      onStartShouldSetResponder={onStartShouldSetResponder}
      onResponderRelease={onResponderRelease}
      onMountedRangeChange={handleMountedRangeChange}
      {...mountedRangeProps}
      mountOverscanRows={mountOverscanRows}
      mountOverscanRowsLeading={mountOverscanRowsAhead}
      onViewabilityChange={
        viewableEventEnabled || rowColumnsEventEnabled
          ? handleViewabilityChange
          : undefined
      }
      prefetchRows={nativePrefetchRows}
      onPrefetchChange={handlePrefetchChange}
      /*
       * An undefined handler drops the JS listener, but native would still send the event
       * every frame. These flags turn that work off, leaving one event per frame that Fabric
       * can coalesce.
       */
      scrollEventEnabled={onScroll != null}
      scrollEventThrottle={scrollEventThrottle}
      viewableEventEnabled={viewableEventEnabled}
      rowColumnsEventEnabled={rowColumnsEventEnabled}
      columnPaddings={nativeColumnPaddings}
      viewableRules={viewableRules}
      viewableTimings={viewableTimings}
      viewabilityInteracted={viewabilityInteracted}
      visibleRangeEventEnabled={keySelectionEnabled}
      keysStore={store?.id ?? 0}
      keysVersion={source.keysVersion}
      // Codegen wants a string array. Native only reads it. A ReadonlyArray is fine.
      rowKeys={source.propKeys as string[]}
      nonAnchorKeys={(nonAnchorKeys ?? EMPTY_STRINGS) as string[]}
      rowSizeSpecs={rowSizeSpecs}
      sizeSpecsVersion={sizeSpecsVersion}
      inverted={inverted}
      followAppends={followAppends}
      horizontal={horizontal}
      stickyHeader={stickyHeader}
      stickyFooter={stickyFooter}
      autoHideHeader={autoHideHeader}
      autoHideFooter={autoHideFooter}
      stickyIndices={stickyRows as number[]}
      numberOfColumns={numberOfColumns}
      rowSpans={rowSpans}
      rowSpansVersion={rowSpansVersion}
      overscan={overscan}
      scrollIndex={scrollIndex}
      refreshEnabled={!!onRefresh}
      refreshing={refreshing}
      refreshColor={refreshColor}
      progressViewOffset={progressViewOffset}
      startReachedThreshold={onStartReachedThreshold}
      endReachedThreshold={onEndReachedThreshold}
      snapToItem={snapToItem}
      snapAlignment={SNAP_ALIGNMENT[snapAlignment]}
      reorderEnabled={reorderEnabled}
      dragBoardId={dragBoardId}
      dragListId={dragListId}
      dragListLabel={dragListLabel ?? accessibilityLabel ?? dragListId}
      scrollEnabled={scrollEnabled}
      showsVerticalScrollIndicator={showsVerticalScrollIndicator}
      showsHorizontalScrollIndicator={showsHorizontalScrollIndicator}
      bounces={bounces}
      decelerationRate={nativeDecelerationRate}
      scrollsToTop={scrollsToTop}
      keyboardDismissMode={keyboardDismissMode}
      nestedScrollEnabled={nestedScrollEnabled}
      onStartReached={onStartReached ? handleStartReached : undefined}
      onEndReached={onEndReached ? handleEndReached : undefined}
      onAtEndChange={onAtEndChange ? handleAtEndChange : undefined}
      {...scrollHandlers}
      contentSizeEventEnabled={onContentSizeChange != null}
      onContentSizeChange={
        onContentSizeChange ? handleContentSizeChange : undefined
      }
      onAnchorState={handleAnchorState}
      onRefresh={onRefresh ? handleRefresh : undefined}
      onRefreshSettle={onRefresh ? handleRefreshSettle : undefined}
      onDragStart={handleDragStart}
      onDragEnd={handleDragEnd}
      {...keySelectionProps}
    >
      {Boolean(header || padding.leading > 0 || ListHeaderComponentStyle) && (
        <ShadowListTemplateView
          templateType="header"
          style={headerPadding ?? ListHeaderComponentStyle}
        >
          {headerPadding && ListHeaderComponentStyle ? (
            <View style={ListHeaderComponentStyle}>{header}</View>
          ) : (
            header
          )}
        </ShadowListTemplateView>
      )}
      {rowCount === 0 && empty ? (
        <ShadowListTemplateView templateType="empty" style={crossPaddingStyle}>
          {empty}
        </ShadowListTemplateView>
      ) : (
        renderIndices.map((index) => {
          const item = source.itemAt(index);

          if (item === undefined) return null;

          const rowKey = source.keyAt(index)!;
          const last = index >= rowCount - 1;
          const span = rowSpans[index] ?? 1;
          const column = hasMixedSpans
            ? (getRowColumn(rowKey, index) ?? 0)
            : index % numberOfColumns;
          const columnStyles =
            cellColumnStyles[span - 1] ?? cellColumnStyles[0]!;

          return (
            <CellRenderer
              key={rowKey}
              item={item}
              index={index}
              rowIndex={rowIndex}
              rowKey={rowKey}
              style={columnStyles[columnStyles.length > 1 ? column : 0]}
              renderItem={renderItemWithExtraData}
              separator={last ? null : separator}
              Separator={last ? null : SeparatorComponent}
              trailingItem={
                last || SeparatorComponent === null
                  ? undefined
                  : source.itemAt(index + 1)
              }
              separatorStore={separatorStore}
              selected={selectedKeySet.has(rowKey)}
              selection={selection}
              leadingSwipeActionsForItem={leadingSwipeActionsForItem}
              trailingSwipeActionsForItem={trailingSwipeActionsForItem}
              contextMenuForItem={contextMenuForItem}
              onCellLayout={tracksCells ? handleCellLayout : undefined}
              onCellRelease={tracksCells ? handleCellRelease : undefined}
            />
          );
        })
      )}
      {Boolean(footer || padding.trailing > 0 || ListFooterComponentStyle) && (
        <ShadowListTemplateView
          templateType="footer"
          style={footerPadding ?? ListFooterComponentStyle}
        >
          {footerPadding && ListFooterComponentStyle ? (
            <View style={ListFooterComponentStyle}>{footer}</View>
          ) : (
            footer
          )}
        </ShadowListTemplateView>
      )}
      {stickyEnabled && (
        <ShadowListTemplateView templateType="sectionHeader">
          {stickyOverlay}
        </ShadowListTemplateView>
      )}
    </ShadowListView>
  );
}

const styles = StyleSheet.create({
  container: {
    flex: 1,
  },
  containerHorizontal: {
    flexDirection: 'row',
  },
  cell: {
    position: 'absolute',
  },
  cellVertical: {
    width: '100%',
  },
  cellHorizontal: {
    height: '100%',
  },
});

export const ShadowListBase = forwardRef(ShadowListBaseInner) as <ItemT>(
  props: ShadowListBaseProps<ItemT> & { ref?: Ref<ShadowListCommands> }
) => ReactElement;

/*
 * A list of data. Keys come from keyExtractor, and native gets them through the list's key
 * store, only the ones that changed.
 */
function ShadowListInner<ItemT>(
  { data, keyExtractor = defaultKeyExtractor, ...rest }: ShadowListProps<ItemT>,
  ref: Ref<ShadowListCommands>
) {
  const store = useListStore();
  const source = usePlainSource(data, keyExtractor, store);
  return <ShadowListBase {...rest} ref={ref} source={source} store={store} />;
}

const ShadowList = forwardRef(ShadowListInner) as <ItemT>(
  props: ShadowListProps<ItemT> & { ref?: Ref<ShadowListCommands> }
) => ReactElement;

export default ShadowList;
