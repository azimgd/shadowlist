#pragma once

#include <jsi/jsi.h>
#include <react/renderer/components/ShadowListViewSpec/EventEmitters.h>
#include <react/renderer/components/ShadowListViewSpec/Props.h>
#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/core/LayoutContext.h>

#include "ShadowListViewState.h"

#include <shadowlist-core/Container.hpp>
#include <shadowlist-core/Virtualizer.hpp>
#include <shadowlist-core/host/RowKeyStore.hpp>
#include <shadowlist-core/host/RowSizeSpec.hpp>
#include <shadowlist-core/host/ListLayout.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace facebook::react {

JSI_EXPORT extern const char ShadowListViewComponentName[];

/*
 * What one list caches across commits, shared by every committed clone like the Container.
 */
struct ShadowListViewGeometryCache {
  /*
   * Sticky header and snap positions sent to the platform view through state. It pins
   * headers and snaps on the UI thread. See azimgd::shadowlist::PublishedGeometry.
   */
  azimgd::shadowlist::PublishedGeometry published;

  /*
   * The props whose keys the core last took in. Holding a strong reference keeps the
   * address from being freed and reused. A pointer match really means same keys.
   */
  std::shared_ptr<const Props> keysProps;

  /*
   * The list's key store when JS keeps the row keys there instead of in rowKeys, found once by
   * the keysStore prop's id, and the version of keys the core last took in. A snapshot never
   * changes. The same pointer means the same keys whatever else the props changed. See
   * ShadowListStoreJsi.h.
   */
  std::int64_t keysStoreId = 0;
  std::shared_ptr<azimgd::shadowlist::RowKeyStore> keysStore;
  std::shared_ptr<const azimgd::shadowlist::RowKeysSnapshot> keysSnapshot;

  /*
   * The event emitter the core's callbacks dispatch through, and which optional ones were
   * set. The emitter belongs to the node family. The callbacks are only built again
   * when it or the listened events change, not on every commit.
   */
  std::shared_ptr<const EventEmitter> callbacksEmitter;
  bool callbacksViewable = false;

  /*
   * viewableRules from these props, read for the core. Same pointer trick as the keys.
   */
  std::shared_ptr<const Props> viewableRulesProps;
  std::vector<azimgd::shadowlist::ViewableRule> viewableRules;

  /*
   * The newest animated scroll command the core estimated, and where it lands along the scroll
   * axis. The layout pass publishes both. 0 before the first one.
   */
  double animationSequence = 0.0;
  double animationOffset = 0.0;

  /*
   * Whether that command is far and its animation starts at animationFrom, close to where it
   * lands, see commandApproachOffset.
   */
  bool animationJumps = false;
  double animationFrom = 0.0;

  /*
   * A far animated command to an offset waits here for its estimate. JS was asked to mount the
   * rows at its target, see ShadowListMountDriver::requestSeed, and answers with a
   * mountedGeneration other than animationWaitGeneration. The layout pass that sees the answer
   * publishes the estimate. 0 when nothing waits.
   */
  double animationWaitSequence = 0.0;
  int animationWaitGeneration = 0;
  double animationWaitOffset = 0.0;

  /*
   * The newest anchor request answered with onAnchorState.
   */
  double anchorRequestSequence = 0.0;

  /*
   * The content size most recently sent with onContentSizeChange, or negative before the first.
   */
  double emittedContentWidth = -1.0;
  double emittedContentHeight = -1.0;

  /*
   * stickyIndices from these props, cleaned up for the core. Same pointer trick.
   */
  std::shared_ptr<const Props> stickyIndicesProps;
  std::vector<std::size_t> stickyIndices;

  /* Canonical span input and physical padding pairs from the props the core last adopted. */
  double rowSpansVersion = -1.0;
  std::vector<std::size_t> rowSpans;
  std::vector<double> columnPaddings;

  /*
   * Row size specs measured a few rows per commit, keyed by where they came from: the store's
   * specs of a version, or the props whose rowSizeSpecs JSON they were parsed from. Null without
   * specs. See azimgd::shadowlist::SizeSpecQueue.
   */
  azimgd::shadowlist::SizeSpecQueue sizeSpecs;
  std::shared_ptr<const void> sizeSpecsSource;
  std::shared_ptr<const std::vector<azimgd::shadowlist::RowSizeSpec>> storeSizeSpecs;

