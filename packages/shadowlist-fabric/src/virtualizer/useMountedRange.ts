import { useCallback, useLayoutEffect, useMemo, useRef, useState } from 'react';
import type { CodegenTypes } from 'react-native';
import type { MountedRangeChangeEvent } from '../ShadowListViewNativeComponent';
import {
  mergeSortedIndices,
  SHADOWLIST_OVERSCAN,
  slTrace,
  slTraceEnabled,
} from './helpers';

/*
 * A range of rows, low to high. Mounts mountOverscanRows extra rows on each side of the screen
 * and only re-renders when the screen leaves that range.
 */
export interface MountedRange {
  low: number;
  high: number;
}

export function initialMountedRange(
  size: number,
  initial: number,
  inverted: boolean,
  offsetIndex: number,
  mountOverscanRows: number = SHADOWLIST_OVERSCAN,
  viewPosition: number = 0
): MountedRange {
  if (size <= 0) return { low: -1, high: -1 };
  /*
   * With a starting target, mount around it so it doesn't flash blank. It wins over the
   * inverted list's bottom start.
   * viewPosition decides which side of the target is on screen. Aligned to the start the
   * rows after it fill the screen, centered or at the end the rows before it. Split the
   * mounted rows the same way.
   */
  if (offsetIndex >= 0) {
    const target = Math.min(offsetIndex, size - 1);
    const before = Math.round(viewPosition * initial);
    return {
      low: Math.max(0, target - mountOverscanRows - before),
      high: Math.min(size - 1, target + (initial - before)),
    };
  }
  if (inverted) {
    return { low: Math.max(0, size - initial), high: size - 1 };
  }
  return { low: 0, high: Math.min(initial, size - 1) };
}

export function rangeToIndices(range: MountedRange): number[] {
  if (range.low < 0 || range.high < 0 || range.low > range.high) return [];
  const indices: number[] = [];
  for (let index = range.low; index <= range.high; index++) indices.push(index);
  return indices;
}

/*
 * Indices of both ranges, sorted and without duplicates. While a scroll command is on its
 * way, mount the rows around its target and keep the rows still on screen. Native jumps a
 * frame or more later, and unmounting the visible rows early would show a blank screen.
 */
export function unionRangeIndices(
  first: MountedRange,
  second: MountedRange
): number[] {
  const firstIndices = rangeToIndices(first);
  const secondIndices = rangeToIndices(second);
  if (firstIndices.length === 0) return secondIndices;
  if (secondIndices.length === 0) return firstIndices;
  const [lower, upper] =
    first.low <= second.low ? [first, second] : [second, first];
  if (upper.low <= lower.high + 1) {
    return rangeToIndices({
      low: lower.low,
      high: Math.max(lower.high, upper.high),
    });
  }
  return [...rangeToIndices(lower), ...rangeToIndices(upper)];
}

/*
 * A scroll command's rows with the rows it passes on its way in. An animated command over a
 * long way jumps close to its target first and animates only the last stretch, coming from the
 * side of the rows on screen. The rows of that stretch mount with the target's, half a first
 * screen of them, so the view never passes rows React has not mounted. A target inside the rows
 * on screen needs none.
 */
export function approachedSeedRange(
  target: MountedRange,
  onScreen: MountedRange,
  size: number,
  initial: number
): MountedRange {
  if (target.low < 0 || onScreen.low < 0 || size <= 0) return target;
  const pad = Math.ceil(initial / 2);
  if (target.low > onScreen.high) {
    return { low: Math.max(0, target.low - pad), high: target.high };
  }
  if (target.high < onScreen.low) {
    return { low: target.low, high: Math.min(size - 1, target.high + pad) };
  }
  return target;
}

/*
 * Whether a new scrollIndex should rebuild the mounted rows around it, instead of
 * where native last reported. A negative value means no target, and must not pull a reader
 * who scrolled away back to the start.
 */
export function shouldReseedFromOffsetIndex(
  previousOffsetIndex: number,
  nextOffsetIndex: number
): boolean {
  return nextOffsetIndex !== previousOffsetIndex && nextOffsetIndex >= 0;
}

