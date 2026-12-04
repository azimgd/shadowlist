#pragma once

#include <shadowlist-core/Container.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace azimgd::shadowlist {

/*
 * A scroll position that survives data changes: the row at the viewport start, by key, and
 * how far the viewport start is past the row's leading edge.
 */
struct AnchorState {
  std::string key;
  double offset = 0.0;
};

/*
 * The row at the viewport start for an offset along the scroll axis, or nothing before the
 * first layout. The row nearest the viewport start that still reaches into it wins, and in a
 * grid the first column's row wins a tie.
 */
std::optional<AnchorState> anchorStateAt(const Container& core, double offset);

/*
 * Where a scroll to a row aims with the core's current sizes: the row placed at viewPosition
 * and moved viewOffset further, inside 0 and maxOffset. Unmeasured rows use their estimates.
 */
double rowTargetOffset(
  const Container& core,
  std::size_t index,
  double viewPosition,
  double viewOffset,
  double windowAlong,
  double maxOffset);

/*
 * Where a scroll command aims with the core's current sizes, for a host that animates toward
 * it before the core lands exactly. SCROLL_TO_END_INDEX aims at the end and SCROLL_TO_OFFSET_INDEX
 * at the offset in viewOffset. Returns nothing for an index past the rows.
 */
std::optional<double>
commandTargetOffset(const Container& core, std::size_t commandIndex, double viewPosition, double viewOffset);

/*
 * The row at an offset along the scroll axis: the one reaching furthest back that still covers
 * it, the last row for an offset past them all, or UNDEFINED_INDEX without rows.
 */
std::size_t rowIndexAtOffset(const Container& core, double offset);

/*
 * An animated command further away than this many windows does not animate the whole way.
 */
constexpr double FAR_COMMAND_WINDOWS = 2.0;

/*
 * Where a far animated scroll command starts its animation. A renderer that mounts its own rows,
 * like React, cannot mount them at the speed of an animation across the whole list, and the view
 * would fly over rows that are not there. The view jumps close to the target first, on the side
 * it comes from, and animates the last stretch of at most one window over rows already mounted.
 * offset is where the view is, target where the command lands and mountedRows the rows the
 * renderer has mounted, ascending. Returns nothing for a command within FAR_COMMAND_WINDOWS
 * windows, or when the mounted rows around the target do not fill its window: the animation
 * then goes the whole way. The content before the first row and after the last counts as filled.
 */
std::optional<double>
commandApproachOffset(const Container& core, double offset, double target, const std::vector<std::size_t>& mountedRows);

/*
 * Where a page scroll lands: one window toward the end for a positive direction, toward the
 * start for a negative one, inside 0 and maxOffset. Accessibility page scrolls use it.
 */
double pageScrollTarget(double offset, double windowAlong, double maxOffset, int direction);

}
