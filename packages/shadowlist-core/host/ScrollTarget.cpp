#include <shadowlist-core/host/ScrollTarget.hpp>

#include <shadowlist-core/Constants.hpp>

#include <algorithm>
#include <cmath>

namespace azimgd::shadowlist {

std::optional<AnchorState> anchorStateAt(const Container& core, double offset) {
  IndexRange measured = core.getMeasuredRange();
  const auto& rows = core.revision.rows;
  if (measured.isEmpty() || rows.empty()) {
    return std::nullopt;
  }
  std::size_t low = measured.low;
  std::size_t high = std::min(measured.high, rows.size() - 1);
  std::size_t best = UNDEFINED_INDEX;
  for (std::size_t index = low; index <= high; ++index) {
    double leading = core.getRowOffset(index);
    if (leading + core.getRowSize(index) <= offset) {
      continue;
    }
    if (best == UNDEFINED_INDEX || leading < core.getRowOffset(best)) {
      best = index;
    }
  }
  if (best == UNDEFINED_INDEX) {
    return std::nullopt;
  }
  return AnchorState{rows[best].key, offset - core.getRowOffset(best)};
}

double rowTargetOffset(
  const Container& core,
  std::size_t index,
  double viewPosition,
  double viewOffset,
  double windowAlong,
  double maxOffset) {
  if (index >= core.getRowCount()) {
    return 0.0;
  }
  double target =
    core.getRowOffset(index) - viewPosition * std::max(0.0, windowAlong - core.getRowSize(index)) + viewOffset;
  return std::min(std::max(target, 0.0), std::max(0.0, maxOffset));
}

std::optional<double>
commandTargetOffset(const Container& core, std::size_t commandIndex, double viewPosition, double viewOffset) {
  double windowAlong = core.getWindowSize();
  double totalAlong = core.horizontal ? core.revision.contentWidth : core.revision.contentHeight;
  double maxOffset = std::max(0.0, totalAlong - windowAlong);
  if (commandIndex == SCROLL_TO_END_INDEX) {
    return maxOffset;
  }
  if (commandIndex == SCROLL_TO_OFFSET_INDEX) {
    return std::min(std::max(std::isfinite(viewOffset) ? viewOffset : 0.0, 0.0), maxOffset);
  }
  if (commandIndex >= core.getRowCount()) {
    return std::nullopt;
  }
  double position = std::isfinite(viewPosition) ? std::min(1.0, std::max(0.0, viewPosition)) : 0.0;
  double offset = std::isfinite(viewOffset) ? viewOffset : 0.0;
  return rowTargetOffset(core, commandIndex, position, offset, windowAlong, maxOffset);
}

std::size_t rowIndexAtOffset(const Container& core, double offset) {
  std::size_t count = core.getRowCount();
  std::size_t best = UNDEFINED_INDEX;
  double bestLeading = 0.0;
  for (std::size_t index = 0; index < count; ++index) {
    double leading = core.getRowOffset(index);
    if (leading + core.getRowSize(index) <= offset) {
      continue;
    }
    if (best == UNDEFINED_INDEX || leading < bestLeading) {
      best = index;
      bestLeading = leading;
    }
  }
  if (best == UNDEFINED_INDEX && count > 0) {
    return count - 1;
  }
  return best;
}

std::optional<double> commandApproachOffset(
  const Container& core,
  double offset,
  double target,
  const std::vector<std::size_t>& mountedRows) {
  double windowAlong = core.getWindowSize();
  std::size_t rowCount = core.getRowCount();
  if (
    !(windowAlong > 0.0) || !std::isfinite(offset) || !std::isfinite(target) ||
    std::fabs(target - offset) <= FAR_COMMAND_WINDOWS * windowAlong) {
    return std::nullopt;
  }
  double totalAlong = core.horizontal ? core.revision.contentWidth : core.revision.contentHeight;
  double maxOffset = std::max(0.0, totalAlong - windowAlong);
  // Walk the mounted rows one unbroken run at a time, and take the run that fills the target's window.
  std::size_t position = 0;
  while (position < mountedRows.size()) {
    std::size_t first = mountedRows[position];
    std::size_t last = first;
    if (first >= rowCount) {
      break;
    }
    double low = first == 0 ? 0.0 : core.getRowOffset(first);
    double high = low;
    for (; position < mountedRows.size() && mountedRows[position] < rowCount && mountedRows[position] <= last + 1;
         ++position) {
      last = mountedRows[position];
      high = std::max(high, core.getRowOffset(last) + core.getRowSize(last));
    }
    if (last == rowCount - 1) {
      high = std::max(high, totalAlong);
    }
    if (low > target + OFFSET_MOVED_THRESHOLD || high < target + windowAlong - OFFSET_MOVED_THRESHOLD) {
      continue;
    }
    double start =
      target > offset ? std::max(target - windowAlong, low) : std::min(target + windowAlong, high - windowAlong);
    start = std::min(std::max(start, 0.0), maxOffset);
    // Nothing to animate over, or no closer than the view already is.
    bool closer = target > offset ? start > offset : start < offset;
    if (!closer || std::fabs(start - target) <= OFFSET_MOVED_THRESHOLD) {
      return std::nullopt;
    }
    return start;
  }
  return std::nullopt;
}

double pageScrollTarget(double offset, double windowAlong, double maxOffset, int direction) {
  double target = offset + (direction > 0 ? windowAlong : direction < 0 ? -windowAlong : 0.0);
  return std::min(std::max(target, 0.0), std::max(maxOffset, 0.0));
}

}
