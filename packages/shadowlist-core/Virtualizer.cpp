#include <shadowlist-core/Virtualizer.hpp>
#include <shadowlist-core/VirtualizerInternal.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>

namespace azimgd::shadowlist {

namespace {
/*
 * How many offsets ContainerState::unreportedOffsets keeps. The oldest goes first.
 */
constexpr std::size_t UNREPORTED_OFFSETS_KEPT = 4;

/*
 * Debug only. Gives the key at an index so native and JS logs can be matched by content,
 * since an index points at different rows during a prepend. It is only used inside SHADOWLIST_LOG.
 * It is marked maybe_unused to keep Android builds with -Werror=unused-function clean.
 */
[[maybe_unused]] const char* debugKeyAt(const Container& container, std::size_t index) {
  if (index < container.revision.rows.size()) {
    const std::string& key = container.revision.rows[index].key;
    return key.empty() ? "(empty)" : key.c_str();
  }
  return "(oob)";
}

/*
 * Give a row the fallback size if it has none and widen the measured range to include it.
 * Returns false when there is no estimate to give it.
 */
bool visitMeasuredRow(
  Container& container,
  std::size_t nextRowIndex,
  std::size_t& measuredLow,
  std::size_t& measuredHigh) {
  Row& nextRow = container.revision.rows[nextRowIndex];

  if (!nextRow.estimated) {
    auto [width, height] = effectiveFallbackSize(container);

    if (width == 0.0 && height == 0.0) {
      return false;
    }

    /*
     * Layout already gave unmeasured rows this size. Usually nothing changes here.
     * Only mark sizes dirty on a real change. Otherwise dragging the scroll indicator
     * would reflow the whole list on every frame.
     */
    if (nextRow.width != width || nextRow.height != height) {
      nextRow.width = width;
      nextRow.height = height;
      // The size changed outside the layout loop. Make sure it reflows offsets.
      container.markRowSizeDirty(nextRowIndex);
    }
    nextRow.estimated = true;
  }

  if (measuredLow == UNDEFINED_INDEX || nextRowIndex < measuredLow) {
    measuredLow = nextRowIndex;
  }
  if (measuredHigh == UNDEFINED_INDEX || nextRowIndex > measuredHigh) {
    measuredHigh = nextRowIndex;
  }
  return true;
}

/*
 * A length the frame can lay rows out with: a number, and not below zero.
 */
bool isUsableLength(double length) {
  return std::isfinite(length) && length >= 0.0;
}

/*
 * Whether the frame's offsets and sizes are all numbers the passes can compare. One that is
 * not would make every comparison against it false, and the range search would stop pruning.
 */
bool hasUsableGeometry(const FrameInput& input) {
  return std::isfinite(input.offsetX) && std::isfinite(input.offsetY) && isUsableLength(input.windowWidth) &&
         isUsableLength(input.windowHeight) && isUsableLength(input.headerSize) && isUsableLength(input.footerSize);
}
}

void Virtualizer::update(Container& container, const FrameInput& input) {
  std::lock_guard<std::recursive_mutex> lock(container.coreMutex);

  /*
   * A host can report an offset or a size that is not a number, like a view measured before it
   * has a frame. Run the frame on what the core already has for that value. The copy only
   * happens on such a frame.
   */
  if (!hasUsableGeometry(input)) {
    FrameInput usable = input;
    if (!std::isfinite(usable.offsetX)) {
      usable.offsetX = container.revision.offsetX;
    }
    if (!std::isfinite(usable.offsetY)) {
      usable.offsetY = container.revision.offsetY;
    }
    if (!isUsableLength(usable.windowWidth)) {
      usable.windowWidth = container.revision.windowWidth;
    }
    if (!isUsableLength(usable.windowHeight)) {
      usable.windowHeight = container.revision.windowHeight;
    }
    if (!isUsableLength(usable.headerSize)) {
      usable.headerSize = container.headerSize;
    }
    if (!isUsableLength(usable.footerSize)) {
      usable.footerSize = container.footerSize;
    }
    update(container, usable);
    return;
  }

  // The keys may be borrowed from the caller. They are only valid during this call.
  KeyList inputKeys = input.getKeyList();

  SHADOWLIST_LOG(
    "update: keys=%zu prevRows=%zu off=(%.1f,%.1f) win=(%.1f,%.1f) inv=%d cols=%zu hdr=%.1f ftr=%.1f invInit=%d total=%.1f dirtyFrom=%zd enabled=%d corrected=%d coreOff=%.1f",
    inputKeys.size(), container.revision.rows.size(), input.offsetX, input.offsetY, input.windowWidth,
    input.windowHeight, input.inverted ? 1 : 0, input.numberOfColumns, input.headerSize, input.footerSize,
    container.state.invertedInitialized ? 1 : 0,
    container.horizontal ? container.revision.contentWidth : container.revision.contentHeight,
    static_cast<std::ptrdiff_t>(container.state.rowSizeDirtyFromIndex), input.offsetEnabled ? 1 : 0,
    container.state.offsetCorrected ? 1 : 0, container.getOffset());

  // Keep the previous header size to settle a change after the rows reflow.
  double previousHeaderSize = container.headerSize;
  applyFrameInput(container, input);

  double inputOffset = container.horizontal ? input.offsetX : input.offsetY;

  /*
   * An enabled offset is our own write coming back before the host applied it, not a host
   * report. It can't confirm the correction or count as gesture travel.
   */
  bool coreOffsetWrite = input.offsetEnabled;
  /*
   * A correction made without an operation, like the layout pass holding the anchor while rows
   * get measured, has no token. Remember where the view was when the previous frame made one.
   */
  std::vector<double>& unreportedOffsets = container.state.unreportedOffsets;
  if (container.state.offsetCorrected && !container.state.operation) {
    if (unreportedOffsets.size() == UNREPORTED_OFFSETS_KEPT) {
      unreportedOffsets.erase(unreportedOffsets.begin());
    }
    unreportedOffsets.push_back(container.state.previousFrameOffset);
  }
  container.state.previousFrameOffset = inputOffset;
  bool gestureTakeover = applyGestureState(container, input, inputOffset, coreOffsetWrite);
  bool restingAtBottom = applyInvertedBottomPin(container, input, inputOffset, gestureTakeover);

  /*
   * A resting view reported at one of those offsets has not taken the writes that followed, or
   * the report is from before them. The reader's rows are the ones at the core's own offset.
   * The anchor is captured there, and step 4 of resolveScroll asks for that offset again, as an
   * operation this time. A finger or momentum adds a correction to wherever the view is, and
   * asking again would add it twice.
   */
  bool awaitsOwnWrites = false;
  if (!coreOffsetWrite) {
    bool reportedBeforeWrites = std::any_of(unreportedOffsets.begin(), unreportedOffsets.end(), [&](double offset) {
      return std::fabs(inputOffset - offset) < OFFSET_MOVED_THRESHOLD;
    });
    awaitsOwnWrites = reportedBeforeWrites && !gestureTakeover && !container.state.operation &&
                      std::fabs(container.getOffset() - inputOffset) >= OFFSET_MOVED_THRESHOLD;
    unreportedOffsets.clear();
    // Our own write is not where the host is. Only a report is recorded.
    container.state.previousReportedOffset = inputOffset;
  }

  // Capture the anchor row so the same content stays in view through the reconcile.
  bool hadRowsBefore = !container.revision.rows.empty();
  std::size_t anchorIndex = captureAnchor(container, awaitsOwnWrites ? container.getOffset() : inputOffset);

  std::string& anchorKey = container.state.frameAnchorKey;
  anchorKey = container.state.anchor.key;
  double anchorDelta = container.state.anchor.offset;
  // Lookups by key find the first of repeated keys. Keep to that row.
  if (anchorKey.empty()) {
    anchorIndex = UNDEFINED_INDEX;
  } else if (container.revision.hasDuplicateKeys) {
    anchorIndex = container.indexOfKey(anchorKey);
  }
  reconcileFrameKeys(
    container, input, inputKeys, inputOffset, restingAtBottom, hadRowsBefore, anchorKey, anchorIndex, anchorDelta);

  applyRowSpans(container, input);
  measureFrame(container, input, previousHeaderSize, hadRowsBefore, anchorKey, anchorIndex, anchorDelta);

  // The commit token is just the running operation's id. No operation means no token.
  SHADOWLIST_LOG(
    "  resolved: offset=(%.1f,%.1f) corrected=%d invInit=%d token=%llu", container.revision.offsetX,
    container.revision.offsetY, container.state.offsetCorrected ? 1 : 0, container.state.invertedInitialized ? 1 : 0,
    static_cast<unsigned long long>(container.state.operation ? container.state.operation->commitToken : 0));

  if (container.state.gestureActive && container.state.operation) {
    container.state.gestureCommitToken = container.state.operation->commitToken;
  }

  container.endRevision();
}

/*
 * Span metadata belongs to the reconciled keyed rows. Capture the old anchor first, then
 * invalidate only a row whose available cross size changed, preserving unrelated real sizes.
 */
void Virtualizer::applyRowSpans(Container& container, const FrameInput& input) {
  const auto& spans = input.getRowSpanList();
  auto& state = container.state;
  state.hasRowSpanSource = !spans.empty();
  bool hadSpans = state.hasRowSpans;
  double cross = container.horizontal ? input.windowHeight : input.windowWidth;
  double previousCross = container.horizontal ? state.previousLayoutWindowHeight : state.previousLayoutWindowWidth;
  if (
    input.rowSpansUnchanged && !state.rowStructureDirty &&
    container.numberOfColumns == state.previousLayoutNumberOfColumns && cross == previousCross &&
    container.horizontal == state.previousLayoutHorizontal) {
    return;
  }
  if (spans.empty() && !state.hasRowSpans) {
    return;
  }
  std::size_t columns = std::max<std::size_t>(1, container.numberOfColumns);
  /*
   * A single column never writes a cell width onto its rows, which keep the width the host
   * measured. There the cell changed only when the layout it was placed with did.
   */
  bool singleTrackCrossChanged =
    previousCross >= 0.0 &&
    (cross != previousCross || container.numberOfColumns != state.previousLayoutNumberOfColumns ||
     container.horizontal != state.previousLayoutHorizontal);
  bool any = false;
  bool changed = false;
  for (std::size_t index = 0; index < container.revision.rows.size(); ++index) {
    Row& row = container.revision.rows[index];
    std::size_t span = index < spans.size() ? std::clamp<std::size_t>(spans[index], 1, columns) : 1;
    any = any || span > 1;
    double width = spanCrossSize(cross, columns, span);
    double previousWidth = container.horizontal ? row.height : row.width;
    bool crossChanged = columns > 1 ? previousWidth != width : singleTrackCrossChanged;
    if (row.columnSpan == span && !crossChanged) {
      continue;
    }
    changed = true;
    row.columnSpan = span;
    if (crossChanged) {
      if (row.measured) {
        --container.revision.measuredRealCount;
        container.revision.measuredRealTotalWidth -= row.width;
        container.revision.measuredRealTotalHeight -= row.height;
      }
      row.measured = false;
      if (row.predicted) {
        row.estimated = false;
        state.previousFallbackWidth = -1.0;
        state.previousFallbackHeight = -1.0;
      }
      row.predicted = false;
      state.predictedSizes.erase(row.key);
    }
    container.markRowSizeDirty(index);
    state.rowExtentChanged = true;
    if (index < state.spanLayoutRowCount) {
      state.spanLayoutRowCount = UNDEFINED_INDEX;
    }
  }
  state.hasRowSpans = any;
  if (hadSpans && !any) {
    state.spanLayout = TrackLayout{};
    state.spanRanges = TrackRanges{};
    state.spanLayoutRowCount = UNDEFINED_INDEX;
  }
  if (changed) {
    ++state.rowSpansVersion;
  }
}

void Virtualizer::applyFrameInput(Container& container, const FrameInput& input) {
  const std::vector<std::string>& inputNonAnchorKeys = input.getNonAnchorKeyList();

  // Flipping the list order moves the bottom. Start following the bottom again.
  if (container.inverted != input.inverted) {
    container.state.invertedBottomReleased = false;
  }

  container.inverted = input.inverted;
  container.followAppends = input.followAppends;
  container.horizontal = input.horizontal;
  container.numberOfColumns = input.numberOfColumns;
  /*
   * The overscan multiplies the window size. Not a number or negative means none. An endless
   * one is capped, or a window with no size yet would multiply it into something that is not
   * a number.
   */
  container.overscan = input.overscan > 0.0 ? std::min(input.overscan, std::numeric_limits<double>::max()) : 0.0;
  container.headerSize = input.headerSize;
  container.footerSize = input.footerSize;
  // Compare first. An unchanged list costs no copy.
  const std::vector<std::size_t>& inputStickyIndices = input.getStickyIndexList();
  if (container.stickyIndices != inputStickyIndices) {
    container.stickyIndices = inputStickyIndices;
  }
  container.startReachedThreshold = input.startReachedThreshold;
  container.endReachedThreshold = input.endReachedThreshold;
  // Compare first. Rules rarely change and a copy costs an allocation.
  const std::vector<ViewableRule>& inputViewableRules = input.getViewableRules();
  if (container.viewableRules != inputViewableRules) {
    container.viewableRules = inputViewableRules;
  }
  container.estimatedRowSize = input.estimatedRowSize;
  container.snapToItem = input.snapToItem;
  container.snapAlignment = input.snapAlignment;

  /*
   * Decoration rows must never become the anchor. This runs before captureAnchor reads it,
   * and is rebuilt every frame so a row switching roles takes effect right away.
   */
  if (
    !input.nonAnchorKeysUnchanged &&
    (container.nonAnchorKeys.size() != inputNonAnchorKeys.size() ||
     !std::all_of(inputNonAnchorKeys.begin(), inputNonAnchorKeys.end(), [&](const std::string& ignoredKey) {
       return container.nonAnchorKeys.count(ignoredKey) != 0;
     }))) {
    container.nonAnchorKeys.clear();
    for (const std::string& ignoredKey : inputNonAnchorKeys) {
      container.nonAnchorKeys.insert(ignoredKey);
    }
  }

  // A drop waits for the frame whose keys make its change, see reconcileFrameKeys.
  if (input.dropHint.kind != DropHint::Kind::None && !input.dropHint.key.empty()) {
    container.state.pendingDrop = input.dropHint;
    container.state.pendingDropAtMs = input.frameTimeMs;
  } else if (
    container.state.pendingDrop.kind != DropHint::Kind::None && input.frameTimeMs > 0.0 &&
    container.state.pendingDropAtMs > 0.0 &&
    input.frameTimeMs - container.state.pendingDropAtMs > DROP_HINT_TIMEOUT_MS) {
    container.state.pendingDrop = DropHint{};
  }
}

namespace {

/*
 * Whether the keys went from before to after by exactly the change the hint names, with every
 * other row keeping its order. A sort that also moved other rows is not the drop.
 */
bool keysMakeDropChange(const std::vector<Row>& before, const KeyList& after, const DropHint& hint) {
  std::size_t expected = before.size();
  if (hint.kind == DropHint::Kind::Removed) {
    expected -= expected > 0 ? 1 : 0;
  } else if (hint.kind == DropHint::Kind::Inserted) {
    expected += 1;
  }
  if (hint.kind == DropHint::Kind::None || after.size() != expected) {
    return false;
  }
  bool foundBefore = false;
  bool foundAfter = false;
  std::size_t beforeIndex = 0;
  std::size_t afterIndex = 0;
  std::size_t movedBefore = UNDEFINED_INDEX;
  std::size_t movedAfter = UNDEFINED_INDEX;
  // Walk both lists without the hinted row. What is left must match key for key.
  while (true) {
    while (beforeIndex < before.size() && before[beforeIndex].key == hint.key) {
      foundBefore = true;
      movedBefore = beforeIndex;
      ++beforeIndex;
    }
    while (afterIndex < after.size() && after[afterIndex] == hint.key) {
      foundAfter = true;
      movedAfter = afterIndex;
      ++afterIndex;
    }
    if (beforeIndex == before.size() || afterIndex == after.size()) {
      break;
    }
    if (before[beforeIndex].key != after[afterIndex]) {
      return false;
    }
    ++beforeIndex;
    ++afterIndex;
  }
  if (beforeIndex != before.size() || afterIndex != after.size()) {
    return false;
  }
  switch (hint.kind) {
    case DropHint::Kind::Moved:
      return foundBefore && foundAfter && movedBefore != movedAfter;
    case DropHint::Kind::Removed:
      return foundBefore && !foundAfter;
    case DropHint::Kind::Inserted:
      return !foundBefore && foundAfter;
    case DropHint::Kind::None:
      break;
  }
  return false;
}

}

bool Virtualizer::applyGestureState(
  Container& container,
  const FrameInput& input,
  double inputOffset,
  bool coreOffsetWrite) {
  // A running correction survives while the offset has not moved. The user is not scrolling.
  bool userMovedOffset =
    !coreOffsetWrite && std::fabs(inputOffset - container.state.previousReportedOffset) >= OFFSET_MOVED_THRESHOLD;
  /*
   * When the user takes over, drop any running correction and stop pinning to the bottom.
   * The host's gesture phase decides. userScrolled only counts with a real move. A stale
   * flag can't cancel a correction and hosts without a phase still work.
   */
  bool gestureTakeover = (input.userScrolled && userMovedOffset) || input.scrollPhase == ScrollPhase::Dragging ||
                         input.scrollPhase == ScrollPhase::Settling;
  /*
   * Only a finger, or a user move that isn't momentum, cancels a scroll command.
   * A command sent during a fling must still run, even though its first frames report
   * the settling phase. The host stops the fling itself.
   */
  bool dragTakeover = input.scrollPhase == ScrollPhase::Dragging ||
                      (input.userScrolled && userMovedOffset && input.scrollPhase != ScrollPhase::Settling);
  bool scrollCommandInFlight =
    container.state.operation && (container.state.operation->type == OperationType::ScrollToEnd ||
                                  container.state.operation->type == OperationType::ScrollToKey ||
                                  container.state.operation->type == OperationType::ScrollToStart);
  /*
   * A correction that keeps the visible content in place is not something a gesture cancels.
   * A prepend during a fling runs update twice on the same settling report, and dropping the
   * correction on the second pass would leave the view unmoved. So keep it until the host
   * reports back its commit token, and shift it by any momentum travel before then.
   * A clamp to shorter content is kept the same way. Dropped on a report from before its write,
   * it would start again under a new token while the content still shrinks, and the host would
   * add the same correction to the view a second time.
   */
  bool maintainingAnchor = container.state.operation &&
                           container.state.operation->type == OperationType::MaintainAnchor &&
                           container.state.operation->target.mode == AnchorMode::Row;
  bool clampingShrink = container.state.operation && container.state.operation->type == OperationType::ShrinkClamp;
  bool echoesOperation =
    container.state.operation && !coreOffsetWrite && input.commitToken == container.state.operation->commitToken;
  bool confirmsOperation = echoesOperation && input.commitRevision == container.state.commitRevision;
  /*
   * Scrolling reported before the host applies the correction moves its target along.
   * A correction started during a gesture keeps following after the frames go idle, since
   * the end of a bounce still moves the offset. Other idle moves, like a host clamping to
   * shorter content, are not followed.
   */
  if (
    maintainingAnchor && !echoesOperation && userMovedOffset &&
    (gestureTakeover || container.state.operation->commitToken == container.state.gestureCommitToken)) {
    container.state.operation->target.offset += inputOffset - container.state.previousReportedOffset;
  }
  // The row a correction held is the row held so far for the capture that follows, see captureAnchor.
  auto endOperation = [&]() {
    if (container.state.operation->target.mode == AnchorMode::Row) {
      container.state.anchor.key = container.state.operation->target.key;
    }
    container.state.operation.reset();
  };
  /*
   * A correction made during a gesture is done once the host reports it back while idle. The
   * host added it to the moving view and has nothing left of it to apply, wherever the view rests.
   */
  bool survivesGesture = maintainingAnchor || clampingShrink;
  if (
    survivesGesture && confirmsOperation && !gestureTakeover &&
    container.state.operation->commitToken == container.state.gestureCommitToken) {
    endOperation();
  }
  if (gestureTakeover && container.state.operation) {
    bool keepsCorrection = survivesGesture && !confirmsOperation;
    if (!keepsCorrection && (!scrollCommandInFlight || dragTakeover)) {
      endOperation();
    }
  }
  if (gestureTakeover) {
    container.state.clampedAnchor.reset();
    if (dragTakeover) {
      container.state.pendingScrollToEnd = false;
    }
    container.state.invertedInitialized = true;
    container.state.invertedOpeningPin = false;
  }
  container.state.gestureActive = gestureTakeover;
  return gestureTakeover;
}

bool Virtualizer::applyInvertedBottomPin(
  Container& container,
  const FrameInput& input,
  double inputOffset,
  bool gestureTakeover) {
  // Whether an inverted list rests at its bottom. Rows appended there get followed.
  bool restingAtBottom = false;

  /*
   * Pin or release the inverted list's bottom.
   * Judge it with last frame's total and window together. Mixing frames would make a
   * keyboard opening or a rotation release a reader who never moved. That is also why
   * this runs before the reconcile below.
   * A gesture releases the pin here. A report that moved toward the bottom pins again when the
   * user or a scroll command made the move. Shrinking content or our own correction can't
   * quietly pin the reader again.
   * A scroll command also decides when the view arrives at its target, see resolveScroll. Away
   * from the bottom it releases the pin. On the bottom it pins again without a move, because a
   * host that animated there on its own lands the command where the view already is.
   */
  if (container.inverted) {
    double previousOffset = container.state.previousReportedOffset;
    double bottomTotal = container.horizontal ? container.revision.contentWidth : container.revision.contentHeight;
    double bottomWindow = container.horizontal ? container.revision.windowWidth : container.revision.windowHeight;
    bool atBottom = atInvertedBottom(inputOffset, bottomTotal, bottomWindow);
    // Content that fits the window has no bottom to leave. A bounce must not release it.
    bool scrollable = bottomTotal > bottomWindow;

    if (gestureTakeover && scrollable && !atBottom) {
      container.state.invertedBottomReleased = true;
    } else if (
      container.state.invertedBottomReleased && atBottom && inputOffset >= previousOffset + OFFSET_MOVED_THRESHOLD &&
      (input.userScrolled || container.state.pendingScrollToEnd ||
       (container.state.operation && (container.state.operation->type == OperationType::ScrollToEnd ||
                                      container.state.operation->type == OperationType::ScrollToKey)))) {
      container.state.invertedBottomReleased = false;
    }

    restingAtBottom = !gestureTakeover && !container.state.invertedBottomReleased &&
                      container.state.invertedInitialized && !container.revision.rows.empty() && bottomWindow > 0.0 &&
                      atBottom;
  }
  // resolveScroll reads this to hold the bottom while the list opens.
  container.state.restingAtInvertedBottom = restingAtBottom;
  return restingAtBottom;
}

void Virtualizer::reconcileFrameKeys(
  Container& container,
  const FrameInput& input,
  const KeyList& inputKeys,
  double inputOffset,
  bool restingAtBottom,
  bool hadRowsBefore,
  std::string& anchorKey,
  std::size_t& anchorIndex,
  double& anchorDelta) {
  /*
   * Debug only. Log the frame where the keys changed, which is when JS and native indices
   * drift apart. oldFront@newIdx is how many rows were prepended above the old top row.
   */
#if SHADOWLIST_DEBUG_LOG
  {
    std::size_t previousSize = container.revision.rows.size();
    std::size_t nextSize = inputKeys.size();
    bool frontChanged = previousSize && nextSize && container.revision.rows.front().key != inputKeys.front();
    if (previousSize != nextSize || frontChanged) {
      std::size_t previousFrontNextIndex = UNDEFINED_INDEX;
      if (previousSize) {
        const std::string& previousFront = container.revision.rows.front().key;
        for (std::size_t nextRowIndex = 0; nextRowIndex < nextSize; ++nextRowIndex) {
          if (inputKeys[nextRowIndex] == previousFront) {
            previousFrontNextIndex = nextRowIndex;
            break;
          }
        }
      }
      SHADOWLIST_LOG(
        "  RECONCILE: size %zu->%zu front '%s'->'%s' oldFront@newIdx=%zd anchorKey=%s anchorDelta=%.1f", previousSize,
        nextSize, previousSize ? container.revision.rows.front().key.c_str() : "(none)",
        nextSize ? inputKeys.front().c_str() : "(none)", static_cast<std::ptrdiff_t>(previousFrontNextIndex),
        anchorKey.empty() ? "(none)" : anchorKey.c_str(), anchorDelta);
    }
  }
#endif

  /*
   * Match the rows to the new keys. Most commits don't change the keys. Compare them
   * first and skip the rebuild, which is the main cost of each commit after a prepend.
   */
  KeyEdit keyEdit = input.keyEdit;
  bool keysChanged = !input.keysUnchanged && container.revision.rows.size() != inputKeys.size();
  if (!keysChanged && !input.keysUnchanged) {
    /*
     * The same count. The keys from the first to the last one that differs are a splice,
     * which the reconcile then takes without comparing the keys again.
     */
    const std::vector<Row>& rows = container.revision.rows;
    inputKeys.visit([&](auto keyAt) {
      std::size_t count = inputKeys.size();
      std::size_t first = 0;
      while (first < count && rows[first].key == keyAt(first)) {
        ++first;
      }
      if (first < count) {
        std::size_t end = count;
        while (end - 1 > first && rows[end - 1].key == keyAt(end - 1)) {
          --end;
        }
        keysChanged = true;
        keyEdit = KeyEdit{KeyEditKind::Splice, 0, first, end - first, end - first};
      }
    });
  }
  if (keysChanged) {
    container.state.clampedAnchor.reset();
    // New keys end the opening settle.
    container.state.invertedOpeningPin = false;
    /*
     * With followAppends, an inverted list resting at the bottom scrolls to new rows
     * appended below. By default they land below the fold. Following runs as a scroll to
     * the end, which yields to a drag. A reply growing in place is not an append.
     */
    std::string previousLastKey =
      restingAtBottom && input.followAppends ? container.revision.rows.back().key : std::string();
    std::vector<Anchor> fallbackAnchors = captureFallbackAnchors(container, anchorIndex, inputOffset);
    /*
     * The keys make exactly the change a drag just showed: its row moved within the list, left
     * it for another list of a drag board, or landed here from one. The drag already showed
     * every row in its new place at this offset. Holding the anchor would scroll by the distance
     * the anchor row moved, the whole move when the dragged row was the anchor, like the top row
     * dragged down, or a row's height when one lands above it. Keep the offset. The next frame
     * captures a new anchor. The hint is used up by this key change either way.
     */
    DropHint drop = std::move(container.state.pendingDrop);
    container.state.pendingDrop = DropHint{};
    bool dropKeepsOffset = keysMakeDropChange(container.revision.rows, inputKeys, drop);
    std::size_t survivors = reconcileRows(container, inputKeys, keyEdit);
    if (dropKeepsOffset) {
      SHADOWLIST_LOG(
        "  drop keeps offset: %s kind=%d, anchor %s released", drop.key.c_str(), static_cast<int>(drop.kind),
        anchorKey.empty() ? "(none)" : anchorKey.c_str());
      container.state.anchor = Anchor{"", 0.0, AnchorMode::Row};
      anchorKey.clear();
      anchorDelta = 0.0;
      fallbackAnchors.clear();
    }
    /*
     * An inverted list whose rows were all replaced, like another conversation, opens on the
     * new bottom the way a fresh list does.
     */
    if (container.inverted && hadRowsBefore && survivors == 0 && !container.revision.rows.empty()) {
      SHADOWLIST_LOG("  inverted swap: %zu rows, pinning to the bottom again", container.revision.rows.size());
      container.state.invertedInitialized = false;
      container.state.invertedBottomReleased = false;
      container.state.invertedOpeningPin = false;
      container.state.operation.reset();
      container.state.pendingScrollToEnd = false;
      anchorKey.clear();
      fallbackAnchors.clear();
    }
    /*
     * The anchor row may have been removed, like a refresh that drops the top post while
     * adding new ones. Hold the next row that was on screen instead.
     */
    anchorIndex = anchorKey.empty() ? UNDEFINED_INDEX : container.indexOfKey(anchorKey);
    if (!anchorKey.empty() && anchorIndex == UNDEFINED_INDEX) {
      for (const Anchor& candidate : fallbackAnchors) {
        std::size_t candidateIndex = container.indexOfKey(candidate.key);
        if (candidateIndex != UNDEFINED_INDEX) {
          SHADOWLIST_LOG(
            "  anchor fallback: %s -> %s sub=%.1f", anchorKey.c_str(), candidate.key.c_str(), candidate.offset);
          container.state.anchor = candidate;
          anchorKey = candidate.key;
          anchorIndex = candidateIndex;
          anchorDelta = candidate.offset;
          break;
        }
      }
    }
    if (!previousLastKey.empty()) {
      std::size_t previousLastIndex = container.indexOfKey(previousLastKey);
      // A scroll command asked for another place. Following the append would take the view from it.
      if (
        previousLastIndex != UNDEFINED_INDEX && previousLastIndex + 1 < container.revision.rows.size() &&
        !scrollCommandOwnsOffset(container)) {
        container.state.pendingScrollToEnd = true;
      }
    }
  }
}

void Virtualizer::measureFrame(
  Container& container,
  const FrameInput& input,
  double previousHeaderSize,
  bool hadRowsBefore,
  const std::string& anchorKey,
  std::size_t anchorIndex,
  double anchorDelta) {
  /*
   * Apply sizes the host predicted since the last frame. This runs after the reconcile to
   * give new rows theirs, and before measure for the measured range to use the predicted sizes.
   */
  consumePredictions(container);

  container.revision.offsetX = input.offsetX;
  container.revision.offsetY = input.offsetY;
  double previousWindowSize = container.getWindowSize();
  container.revision.windowWidth = input.windowWidth;
  container.revision.windowHeight = input.windowHeight;
  /*
   * A window change that moves the offset, like an inverted list following its bottom as the
   * composer grows, is our own write and gets published even when nothing else corrects.
   */
  double offsetBeforeWindow = container.getOffset();
  container.state.offsetCorrected = false;
  applyWindowSizeChange(container, previousWindowSize);
  bool windowMovedOffset = container.state.offsetCorrected && container.getOffset() != offsetBeforeWindow;
  anchorDelta = container.state.anchor.offset;
  measure(container);

  /*
   * Settle a header size change the same way the Fabric layout pass does. The code below
   * then doesn't read it as a scroll. An offset moved here is our own write. It can't confirm
   * a running correction, and it is published even if nothing else corrects.
   */
  bool headerMovedOffset = false;
  if (hadRowsBefore && container.headerSize != previousHeaderSize) {
    double offsetBeforeHeader = container.getOffset();
    container.state.offsetCorrected = false;
    applyHeaderSizeChange(container, previousHeaderSize);
    anchorDelta = container.state.anchor.offset;
    headerMovedOffset = container.state.offsetCorrected && container.getOffset() != offsetBeforeHeader;
    if (headerMovedOffset) {
      measure(container, true);
    }
  }

  SHADOWLIST_LOG(
    "  measured: total=(%.1f,%.1f) offset=(%.1f,%.1f) visible=[%zd..%zd] visKeys=[%s..%s] anchorKey=%s anchor@newIdx=%zd",
    container.revision.contentWidth, container.revision.contentHeight, container.revision.offsetX,
    container.revision.offsetY, static_cast<std::ptrdiff_t>(container.getMeasuredRange().low),
    static_cast<std::ptrdiff_t>(container.getMeasuredRange().high),
    debugKeyAt(container, container.getMeasuredRange().low), debugKeyAt(container, container.getMeasuredRange().high),
    anchorKey.empty() ? "(none)" : anchorKey.c_str(), static_cast<std::ptrdiff_t>(anchorIndex));

  // Apply scroll corrections, and pick the measured range again if the offset moved.
  bool offsetConfirmed = !input.offsetEnabled && !headerMovedOffset && !windowMovedOffset;
  // An earlier own-write report cannot ask for another clamp after a newer size correction.
  bool reportedBeforeWrite = !input.offsetEnabled && !input.userScrolled && input.commitRevision != 0 &&
                             input.commitRevision < container.state.commitRevision;
  bool scrollCorrected =
    resolveScroll(container, anchorKey, anchorIndex, anchorDelta, hadRowsBefore, offsetConfirmed, reportedBeforeWrite);
  if (headerMovedOffset || windowMovedOffset) {
    container.state.offsetCorrected = true;
  }
  /*
   * The first revision fills from the edge. A view that already rests away from it, like a
   * list whose sizes were dropped (ListDriver::resetKeepingPosition) and whose anchor row
   * lands right where the view is, needs the measured range at its offset, or no row shows there
   * until the next layout.
   */
  bool restsAwayFromEdge =
    container.revisionCount == REVISION_COUNT_FIRST && !container.inverted && container.getOffset() > 0.0;
  if (scrollCorrected || restsAwayFromEdge) {
    measure(container, true);
    SHADOWLIST_LOG(
      "  remeasured: offset=(%.1f,%.1f) visible=[%zd..%zd] visKeys=[%s..%s] invInit=%d", container.revision.offsetX,
      container.revision.offsetY, static_cast<std::ptrdiff_t>(container.getMeasuredRange().low),
      static_cast<std::ptrdiff_t>(container.getMeasuredRange().high),
      debugKeyAt(container, container.getMeasuredRange().low), debugKeyAt(container, container.getMeasuredRange().high),
      container.state.invertedInitialized ? 1 : 0);
  }
}

void Virtualizer::measure(Container& container, bool rangeFromOffset) {
  std::lock_guard<std::recursive_mutex> lock(container.coreMutex);

  // Reset the measured range so it reflects only this pass.
  container.revision.measuredLow = UNDEFINED_INDEX;
  container.revision.measuredHigh = UNDEFINED_INDEX;
  container.state.measuredRangeStale = false;

  /*
   * After an insert, remove or reorder, rows still hold their old offsets. Reflow first so
   * the measured range is chosen from real positions and no row that moved into view is left blank.
   * It also lets the measured range pass use its fast search instead of scanning every row.
   * A new fallback size moves every row that has no size of its own the same way.
   */
  auto [fallbackWidth, fallbackHeight] = effectiveFallbackSize(container);
  bool fallbackChanged =
    fallbackWidth != container.state.previousFallbackWidth || fallbackHeight != container.state.previousFallbackHeight;
  bool spanConfigChanged =
    container.state.hasRowSpanSource &&
    (container.numberOfColumns != container.state.previousLayoutNumberOfColumns ||
     container.horizontal != container.state.previousLayoutHorizontal ||
     (container.horizontal ? container.revision.windowHeight != container.state.previousLayoutWindowHeight
                           : container.revision.windowWidth != container.state.previousLayoutWindowWidth));
  bool spansChanged = container.state.rowSpansVersion != container.state.previousLayoutRowSpansVersion;
  bool spanSizesChanged = container.state.hasRowSpans && container.state.rowSizeDirtyFromIndex != UNDEFINED_INDEX;
  if (container.state.rowStructureDirty || fallbackChanged || spansChanged || spanConfigChanged || spanSizesChanged) {
    layoutRows(container);
  }

  // The first revision fills from the edge. After a correction, use the corrected offset.
  if (!rangeFromOffset && container.revisionCount == REVISION_COUNT_FIRST) {
    measureFirstRevision(container);
  } else {
    measureNextRevision(container);
  }

  layoutRows(container);
  recomputeContentSize(container);
}

void Virtualizer::measureFirstRevision(Container& container) {
  if (container.state.hasRowSpans) {
    measureNextRevision(container);
    return;
  }
  std::size_t rowCount = container.revision.rows.size();
  double windowSize = container.getWindowSize();
  double effectiveColumns = container.numberOfColumns > 0 ? static_cast<double>(container.numberOfColumns) : 1.0;

  std::size_t measuredLow = UNDEFINED_INDEX;
  std::size_t measuredHigh = UNDEFINED_INDEX;
  double accumulated = 0.0;

  // Fill from the start, or from the end for an inverted list.
  for (std::size_t iteration = 0; iteration < rowCount; ++iteration) {
    std::size_t nextRowIndex = container.inverted ? (rowCount - 1 - iteration) : iteration;
    if (!visitMeasuredRow(container, nextRowIndex, measuredLow, measuredHigh)) {
      continue;
    }

    const Row& nextRow = container.revision.rows[nextRowIndex];
    accumulated += container.horizontal ? nextRow.width : nextRow.height;

    // Stop once the window plus the overscan buffer is full, shared across columns.
    if (accumulated / effectiveColumns >= windowSize * (1.0 + container.overscan)) {
      break;
    }
  }

  finalizeMeasurement(container, measuredLow, measuredHigh);
}

void Virtualizer::measureNextRevision(Container& container) {
  std::size_t rowCount = container.revision.rows.size();
  double offset = container.getOffset();
  double windowSize = container.getWindowSize();

  /*
   * Measure the window plus a buffer on each side so scrolling shows rows, not blanks.
   * Overscan counts in window heights. 1 means one window above and one below.
   */
  double overscanSize = windowSize * container.overscan;
  double lowerBound = offset - overscanSize;
  double upperBound = offset + windowSize + overscanSize;

  std::size_t measuredLow = UNDEFINED_INDEX;
  std::size_t measuredHigh = UNDEFINED_INDEX;

  // Before a reflow, offsets may be stale and out of order. Scan every row instead.
  bool geometryOrdered = !container.state.rowStructureDirty;

  auto rowOffsetAt = [&](std::size_t index) {
    const Row& row = container.revision.rows[index];
    return container.horizontal ? row.offsetX : row.offsetY;
  };
  auto rowSizeAt = [&](std::size_t index) {
    const Row& row = container.revision.rows[index];
    return container.horizontal ? row.width : row.height;
  };

  auto visit = [&](std::size_t nextRowIndex) { visitMeasuredRow(container, nextRowIndex, measuredLow, measuredHigh); };

  /*
   * Binary search a column for the first row whose end is past lowerBound.
   * This works because rows in a column sit end to end. Deep scrolls avoid walking every row.
   */
  auto seekTrack = [&](std::size_t first, std::size_t step) {
    std::size_t low = 0;
    std::size_t high = first < rowCount ? (rowCount - 1 - first) / step + 1 : 0;
    while (low < high) {
      std::size_t mid = low + (high - low) / 2;
      std::size_t index = first + mid * step;
      if (rowOffsetAt(index) + rowSizeAt(index) <= lowerBound) {
        low = mid + 1;
      } else {
        high = mid;
      }
    }
    return low;
  };

  if (geometryOrdered && container.state.hasRowSpans) {
    container.state.spanRanges.visit(lowerBound, upperBound, visit);
  } else if (geometryOrdered && container.numberOfColumns <= 1) {
    for (std::size_t nextRowIndex = seekTrack(0, 1); nextRowIndex < rowCount; ++nextRowIndex) {
      if (rowOffsetAt(nextRowIndex) > upperBound) {
        break;
      }
      visit(nextRowIndex);
    }
  } else if (geometryOrdered && container.numberOfColumns > 1) {
    // Rows go to columns in turn. Each column is in order. Search each one separately.
    for (std::size_t track = 0; track < container.numberOfColumns && track < rowCount; ++track) {
      std::size_t stepsPast = seekTrack(track, container.numberOfColumns);
      for (std::size_t nextRowIndex = track + stepsPast * container.numberOfColumns; nextRowIndex < rowCount;
           nextRowIndex += container.numberOfColumns) {
        if (rowOffsetAt(nextRowIndex) > upperBound) {
          break;
        }
        visit(nextRowIndex);
      }
    }
  } else {
    // Offsets are not in order yet. Check every row against the window.
    for (std::size_t nextRowIndex = 0; nextRowIndex < rowCount; ++nextRowIndex) {
      double rowOffset = rowOffsetAt(nextRowIndex);
      double rowSize = rowSizeAt(nextRowIndex);

      // A row that starts above the window but still overlaps it counts too.
      if (rowOffset > upperBound || rowOffset + rowSize <= lowerBound) {
        continue;
      }
      visit(nextRowIndex);
    }
  }

  finalizeMeasurement(container, measuredLow, measuredHigh);
}

void Virtualizer::finalizeMeasurement(Container& container, std::size_t measuredLow, std::size_t measuredHigh) {
  container.revision.measuredLow = measuredLow;
  container.revision.measuredHigh = measuredHigh;
}

}
