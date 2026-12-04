import { describe, expect, it } from '@jest/globals';
import {
  MAX_FOLLOWED_APPEND,
  grownMountedRange,
  initialMountedRange,
  rangeToIndices,
  shouldReseedFromOffsetIndex,
  unionRangeIndices,
  approachedSeedRange,
} from '../virtualizer/useMountedRange';
import { SHADOWLIST_OVERSCAN } from '../virtualizer/helpers';

describe('initialMountedRange', () => {
  it('seeds around an explicit target rather than the head of the data', () => {
    const range = initialMountedRange(
      1000,
      20,
      false,
      400,
      SHADOWLIST_OVERSCAN
    );
    expect(range.low).toBe(400 - SHADOWLIST_OVERSCAN);
    expect(range.high).toBe(420);
    expect(rangeToIndices(range)).toContain(400);
  });

  it('treats every negative value as "no target", not only -2', () => {
    // -1 reads like an index sentinel and must not be mistaken for one.
    for (const off of [-1, -2, -99]) {
      expect(
        initialMountedRange(1000, 20, false, off, SHADOWLIST_OVERSCAN)
      ).toEqual({
        low: 0,
        high: 20,
      });
    }
  });

  it('anchors an inverted list to the end when it has no target', () => {
    expect(
      initialMountedRange(1000, 20, true, -2, SHADOWLIST_OVERSCAN)
    ).toEqual({
      low: 980,
      high: 999,
    });
  });

  it("seeds the mounted range from the caller's mountOverscanRows, not a fixed constant", () => {
    // A feed of full screen cards mounts one row ahead, not ten.
    expect(initialMountedRange(1000, 2, false, 400, 1)).toEqual({
      low: 399,
      high: 402,
    });
  });

  /*
   * A jump centered or aligned to the end shows the rows before the target. Mounting only
   * forward would leave that half blank until native reports.
   */
  it('seeds behind the target in proportion to viewPosition', () => {
    const centred = initialMountedRange(1000, 20, false, 400, 4, 0.5);
    expect(centred).toEqual({ low: 400 - 4 - 10, high: 410 });

    const atEnd = initialMountedRange(1000, 20, false, 400, 4, 1);
    expect(atEnd).toEqual({ low: 400 - 4 - 20, high: 400 });
  });

  it('keeps the start-aligned seed when viewPosition is omitted or zero', () => {
    const omitted = initialMountedRange(1000, 20, false, 400, 4);
    expect(initialMountedRange(1000, 20, false, 400, 4, 0)).toEqual(omitted);
    expect(omitted).toEqual({ low: 396, high: 420 });
  });

  /*
   * initialMountedRange is public. Callers passing four arguments must not get a NaN
   * range, which mounts nothing.
   */
  it('falls back to the default overscan when the caller omits it', () => {
    expect(initialMountedRange(1000, 20, false, 400)).toEqual(
      initialMountedRange(1000, 20, false, 400, SHADOWLIST_OVERSCAN)
    );
    expect(rangeToIndices(initialMountedRange(1000, 20, false, 400))).toContain(
      400
    );
  });

  it('clamps a target past the end of the data', () => {
    const range = initialMountedRange(10, 20, false, 500, SHADOWLIST_OVERSCAN);
    expect(range.high).toBe(9);
    expect(range.low).toBeGreaterThanOrEqual(0);
  });
});

describe('shouldReseedFromOffsetIndex', () => {
  /*
   * The target arrives one render after mount, and without a
   * rebuild the screen sits on rows React never rendered.
   */
  it('reseeds when a target arrives after mount', () => {
    expect(shouldReseedFromOffsetIndex(-2, 340)).toBe(true);
    expect(shouldReseedFromOffsetIndex(-1, 340)).toBe(true);
  });

  it('reseeds when the target moves to another row', () => {
    expect(shouldReseedFromOffsetIndex(340, 12)).toBe(true);
  });

  it('does not reseed while the target is unchanged', () => {
    expect(shouldReseedFromOffsetIndex(340, 340)).toBe(false);
    expect(shouldReseedFromOffsetIndex(-2, -2)).toBe(false);
  });

  // Turning the target off must not drag a reader who has scrolled away back to it.
  it('does not reseed when the target is cleared', () => {
    expect(shouldReseedFromOffsetIndex(340, -2)).toBe(false);
  });
});

