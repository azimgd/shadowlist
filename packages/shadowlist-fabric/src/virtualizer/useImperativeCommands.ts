import { useImperativeHandle, type ComponentRef, type Ref } from 'react';
import ShadowListView, { Commands } from '../ShadowListViewNativeComponent';
import type {
  AnchorState,
  ScrollToIndexFailedInfo,
  ScrollToIndexParams,
  ScrollToItemParams,
  ShadowListCommands,
} from '../types';
import { nativeTagOf } from './helpers';

interface ShadowListViewRef {
  current: ComponentRef<typeof ShadowListView> | null;
}

interface ItemSizesRef {
  current: Map<string, number> | null;
}

/*
 * What the commands read at call time, refreshed on every render.
 */
export interface CommandSource {
  count: number;
  indexOfItem: (item: unknown) => number;
  highestMountedIndex: number;
  contentLength: number;
  onScrollToIndexFailed: ((info: ScrollToIndexFailedInfo) => void) | undefined;
  seedAroundIndex: (
    index: number,
    viewPosition: number,
    animated?: boolean,
    end?: boolean,
    send?: () => void
  ) => void;
  releaseSeed: () => void;
  recordInteraction: () => void;
  selectIndex: (index: number) => void;
  deselectIndex: (index: number) => void;
  getSelectedIndices: () => number[];
  requestAnchorState: () => Promise<AnchorState | null>;
  restoreAnchorState: (state: AnchorState) => void;
}

interface CommandSourceRef {
  current: CommandSource;
}

/*
 * Returned when a list doesn't track sizes. Callers always get a map.
 */
const EMPTY_SIZES: ReadonlyMap<string, number> = new Map();

function clampViewPosition(viewPosition: number | undefined): number {
  // Clamp to 0 through 1, since anything else puts the row off screen.
  return Math.min(1, Math.max(0, viewPosition ?? 0));
}

/*
 * The ref commands. scrollToIndex and scrollToItem animate by default. They only read refs,
 * which keeps one set of commands for the list's life.
 */
export function useImperativeCommands(
  ref: Ref<ShadowListCommands>,
  viewRef: ShadowListViewRef,
  itemSizesRef: ItemSizesRef,
  sourceRef: CommandSourceRef
): void {
  useImperativeHandle(ref, () => {
    /*
     * Mount the rows around the target first. The command goes to native from the commit that
     * mounts them, see seedAroundIndex. With a viewPosition above 0 the rows before the target
     * fill the screen, and a list at rest has none of them mounted.
     */
    const scrollToRow = (
      index: number,
      viewPosition: number,
      viewOffset: number,
      animated: boolean
    ) => {
      if (!viewRef.current) return;
      const position = clampViewPosition(viewPosition);
      sourceRef.current.seedAroundIndex(
        index,
        position,
        animated,
        false,
        () => {
          if (!viewRef.current) return;
          Commands.scrollToRow(
            viewRef.current,
            index,
            position,
            Number.isFinite(viewOffset) ? viewOffset : 0,
            animated
          );
        }
      );
    };

    /*
     * A target the list does not hold goes to onScrollToIndexFailed. An item that is not in the
     * data has index -1.
     */
    const failScroll = (index: number, warning: string) => {
      const source = sourceRef.current;
      const count = source.count;
      const info: ScrollToIndexFailedInfo = {
        index,
        highestMeasuredFrameIndex: source.highestMountedIndex,
        averageItemLength: count > 0 ? source.contentLength / count : 0,
      };
      if (source.onScrollToIndexFailed) {
        source.onScrollToIndexFailed(info);
      } else if (__DEV__) {
        console.warn(`${warning} Pass onScrollToIndexFailed to handle this.`);
      }
    };

    const scrollToIndex = (params: ScrollToIndexParams) => {
      const { index } = params;
      if (
        !Number.isInteger(index) ||
        index < 0 ||
        index >= sourceRef.current.count
      ) {
        failScroll(
          index,
          `scrollToIndex out of range: requested index ${index} but the list has ${sourceRef.current.count} items.`
        );
        return;
      }
      scrollToRow(
        index,
        params.viewPosition ?? 0,
        params.viewOffset ?? 0,
        params.animated ?? true
      );
    };

    const scrollToItem = (params: ScrollToItemParams) => {
      const index = sourceRef.current.indexOfItem(params.item);
      if (index < 0) {
        failScroll(index, 'scrollToItem: the item is not in the data.');
        return;
      }
      scrollToRow(
        index,
        params.viewPosition ?? 0,
        params.viewOffset ?? 0,
        params.animated ?? true
      );
    };

    const scrollToOffset = (
      offsetOrParams: number | { offset: number; animated?: boolean },
      animated?: boolean
    ) => {
      if (!viewRef.current) return;
      const params =
        typeof offsetOrParams === 'number'
          ? { offset: offsetOrParams, animated: animated ?? true }
          : offsetOrParams;
      /*
       * The start is the one offset whose rows are known. Mount them before the jump. Any
       * other offset takes the view from a command still on its way.
       */
      const send = () => {
        if (!viewRef.current) return;
        Commands.scrollToOffset(
          viewRef.current,
          params.offset,
          params.animated ?? true
        );
      };
      if (params.offset <= 0 && sourceRef.current.count > 0) {
        sourceRef.current.seedAroundIndex(
          0,
          0,
          params.animated ?? true,
          false,
          send
        );
      } else {
        sourceRef.current.releaseSeed();
        send();
      }
    };

    const scrollToEnd = (
      animatedOrParams?: boolean | { animated?: boolean }
    ) => {
      if (!viewRef.current) return;
      const animated =
        typeof animatedOrParams === 'object'
          ? (animatedOrParams.animated ?? true)
          : (animatedOrParams ?? true);
      // Mount the last rows first. A host that lands at once would show them blank.
      const count = sourceRef.current.count;
      const send = () => {
        if (viewRef.current) Commands.scrollToEnd(viewRef.current, animated);
      };
      if (count > 0) {
        sourceRef.current.seedAroundIndex(count - 1, 1, animated, true, send);
      } else {
        send();
      }
    };

    return {
      setStartReachedEnabled: (enabled: boolean) => {
        if (!viewRef.current) return;
        Commands.setStartReachedEnabled(viewRef.current, enabled);
      },
      setEndReachedEnabled: (enabled: boolean) => {
        if (!viewRef.current) return;
        Commands.setEndReachedEnabled(viewRef.current, enabled);
      },
      scrollToItem,
      scrollToIndex,
      scrollToOffset: scrollToOffset as ShadowListCommands['scrollToOffset'],
      scrollToEnd: scrollToEnd as ShadowListCommands['scrollToEnd'],
      flashScrollIndicators: () => {
        if (!viewRef.current) return;
        Commands.flashScrollIndicators(viewRef.current);
      },
      recordInteraction: () => sourceRef.current.recordInteraction(),
      /*
       * The list's native view. It hosts the scroll view, which has no React instance of its
       * own under Fabric.
       */
      getNativeScrollRef: () => viewRef.current,
      getScrollResponder: () => viewRef.current,
      getScrollableNode: () => {
        const tag = nativeTagOf(viewRef.current);
        return tag === -1 ? null : tag;
      },
      getItemSize: (key: string) => itemSizesRef.current?.get(key),
      getItemSizes: () => itemSizesRef.current ?? EMPTY_SIZES,
      selectItem: (index: number) => sourceRef.current.selectIndex(index),
      deselectItem: (index: number) => sourceRef.current.deselectIndex(index),
      getSelectedIndices: () => sourceRef.current.getSelectedIndices(),
      closeSwipeActions: () => {
        if (!viewRef.current) return;
        Commands.closeSwipeActions(viewRef.current);
      },
      getAnchorState: () => sourceRef.current.requestAnchorState(),
      restoreAnchorState: (state: AnchorState) =>
        sourceRef.current.restoreAnchorState(state),
    };
  }, [viewRef, itemSizesRef, sourceRef]);
}