/*
 * How many appended rows an inverted list at its end mounts on top of its range. A bigger
 * burst, like a reconnect syncing hundreds of messages, moves the range to the tail instead.
 * It is MAX_FOLLOWED_APPEND in the core's host/MountedRange.hpp, and coreConstants.test holds
 * the two equal.
 */
export const MAX_FOLLOWED_APPEND = 50;

/*
 * The mounted range from its edge rows' current indices. A range at an edge of the data grows
 * by up to the leading pad to take rows added past it, and a followed tail takes every append.
 * New rows at an edge mount with the new data because this runs in the render that brings it.
 * Empty, as { low: -1, high: -1 }, when an edge index is below 0 or the list has no rows.
 */
export function grownMountedRange(
  lowIndex: number,
  highIndex: number,
  lowAtStart: boolean,
  highAtEnd: boolean,
  size: number,
  mountOverscanRowsLeading: number,
  followTail: boolean
): MountedRange {
  if (lowIndex < 0 || highIndex < 0 || size <= 0) {
    return { low: -1, high: -1 };
  }
  const low = Math.min(lowIndex, highIndex);
  const high = Math.max(lowIndex, highIndex);
  const grownLow = lowAtStart
    ? Math.max(0, low - mountOverscanRowsLeading)
    : low;
  if (followTail && highAtEnd) {
    const tailHigh = size - 1;
    const tailLow = tailHigh - (high - low) - MAX_FOLLOWED_APPEND;
    return { low: Math.max(grownLow, tailLow), high: tailHigh };
  }
  return {
    low: grownLow,
    high: highAtEnd
      ? Math.min(size - 1, high + mountOverscanRowsLeading)
      : high,
  };
}

/*
 * Where the edge rows of a range are now. lowIndex and highIndex are the looked up edges, below
 * 0 for a row that left the data, and storedLow and storedHigh where native had them. A missing
 * edge sits as far from the one still there as it did before. With both gone the range stays
 * where it was, moved up to fit the rows left. The rows on screen lie between the edges, and
 * they stay mounted even when native sends no new range for the change.
 * Edges closer together than native had them mean an edge row moved, like a dragged row
 * dropped inside the range, or rows between them left. The range then keeps its length from
 * the edge that moved less, so the rows that were between the edges stay mounted.
 */
export function resolvedEdgeIndices(
  lowIndex: number,
  highIndex: number,
  storedLow: number,
  storedHigh: number,
  size: number
): MountedRange {
  if (size <= 0) return { low: -1, high: -1 };
  const span = Math.max(0, storedHigh - storedLow);
  if (lowIndex >= 0 && highIndex >= 0) {
    if (highIndex - lowIndex < span) {
      return Math.abs(lowIndex - storedLow) <= Math.abs(highIndex - storedHigh)
        ? { low: lowIndex, high: Math.min(size - 1, lowIndex + span) }
        : { low: Math.max(0, highIndex - span), high: highIndex };
    }
    return { low: lowIndex, high: highIndex };
  }
  if (lowIndex >= 0) {
    return { low: lowIndex, high: Math.min(size - 1, lowIndex + span) };
  }
  if (highIndex >= 0) {
    return { low: Math.max(0, highIndex - span), high: highIndex };
  }
  const high = Math.min(Math.max(0, storedHigh), size - 1);
  return { low: Math.max(0, high - span), high };
}

/*
 * Whether a scroll command's rows can unmount after a message from native. Its rows stay mounted
 * until a range holds the target, or they would mount again only after the view arrived and
 * leave it blank until then. An animated command sends ranges from its way there. One that lands
 * at once can still get a range from where the view was: native reports the rows it measured in
 * the commit that mounted the command's rows, before the command itself arrives, and it does
 * while an earlier command settles. range is the range of the message, or the mounted one for a
 * message without a range.
 */