describe('unionRangeIndices', () => {
  it('keeps the rows on screen mounted next to a far scroll target', () => {
    expect(
      unionRangeIndices({ low: 2, high: 5 }, { low: 40, high: 42 })
    ).toEqual([2, 3, 4, 5, 40, 41, 42]);
    expect(
      unionRangeIndices({ low: 40, high: 42 }, { low: 2, high: 5 })
    ).toEqual([2, 3, 4, 5, 40, 41, 42]);
  });

  it('merges ranges that overlap or touch into one run', () => {
    expect(unionRangeIndices({ low: 2, high: 6 }, { low: 5, high: 8 })).toEqual(
      [2, 3, 4, 5, 6, 7, 8]
    );
    expect(unionRangeIndices({ low: 2, high: 4 }, { low: 5, high: 6 })).toEqual(
      [2, 3, 4, 5, 6]
    );
    expect(unionRangeIndices({ low: 0, high: 9 }, { low: 3, high: 4 })).toEqual(
      rangeToIndices({ low: 0, high: 9 })
    );
  });

  it('ignores an empty range', () => {
    expect(
      unionRangeIndices({ low: -1, high: -1 }, { low: 3, high: 4 })
    ).toEqual([3, 4]);
    expect(
      unionRangeIndices({ low: 3, high: 4 }, { low: -1, high: -1 })
    ).toEqual([3, 4]);
  });
});

describe('approachedSeedRange', () => {
  it('adds half a first screen of rows on the side the view comes from', () => {
    expect(
      approachedSeedRange(
        { low: 146, high: 170 },
        { low: 30, high: 45 },
        200,
        20
      )
    ).toEqual({ low: 136, high: 170 });
    expect(
      approachedSeedRange(
        { low: 46, high: 70 },
        { low: 130, high: 150 },
        200,
        20
      )
    ).toEqual({ low: 46, high: 80 });
  });

  it('stays inside the rows', () => {
    expect(
      approachedSeedRange({ low: 4, high: 28 }, { low: -1, high: -1 }, 200, 20)
    ).toEqual({ low: 4, high: 28 });
    expect(
      approachedSeedRange(
        { low: 170, high: 199 },
        { low: 240, high: 260 },
        204,
        20
      )
    ).toEqual({ low: 170, high: 203 });
  });

  it('adds nothing for a target among the rows on screen', () => {
    expect(
      approachedSeedRange({ low: 36, high: 60 }, { low: 30, high: 45 }, 200, 20)
    ).toEqual({ low: 36, high: 60 });
  });
});

describe('grownMountedRange', () => {
  it('keeps a range away from the data edges as is', () => {
    expect(grownMountedRange(30, 20, false, false, 100, 10, false)).toEqual({
      low: 20,
      high: 30,
    });
  });

  it('grows a range at an edge by the leading pad', () => {
    expect(grownMountedRange(5, 20, true, false, 100, 10, false)).toEqual({
      low: 0,
      high: 20,
    });
    expect(grownMountedRange(80, 95, false, true, 100, 10, false)).toEqual({
      low: 80,
      high: 99,
    });
  });

  it('follows every appended row at the tail of an inverted list', () => {
    // 30 rows arrived past the old end at 69, more than the pad.
    expect(grownMountedRange(60, 69, false, true, 100, 10, true)).toEqual({
      low: 60,
      high: 99,
    });
    // A burst past MAX_FOLLOWED_APPEND moves the range to the tail instead.
    const size = 70 + MAX_FOLLOWED_APPEND + 100;
    expect(grownMountedRange(60, 69, false, true, size, 10, true)).toEqual({
      low: size - 1 - 9 - MAX_FOLLOWED_APPEND,
      high: size - 1,
    });
  });
});
