#pragma once

#include <react/renderer/graphics/Float.h>

#include <shadowlist-core/host/ListCommit.hpp>
#include <shadowlist-core/host/LiveScroll.hpp>
#include <shadowlist-core/host/ScrollSync.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifdef ANDROID
#include <folly/dynamic.h>
#include <react/renderer/mapbuffer/MapBuffer.h>
#include <react/renderer/mapbuffer/MapBufferBuilder.h>
#endif

namespace facebook::react {

/*
 * Values of scrollPhase_, see azimgd::shadowlist::LiveScroll.
 */
using azimgd::shadowlist::SCROLL_PHASE_DRAGGING;
using azimgd::shadowlist::SCROLL_PHASE_IDLE;
using azimgd::shadowlist::SCROLL_PHASE_SETTLING;

using ShadowListLiveScroll = azimgd::shadowlist::LiveScroll;

/*
 * See ShadowListMountDriver.h. Made through a function so this header stays light.
 */
class ShadowListMountDriver;
std::shared_ptr<ShadowListMountDriver> makeShadowListMountDriver();

/*
 * Build switches for the scroll state path. Both can be A/B tested on one build with the
 * environment variables below, read once at launch.
 *
 * SHADOWLIST_SCROLL_BAND: hosts write every scroll frame into ShadowListLiveScroll and only
 * send a state update, which is a full commit, when the offset leaves the band the layout
 * pass published or something else the core needs changed. With the switch off the layout
 * pass publishes an empty band and both hosts send every frame. Set the
 * environment variable SHADOWLIST_SCROLL_BAND=0 to turn it off. Android apps get no launch
 * environment. There only the define counts.
 *
 * SHADOWLIST_IMMEDIATE_STATE: the iOS host commits its state update right away on the
 * calling thread instead of on the next event beat. Off by default. Set
 * SHADOWLIST_IMMEDIATE_STATE=1 to try it.
 */
#ifndef SHADOWLIST_SCROLL_BAND
#define SHADOWLIST_SCROLL_BAND 1
#endif

#ifndef SHADOWLIST_IMMEDIATE_STATE
#define SHADOWLIST_IMMEDIATE_STATE 0
#endif

namespace shadowlist::detail {

/*
 * A compiled default that an environment variable set to 0 or 1 can flip.
 */
inline bool switchFromEnvironment(const char* name, bool compiledDefault) {
  const char* value = std::getenv(name);
  if (value == nullptr) {
    return compiledDefault;
  }
  if (std::strcmp(value, "0") == 0) {
    return false;
  }
  if (std::strcmp(value, "1") == 0) {
    return true;
  }
  return compiledDefault;
}

}

inline bool shadowListScrollBandEnabled() {
  static const bool enabled =
    shadowlist::detail::switchFromEnvironment("SHADOWLIST_SCROLL_BAND", SHADOWLIST_SCROLL_BAND != 0);
  return enabled;
}

inline bool shadowListImmediateStateEnabled() {
  static const bool enabled =
    shadowlist::detail::switchFromEnvironment("SHADOWLIST_IMMEDIATE_STATE", SHADOWLIST_IMMEDIATE_STATE != 0);
  return enabled;
}

#ifdef ANDROID
/*
 * Keys of the MapBuffer the Android host reads on every mount. ShadowListView.java uses
 * the same numbers.
 */
namespace ShadowListStateKey {
constexpr MapBuffer::Key CONTENT_WIDTH = 0;
constexpr MapBuffer::Key CONTENT_HEIGHT = 1;
constexpr MapBuffer::Key OFFSET_ENABLED = 2;
constexpr MapBuffer::Key OFFSET_X = 3;
constexpr MapBuffer::Key OFFSET_Y = 4;
constexpr MapBuffer::Key COMMIT_TOKEN = 5;
constexpr MapBuffer::Key OFFSET_BASE_X = 7;
constexpr MapBuffer::Key OFFSET_BASE_Y = 8;
constexpr MapBuffer::Key USER_SCROLLED = 9;
constexpr MapBuffer::Key SCROLL_PHASE = 10;
constexpr MapBuffer::Key COMMAND_SEQUENCE = 11;
constexpr MapBuffer::Key STICKY_VERSION = 12;
constexpr MapBuffer::Key SNAP_VERSION = 13;
constexpr MapBuffer::Key BAND_LOW = 14;
constexpr MapBuffer::Key BAND_HIGH = 15;
constexpr MapBuffer::Key LIVE_HANDLE = 16;
constexpr MapBuffer::Key CONCEAL_GENERATION = 17;
constexpr MapBuffer::Key ANIMATION_SEQUENCE = 18;
constexpr MapBuffer::Key ANIMATION_OFFSET = 19;
constexpr MapBuffer::Key MOUNT_HANDLE = 20;
constexpr MapBuffer::Key COMMIT_REVISION = 21;
constexpr MapBuffer::Key COMMAND_PENDING = 22;
constexpr MapBuffer::Key ANIMATION_JUMPS = 23;
constexpr MapBuffer::Key ANIMATION_FROM = 24;
}

/*
 * Slots of the "patch" array the Android host sends in a state update, one ScrollPatch.
 * ShadowListScrollSync.java's PATCH_* slots use the same numbers.
 */
enum ShadowListPatchSlot {
  PATCH_OFFSET_X = 0,
  PATCH_OFFSET_Y,
  PATCH_OFFSET_ENABLED,
  PATCH_USER_SCROLLED,
  PATCH_SCROLL_PHASE,
  PATCH_COMMIT_TOKEN,
  PATCH_SEQUENCE,
  PATCH_HAS_COMMAND,
  PATCH_COMMAND_INDEX,
  PATCH_COMMAND_SEQUENCE,
  PATCH_COMMAND_VIEW_POSITION,
  PATCH_COMMAND_VIEW_OFFSET,
  PATCH_COMMAND_ANIMATED,
  PATCH_HAS_ANCHOR_REQUEST,
  PATCH_ANCHOR_REQUEST_SEQUENCE,
  PATCH_COMMIT_REVISION,
  PATCH_HAS_START_REACHED_ENABLED,
  PATCH_START_REACHED_ENABLED,
  PATCH_HAS_END_REACHED_ENABLED,
  PATCH_END_REACHED_ENABLED,
  PATCH_SLOTS,
};
#endif

class ShadowListViewState final {
public:
  ShadowListViewState() = default;

