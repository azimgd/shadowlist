import { createRef, type ComponentType, type ReactElement } from 'react';
import { Text } from 'react-native';
import {
  afterEach,
  beforeEach,
  describe,
  expect,
  it,
  jest,
} from '@jest/globals';
import TestRenderer, { act, type ReactTestRenderer } from 'react-test-renderer';
import ShadowList from '../ShadowList';
import { Commands } from '../ShadowListViewNativeComponent';
import type { ShadowListCommands } from '../types';
import { setShadowListStoreModule } from '../virtualizer/nativeStore';
import { resolvedEdgeIndices } from '../virtualizer/useMountedRange';

/*
 * Records the props of every render of the native list view.
 */
type MockProps = Record<string, unknown>;
type MockHostComponent = ComponentType<MockProps>;

const mockRenders = {
  list: [] as MockProps[],
};

jest.mock('../ShadowListViewNativeComponent', () => {
  const actual = jest.requireActual<
    typeof import('../ShadowListViewNativeComponent')
  >('../ShadowListViewNativeComponent');
  const Host = actual.default as unknown as MockHostComponent;
  function RecordingListView(props: MockProps) {
    mockRenders.list.push(props);
    return <Host {...props} />;
  }
  return { __esModule: true, ...actual, default: RecordingListView };
});

interface Row {
  id: string;
}

function rowsOf(count: number): Row[] {
  return Array.from({ length: count }, (_, index) => ({ id: `r${index}` }));
}

const MANY = rowsOf(200);

function keyOf(row: Row) {
  return row.id;
}

function renderRow({ item }: { item: Row }) {
  return <Text>{item.id}</Text>;
}

let renderer: ReactTestRenderer | null = null;

/*
 * Mounts with a native view behind the list's ref, which the scroll commands need.
 */
async function mount(tree: ReactElement) {
  await act(async () => {
    renderer = TestRenderer.create(tree, { createNodeMock: () => ({}) });
  });
}

async function update(tree: ReactElement) {
  await act(async () => {
    renderer!.update(tree);
  });
}

function listProps(): MockProps {
  return mockRenders.list[mockRenders.list.length - 1]!;
}

type ListEventHandler = (event: { nativeEvent: unknown }) => void;

async function sendToList(name: string, nativeEvent: unknown) {
  await act(async () => {
    (listProps()[name] as ListEventHandler)({ nativeEvent });
  });
}

function mountedCellKeys(): string[] {
  const children = (listProps().children as unknown[]).flat(2) as {
    props?: { rowKey?: string };
  }[];
  return children
    .map((child) => child?.props?.rowKey)
    .filter((key): key is string => typeof key === 'string');
}

function rangeEvent(
  low: number,
  high: number,
  sequence: number,
  generation: number
) {
  return {
    lowKey: `r${low}`,
    highKey: `r${high}`,
    lowIndex: low,
    highIndex: high,
    lowAtStart: false,
    highAtEnd: false,
    sequence,
    generation,
    landed: false,
  };
}

beforeEach(() => {
  setShadowListStoreModule(null);
  jest.spyOn(Commands, 'scrollToRow').mockImplementation(() => {});
  jest.spyOn(Commands, 'scrollToEnd').mockImplementation(() => {});
  jest.spyOn(Commands, 'scrollToOffset').mockImplementation(() => {});
});

afterEach(async () => {
  await act(async () => {
    renderer?.unmount();
  });
  renderer = null;
  mockRenders.list = [];
  jest.restoreAllMocks();
  setShadowListStoreModule(undefined);
});