export function seedHasLanded(
  targetIndex: number,
  range: MountedRange
): boolean {
  return range.low <= targetIndex && targetIndex <= range.high;
}

/*
 * Whether a message from native ends a command's seed. An animated scroll to the end is not over
 * when its rows are in a range: the core follows the end while it settles, and rows appended
 * then, like a next page loaded on arrival, take the view further. Its rows stay until the list
 * reports the end of the scroll, see settleSeed. released ends any seed.
 */
function messageEndsSeed(
  seed: SeedTarget,
  released: boolean,
  range: MountedRange | null
): boolean {
  if (released) return true;
  if (seed.end && seed.animated) return false;
  return range === null || seedHasLanded(seed.index, range);
}

/*
 * count is the number of rows and indexOfKey a key lookup that takes where the key was as a
 * hint.
 */
interface UseMountedRangeOptions {
  count: number;
  indexOfKey: (key: string, hint: number) => number;
  initialNumToRender: number;
  inverted: boolean;
  followAppends: boolean;
  scrollIndex: number;
  mountOverscanRows: number;
  mountOverscanRowsLeading: number;
}

/*
 * The props that tell native what is mounted, see ShadowListMountDriver.
 */
interface MountedRangeProps {
  mountedLow: number;
  mountedHigh: number;
  mountedSequence: number;
  mountedGeneration: number;
  seedPending: boolean;
}

interface UseMountedRangeResult {
  mountedIndices: number[];
  mountedRangeProps: MountedRangeProps;
  handleMountedRangeChange: CodegenTypes.DirectEventHandler<
    MountedRangeChangeEvent,
    never
  >;
  seedAroundIndex: (
    index: number,
    viewPosition: number,
    animated?: boolean,
    end?: boolean,
    send?: () => void
  ) => void;
  releaseSeed: () => void;
  settleSeed: () => void;
}

/*
 * Where a scrollToItem call is about to scroll to, and whether the view animates there.
 * end is a scroll to the end: it aims at the last row there is, also after rows were added.
 * previous are the commands it replaced on their way, newest first. Their rows may be the ones on
 * screen, and they stay mounted until native says where the screen is. request is the call's
 * number, see MountState.seedRequest.
 */
interface SeedTarget {
  index: number;
  viewPosition: number;
  animated: boolean;
  end: boolean;
  request: number;
  previous: ReadonlyArray<{ index: number; viewPosition: number }>;
}

/*
 * No more replaced commands than this keep their rows. Native says where the screen is after
 * every commit, which clears them, so more only pile up from calls made faster than commits.
 */
const MAX_PREVIOUS_SEEDS = 3;
const NO_PREVIOUS: SeedTarget['previous'] = [];

/*
 * The range native sent last, by its edge keys, and the sequence that tells native it was
 * applied.
 */
interface MountedKeys {
  lowKey: string;
  highKey: string;
  lowIndex: number;
  highIndex: number;
  lowAtStart: boolean;
  highAtEnd: boolean;
  sequence: number;
}

/*
 * What the hook holds. One value, so a message from native and a scroll command apply in the
 * order they were handled, whatever render comes between them.
 * mountedKeys is null until native first sends a range. Until then the range comes from
 * initialNumToRender, inverted and scrollIndex.
 * generation goes up whenever this hook rebuilds the range itself. Native drops a range it
 * built for an older one, and so does the handler.
 * commandSeed is the target of a scrollToItem call that hasn't landed yet. The prop always
 * aligns to the start, and the core prefers a command over the prop when a commit has both. So
 * it wins over scrollIndex and survives a prop change until native says the scroll landed.
 * seedRequest counts the scrollToItem calls applied, see seedAroundIndex.
 * screenKeys is a range native built for an older generation, while a command waits. It is not
 * applied, but it says where the screen was, and those rows stay mounted next to the command's.
 * Commands called faster than commits leave every range a generation behind, and the view
 * would rest on rows nothing holds.
 */
interface MountState {
  mountedKeys: MountedKeys | null;
  generation: number;
  commandSeed: SeedTarget | null;
  seedRequest: number;
  screenKeys: MountedKeys | null;
}