  ShadowListViewState(
    double windowHeight,
    double windowWidth,
    double offsetY,
    double offsetX,
    std::size_t scrollIndex,
    double scrollIndexSequence,
    double contentHeight,
    double contentWidth,
    bool startReachedEnabled,
    bool endReachedEnabled,
    bool offsetEnabled,
    double dragEventSequence,
    double dragEventType,
    std::string dragSourceKey,
    std::string dragDestinationKey)
    : windowHeight_(windowHeight),
      windowWidth_(windowWidth),
      offsetY_(offsetY),
      offsetX_(offsetX),
      scrollIndex_(scrollIndex),
      scrollIndexSequence_(scrollIndexSequence),
      contentHeight_(contentHeight),
      contentWidth_(contentWidth),
      startReachedEnabled_(startReachedEnabled),
      endReachedEnabled_(endReachedEnabled),
      offsetEnabled_(offsetEnabled),
      dragEventSequence_(dragEventSequence),
      dragEventType_(dragEventType),
      dragSourceKey_(std::move(dragSourceKey)),
      dragDestinationKey_(std::move(dragDestinationKey)) {}

#ifdef ANDROID
  ShadowListViewState(const ShadowListViewState& previousState, folly::dynamic data);

  /*
   * Serializes the state into folly::dynamic for the Android renderer.
   */
  folly::dynamic getDynamic() const;

  /*
   * The scalars the Android host reads on every mount. Much cheaper than getDynamic, which
   * copies the sticky and snap lists each time. Those lists get a version instead, see
   * ShadowListLiveScroll::geometryVersions, and the host copies them from the mount driver
   * only when one moved, see ShadowListMountDriver::MountedGeometry.
   */
  MapBuffer getMapBuffer() const;
#endif