describe('resolvedEdgeIndices', () => {
  it('keeps both edges that are still in the data', () => {
    expect(resolvedEdgeIndices(32, 47, 30, 45, 200)).toEqual({
      low: 32,
      high: 47,
    });
  });

  it('keeps the rows between the edges when an edge row moved', () => {
    // The low edge row was dropped inside the range, then past its end.
    expect(resolvedEdgeIndices(27, 45, 0, 45, 60)).toEqual({
      low: 0,
      high: 45,
    });
    expect(resolvedEdgeIndices(50, 44, 0, 45, 60)).toEqual({
      low: 0,
      high: 44,
    });
    // The high edge row was dropped inside the range, then before its start.
    expect(resolvedEdgeIndices(10, 20, 10, 45, 60)).toEqual({
      low: 10,
      high: 45,
    });
    expect(resolvedEdgeIndices(11, 0, 10, 45, 60)).toEqual({
      low: 11,
      high: 46,
    });
  });

  it('keeps its length when rows between the edges left', () => {
    expect(resolvedEdgeIndices(30, 40, 30, 45, 200)).toEqual({
      low: 30,
      high: 45,
    });
    expect(resolvedEdgeIndices(30, 40, 30, 45, 42)).toEqual({
      low: 30,
      high: 41,
    });
  });

  it('puts a missing edge as far from the other as it was', () => {
    expect(resolvedEdgeIndices(100, -1, 100, 130, 199)).toEqual({
      low: 100,
      high: 130,
    });
    expect(resolvedEdgeIndices(-1, 129, 100, 130, 199)).toEqual({
      low: 99,
      high: 129,
    });
    expect(resolvedEdgeIndices(190, -1, 190, 199, 195)).toEqual({
      low: 190,
      high: 194,
    });
    expect(resolvedEdgeIndices(-1, 4, 0, 10, 50)).toEqual({ low: 0, high: 4 });
  });

  it('keeps the range where it was when both edges are gone', () => {
    expect(resolvedEdgeIndices(-1, -1, 100, 130, 198)).toEqual({
      low: 100,
      high: 130,
    });
    expect(resolvedEdgeIndices(-1, -1, 480, 499, 30)).toEqual({
      low: 10,
      high: 29,
    });
    expect(resolvedEdgeIndices(-1, -1, -1, -1, 30)).toEqual({
      low: 0,
      high: 0,
    });
  });

  it('is empty without rows', () => {
    expect(resolvedEdgeIndices(-1, -1, 3, 9, 0)).toEqual({ low: -1, high: -1 });
  });
});

describe('a deleted edge row of the mounted range', () => {
  const tree = (data: Row[]) => (
    <ShadowList data={data} renderItem={renderRow} keyExtractor={keyOf} />
  );
  const without = (...ids: string[]) =>
    MANY.filter((row) => !ids.includes(row.id));

  beforeEach(async () => {
    await mount(tree(MANY));
    await sendToList('onMountedRangeChange', rangeEvent(100, 130, 1, 0));
    expect(listProps()).toMatchObject({ mountedLow: 100, mountedHigh: 130 });
  });

  it('keeps the rows on screen mounted when the high edge goes', async () => {
    await update(tree(without('r130')));
    expect(listProps()).toMatchObject({
      mountedLow: 100,
      mountedHigh: 130,
      mountedSequence: 1,
    });
    const keys = mountedCellKeys();
    expect(keys[0]).toBe('r100');
    expect(keys).toContain('r115');
    expect(keys).not.toContain('r0');
  });

  it('keeps the rows on screen mounted when the low edge goes', async () => {
    await update(tree(without('r100')));
    expect(listProps()).toMatchObject({ mountedLow: 99, mountedHigh: 129 });
    const keys = mountedCellKeys();
    expect(keys).toContain('r115');
    expect(keys[keys.length - 1]).toBe('r130');
    expect(keys).not.toContain('r0');
  });

  it('keeps the rows on screen mounted when both edges go', async () => {
    await update(tree(without('r100', 'r130')));
    expect(listProps()).toMatchObject({ mountedLow: 100, mountedHigh: 130 });
    expect(mountedCellKeys()).toContain('r115');
    expect(mountedCellKeys()).not.toContain('r0');
  });
});