const INITIAL_MOUNT_STATE: MountState = {
  mountedKeys: null,
  generation: 0,
  commandSeed: null,
  seedRequest: 0,
  screenKeys: null,
};

function keysOfMessage(message: MountedRangeChangeEvent): MountedKeys {
  return {
    lowKey: message.lowKey,
    highKey: message.highKey,
    lowIndex: message.lowIndex,
    highIndex: message.highIndex,
    lowAtStart: message.lowAtStart,
    highAtEnd: message.highAtEnd,
    sequence: message.sequence,
  };
}

/*
 * A scroll command waiting for the commit that mounts its rows.
 */
interface PendingSend {
  request: number;
  send: () => void;
}

/*
 * The state after native asked for the rows around a row, for an animated scroll to an offset.
 * They mount like a command's. The generation always goes up: native waits for it as the answer,
 * also when a newer command of ours already has its rows mounted.
 */
function mountStateSeededByNative(
  state: MountState,
  index: number
): MountState {
  return {
    ...state,
    generation: state.generation + 1,
    commandSeed: state.commandSeed ?? {
      index,
      viewPosition: 0,
      animated: true,
      end: false,
      request: state.seedRequest,
      previous: NO_PREVIOUS,
    },
  };
}

/*
 * The state after a message from native. One built for an older generation changes nothing: a
 * range native sent before a scroll command is on its way, and it must neither clear the
 * command's rows nor count as its landing. released says the host gave an animated command up.
 */
export function mountStateAfterMessage(
  state: MountState,
  message: MountedRangeChangeEvent
): MountState {
  if (message.generation !== state.generation) {
    const behind =
      state.commandSeed !== null &&
      !message.landed &&
      message.generation < state.generation &&
      message.sequence > (state.screenKeys?.sequence ?? 0);
    return behind ? { ...state, screenKeys: keysOfMessage(message) } : state;
  }
  const seed = state.commandSeed;
  const seedIndex = message.seedIndex ?? -1;
  if (message.landed) {
    if (seedIndex >= 0) return mountStateSeededByNative(state, seedIndex);
    if (seed === null) return state;
    const keys = state.mountedKeys;
    const landed = messageEndsSeed(
      seed,
      message.released === true,
      keys === null ? null : { low: keys.lowIndex, high: keys.highIndex }
    );
    return landed ? { ...state, commandSeed: null } : state;
  }
  const landed =
    seed !== null &&
    messageEndsSeed(seed, message.released === true, {
      low: message.lowIndex,
      high: message.highIndex,
    });
  const next: MountState = {
    ...state,
    mountedKeys: keysOfMessage(message),
    screenKeys: null,
    // The range holds the rows on screen. The replaced commands' rows are no longer needed.
    commandSeed:
      seed === null || landed
        ? null
        : seed.previous.length === 0
          ? seed
          : { ...seed, previous: NO_PREVIOUS },
  };
  return seedIndex >= 0 ? mountStateSeededByNative(next, seedIndex) : next;
}

/*
 * Decides which rows are mounted. Native moves the range along with the visible rows, paces
 * its overscan on display frames and sends each range by its edge keys. This hook applies it,
 * and only works out what has to change in the same render: the initial range, the rows around
 * a new scroll target, and how the edges grow with rows added past them.
 */