/*
 * Commands that call through to an inner list's ref, for lists that wrap ShadowList.
 */
export function forwardedCommands(innerRef: {
  current: ShadowListCommands | null;
}): ShadowListCommands {
  return {
    setStartReachedEnabled: (enabled) =>
      innerRef.current?.setStartReachedEnabled(enabled),
    setEndReachedEnabled: (enabled) =>
      innerRef.current?.setEndReachedEnabled(enabled),
    scrollToItem: (params) => innerRef.current?.scrollToItem(params),
    scrollToIndex: (params) => innerRef.current?.scrollToIndex(params),
    scrollToOffset: ((...args: [number, boolean?]) =>
      innerRef.current?.scrollToOffset(
        ...args
      )) as ShadowListCommands['scrollToOffset'],
    scrollToEnd: ((...args: [boolean?]) =>
      innerRef.current?.scrollToEnd(
        ...args
      )) as ShadowListCommands['scrollToEnd'],
    flashScrollIndicators: () => innerRef.current?.flashScrollIndicators(),
    recordInteraction: () => innerRef.current?.recordInteraction(),
    getNativeScrollRef: () => innerRef.current?.getNativeScrollRef() ?? null,
    getScrollResponder: () => innerRef.current?.getScrollResponder() ?? null,
    getScrollableNode: () => innerRef.current?.getScrollableNode() ?? null,
    getItemSize: (key) => innerRef.current?.getItemSize(key),
    getItemSizes: () => innerRef.current?.getItemSizes() ?? EMPTY_SIZES,
    selectItem: (index) => innerRef.current?.selectItem(index),
    deselectItem: (index) => innerRef.current?.deselectItem(index),
    getSelectedIndices: () => innerRef.current?.getSelectedIndices() ?? [],
    closeSwipeActions: () => innerRef.current?.closeSwipeActions(),
    getAnchorState: () =>
      innerRef.current?.getAnchorState() ?? Promise.resolve(null),
    restoreAnchorState: (state) => innerRef.current?.restoreAnchorState(state),
  };
}