describe('a scroll command seed', () => {
  it('survives a range native sent before the command and ends when the jump lands', async () => {
    const ref = createRef<ShadowListCommands>();
    await mount(
      <ShadowList
        ref={ref}
        data={MANY}
        renderItem={renderRow}
        keyExtractor={keyOf}
      />
    );
    await sendToList('onMountedRangeChange', rangeEvent(30, 45, 1, 0));
    await act(async () => {
      ref.current!.scrollToIndex({ index: 150, animated: false });
    });
    expect(Commands.scrollToRow).toHaveBeenCalledTimes(1);
    expect(listProps()).toMatchObject({
      seedPending: true,
      mountedGeneration: 1,
      mountedLow: 30,
      mountedHigh: 45,
    });
    expect(mountedCellKeys()).toEqual(
      expect.arrayContaining(['r30', 'r45', 'r150'])
    );

    // Built before the command: neither applied nor taken for the landing.
    await sendToList('onMountedRangeChange', rangeEvent(31, 46, 2, 0));
    expect(listProps()).toMatchObject({
      seedPending: true,
      mountedLow: 30,
      mountedHigh: 45,
      mountedSequence: 1,
    });
    expect(mountedCellKeys()).toContain('r150');

    /*
     * A report from where the view still is, like the one of the commit that mounted the
     * command's rows, and a range measured there: the command has not arrived yet.
     */
    await sendToList('onMountedRangeChange', {
      ...rangeEvent(0, 0, 0, 1),
      lowKey: '',
      highKey: '',
      landed: true,
    });
    expect(listProps()).toMatchObject({ seedPending: true });
    await sendToList('onMountedRangeChange', rangeEvent(32, 47, 3, 1));
    expect(listProps()).toMatchObject({
      seedPending: true,
      mountedLow: 32,
      mountedHigh: 47,
    });
    expect(mountedCellKeys()).toContain('r150');

    await sendToList('onMountedRangeChange', rangeEvent(146, 170, 4, 1));
    expect(listProps()).toMatchObject({
      seedPending: false,
      mountedLow: 146,
      mountedHigh: 170,
      mountedSequence: 4,
    });
    expect(mountedCellKeys()).not.toContain('r30');
  });

  it('sends the command to native once its rows are mounted', async () => {
    const ref = createRef<ShadowListCommands>();
    await mount(
      <ShadowList
        ref={ref}
        data={MANY}
        renderItem={renderRow}
        keyExtractor={keyOf}
      />
    );
    await sendToList('onMountedRangeChange', rangeEvent(30, 45, 1, 0));
    const mountedAtSend: string[][] = [];
    (Commands.scrollToRow as jest.Mock).mockImplementation(() => {
      mountedAtSend.push(mountedCellKeys());
    });
    await act(async () => {
      ref.current!.scrollToIndex({ index: 150, animated: false });
    });
    expect(mountedAtSend).toHaveLength(1);
    expect(mountedAtSend[0]).toContain('r150');
  });

  it('keeps the rows of a range built before a command that replaced another', async () => {
    const ref = createRef<ShadowListCommands>();
    await mount(
      <ShadowList
        ref={ref}
        data={MANY}
        renderItem={renderRow}
        keyExtractor={keyOf}
      />
    );
    await sendToList('onMountedRangeChange', rangeEvent(30, 45, 1, 0));
    await act(async () => {
      ref.current!.scrollToIndex({ index: 60, animated: false });
    });
    await act(async () => {
      ref.current!.scrollToIndex({ index: 100, animated: false });
    });
    await act(async () => {
      ref.current!.scrollToIndex({ index: 190, animated: false });
    });
    // The view went to the first command's rows, and native says so a generation late.
    await sendToList('onMountedRangeChange', rangeEvent(56, 80, 2, 2));
    await act(async () => {
      ref.current!.scrollToIndex({ index: 5, animated: false });
    });
    await act(async () => {
      ref.current!.scrollToIndex({ index: 140, animated: false });
    });
    expect(listProps()).toMatchObject({
      seedPending: true,
      mountedLow: 30,
      mountedHigh: 45,
      mountedSequence: 1,
    });
    expect(mountedCellKeys()).toEqual(
      expect.arrayContaining(['r56', 'r80', 'r140'])
    );
  });

  it('survives an older range handled before the seed renders', async () => {
    const ref = createRef<ShadowListCommands>();
    await mount(
      <ShadowList
        ref={ref}
        data={MANY}
        renderItem={renderRow}
        keyExtractor={keyOf}
      />
    );
    await sendToList('onMountedRangeChange', rangeEvent(30, 45, 1, 0));
    const handler = listProps().onMountedRangeChange as ListEventHandler;
    await act(async () => {
      ref.current!.scrollToIndex({ index: 150, animated: false });
      handler({ nativeEvent: rangeEvent(31, 46, 2, 0) });
    });
    expect(listProps()).toMatchObject({
      seedPending: true,
      mountedGeneration: 1,
      mountedSequence: 1,
    });
    expect(mountedCellKeys()).toContain('r150');
  });

  const landedEvent = (generation: number) => ({
    ...rangeEvent(0, 0, 0, generation),
    lowKey: '',
    highKey: '',
    landed: true,
  });

  async function mountAndAnimateTo(index: number) {
    const ref = createRef<ShadowListCommands>();
    await mount(
      <ShadowList
        ref={ref}
        data={MANY}
        renderItem={renderRow}
        keyExtractor={keyOf}
      />
    );
    await sendToList('onMountedRangeChange', rangeEvent(30, 45, 1, 0));
    await act(async () => {
      ref.current!.scrollToIndex({ index, animated: true });
    });
    expect(listProps()).toMatchObject({ seedPending: true });
    return ref;
  }

  it('of an animated command keeps the target rows through the ranges on the way', async () => {
    await mountAndAnimateTo(150);

    // The first frames of the animation stay inside the mounted range.
    await sendToList('onMountedRangeChange', landedEvent(1));
    expect(listProps()).toMatchObject({ seedPending: true });
    expect(mountedCellKeys()).toContain('r150');

    await sendToList('onMountedRangeChange', rangeEvent(60, 80, 2, 1));
    expect(listProps()).toMatchObject({
      seedPending: true,
      mountedLow: 60,
      mountedHigh: 80,
      mountedSequence: 2,
    });
    expect(mountedCellKeys()).toEqual(
      expect.arrayContaining(['r60', 'r80', 'r150'])
    );

    await sendToList('onMountedRangeChange', rangeEvent(146, 170, 3, 1));
    expect(listProps()).toMatchObject({
      seedPending: false,
      mountedLow: 146,
      mountedHigh: 170,
    });
    expect(mountedCellKeys()).not.toContain('r60');
  });

  it('of an animated command ends on a report inside a range that holds the target', async () => {
    await mountAndAnimateTo(40);
    await sendToList('onMountedRangeChange', landedEvent(1));
    expect(listProps()).toMatchObject({ seedPending: false });
  });

  it('of an animated command ends when a drag takes the view', async () => {
    await mountAndAnimateTo(150);
    await sendToList('onMountedRangeChange', rangeEvent(60, 80, 2, 1));
    expect(mountedCellKeys()).toContain('r150');

    await sendToList('onScrollBeginDrag', { contentOffset: { x: 0, y: 0 } });
    expect(listProps()).toMatchObject({ seedPending: false });
    expect(mountedCellKeys()).not.toContain('r150');
  });

  it('of an animated command ends when a scroll to an offset replaces it', async () => {
    const ref = await mountAndAnimateTo(150);
    await act(async () => {
      ref.current!.scrollToOffset({ offset: 400, animated: false });
    });
    expect(listProps()).toMatchObject({ seedPending: false });
    expect(mountedCellKeys()).not.toContain('r150');
  });

  it('of an animated command ends when the host gave the command up', async () => {
    await mountAndAnimateTo(150);
    // A scroll to top took the view: the range it sends does not hold the target.
    await sendToList('onMountedRangeChange', {
      ...rangeEvent(20, 40, 2, 1),
      released: true,
    });
    expect(listProps()).toMatchObject({
      seedPending: false,
      mountedLow: 20,
      mountedHigh: 40,
    });
    expect(mountedCellKeys()).not.toContain('r150');
  });

  it('of an animated command mounts the rows it passes on its way in', async () => {
    await mountAndAnimateTo(150);
    // The view comes from above: half a first screen of rows before the target's.
    const keys = mountedCellKeys();
    expect(keys).toEqual(expect.arrayContaining(['r136', 'r146', 'r170']));
    expect(keys).not.toContain('r135');
    expect(keys).not.toContain('r171');
  });

  it('keeps the rows of a command it replaced until native says where the screen is', async () => {
    const ref = await mountAndAnimateTo(150);
    // The view may rest on the first command's rows when the second arrives.
    await act(async () => {
      ref.current!.scrollToIndex({ index: 90, animated: false });
    });
    expect(listProps()).toMatchObject({
      seedPending: true,
      mountedGeneration: 2,
    });
    expect(mountedCellKeys()).toEqual(
      expect.arrayContaining(['r30', 'r90', 'r150'])
    );
    await sendToList('onMountedRangeChange', rangeEvent(86, 110, 2, 2));
    expect(listProps()).toMatchObject({ seedPending: false });
    expect(mountedCellKeys()).not.toContain('r150');
  });

  it('mounts the rows native asks for, for an animated scroll to an offset', async () => {
    const ref = await mountAndAnimateTo(150);
    await act(async () => {
      ref.current!.scrollToOffset({ offset: 9000, animated: true });
    });
    expect(listProps()).toMatchObject({
      seedPending: false,
      mountedGeneration: 1,
    });
    // The core found row 120 at that offset. The answer is a new generation.
    await sendToList('onMountedRangeChange', {
      ...landedEvent(1),
      seedIndex: 120,
    });
    expect(listProps()).toMatchObject({
      seedPending: true,
      mountedGeneration: 2,
      mountedLow: 30,
      mountedHigh: 45,
    });
    expect(mountedCellKeys()).toEqual(
      expect.arrayContaining(['r30', 'r106', 'r120', 'r140'])
    );
    // The same request on a later message of the old generation is not taken twice.
    await sendToList('onMountedRangeChange', {
      ...rangeEvent(31, 46, 2, 1),
      seedIndex: 120,
    });
    expect(listProps()).toMatchObject({ mountedGeneration: 2 });
    await sendToList('onMountedRangeChange', rangeEvent(116, 140, 3, 2));
    expect(listProps()).toMatchObject({ seedPending: false });
  });
});

