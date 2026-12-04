#include <shadowlist-core/Container.hpp>

#include <shadowlist-core/Error.hpp>

#include <algorithm>
#include <cmath>

namespace azimgd::shadowlist {

namespace {
/*
 * Debug only. Looks up the key at an index so JS and native logs can be matched up.
 */
[[maybe_unused]] const char* debugKeyAt(const std::vector<Row>& rows, std::size_t index) {
  if (index < rows.size()) {
    return rows[index].key.empty() ? "(empty)" : rows[index].key.c_str();
  }
  return "(oob)";
}
}

void Container::endRevision() {
  if (revision.rows.empty()) {
    revisionCount = REVISION_COUNT_FIRST;
  } else {
    revisionCount++;
  }

  double offset = getOffset();
  double windowSize = getWindowSize();
  double totalSize = horizontal ? revision.contentWidth : revision.contentHeight;

  bool reachingLowEdge = offset <= windowSize * startReachedThreshold;
  bool reachingHighEdge = offset + windowSize >= totalSize - windowSize * endReachedThreshold;

  /*
   * Start is always row 0 and end the last row, even when inverted.
   * Swapping them breaks inverted chats: onStartReached would fire at the bottom, each
   * prepend would re-arm it, and loading earlier messages would loop forever.
   */
  bool reachedEnd = reachingHighEdge;
  bool reachedStart = reachingLowEdge;

  /*
   * A list shorter than the viewport touches both edges. Report only the end. A list that
   * scrolls reports both, or a short chat scrolled to its top could never load older rows.
   */
  if (reachedStart && reachedEnd && totalSize <= windowSize) {
    reachedStart = false;
  }

  // New data means the edge is new too, even if the offset never moved.
  std::size_t rowCount = revision.rows.size();
  if (rowCount != previousReachedRowCount_) {
    previousReachedRowCount_ = rowCount;
    previousReachedEnd_ = false;
    previousReachedStart_ = false;
  }

  // Fire once when we arrive at an edge, not on every frame near it.
  if (endReachedEnabled && onEndReachedCallback && reachedEnd && !previousReachedEnd_) {
    onEndReachedCallback();
  }

  if (startReachedEnabled && onStartReachedCallback && reachedStart && !previousReachedStart_) {
    onStartReachedCallback();
  }

  previousReachedEnd_ = reachedEnd;
  previousReachedStart_ = reachedStart;

  // Only a scroll or a scroll command that ends away from the bottom leaves the end. Content growth never does.
  bool atEnd = !state.invertedBottomReleased;
  if (atEnd != previousAtEnd_) {
    previousAtEnd_ = atEnd;
    if (onAtEndChangeCallback) {
      onAtEndChangeCallback(atEnd);
    }
  }

  dispatchObservers();
}

/*
 * The newest scroll command wins. Each one replaces any command still pending.
 */
void Container::scrollToRow(std::size_t index, double viewPosition, double viewOffset) {
  state.clampedAnchor.reset();
  state.scrollToRowTarget = index;
  state.scrollToRowViewPosition = viewPosition;
  state.scrollToRowViewOffset = viewOffset;
  state.pendingScrollToStart = false;
  state.pendingScrollToEnd = false;
}

void Container::scrollToEnd() {
  state.clampedAnchor.reset();
  state.pendingScrollToEnd = true;
  state.pendingScrollToStart = false;
  state.scrollToRowTarget = UNDEFINED_INDEX;
}

void Container::scrollToStart() {
  state.clampedAnchor.reset();
  state.pendingScrollToStart = true;
  state.pendingScrollToEnd = false;
  state.scrollToRowTarget = UNDEFINED_INDEX;
}

void Container::scrollToOffset(double offset) {
  std::size_t count = getRowCount();
  // A NaN offset matches no row and would carry NaN into the row offset. Treat it as the top.
  if (std::isnan(offset) || offset <= 0.0 || count == 0) {
    scrollToStart();
    return;
  }
  // The row reaching furthest back that still covers the offset. In a grid the first column wins.
  std::size_t best = UNDEFINED_INDEX;
  double bestLeading = 0.0;
  for (std::size_t index = 0; index < count; ++index) {
    double leading = getRowOffset(index);
    if (leading + getRowSize(index) <= offset) {
      continue;
    }
    if (best == UNDEFINED_INDEX || leading < bestLeading) {
      best = index;
      bestLeading = leading;
    }
  }
  if (best == UNDEFINED_INDEX) {
    scrollToEnd();
    return;
  }
  scrollToRow(best, 0.0, offset - bestLeading);
}

void Container::requestScrollToRow(
  std::size_t commandIndex,
  double commandSequence,
  std::size_t propIndex,
  double commandViewPosition,
  double commandViewOffset) {
  /*
   * The command wins over the prop. Each call bumps a counter. The same index can scroll
   * twice, and a lower sequence is an older state that must not run the command again.
   */
  bool fired = false;
  if (commandSequence > previousScrollToRowSequence_) {
    SHADOWLIST_LOG(
      "  scroll command: index=%zu sequence=%.0f position=%.2f", commandIndex, commandSequence, commandViewPosition);
    previousScrollToRowSequence_ = commandSequence;
    // scrollToEnd comes through the same command with SCROLL_TO_END_INDEX as the index.
    if (commandIndex == SCROLL_TO_END_INDEX) {
      scrollToEnd();
      fired = true;
    } else if (commandIndex == SCROLL_TO_OFFSET_INDEX) {
      scrollToOffset(std::isfinite(commandViewOffset) ? commandViewOffset : 0.0);
      fired = true;
    } else if (commandIndex != UNDEFINED_INDEX) {
      // A missing position means the top. Anything else is clamped between 0 and 1 to keep the row on screen.
      double viewPosition =
        std::isfinite(commandViewPosition) ? std::min(1.0, std::max(0.0, commandViewPosition)) : 0.0;
      double viewOffset = std::isfinite(commandViewOffset) ? commandViewOffset : 0.0;
      scrollToRow(commandIndex, viewPosition, viewOffset);
      fired = true;
    }
  }

  // The prop only scrolls when its value changes. UNDEFINED_INDEX turns it off.
  if (!fired && propIndex != UNDEFINED_INDEX && propIndex != previousScrollToRowProp_) {
    scrollToRow(propIndex);
  }
  previousScrollToRowProp_ = propIndex;
}

ContainerStateUpdate Container::resolveStateUpdate(
  double previousOffsetX,
  double previousOffsetY,
  double previousContentWidth,
  double previousContentHeight) {
  std::lock_guard<std::recursive_mutex> lock(coreMutex);
  ContainerStateUpdate update;

  bool corrected = state.offsetCorrected;
  bool sizeChanged = revision.contentWidth != previousContentWidth || revision.contentHeight != previousContentHeight;

  update.contentWidth = revision.contentWidth;
  update.contentHeight = revision.contentHeight;

  // Use our offset only when we want to move the view. Otherwise keep the reported one so we don't fight the user.
  if (corrected) {
    update.offsetX = revision.offsetX;
    update.offsetY = revision.offsetY;
  } else {
    update.offsetX = previousOffsetX;
    update.offsetY = previousOffsetY;
  }

  update.applyOffset = corrected;
  update.changed = corrected || sizeChanged;

  /*
   * Send the commit token only when an operation moved the offset. The host sends it back.
   * Offset changes without an operation send 0.
   */
  update.commitToken = (corrected && state.operation) ? state.operation->commitToken : 0;
  if (update.applyOffset) {
    if (
      state.commitRevision == 0 || state.publishedCommitToken != update.commitToken ||
      state.publishedOffsetX != update.offsetX || state.publishedOffsetY != update.offsetY) {
      ++state.commitRevision;
      state.publishedCommitToken = update.commitToken;
      state.publishedOffsetX = update.offsetX;
      state.publishedOffsetY = update.offsetY;
    }
    update.commitRevision = state.commitRevision;
  }

  return update;
}

double Container::getFooterStart(double footerSize) const {
  double totalSize = horizontal ? revision.contentWidth : revision.contentHeight;
  return totalSize - footerSize;
}

const std::vector<double>& Container::getSnapOffsets() const {
  double windowSize = getWindowSize();
  double totalSize = horizontal ? revision.contentWidth : revision.contentHeight;

  // Scrolling alone never changes the snap offsets. Reuse them unless the geometry or settings changed.
  if (
    snapCacheVersion_ == state.geometryVersion && snapCacheSnapToItem_ == snapToItem &&
    snapCacheAlignment_ == snapAlignment && snapCacheWindowSize_ == windowSize && snapCacheTotalSize_ == totalSize &&
    snapCacheHorizontal_ == horizontal) {
    return snapOffsetsCache_;
  }

  snapCacheVersion_ = state.geometryVersion;
  snapCacheSnapToItem_ = snapToItem;
  snapCacheAlignment_ = snapAlignment;
  snapCacheWindowSize_ = windowSize;
  snapCacheTotalSize_ = totalSize;
  snapCacheHorizontal_ = horizontal;

  std::vector<double>& snapOffsets = snapOffsetsCache_;
  snapOffsets.clear();

  if (!snapToItem) {
    return snapOffsets;
  }

  std::size_t rowCount = revision.rows.size();
  if (rowCount == 0) {
    return snapOffsets;
  }

  double maxOffset = totalSize - windowSize;
  if (maxOffset < 0.0) {
    maxOffset = 0.0;
  }

  /*
   * One target per row, clamped to the scroll range, plus both ends of the range. A header
   * or footer can then still be scrolled into view. Rows near either end collapse onto the
   * same value. A single column comes in order. Grid tracks do not. Sort them and skip repeats.
   */
  snapOffsets.reserve(rowCount + 2);
  snapOffsets.push_back(0.0);
  bool ordered = true;
  for (std::size_t nextRowIndex = 0; nextRowIndex < rowCount; ++nextRowIndex) {
    const Row& nextRow = revision.rows[nextRowIndex];
    double rowOffset = horizontal ? nextRow.offsetX : nextRow.offsetY;
    double rowSize = horizontal ? nextRow.width : nextRow.height;

    double target;
    if (snapAlignment == SnapAlignment::Center) {
      target = rowOffset - (windowSize - rowSize) / 2.0;
    } else if (snapAlignment == SnapAlignment::End) {
      target = rowOffset + rowSize - windowSize;
    } else {
      target = rowOffset;
    }

    if (target < 0.0) {
      target = 0.0;
    }
    if (target > maxOffset) {
      target = maxOffset;
    }

    if (target < snapOffsets.back()) {
      ordered = false;
      snapOffsets.push_back(target);
    } else if (target - snapOffsets.back() > OFFSET_MOVED_THRESHOLD) {
      snapOffsets.push_back(target);
    }
  }
  if (!ordered || maxOffset - snapOffsets.back() > OFFSET_MOVED_THRESHOLD) {
    snapOffsets.push_back(maxOffset);
  }

  if (!ordered) {
    std::sort(snapOffsets.begin(), snapOffsets.end());
    snapOffsets.erase(
      std::unique(
        snapOffsets.begin(), snapOffsets.end(),
        [](double previous, double next) { return next - previous <= OFFSET_MOVED_THRESHOLD; }),
      snapOffsets.end());
  }
  return snapOffsets;
}

std::size_t Container::indexOfKey(const std::string& key) const {
  if (key.empty()) {
    return UNDEFINED_INDEX;
  }

  return revision.indexOfKey(key);
}

bool Container::isAnchorable(const std::string& key) const {
  if (key.empty()) {
    return false;
  }
  // With no keys excluded, every row can be the anchor.
  return nonAnchorKeys.empty() || nonAnchorKeys.find(key) == nonAnchorKeys.end();
}

const Anchor* Container::getCompensationAnchor() const {
  if (!state.operation) {
    if (state.clampedAnchor) {
      return &*state.clampedAnchor;
    }
    return &state.anchor;
  }
  return state.operation->target.mode == AnchorMode::Row ? &state.operation->target : nullptr;
}

void Container::dispatchObservers() {
  /*
   * Before the host gives the viewport a size, the measured range holds only the row at the offset.
   * Reporting that would unmount the rows the first frame shows.
   */
  if (getWindowSize() <= 0.0) {
    return;
  }
  IndexRange measured = getMeasuredRange();
  if (
    onMeasuredRangeChangeCallback && (measured.low != previousMeasuredLow_ || measured.high != previousMeasuredHigh_)) {
    SHADOWLIST_LOG(
      "  emit onMeasuredRangeChange(%zd, %zd) keys=[%s..%s]", static_cast<std::ptrdiff_t>(measured.low),
      static_cast<std::ptrdiff_t>(measured.high), debugKeyAt(revision.rows, measured.low),
      debugKeyAt(revision.rows, measured.high));
    onMeasuredRangeChangeCallback(measured.low, measured.high);
  }
  previousMeasuredLow_ = measured.low;
  previousMeasuredHigh_ = measured.high;

  // Only work out the viewable rows when someone listens, since it scans the measured range.
  if (onViewableIndicesChangeCallback) {
    std::vector<std::size_t>& ranges = viewableRangesScratch_;
    ranges.clear();
    for (const auto& rule : viewableRules) {
      IndexRange viewable = getViewableIndices(rule);
      ranges.push_back(viewable.low);
      ranges.push_back(viewable.high);
    }
    if (ranges != previousViewableRanges_) {
      SHADOWLIST_LOG(
        "  emit onViewableIndicesChange(%zd, %zd) rules=%zu",
        static_cast<std::ptrdiff_t>(ranges.empty() ? UNDEFINED_INDEX : ranges[0]),
        static_cast<std::ptrdiff_t>(ranges.empty() ? UNDEFINED_INDEX : ranges[1]), viewableRules.size());
      previousViewableRanges_ = ranges;
      // Hand out a local copy. A callback that runs another frame rewrites the members under it.
      std::vector<std::size_t> changed = ranges;
      onViewableIndicesChangeCallback(changed);
    }
  }
}

bool Container::hasPendingCommand() const {
  // A request made before any row exists waits for rows, not for frames.
  if (revision.rows.empty()) {
    return state.operation.has_value();
  }
  return state.operation.has_value() || state.pendingScrollToEnd || state.pendingScrollToStart ||
         state.scrollToRowTarget != UNDEFINED_INDEX;
}

OffsetBand Container::computeOffsetBand() const {
  const OffsetBand empty;
  const std::vector<Row>& rows = revision.rows;
  std::size_t rowCount = rows.size();

  // Before the first real frame the measured range fills from the edge, not from the offset.
  if (rowCount == 0 || revisionCount == REVISION_COUNT_FIRST) {
    return empty;
  }

  // Corrections and scroll commands settle over several frames.
  if (hasPendingCommand() || state.offsetCorrected) {
    return empty;
  }

  // Rows or sizes the next frame would still lay out. Positions are about to move.
  if (state.rowStructureDirty || state.rowSizeDirtyFromIndex != UNDEFINED_INDEX || state.measuredRangeStale) {
    return empty;
  }
  auto [estimatedWidth, estimatedHeight] = estimatedRowSize;
  double fallbackWidth = revision.averageRowWidth > 0.0 ? revision.averageRowWidth : estimatedWidth;
  double fallbackHeight = revision.averageRowHeight > 0.0 ? revision.averageRowHeight : estimatedHeight;
  /*
   * Same inputs as the row reflow in layoutRows. The footer and the window size along the
   * scroll axis never move rows, and the band is recomputed on the frame that changes them.
   */
  bool crossWindowChanged = horizontal ? revision.windowHeight != state.previousLayoutWindowHeight
                                       : revision.windowWidth != state.previousLayoutWindowWidth;
  if (
    fallbackWidth != state.previousFallbackWidth || fallbackHeight != state.previousFallbackHeight ||
    headerSize != state.previousLayoutHeaderSize || crossWindowChanged ||
    numberOfColumns != state.previousLayoutNumberOfColumns || horizontal != state.previousLayoutHorizontal) {
    return empty;
  }

  // An inverted list still settling on the bottom it opened at follows every frame.
  if (inverted && (!state.invertedInitialized || state.invertedOpeningPin)) {
    return empty;
  }

  double offset = getOffset();
  double windowSize = getWindowSize();
  double totalSize = horizontal ? revision.contentWidth : revision.contentHeight;
  double maxOffset = std::max(0.0, totalSize - windowSize);
  std::size_t measuredLow = revision.measuredLow;
  std::size_t measuredHigh = revision.measuredHigh;
  if (
    !(windowSize > 0.0) || !std::isfinite(offset) || measuredLow == UNDEFINED_INDEX ||
    measuredHigh == UNDEFINED_INDEX) {
    return empty;
  }

  // Past either end of the scroll range, like a bounce or a pull to refresh, send every frame.
  if (offset < 0.0 || offset > maxOffset) {
    return empty;
  }

  /*
   * Start from the whole scroll range, whose ends are real offsets the host can rest on,
   * then pull each side in to the nearest offset where something flips.
   */
  double low = 0.0;
  double high = maxOffset;
  auto addFlip = [&](double flip) {
    if (!std::isfinite(flip)) {
      return;
    }
    if (flip <= offset) {
      low = std::max(low, flip + OFFSET_BAND_MARGIN);
    } else {
      high = std::min(high, flip - OFFSET_BAND_MARGIN);
    }
  };

  /*
   * A row is in the measured range while it ends past offset minus the overscan and starts
   * before the far edge plus the overscan. So it enters and leaves at these two offsets. Only
   * rows near the measured range matter. Each column is in order. The nearest flips come from rows
   * at most a couple of columns outside the measured range.
   */
  double overscanSize = windowSize * overscan;
  std::size_t columnCount = numberOfColumns > 0 ? numberOfColumns : 1;
  std::size_t reach = 2 * columnCount + 2;
  // Mixed spans can leave a track unused far outside the nearby row indices.
  std::size_t fromIndex = state.hasRowSpans ? 0 : (measuredLow > reach ? measuredLow - reach : 0);
  std::size_t toIndex = state.hasRowSpans ? rowCount - 1 : std::min(rowCount - 1, measuredHigh + reach);
  for (std::size_t index = fromIndex; index <= toIndex; ++index) {
    const Row& row = rows[index];
    double rowStart = horizontal ? row.offsetX : row.offsetY;
    double rowSize = horizontal ? row.width : row.height;
    addFlip(rowStart - windowSize - overscanSize);
    addFlip(rowStart + rowSize + overscanSize);
    /*
     * A row is viewable once the share getViewableIndices asks of it shows, so it turns
     * viewable and stops at these two offsets.
     */
    if (onViewableIndicesChangeCallback && rowSize > 0.0) {
      for (const ViewableRule& rule : viewableRules) {
        double shown = rule.coverage ? std::min(rowSize, rule.threshold * windowSize)
                                     : rule.threshold * std::min(rowSize, windowSize);
        addFlip(rowStart - windowSize + shown);
        addFlip(rowStart + rowSize - shown);
      }
    }
  }

  // The edge callbacks flip where they start and stop counting as reached.
  addFlip(windowSize * startReachedThreshold);
  addFlip(totalSize - windowSize - windowSize * endReachedThreshold);

  // The inverted bottom pin flips where it starts counting as at the bottom.
  if (inverted) {
    addFlip(maxOffset - INVERTED_FOLLOW_BAND);
  }

  OffsetBand band;
  band.low = low;
  band.high = high;
  if (!band.contains(offset)) {
    return empty;
  }
  return band;
}

const Row& Container::getRowAtIndex(std::size_t index) const {
  if (index >= revision.rows.size()) {
    throw InvalidOperationError("Index out of bounds");
  }

  return revision.rows[index];
}

std::size_t Container::getRowCount() const {
  return revision.rows.size();
}

IndexRange Container::getMeasuredRange() const {
  if (revision.measuredLow == UNDEFINED_INDEX || revision.measuredHigh == UNDEFINED_INDEX) {
    return {};
  }
  return {revision.measuredLow, revision.measuredHigh};
}

bool isRowViewable(double rowStart, double rowSize, double offset, double windowSize, const ViewableRule& rule) {
  if (!(rowSize > 0.0) || !(windowSize > 0.0)) {
    return false;
  }
  double visible = std::min(rowStart + rowSize, offset + windowSize) - std::max(rowStart, offset);
  // A row taller than the viewport can qualify when its visible viewport share meets the rule.
  double referenceSize = rule.coverage ? windowSize : std::min(rowSize, windowSize);
  bool fullyVisible = rule.coverage && visible >= rowSize;
  return visible > 0.0 && (fullyVisible || visible / referenceSize >= rule.threshold);
}

IndexRange Container::getViewableIndices(const ViewableRule& rule) const {
  IndexRange measured = getMeasuredRange();
  if (measured.isEmpty()) {
    return {};
  }
  IndexRange viewable;
  for (std::size_t index = measured.low; index <= measured.high && index < revision.rows.size(); ++index) {
    const Row& row = revision.rows[index];
    if (
      isRowViewable(
        horizontal ? row.offsetX : row.offsetY, horizontal ? row.width : row.height, getOffset(), getWindowSize(),
        rule)) {
      if (viewable.low == UNDEFINED_INDEX) {
        viewable.low = index;
      }
      viewable.high = index;
    }
  }
  return viewable;
}

void Container::setPredictedSize(const std::string& key, Size size) {
  // A size that is not a number is no prediction. A negative side counts as zero.
  if (key.empty() || !std::isfinite(size.width) || !std::isfinite(size.height)) {
    return;
  }
  state.predictedSizes[key] = Size{std::max(0.0, size.width), std::max(0.0, size.height)};
}

bool Container::hasTrustedSize(std::size_t index) const {
  if (index >= revision.rows.size()) {
    return false;
  }

  const Row& nextRow = revision.rows[index];
  return nextRow.measured || nextRow.predicted;
}

double Container::getRowOffset(std::size_t index) const {
  if (index >= revision.rows.size()) {
    throw InvalidOperationError("Index out of bounds");
  }

  const Row& nextRow = revision.rows[index];
  return horizontal ? nextRow.offsetX : nextRow.offsetY;
}

double Container::getRowSize(std::size_t index) const {
  if (index >= revision.rows.size()) {
    throw InvalidOperationError("Index out of bounds");
  }

  const Row& nextRow = revision.rows[index];
  return horizontal ? nextRow.width : nextRow.height;
}

double Container::getOffset() const {
  return horizontal ? revision.offsetX : revision.offsetY;
}

double Container::getWindowSize() const {
  return horizontal ? revision.windowWidth : revision.windowHeight;
}

void Container::setEndReachedEnabled(bool enabled) {
  endReachedEnabled = enabled;
}

void Container::setStartReachedEnabled(bool enabled) {
  startReachedEnabled = enabled;
}

}