  /*
   * The rowSizeSpecs JSON the specs came from without a store. A props change that keeps the
   * same JSON keeps this source.
   */
  std::shared_ptr<const std::string> rowSizeSpecsJson;

  /*
   * The size each row's spec measured to, by key, with the width and scale it measured at.
   * A new source that sends a row's spec unchanged takes its size from here, and only the rows
   * of the newest source stay.
   */
  struct MeasuredSpec {
    azimgd::shadowlist::RowSizeSpec spec;
    double width = 0.0;
    Float pointScaleFactor = 0.0;
    azimgd::shadowlist::Size size;
  };
  std::unordered_map<std::string, MeasuredSpec> measuredSpecs;

  /*
   * Rows the layout pass hid with opacity 0, by row tag, see azimgd::shadowlist::ConcealTracker.
   * Guarded by Container::coreMutex. Both props are kept so a React commit that hands back the
   * original props gets hidden again, while truly new props get parsed again.
   */
  struct ConcealedProps {
    std::shared_ptr<const Props> sourceProps;
    std::shared_ptr<const Props> concealedProps;
  };
  azimgd::shadowlist::ConcealTracker<ConcealedProps> concealedRows;

  /*
   * The newest scroll command the hidden rows were shown for, and whether the next layout pass
   * shows them. A command takes the view to its own rows. The ones JS mounted for it were first
   * measured before the place the view left and got hidden there, and they are the rows the
   * view lands on.
   */
  double revealedCommandSequence = 0.0;
  bool revealConcealedRows = false;
};