  /*
   * The scroll fields as the host layer's plain struct, and back.
   */
  azimgd::shadowlist::ListScrollState scrollState() const {
    azimgd::shadowlist::ListScrollState state;
    state.offsetX = offsetX_;
    state.offsetY = offsetY_;
    state.offsetEnabled = offsetEnabled_;
    state.baseX = offsetBaseX_;
    state.baseY = offsetBaseY_;
    state.commitToken = commitToken_;
    state.commitRevision = commitRevision_;
    state.userScrolled = userScrolled_;
    state.scrollPhase = scrollPhase_;
    state.contentWidth = contentWidth_;
    state.contentHeight = contentHeight_;
    return state;
  }

  void setScrollState(const azimgd::shadowlist::ListScrollState& state) {
    offsetX_ = state.offsetX;
    offsetY_ = state.offsetY;
    offsetEnabled_ = state.offsetEnabled;
    offsetBaseX_ = state.baseX;
    offsetBaseY_ = state.baseY;
    commitToken_ = state.commitToken;
    commitRevision_ = state.commitRevision;
    userScrolled_ = state.userScrolled;
    scrollPhase_ = state.scrollPhase;
    contentWidth_ = state.contentWidth;
    contentHeight_ = state.contentHeight;
  }

  /*
   * Take a live report over the host owned fields.
   */
  void applyLiveReport(const ShadowListLiveScroll::Report& report) {
    offsetX_ = report.offsetX;
    offsetY_ = report.offsetY;
    offsetEnabled_ = false;
    commitToken_ = report.commitToken;
    commitRevision_ = report.commitRevision;
    concealGenerationAck_ = report.concealGenerationAck;
    userScrolled_ = report.userScrolled;
    scrollPhase_ = report.scrollPhase;
    hostSequence_ = static_cast<double>(report.sequence);
  }

  /*
   * Patch a host update onto this state, see azimgd::shadowlist::ScrollPatch.
   */
  void applyPatch(const azimgd::shadowlist::ScrollPatch& patch);

  /*
   * Whether this state holds an offset correction the host has not mounted and the patch
   * is only a scroll report taken before it. Applying it would drop the correction and the
   * content would jump. The rows the correction hides are not acknowledged by the report yet.
   * The host reports again once it mounts this state. Reached flags and a drag event ride
   * along on every patch and only count when this state does not hold them yet.
   */
  bool awaitsMountBefore(const azimgd::shadowlist::ScrollPatch& patch) const {
    return offsetEnabled_ && concealGeneration_ > patch.report.concealGenerationAck && !patch.offsetEnabled &&
           !patch.hasCommand && !patch.hasAnchorRequest &&
           (!patch.hasStartReachedEnabled || startReachedEnabled_ == patch.startReachedEnabled) &&
           (!patch.hasEndReachedEnabled || endReachedEnabled_ == patch.endReachedEnabled) &&
           (!patch.hasDragEvent || dragEventSequence_ >= patch.dragEventSequence);
  }

  /*
   * Whether this state already holds all of a patch and the update can be dropped. Only when
   * nothing waits on the host: a state with an offset to apply or hidden rows needs its report
   * even if it repeats, since each commit moves those along.
   */
  bool holdsPatch(const azimgd::shadowlist::ScrollPatch& patch) const {
    const auto& report = patch.report;
    if (offsetEnabled_ || patch.offsetEnabled || concealGeneration_ != 0.0) {
      return false;
    }
    return offsetX_ == report.offsetX && offsetY_ == report.offsetY && commitToken_ == report.commitToken &&
           commitRevision_ == report.commitRevision && concealGenerationAck_ == report.concealGenerationAck &&
           userScrolled_ == report.userScrolled && scrollPhase_ == report.scrollPhase &&
           (!patch.hasCommand ||
            (scrollIndex_ == patch.commandIndex && scrollIndexSequence_ == patch.commandSequence &&
             scrollIndexViewPosition_ == patch.commandViewPosition &&
             scrollIndexViewOffset_ == patch.commandViewOffset && scrollIndexAnimated_ == patch.commandAnimated)) &&
           (!patch.hasAnchorRequest || anchorRequestSequence_ == patch.anchorRequestSequence) &&
           (!patch.hasStartReachedEnabled || startReachedEnabled_ == patch.startReachedEnabled) &&
           (!patch.hasEndReachedEnabled || endReachedEnabled_ == patch.endReachedEnabled) &&
           (!patch.hasDragEvent || dragEventSequence_ >= patch.dragEventSequence);
  }