describe('an animated scroll to the end', () => {
  const tree = (
    data: Row[],
    ref: { current: ShadowListCommands | null },
    onMomentumScrollEnd?: () => void
  ) => (
    <ShadowList
      ref={ref}
      data={data}
      renderItem={renderRow}
      keyExtractor={keyOf}
      onMomentumScrollEnd={onMomentumScrollEnd}
    />
  );

  it('keeps the last rows mounted, also rows added on the way, until the list rests', async () => {
    const ref = createRef<ShadowListCommands>();
    const onMomentumScrollEnd = jest.fn();
    await mount(tree(MANY, ref, onMomentumScrollEnd));
    await sendToList('onMountedRangeChange', rangeEvent(30, 45, 1, 0));
    await act(async () => {
      ref.current!.scrollToEnd({ animated: true });
    });
    expect(mountedCellKeys()).toContain('r199');

    // The view arrived, and the core still follows the end while it settles.
    await sendToList('onMountedRangeChange', rangeEvent(180, 199, 2, 1));
    expect(listProps()).toMatchObject({ seedPending: true });

    // The next page arrives. The view goes on to its last rows, and they are mounted.
    await update(tree(rowsOf(250), ref, onMomentumScrollEnd));
    expect(mountedCellKeys()).toEqual(
      expect.arrayContaining(['r199', 'r225', 'r249'])
    );

    await sendToList('onMountedRangeChange', rangeEvent(230, 249, 3, 1));
    await sendToList('onMomentumScrollEnd', { contentOffset: { x: 0, y: 0 } });
    expect(onMomentumScrollEnd).toHaveBeenCalledTimes(1);
    expect(listProps()).toMatchObject({
      seedPending: false,
      mountedLow: 230,
    });
    expect(mountedCellKeys()).not.toContain('r199');
  });

  it('ends at once without the animation', async () => {
    const ref = createRef<ShadowListCommands>();
    await mount(tree(MANY, ref));
    await sendToList('onMountedRangeChange', rangeEvent(30, 45, 1, 0));
    await act(async () => {
      ref.current!.scrollToEnd({ animated: false });
    });
    expect(listProps()).toMatchObject({ seedPending: true });
    await sendToList('onMountedRangeChange', rangeEvent(180, 199, 2, 1));
    expect(listProps()).toMatchObject({ seedPending: false });
  });
});