class ShadowListViewShadowNode final : public ConcreteViewShadowNode<
                                         ShadowListViewComponentName,
                                         ShadowListViewProps,
                                         ShadowListViewEventEmitter,
                                         ShadowListViewState> {
public:
  using ConcreteViewShadowNode::ConcreteViewShadowNode;

  /*
   * The core and geometry cache live on the node so they die with the node family.
   * Inherited constructors leave derived members empty. The clone copies them from
   * its source. That keeps one core per list across all its clones.
   */
  ShadowListViewShadowNode(const ShadowNode& sourceShadowNode, const ShadowNodeFragment& fragment);

#pragma mark - LayoutableShadowNode

  void layout(LayoutContext layoutContext) override;
  void replaceChild(
    const ShadowNode& previousChildShadowNode,
    const std::shared_ptr<const ShadowNode>& nextChildShadowNode,
    std::size_t suggestedIndex = SIZE_MAX) override;

  void setContainerManager(std::shared_ptr<azimgd::shadowlist::Container> containerManager);
  void setGeometryCache(std::shared_ptr<ShadowListViewGeometryCache> geometryCache);

  const std::shared_ptr<azimgd::shadowlist::Container>& getContainerManager() const { return containerManager_; }

  std::vector<std::string> getMountedRowKeys() const;

  /*
   * The rows whose cells the node holds, ascending. A node cloned for a state update has the
   * cells of the tree it was cloned from.
   */
  std::vector<std::size_t> getMountedRows(const azimgd::shadowlist::Container& core) const;

  /*
   * Build this clone on the newest committed state when its own is behind it. Fabric only
   * moves a state on that it marked obsolete, and one a layout pass or a live report wrote
   * onto a clone never is. React keeps cloning from that clone, and its state would come back
   * with every React commit and undo the host's and the core's newer writes. A clone Fabric
   * built for a state update keeps the state it was given. Returns whether the state changed.
   */
  bool adoptCommittedState();

  /*
   * Write the host's live scroll report into the node's state when it is newer than the state.
   * Returns whether it did.
   */
  bool takeLiveScrollReport();

  /* Called under the core lock, after Yoga has supplied the currently requested rows. */
  bool hasPendingCommand() const;
  const std::shared_ptr<ShadowListViewGeometryCache>& getGeometryCache() const { return geometryCache_; }

private:
  /*
   * A template child and where it sits in the children, or no node when it isn't mounted.
   * Raw pointers are fine, the children keep them alive for the whole pass.
   */
  struct TemplateSlot {
    const YogaLayoutableShadowNode* node = nullptr;
    std::size_t childIndex = 0;
  };

  /*
   * Sort the children once. Rows keep their current core index and their layoutable node so
   * the passes below don't repeat the casts or the key lookup.
   */
  struct MountedRow {
    std::size_t childIndex;
    std::size_t rowIndex;
    const YogaLayoutableShadowNode* node;
  };

  /*
   * The templates, their sizes along the scroll axis and the mounted rows of one layout pass.
   */
  struct LayoutSlots {
    TemplateSlot headerSlot;
    TemplateSlot footerSlot;
    /*
     * The SectionList sticky header overlay, an always mounted template showing the current
     * section's header. It floats over the content and takes no list space, and the platform pins it.
     */
    TemplateSlot sectionHeaderSlot;
    /*
     * Separate from headerSlot because an empty list mounts both the header and the empty
     * template, and sharing one slot would overwrite the real header.
     */
    TemplateSlot emptySlot;
    double headerSize = 0.0;
    double emptySize = 0.0;
    double footerSize = 0.0;
    std::vector<MountedRow> mountedRows;
  };

  /*
   * Sorts the children into slots, then writes the header, footer and window sizes and every
   * mounted row's size into the core.
   */
  bool measureChildren(
    azimgd::shadowlist::Container& core,
    bool horizontal,
    LayoutSlots& slots,
    LayoutContext& layoutContext,
    std::unique_lock<std::recursive_mutex>& coreLock);

  /*
   * Moves each mounted row to the core's frame, hiding or showing unsettled rows.
   */
  void placeRows(
    azimgd::shadowlist::Container& core,
    const std::vector<MountedRow>& mountedRows,
    bool horizontal,
    LayoutContext& layoutContext);

  /*
   * Moves the header, empty, footer and section header templates along the scroll axis.
   */
  void placeTemplates(
    azimgd::shadowlist::Container& core,
    const LayoutSlots& slots,
    bool horizontal,
    LayoutContext& layoutContext);

  /*
   * Writes a new state when the offset, sizes, sticky or snap geometry, hidden rows, band or
   * animation estimate changed, and reports a new content size to JS.
   */
  void publishLayoutState(azimgd::shadowlist::Container& core, double headerSize, double footerSize);

  /*
   * Whether this node's Yoga node owns the child. Only a child cloned or adopted for this
   * very node is owned. It belongs to this commit alone and no other tree shares it.
   * Yoga writes layout metrics into owned children in place, and so can we.
   */
  bool ownsLayoutableChild(const YogaLayoutableShadowNode& child) const;

  /*
   * Moves a child to layoutMetrics, and gives it nextProps when set. An owned child with
   * no new props is updated in place. Anything else is cloned and swapped in.
   */
  void placeChild(
    const std::shared_ptr<const ShadowNode>& child,
    const YogaLayoutableShadowNode& layoutableChild,
    const LayoutMetrics& layoutMetrics,
    const std::shared_ptr<const facebook::react::Props>& nextProps,
    std::size_t childIndex,
    LayoutContext& layoutContext);

  std::shared_ptr<azimgd::shadowlist::Container> containerManager_;

  /*
   * Geometry from the core to publish, shared across this list's clones.
   */
  std::shared_ptr<ShadowListViewGeometryCache> geometryCache_;

  /*
   * The committed state this node's state was built on, and whether Fabric gave this clone
   * its state, as it does for a state update. See adoptCommittedState.
   */
  State::Shared committedBasis_;
  bool stateAssigned_ = false;

  /*
   * Set while layout() writes its own frames into the tree. replaceChild then doesn't
   * report them as new measurements. Only used inside one single threaded layout pass.
   */
  bool suppressRowSizeFeedback_ = false;

  /*
   * Rows measured for the first time in this layout cycle, which may get hidden.
   * Yoga reports a new row through replaceChild before layout() runs. We record it there.
   * Cleared at the end of layout().
   */
  std::vector<Tag> firstMeasuredTags_;

  /*
   * Children this layout pass swapped out, kept alive until the next pass.
   * Warning: Yoga stores raw pointers to relaid children in LayoutContext::affectedNodes,
   * and ShadowTree::tryCommit reads them after layout in emitLayoutEvents. We replace those
   * children with moved clones. Without this a child could be freed while still listed.
   * That crashes inside emitLayoutEvents, more often the more rows mount per commit.
   */
  std::vector<std::shared_ptr<const ShadowNode>> replacedChildren_;
};

}