  /*
   * What a host mounting this state needs, see azimgd::shadowlist::ScrollSync.
   */
  azimgd::shadowlist::MountedScroll mountedScroll() const {
    azimgd::shadowlist::MountedScroll mounted;
    mounted.offsetEnabled = offsetEnabled_;
    mounted.offsetX = offsetX_;
    mounted.offsetY = offsetY_;
    mounted.baseX = offsetBaseX_;
    mounted.baseY = offsetBaseY_;
    mounted.commitToken = commitToken_;
    mounted.commitRevision = commitRevision_;
    mounted.userScrolled = userScrolled_;
    mounted.scrollPhase = scrollPhase_;
    mounted.concealGeneration = concealGeneration_;
    mounted.concealGenerationAck = concealGenerationAck_;
    mounted.commandSequence = scrollIndexSequence_;
    mounted.dragEventSequence = dragEventSequence_;
    mounted.animationSequence = animationTargetSequence_;
    mounted.animationOffset = animationTargetOffset_;
    mounted.animationJumps = animationJumps_;
    mounted.animationFrom = animationFrom_;
    mounted.band.low = offsetBandLow_;
    mounted.band.high = offsetBandHigh_;
    return mounted;
  }

  double windowHeight_{0.0};
  double windowWidth_{0.0};
  double offsetY_{0.0};
  double offsetX_{0.0};
  std::size_t scrollIndex_{azimgd::shadowlist::UNDEFINED_INDEX};
  double scrollIndexSequence_{0.0};
  /*
   * Where scrollToRow places its row in the viewport: 0 start, 0.5 center, 1 end.
   * The platform views carry it along with scrollIndex_.
   */
  double scrollIndexViewPosition_{0.0};
  double contentHeight_{0.0};
  double contentWidth_{0.0};
  bool startReachedEnabled_{true};
  bool endReachedEnabled_{true};
  bool offsetEnabled_{false};

  /*
   * Drag to reorder. The platform view writes these as the gesture goes, and the
   * component descriptor fires each JS drag event once. The sequence goes up on every
   * drag event so a fresh event looks different from a carried one. The type is 1 for
   * start, 3 for end, 4 for a row from another list of the drag board landing here, keyed
   * by the source key, and 0 for none. Finger tracking stays native. There is no
   * event in between. The keys name the moved row and its drop neighbor, and JS looks
   * them up in the current data so an edit mid drag can't move the wrong rows.
   * A drop in another list of the same drag board names that list's dragListId and the
   * index the row takes there. They are empty and -1 for every other event.
   * Keep these before userScrolled_ to match the Android constructor's init order.
   */
  double dragEventSequence_{0.0};
  double dragEventType_{0.0};
  std::string dragSourceKey_{};
  std::string dragDestinationKey_{};
  std::string dragDestinationListId_{};
  double dragDestinationIndex_{-1.0};

  /*
   * True when this offset came from the user scrolling, false when it is the resting
   * position or an offset the core wrote. The core drops a pending correction as soon
   * as the user takes over. A short keep in place nudge can't get stuck and freeze
   * the window. The platforms set it from their drag state.
   */
  bool userScrolled_{false};

  /*
   * The gesture phase the host last reported: idle, dragging with a finger down, or
   * settling with momentum. Unlike userScrolled_ it lasts across commits between touch
   * frames. The core can tell a finger is still down even when the offset didn't move.
   * Keep it after userScrolled_ to match the Android constructor's init order.
   */
  double scrollPhase_{0.0};

  /*
   * Sticky header positions along the scroll axis from the layout pass, one entry per
   * sticky header in index order, empty for a plain list. The platforms pin the active
   * header from these each scroll frame. They never read a view frame that may be
   * transformed. Keep them after scrollPhase_ to match the Android constructor's init order.
   *
   * These lists are held by pointer on purpose. State gets copied every commit, every
   * layout and every iOS scroll frame, but the lists change only when rows move. Copying
   * snap offsets by value would copy a 100k entry vector several times a frame.
   * A shared pointer makes a copy cheap and makes the change check a pointer compare.
   *
   * A null pointer means empty, and readers must treat both the same. Nothing changes a
   * list after it is published. Sharing it across copies and threads is safe.
   */
  std::shared_ptr<const std::vector<int>> stickyIndices_{};
  std::shared_ptr<const std::vector<double>> stickyOffsets_{};
  std::shared_ptr<const std::vector<double>> stickySizes_{};

