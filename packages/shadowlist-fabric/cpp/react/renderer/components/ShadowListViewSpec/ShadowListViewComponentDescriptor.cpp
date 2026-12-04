#include "ShadowListViewComponentDescriptor.h"

#include <chrono>
#include <cmath>
#include <cstdint>

namespace facebook::react {

void ShadowListViewComponentDescriptor::adopt(ShadowNode& shadowNode) const {
  ConcreteComponentDescriptor::adopt(shadowNode);

  // Debug trace, does nothing unless the app was launched with SHADOWLIST_FRAME_TRACE=1.
  if (!jsTraceInstalled_.exchange(true, std::memory_order_relaxed)) {
    shadowlist::detail::installJsTrace(contextContainer_);
  }

  auto& shadowlistViewShadowNode = static_cast<ShadowListViewShadowNode&>(shadowNode);

  /*
   * Create the core for a list's first node. Clones carry it along. One core is shared
   * by all clones and freed with the node family. No registry here that could leak.
   */
  if (!shadowlistViewShadowNode.getContainerManager()) {
    shadowlistViewShadowNode.setContainerManager(std::make_shared<azimgd::shadowlist::Container>());
    shadowlistViewShadowNode.setGeometryCache(std::make_shared<ShadowListViewGeometryCache>());
  }

  auto& shadowlistViewProps = static_cast<const ShadowListViewShadowNode::ConcreteProps&>(*shadowNode.getProps());
  /*
   * A React commit clones the list with the state React last saw, which can be several
   * reports old, for example still holding the offset from before a correction. Fabric
   * catches up later in the commit, but update() would already have anchored on the old
   * offset and moved the content by the difference. So the clone takes the newest committed
   * state first.
   */
  [[maybe_unused]] bool tookCommittedState = shadowlistViewShadowNode.adoptCommittedState();
  // Held here. A live report below gives the node a new state.
  const auto adoptedState = shadowNode.getState();
  auto& shadowlistViewState = static_cast<const ShadowListViewShadowNode::ConcreteState&>(*adoptedState);
  auto& shadowlistViewEventEmitter =
    static_cast<const ShadowListViewShadowNode::ConcreteEventEmitter&>(*shadowNode.getEventEmitter());

  /*
   * The host only sends a state update when its offset leaves the published band, but it
   * writes every frame into the live report. If that report is newer than this state, this
   * commit runs on it. The core then sees where the screen really is, see ShadowListLiveScroll.
   * The report goes into this node's state too. The layout pass starts a correction from
   * the same offset the core used. A state with an offset of our own to apply, like a scroll
   * command, is left alone.
   */
  bool tookLiveReport = shadowlistViewShadowNode.takeLiveScrollReport();

  /*
   * Take a reference. A copy of the state costs allocations and refcount bumps on every
   * commit, including every scroll frame, and we only read it.
   */
  const auto& shadowlistViewStateData =
    tookLiveReport ? shadowlistViewShadowNode.getStateData() : shadowlistViewState.getData();
  if (tookCommittedState) {
    SHADOWLIST_LOG(
      "adopt: took the committed state rev=%zu off=(%.1f,%.1f)", adoptedState->getRevision(),
      shadowlistViewStateData.offsetX_, shadowlistViewStateData.offsetY_);
  }
  auto shadowlistViewLayoutMetrics = static_cast<YogaLayoutableShadowNode&>(shadowNode).getLayoutMetrics();

  auto containerManager = shadowlistViewShadowNode.getContainerManager().get();

  /*
   * Lock the shared core for this commit. adopt() can run at the same time as layout,
   * replaceChild or update on another clone of the same list. The mutex is recursive
   * because update() takes it again.
   */
  std::lock_guard<std::recursive_mutex> coreLock(containerManager->coreMutex);

  const auto& mountDriver = shadowlistViewStateData.mountDriver_;
  if (mountDriver) {
    mountDriver->setContainerManager(shadowlistViewShadowNode.getContainerManager());
  }
  applyEventCallbacks(shadowlistViewShadowNode, shadowlistViewProps, containerManager, mountDriver);

  const auto& callbacksCache = shadowlistViewShadowNode.getGeometryCache();
  const auto& eventEmitter = shadowNode.getEventEmitter();

  /*
   * setStartReachedEnabled and setEndReachedEnabled write these flags into state, and the
   * core checks them before firing the reached callbacks.
   */
  containerManager->setStartReachedEnabled(shadowlistViewStateData.startReachedEnabled_);
  containerManager->setEndReachedEnabled(shadowlistViewStateData.endReachedEnabled_);

  /*
   * Tell JS when a drag starts or ends. The platform view bumps the sequence only on pick
   * up and drop, since finger tracking stays native. Fire once per new sequence, never for an
   * older state, see takeDragEventSequence.
   * A drop also tells the core what it did to this list's keys, see DropHint: a row moved
   * within the list, or left it for another list of the drag board. A row landing here from
   * another list comes as DRAG_EVENT_LAND, which JS does not hear. The core keeps the offset
   * when the data change lands.
   */
  azimgd::shadowlist::DropHint dropHint;
  double dragEventSequence = shadowlistViewStateData.dragEventSequence_;
  std::uint64_t dragSequence =
    std::isfinite(dragEventSequence) && dragEventSequence >= 1.0 ? static_cast<std::uint64_t>(dragEventSequence) : 0;
  if (containerManager->takeDragEventSequence(dragSequence)) {
    const std::string& dragSourceKey = shadowlistViewStateData.dragSourceKey_;
    const std::string& dragDestinationKey = shadowlistViewStateData.dragDestinationKey_;
    switch (static_cast<int>(shadowlistViewStateData.dragEventType_)) {
      case azimgd::shadowlist::DRAG_EVENT_START:
        shadowlistViewEventEmitter.onDragStart({.key = dragSourceKey});
        break;
      case azimgd::shadowlist::DRAG_EVENT_END:
        shadowlistViewEventEmitter.onDragEnd({
          .sourceKey = dragSourceKey,
          .destinationKey = dragDestinationKey,
          .destinationListId = shadowlistViewStateData.dragDestinationListId_,
          .destinationIndex = static_cast<int>(shadowlistViewStateData.dragDestinationIndex_),
        });
        if (!shadowlistViewStateData.dragDestinationListId_.empty()) {
          dropHint = {azimgd::shadowlist::DropHint::Kind::Removed, dragSourceKey};
        } else if (dragSourceKey != dragDestinationKey) {
          dropHint = {azimgd::shadowlist::DropHint::Kind::Moved, dragSourceKey};
        }
        break;
      case azimgd::shadowlist::DRAG_EVENT_LAND:
        dropHint = {azimgd::shadowlist::DropHint::Kind::Inserted, dragSourceKey};
        break;
      default:
        break;
    }
  }

  /*
   * Handle a pending scrollToRow. The command writes its target into state and the
   * prop gives the initial index. The core picks which wins and scrolls once per target.
   * An animated command only gets an estimate here, which the layout pass publishes. The
   * host animates there and sends the same command again without the animation.
   * A far one starts close to its target, over the rows JS mounted for it, see
   * commandApproachOffset.
   */
  std::size_t seedRow = azimgd::shadowlist::UNDEFINED_INDEX;
  bool animatedCommand = shadowlistViewStateData.scrollIndexAnimated_;
  double animatedSequence = shadowlistViewStateData.scrollIndexSequence_;
  // A command that waited for rows was replaced or given its estimate.
  if (
    callbacksCache && callbacksCache->animationWaitSequence != 0.0 &&
    (!animatedCommand || animatedSequence != callbacksCache->animationWaitSequence ||
     animatedSequence <= callbacksCache->animationSequence)) {
    callbacksCache->animationWaitSequence = 0.0;
  }
  if (
    animatedCommand && callbacksCache && animatedSequence > callbacksCache->animationSequence &&
    animatedSequence != callbacksCache->animationWaitSequence) {
    auto target = azimgd::shadowlist::commandTargetOffset(
      *containerManager, shadowlistViewStateData.scrollIndex_, shadowlistViewStateData.scrollIndexViewPosition_,
      shadowlistViewStateData.scrollIndexViewOffset_);
    if (target) {
      double offset =
        shadowlistViewProps.horizontal ? shadowlistViewStateData.offsetX_ : shadowlistViewStateData.offsetY_;
      auto approach = azimgd::shadowlist::commandApproachOffset(
        *containerManager, offset, *target, shadowlistViewShadowNode.getMountedRows(*containerManager));
      /*
       * JS mounts the rows around a command's row before it sends the command. It cannot for an
       * offset. A far one waits for the rows: this asks for them, and the layout pass of JS's
       * answer publishes the estimate, see ShadowListViewShadowNode::publishLayoutState.
       */
      bool far =
        std::fabs(*target - offset) > azimgd::shadowlist::FAR_COMMAND_WINDOWS * containerManager->getWindowSize();
      bool waits = !approach && far && mountDriver && *target > 0.0 &&
                   shadowlistViewStateData.scrollIndex_ == azimgd::shadowlist::SCROLL_TO_OFFSET_INDEX;
      if (waits) {
        callbacksCache->animationWaitSequence = animatedSequence;
        callbacksCache->animationWaitGeneration = shadowlistViewProps.mountedGeneration;
        callbacksCache->animationWaitOffset = *target;
        seedRow = azimgd::shadowlist::rowIndexAtOffset(*containerManager, *target);
      } else {
        callbacksCache->animationSequence = animatedSequence;
        callbacksCache->animationOffset = *target;
        callbacksCache->animationJumps = approach.has_value();
        callbacksCache->animationFrom = approach.value_or(0.0);
      }
    }
  }
  if (callbacksCache && shadowlistViewStateData.scrollIndexSequence_ > callbacksCache->revealedCommandSequence) {
    callbacksCache->revealedCommandSequence = shadowlistViewStateData.scrollIndexSequence_;
    callbacksCache->revealConcealedRows = true;
  }
  containerManager->requestScrollToRow(
    shadowlistViewStateData.scrollIndex_, animatedCommand ? 0.0 : shadowlistViewStateData.scrollIndexSequence_,
    shadowlistViewProps.scrollIndex < 0 ? azimgd::shadowlist::UNDEFINED_INDEX
                                        : static_cast<std::size_t>(shadowlistViewProps.scrollIndex),
    shadowlistViewStateData.scrollIndexViewPosition_, shadowlistViewStateData.scrollIndexViewOffset_);

  /*
   * Answer an anchor request once, with the row at the viewport start of the offset this
   * commit runs on.
   */
  if (callbacksCache && shadowlistViewStateData.anchorRequestSequence_ > callbacksCache->anchorRequestSequence) {
    callbacksCache->anchorRequestSequence = shadowlistViewStateData.anchorRequestSequence_;
    double offset =
      shadowlistViewProps.horizontal ? shadowlistViewStateData.offsetX_ : shadowlistViewStateData.offsetY_;
    auto anchor = azimgd::shadowlist::anchorStateAt(*containerManager, offset);
    ShadowListViewEventEmitter::OnAnchorState event;
    event.found = anchor.has_value();
    event.key = anchor ? anchor->key : std::string();
    event.offset = anchor ? anchor->offset : 0.0;
    shadowlistViewEventEmitter.onAnchorState(event);
  }

  azimgd::shadowlist::FrameInput input;
  auto geometryCache = shadowlistViewShadowNode.getGeometryCache();
  const auto& currentProps = shadowNode.getProps();
  /*
   * The same props pointer means the same props, like on a scroll frame. The cache holds the
   * previous props so the address can't be reused.
   */
  bool sameProps = geometryCache && geometryCache->keysProps == currentProps;

  /*
   * Row keys. JS normally keeps them in the list's key store, and the props only name the version,
   * see ShadowListStoreJsi.h. A snapshot never changes: the same one means the same keys. A props
   * change that leaves the keys alone, like the mounted range moving, costs no copy and no
   * comparison. Without a store the keys come in rowKeys. The core points at them instead of
   * copying, since props never change and outlive this call.
   */
  auto keysSnapshot = rowKeysSnapshot(geometryCache.get(), shadowlistViewProps);
  azimgd::shadowlist::KeyList rowKeys =
    keysSnapshot ? keysSnapshot->keys() : azimgd::shadowlist::KeyList(shadowlistViewProps.rowKeys);
  input.keysRef = rowKeys;
  bool keysChanged;
  if (keysSnapshot) {
    const auto& previous = geometryCache->keysSnapshot;
    keysChanged = previous != keysSnapshot;
    input.keysUnchanged = !keysChanged;
    // A splice of the keys the core last took skips its comparison of every key.
    if (keysChanged && previous && keysSnapshot->getBaseVersion() == previous->getVersion()) {
      input.keyEdit = keysSnapshot->getEdit();
    }
  } else {
    keysChanged = !sameProps;
    input.keysUnchanged = sameProps;
  }
  /*
   * Keys of decoration rows like date pills and dividers that the core must never use as
   * the anchor for keeping content in place. An empty list means any row can be the anchor.
   * Props the core already took, or props with the same list, leave the core's set alone.
   */
  input.nonAnchorKeysRef = &shadowlistViewProps.nonAnchorKeys;
  input.nonAnchorKeysUnchanged =
    sameProps || (geometryCache && geometryCache->keysProps &&
                  static_cast<const ShadowListViewProps&>(*geometryCache->keysProps).nonAnchorKeys ==
                    shadowlistViewProps.nonAnchorKeys);
  input.dropHint = std::move(dropHint);
  input.frameTimeMs =
    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
  input.windowWidth = shadowlistViewLayoutMetrics.frame.size.width;
  input.windowHeight = shadowlistViewLayoutMetrics.frame.size.height;
  // These are current because the layout pass writes the header and footer sizes into the core.
  input.headerSize = containerManager->headerSize;
  input.footerSize = containerManager->footerSize;
  /*
   * Rows that stick. A sectioned list's header rows come with its keys from the store. Otherwise
   * stickyIndices, converted once per props and lent to the core, since they only change with
   * the props.
   */
  if (keysSnapshot && keysSnapshot->getKind() == azimgd::shadowlist::RowKeysSnapshot::Kind::Sections) {
    input.stickyIndicesRef = &keysSnapshot->getStickyRows();
  } else if (geometryCache) {
    if (geometryCache->stickyIndicesProps != currentProps) {
      azimgd::shadowlist::stickyIndicesFromProps(shadowlistViewProps.stickyIndices, geometryCache->stickyIndices);
      geometryCache->stickyIndicesProps = currentProps;
    }
    input.stickyIndicesRef = &geometryCache->stickyIndices;
  } else {
    azimgd::shadowlist::stickyIndicesFromProps(shadowlistViewProps.stickyIndices, input.stickyIndices);
  }
  input.inverted = shadowlistViewProps.inverted;
  input.followAppends = shadowlistViewProps.followAppends;
  input.horizontal = shadowlistViewProps.horizontal;
  input.numberOfColumns =
    shadowlistViewProps.numberOfColumns > 0 ? static_cast<std::size_t>(shadowlistViewProps.numberOfColumns) : 1;
  input.rowSpansUnchanged = geometryCache && geometryCache->rowSpansVersion == shadowlistViewProps.rowSpansVersion;
  if (geometryCache) {
    if (!input.rowSpansUnchanged) {
      auto& spans = geometryCache->rowSpans;
      spans.clear();
      spans.reserve(shadowlistViewProps.rowSpans.size());
      for (auto span : shadowlistViewProps.rowSpans) {
        spans.push_back(span > 0 ? static_cast<std::size_t>(span) : 1);
      }
      geometryCache->rowSpansVersion = shadowlistViewProps.rowSpansVersion;
    }
    input.rowSpansRef = &geometryCache->rowSpans;
  } else {
    for (auto span : shadowlistViewProps.rowSpans) {
      input.rowSpans.push_back(span > 0 ? static_cast<std::size_t>(span) : 1);
    }
  }
  if (geometryCache) {
    geometryCache->columnPaddings.assign(
      shadowlistViewProps.columnPaddings.begin(), shadowlistViewProps.columnPaddings.end());
  }
  input.overscan = shadowlistViewProps.overscan;
  input.startReachedThreshold = shadowlistViewProps.startReachedThreshold;
  input.endReachedThreshold = shadowlistViewProps.endReachedThreshold;
  /*
   * Viewability rules, two values each: the threshold from 0 to 1, then 1 for viewport
   * coverage or 0 for the row's own share. Read once per props and lent to the core.
   */
  if (geometryCache) {
    if (geometryCache->viewableRulesProps != currentProps) {
      viewableRulesFromProps(shadowlistViewProps.viewableRules, geometryCache->viewableRules);
      geometryCache->viewableRulesProps = currentProps;
    }
    input.viewableRulesRef = &geometryCache->viewableRules;
  } else {
    viewableRulesFromProps(shadowlistViewProps.viewableRules, input.viewableRules);
  }
  input.snapToItem = shadowlistViewProps.snapToItem;
  input.snapAlignment = static_cast<azimgd::shadowlist::SnapAlignment>(shadowlistViewProps.snapAlignment);

  // Offset, echoed token, user scroll flag and gesture phase, see applyHostScroll.
  azimgd::shadowlist::applyHostScroll(input, shadowlistViewStateData.scrollState());

  /*
   * Give the core predicted sizes before update(). This frame then picks its window from
   * real sizes instead of estimates.
   */
  applyRowSizeSpecs(
    shadowlistViewShadowNode, shadowlistViewProps, containerManager, shadowlistViewLayoutMetrics.frame.size.width,
    shadowlistViewLayoutMetrics.pointScaleFactor, shadowNode.getSurfaceId());

  /*
   * The mounted range, viewability and prefetch take this commit's props, then the core's
   * reports during update, see ShadowListMountDriver.
   */
  if (mountDriver) {
    mountDriver->beginCommit(
      shadowlistViewProps, std::static_pointer_cast<const ShadowListViewShadowNode::ConcreteEventEmitter>(eventEmitter),
      !sameProps || keysChanged);
  }
  if (mountDriver && seedRow != azimgd::shadowlist::UNDEFINED_INDEX) {
    mountDriver->requestSeed(seedRow);
  }

  // If the core throws, skip the frame instead of failing the commit. The next frame recovers.
  try {
    bool hadSpans = containerManager->state.hasRowSpans;
    azimgd::shadowlist::Virtualizer::update(*containerManager, input);
    if (mountDriver) {
      mountDriver->endCommit(*containerManager, shadowlistViewProps, rowKeys, input.getStickyIndexList());
    }
    /*
     * Only the layout pass publishes to the host, and a state only commit won't run it.
     * So mark layout dirty when there's a correction or the state has old geometry.
     * Hosts build scroll reports on the state they mounted, which can carry an old content
     * size. Left alone, a fling can coast past the real end into blank space.
     */
    bool geometryStale =
      shadowlistViewStateData.contentWidth_ != containerManager->revision.contentWidth ||
      shadowlistViewStateData.contentHeight_ != containerManager->revision.contentHeight ||
      (geometryCache && (geometryCache->published.snapOffsets != shadowlistViewStateData.snapOffsets_ ||
                         geometryCache->published.stickyIndices != shadowlistViewStateData.stickyIndices_ ||
                         geometryCache->published.stickyOffsets != shadowlistViewStateData.stickyOffsets_ ||
                         geometryCache->published.stickySizes != shadowlistViewStateData.stickySizes_ ||
                         geometryCache->animationSequence != shadowlistViewStateData.animationTargetSequence_));
    /*
     * The layout pass shows hidden rows again, and the host's echo usually comes in a plain
     * scroll report. Keep layout dirty while any row is hidden.
     */
    bool rowsConcealed = geometryCache && !geometryCache->concealedRows.isEmpty();
    /*
     * The band is also only published by the layout pass. If this frame moved it, like a
     * new window, an edge crossed or rows reconciled, lay out again so the host gets the
     * new one. Otherwise the host would keep sending every frame, or skip frames it needs.
     */
    bool bandStale =
      !shadowListOffsetBandPublished(shadowlistViewStateData, shadowListOffsetBand(shadowlistViewShadowNode));
    bool commandPendingChanged =
      shadowlistViewStateData.commandPending_ != shadowlistViewShadowNode.hasPendingCommand();
    bool spanGeometryChanged = (hadSpans || containerManager->state.hasRowSpans) && !sameProps;
    // JS answered a far command's request for rows. The layout pass publishes its estimate.
    bool animationAnswered = geometryCache && geometryCache->animationWaitSequence != 0.0 &&
                             geometryCache->animationWaitGeneration != shadowlistViewProps.mountedGeneration;
    if (
      containerManager->state.offsetCorrected || geometryStale || rowsConcealed || bandStale || commandPendingChanged ||
      spanGeometryChanged || animationAnswered) {
      shadowlistViewShadowNode.dirtyLayout();
    }
    /*
     * Remember these props only after the core took their keys. If a frame throws, the
     * next one has to check the keys again.
     */
    if (geometryCache) {
      geometryCache->keysProps = currentProps;
      geometryCache->keysSnapshot = keysSnapshot;
      if (keysSnapshot) {
        geometryCache->keysStore->adopted(keysSnapshot->getVersion());
      }
    }
  } catch (...) {
    if (geometryCache) {
      geometryCache->keysProps = nullptr;
      geometryCache->keysSnapshot = nullptr;
    }
  }
}

/*
 * Pass core events to the event emitter. The core already drops repeats.
 *
 * The mount driver's mounted range event, and the scroll event the platform view sends from
 * its scroll callback, skip the generated emitter methods and use dispatchUniqueEvent, which
 * marks them unique and continuous, like React Native's own ScrollView scroll event. The
 * generated methods cause two problems:
 * Events are not merged. When JS falls behind, like while dragging the scroll
 * indicator, the queue grows for the whole gesture. That backlog is the long freeze.
 * Events are sent as discrete. React renders each one synchronously. Dragging content
 * is fine, but the scroll indicator, a macOS scroller and iOS momentum frames would each
 * cost one blocking render per frame.
 * Event names stay the same either way.
 *
 * Merging only looks at the last event queued for this view. Sending several kinds of
 * event per frame defeats it. That's another reason scroll and viewability only fire when
 * someone listens.
 */
void ShadowListViewComponentDescriptor::applyEventCallbacks(
  ShadowListViewShadowNode& shadowlistViewShadowNode,
  const ShadowListViewShadowNode::ConcreteProps& shadowlistViewProps,
  azimgd::shadowlist::Container* containerManager,
  const std::shared_ptr<ShadowListMountDriver>& mountDriver) {
  /*
   * The callbacks hold the family's event emitter. They only need building again when
   * the emitter or the listened events change. Rebuilding five std::function objects on
   * every commit, scroll frames included, is pure allocation.
   */
  const auto& callbacksCache = shadowlistViewShadowNode.getGeometryCache();
  const auto& eventEmitter = shadowlistViewShadowNode.getEventEmitter();
  bool callbacksCurrent = callbacksCache && callbacksCache->callbacksEmitter == eventEmitter &&
                          callbacksCache->callbacksViewable == shadowlistViewProps.viewableEventEnabled;
  if (!callbacksCurrent) {
    auto emitter = std::static_pointer_cast<const ShadowListViewShadowNode::ConcreteEventEmitter>(eventEmitter);
    containerManager->onStartReachedCallback = [emitter]() -> void { emitter->onStartReached({}); };
    containerManager->onEndReachedCallback = [emitter]() -> void { emitter->onEndReached({}); };
    containerManager->onAtEndChangeCallback = [emitter](bool atEnd) -> void { emitter->onAtEndChange({atEnd}); };
    /*
     * The measured and viewable rows go to the mount driver, which sends JS the rows to mount
     * and the viewability changes, not the raw ranges. It never changes under these callbacks
     * because it belongs to the node family like the emitter.
     */
    containerManager->onMeasuredRangeChangeCallback = [mountDriver](std::size_t low, std::size_t high) -> void {
      if (mountDriver) {
        mountDriver->reportMeasured(low, high);
      }
    };

    /*
     * Only track what JS listens to. Otherwise every frame pays for a viewable scan nobody
     * reads. One range per viewability rule, two indices each.
     */
    if (shadowlistViewProps.viewableEventEnabled) {
      containerManager->onViewableIndicesChangeCallback =
        [mountDriver](const std::vector<std::size_t>& ranges) -> void {
        if (mountDriver) {
          mountDriver->reportViewable(ranges);
        }
      };
    } else {
      containerManager->onViewableIndicesChangeCallback = nullptr;
    }

    if (callbacksCache) {
      callbacksCache->callbacksEmitter = eventEmitter;
      callbacksCache->callbacksViewable = shadowlistViewProps.viewableEventEnabled;
    }
  }
}

void ShadowListViewComponentDescriptor::viewableRulesFromProps(
  const std::vector<double>& values,
  std::vector<azimgd::shadowlist::ViewableRule>& rules) {
  rules.clear();
  for (std::size_t position = 0; position + 1 < values.size(); position += 2) {
    rules.push_back({values[position], values[position + 1] != 0.0});
  }
  if (rules.empty()) {
    rules.push_back({});
  }
}

std::shared_ptr<const azimgd::shadowlist::RowKeysSnapshot> ShadowListViewComponentDescriptor::rowKeysSnapshot(
  ShadowListViewGeometryCache* geometryCache,
  const ShadowListViewShadowNode::ConcreteProps& shadowlistViewProps) {
  if (!geometryCache || shadowlistViewProps.keysStore <= 0 || shadowlistViewProps.keysVersion <= 0) {
    return nullptr;
  }
  auto storeId = static_cast<std::int64_t>(shadowlistViewProps.keysStore);
  if (geometryCache->keysStoreId != storeId) {
    geometryCache->keysStoreId = storeId;
    geometryCache->keysStore = nullptr;
    geometryCache->keysSnapshot = nullptr;
  }
  // A store not found yet is looked up again on the next commit instead of staying missing.
  if (!geometryCache->keysStore) {
    geometryCache->keysStore = shadowlist::findRowKeyStore(storeId);
  }
  if (!geometryCache->keysStore) {
    return nullptr;
  }
  auto snapshot = geometryCache->keysStore->snapshot(static_cast<std::uint64_t>(shadowlistViewProps.keysVersion));
  return snapshot ? snapshot : geometryCache->keysSnapshot;
}

void ShadowListViewComponentDescriptor::applyRowSizeSpecs(
  ShadowListViewShadowNode& shadowlistViewShadowNode,
  const ShadowListViewShadowNode::ConcreteProps& shadowlistViewProps,
  azimgd::shadowlist::Container* containerManager,
  Float availableWidth,
  Float pointScaleFactor,
  SurfaceId surfaceId) const {
  const auto& geometryCache = shadowlistViewShadowNode.getGeometryCache();
  if (!textLayoutManager_ || !geometryCache) {
    return;
  }
  /*
   * Specs from the store are typed already. Their source is the version's specs, which a props
   * change that leaves them alone keeps. Nothing is read or measured again then.
   */
  std::shared_ptr<const std::vector<azimgd::shadowlist::RowSizeSpec>> storeSpecs;
  if (
    shadowlistViewProps.sizeSpecsVersion > 0 && geometryCache->keysStore &&
    geometryCache->keysStoreId == static_cast<std::int64_t>(shadowlistViewProps.keysStore)) {
    auto version = static_cast<std::uint64_t>(shadowlistViewProps.sizeSpecsVersion);
    storeSpecs = geometryCache->keysStore->sizeSpecs(version);
    if (storeSpecs) {
      geometryCache->keysStore->adoptedSizeSpecs(version);
    } else {
      // Already dropped: keep measuring what this list measured last.
      storeSpecs = geometryCache->storeSizeSpecs;
    }
  }
  geometryCache->storeSizeSpecs = storeSpecs;
  std::shared_ptr<const void> source;
  if (storeSpecs) {
    source = storeSpecs;
  } else if (!shadowlistViewProps.rowSizeSpecs.empty()) {
    auto& json = geometryCache->rowSizeSpecsJson;
    if (!json || *json != shadowlistViewProps.rowSizeSpecs) {
      json = std::make_shared<const std::string>(shadowlistViewProps.rowSizeSpecs);
    }
    source = json;
  }
  geometryCache->sizeSpecsSource = source;
  if (!source || !(availableWidth > 0.0)) {
    return;
  }
  const auto& textLayoutManager = *textLayoutManager_;
  auto& measuredSpecs = geometryCache->measuredSpecs;
  auto parse = [&]() {
    auto specs = storeSpecs ? *storeSpecs : parseRowSizeSpecs(shadowlistViewProps.rowSizeSpecs);
    std::unordered_map<std::string, ShadowListViewGeometryCache::MeasuredSpec> kept;
    kept.reserve(specs.size());
    for (const auto& spec : specs) {
      auto previous = measuredSpecs.find(spec.key);
      if (previous != measuredSpecs.end()) {
        kept.emplace(spec.key, std::move(previous->second));
      }
    }
    measuredSpecs = std::move(kept);
    return specs;
  };
  std::size_t measures = 0;
  std::size_t layouts = 0;
  auto measure = [&](const azimgd::shadowlist::RowSizeSpec& spec, double width) {
    ++measures;
    auto& measured = measuredSpecs[spec.key];
    if (
      measured.width == width && measured.pointScaleFactor == pointScaleFactor &&
      sameRowSizeSpec(measured.spec, spec)) {
      return measured.size;
    }
    ++layouts;
    measured.spec = spec;
    measured.width = width;
    measured.pointScaleFactor = pointScaleFactor;
    measured.size = measureRowSizeSpec(textLayoutManager, spec, width, pointScaleFactor, surfaceId);
    return measured.size;
  };
  /*
   * The queue spends its budget on text layouts. Rows whose spec measured before cost none,
   * and a source that only resends them finishes in this commit.
   */
  auto& queue = geometryCache->sizeSpecs;
  do {
    measures = 0;
    layouts = 0;
    queue.run(*containerManager, source, availableWidth, parse, measure);
  } while (measures > 0 && layouts == 0 && !queue.isFinished(source));
}

}