export function useMountedRange({
  count,
  indexOfKey,
  initialNumToRender,
  inverted,
  followAppends,
  scrollIndex,
  mountOverscanRows,
  mountOverscanRowsLeading,
}: UseMountedRangeOptions): UseMountedRangeResult {
  const [
    { mountedKeys, generation, commandSeed, seedRequest, screenKeys },
    setMountState,
  ] = useState(INITIAL_MOUNT_STATE);

  /*
   * scrollIndex is the row the core scrolls to, and we mount around it. If we did
   * that only on mount, a later change would scroll to rows React never mounted and the list
   * stayed blank until native reported again. That's common, for example a chat that finds
   * its first unread message after loading. So treat a change like a mount and rebuild the
   * range around the new target in the same commit that scrolls there.
   */
  const [seededScrollIndex, setSeededScrollIndex] = useState(scrollIndex);
  if (seededScrollIndex !== scrollIndex) {
    const reseed = shouldReseedFromOffsetIndex(seededScrollIndex, scrollIndex);
    setSeededScrollIndex(scrollIndex);
    if (reseed) {
      setMountState((state) => ({
        ...state,
        mountedKeys: null,
        generation: state.generation + 1,
      }));
    }
  }

  /*
   * Keep the stored range. The rows on screen stay mounted next to the target's until the
   * jump lands, then the next range replaces them. A command that replaces one still on its way
   * keeps that one's rows too: the view may rest on them.
   * send passes the command to native. It runs in the commit that mounts the rows, so native
   * never scrolls to them first. A touch that moves, like a drag along a section index, renders
   * later than it calls, and a command sent from the call would get there before its rows.
   */
  const requestRef = useRef(0);
  const sentRequestRef = useRef(0);
  const pendingSendsRef = useRef<PendingSend[]>([]);
  const seedAroundIndex = useCallback(
    (
      index: number,
      viewPosition: number,
      animated: boolean = false,
      end: boolean = false,
      send?: () => void
    ) => {
      const request = ++requestRef.current;
      if (send) pendingSendsRef.current.push({ request, send });
      setMountState((state) => {
        /*
         * The view can only rest on the rows of a command native was sent. One replaced before
         * its commit never moved the view. The ones replaced before it stay: no range has said
         * where the screen is since.
         */
        const replaced = state.commandSeed;
        let previous = NO_PREVIOUS;
        if (replaced !== null) {
          previous =
            replaced.request <= sentRequestRef.current
              ? [
                  {
                    index: replaced.index,
                    viewPosition: replaced.viewPosition,
                  },
                  ...replaced.previous,
                ].slice(0, MAX_PREVIOUS_SEEDS)
              : replaced.previous;
        }
        return {
          ...state,
          generation: state.generation + 1,
          seedRequest: Math.max(state.seedRequest, request),
          screenKeys: replaced === null ? null : state.screenKeys,
          commandSeed: {
            index,
            viewPosition,
            animated,
            end,
            request,
            previous,
          },
        };
      });
    },
    []
  );

  useLayoutEffect(() => {
    sentRequestRef.current = seedRequest;
    const pending = pendingSendsRef.current;
    if (pending.length === 0 || pending[0]!.request > seedRequest) return;
    pendingSendsRef.current = pending.filter(
      (entry) => entry.request > seedRequest
    );
    // Commands called before one commit replace each other. Native gets the newest.
    const due = pending.filter((entry) => entry.request <= seedRequest);
    due[due.length - 1]?.send();
  }, [seedRequest]);

  /*
   * An animated command given up on its way never lands. A drag or another scroll takes the
   * view elsewhere, and the rows at the target unmount.
   */
  const releaseSeed = useCallback(() => {
    setMountState((state) =>
      state.commandSeed === null ? state : { ...state, commandSeed: null }
    );
  }, []);

  /*
   * The list came to rest after an animated scroll. A scroll to the end is over, and by now the
   * range holds the rows it rests on.
   */
  const settleSeed = useCallback(() => {
    setMountState((state) =>
      state.commandSeed?.end ? { ...state, commandSeed: null } : state
    );
  }, []);

  /*
   * The row a pending command aims at, the last row for a scroll to the end.
   */
  const seedIndex =
    commandSeed === null ? -1 : commandSeed.end ? count - 1 : commandSeed.index;

  /*
   * The stored edge keys as an index range in the current data, or the initial range before
   * the first range from native. An edge row that was deleted is stood in for, see
   * resolvedEdgeIndices.
   */
  const range = useMemo((): MountedRange => {
    if (mountedKeys !== null) {
      /*
       * Where native had the edge rows is right while the data is the same, and close after
       * most changes. The lookup rarely leaves the rows around them.
       */
      const edges = resolvedEdgeIndices(
        indexOfKey(mountedKeys.lowKey, mountedKeys.lowIndex),
        indexOfKey(mountedKeys.highKey, mountedKeys.highIndex),
        mountedKeys.lowIndex,
        mountedKeys.highIndex,
        count
      );
      return grownMountedRange(
        edges.low,
        edges.high,
        mountedKeys.lowAtStart,
        mountedKeys.highAtEnd,
        count,
        mountOverscanRowsLeading,
        inverted && followAppends
      );
    }
    if (commandSeed !== null) {
      return initialMountedRange(
        count,
        initialNumToRender,
        inverted,
        seedIndex,
        mountOverscanRows,
        commandSeed.viewPosition
      );
    }
    return initialMountedRange(
      count,
      initialNumToRender,
      inverted,
      scrollIndex,
      mountOverscanRows
    );
  }, [
    mountedKeys,
    indexOfKey,
    count,
    initialNumToRender,
    inverted,
    followAppends,
    scrollIndex,
    commandSeed,
    seedIndex,
    mountOverscanRows,
    mountOverscanRowsLeading,
  ]);

  const mountedIndices = useMemo(() => {
    if (commandSeed === null) return rangeToIndices(range);
    const seedRange = (index: number, viewPosition: number) =>
      initialMountedRange(
        count,
        initialNumToRender,
        inverted,
        index,
        mountOverscanRows,
        viewPosition
      );
    const target = seedRange(seedIndex, commandSeed.viewPosition);
    /*
     * A list resting where it opened has had no range from native. Its rows on screen are
     * still the initial ones and stay mounted until the jump lands.
     */
    const onScreen =
      mountedKeys === null
        ? initialMountedRange(
            count,
            initialNumToRender,
            inverted,
            scrollIndex,
            mountOverscanRows
          )
        : range;
    const seeded = commandSeed.animated
      ? approachedSeedRange(target, onScreen, count, initialNumToRender)
      : target;
    let indices = unionRangeIndices(onScreen, seeded);
    for (const previous of commandSeed.previous) {
      indices = mergeSortedIndices(
        indices,
        rangeToIndices(seedRange(previous.index, previous.viewPosition))
      );
    }
    if (screenKeys !== null) {
      indices = mergeSortedIndices(
        indices,
        rangeToIndices(
          resolvedEdgeIndices(
            indexOfKey(screenKeys.lowKey, screenKeys.lowIndex),
            indexOfKey(screenKeys.highKey, screenKeys.highIndex),
            screenKeys.lowIndex,
            screenKeys.highIndex,
            count
          )
        )
      );
    }
    return indices;
  }, [
    range,
    mountedKeys,
    commandSeed,
    screenKeys,
    indexOfKey,
    seedIndex,
    count,
    initialNumToRender,
    inverted,
    scrollIndex,
    mountOverscanRows,
  ]);

  const mountedRangeProps = useMemo<MountedRangeProps>(
    () => ({
      mountedLow: range.low,
      mountedHigh: range.high,
      mountedSequence: mountedKeys?.sequence ?? 0,
      mountedGeneration: generation,
      seedPending: commandSeed !== null,
    }),
    [range, mountedKeys, generation, commandSeed]
  );

  const handleMountedRangeChange: CodegenTypes.DirectEventHandler<
    MountedRangeChangeEvent,
    never
  > = useCallback((event) => {
    const message = event.nativeEvent;
    if (slTraceEnabled()) {
      slTrace(
        message.landed
          ? `vis landed gen=${message.generation}`
          : `vis apply keys=${message.lowKey}..${message.highKey} seq=${message.sequence} gen=${message.generation}`
      );
    }
    // Returning the same state skips the re-render.
    setMountState((state) => mountStateAfterMessage(state, message));
  }, []);

  return {
    mountedIndices,
    mountedRangeProps,
    handleMountedRangeChange,
    seedAroundIndex,
    releaseSeed,
    settleSeed,
  };
}