  /*
   * Snap points along the scroll axis from the layout pass, empty unless snapToItem is
   * set. The platforms land the scroll on the nearest one. Held by pointer, see above.
   */
  std::shared_ptr<const std::vector<double>> snapOffsets_{};

  /*
   * The id of the pending offset correction. The core sends it with the offset and the
   * view echoes it back. The core knows its own write by id instead of guessing by
   * distance. Zero means no correction identity; host reports keep the echoed token. The dynamic and MapBuffer
   * forms carry it as a double. Keep it after snapOffsets_ to match the Android constructor's
   * init order.
   */
  std::uint64_t commitToken_{0};
  /*
   * Publication to mount, or the publication actually applied in a host report.
   */
  std::uint64_t commitRevision_{0};

  /*
   * The offset the core started from when it published a correction. The container
   * offset minus this is the correction as a delta. A commit can mount frames after the
   * report it was built on, and a moving view has gone further by then. Writing the
   * absolute offset would make the content jump. While the view moves, both hosts add the
   * delta to the live offset instead, and also for an operation correction made from a
   * gesture report. Only meaningful when offsetEnabled_ is set. Host reports
   * carry the mounted value.
   */
  double offsetBaseX_{0.0};
  double offsetBaseY_{0.0};

  /*
   * Handshake for hiding rows, see ShadowListViewGeometryCache::concealedRows.
   * The core sets the generation of the newest hide it published, or 0 when nothing is
   * hidden. The host echoes back the generation of the state it mounted, which proves the
   * offset correction the hide waits for is on screen. The layout pass copies the echo
   * through untouched so it never claims more than the host mounted.
   * Keep these after offsetBaseY_ to match the Android constructor's init order.
   */
  double concealGeneration_{0.0};
  double concealGenerationAck_{0.0};

  /*
   * The scroll offsets the host can move through without sending a state update, from the
   * layout pass, see azimgd::shadowlist::OffsetBand. Low above high means send every frame,
   * which is also the start value. Keep these after concealGenerationAck_ to match the Android
   * constructor's init order.
   */
  double offsetBandLow_{1.0};
  double offsetBandHigh_{0.0};

  /*
   * The sequence of the host report this state was built from, see ShadowListLiveScroll.
   * adopt() uses the live report instead when it is newer. Stored as a double like the rest.
   */
  double hostSequence_{0.0};

  /*
   * The host's newest scroll report. Made once with the list's first state and shared by
   * every copy after that, like the sticky and snap lists.
   */
  std::shared_ptr<ShadowListLiveScroll> liveScroll_{std::make_shared<ShadowListLiveScroll>()};

  /*
   * The rest of the newest scroll command: how far past its view position the row rests, and
   * whether it animates to the core's estimate first. Keep these after liveScroll_ to match
   * the Android constructor's init order.
   */
  double scrollIndexViewOffset_{0.0};
  bool scrollIndexAnimated_{false};

  /* Core work and the currently requested mounted band still settling a command. */
  bool commandPending_{false};

  /*
   * Where the core estimates the newest animated command lands along the scroll axis, and its
   * sequence, from the layout pass. The host animates there, then sends the command again
   * without the animation.
   */
  double animationTargetSequence_{0.0};
  double animationTargetOffset_{0.0};

  /*
   * Whether that command is far and its animation starts at animationFrom_, close to where it
   * lands. The view jumps there first, over rows JS mounted for the command.
   */
  bool animationJumps_{false};
  double animationFrom_{0.0};

  /*
   * Bumped by the host to ask for the anchor at its offset. The component descriptor answers
   * once per new value with onAnchorState.
   */
  double anchorRequestSequence_{0.0};

  /*
   * The mounted range, viewability and prefetch of this list, worked out natively and ticked by
   * the host on display frames. Made once with the list's first state and shared by every copy
   * after that, like liveScroll_. Keep it last to match the Android constructor's init order.
   */
  std::shared_ptr<ShadowListMountDriver> mountDriver_{makeShadowListMountDriver()};
};

}
