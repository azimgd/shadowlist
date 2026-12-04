#pragma once

#include <shadowlist-core/Container.hpp>
#include <shadowlist-core/Virtualizer.hpp>
#include <shadowlist-core/host/DragReorder.hpp>
#include <shadowlist-core/host/ListLayout.hpp>
#include <shadowlist-core/host/ListUpdate.hpp>
#include <shadowlist-core/host/MountedRange.hpp>
#include <shadowlist-core/host/Prefetch.hpp>
#include <shadowlist-core/host/RowSizeSpec.hpp>
#include <shadowlist-core/host/ScrollTarget.hpp>
#include <shadowlist-core/host/StickyLayout.hpp>
#include <shadowlist-core/host/Viewability.hpp>
#include <shadowlist-core/host/ListSections.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace azimgd::shadowlist {

/*
 * Core passes per layout that settle a correction and measure no row. A pass that measures the
 * rows its measured range brought in does not count.
 */
constexpr int MAX_CORE_PASSES_PER_LAYOUT = 4;

/*
 * Layouts in a row that may end with a correction still running. After that the driver
 * stops asking the host for another frame.
 */
constexpr int MAX_SETTLING_LAYOUTS = 60;

/*
 * Key edits with at most this many runs of adjacent rows are applied to the key list in
 * place, one vector insert or erase per run. More runs rebuild the list in one pass.
 */
constexpr std::size_t MAX_IN_PLACE_KEY_RUNS = 8;

/*
 * List settings that change rarely. The host sends them again when a property changes.
 */
struct ListSettings {
  double estimatedRowSize = 120.0;
  double overscan = 1.0;
  double startReachedThreshold = 1.0;
  double endReachedThreshold = 1.0;
  std::size_t numberOfColumns = 1;
  bool inverted = false;
  bool followAppends = false;
  bool horizontal = false;
  bool snapToItem = false;
  SnapAlignment snapAlignment = SnapAlignment::Start;

  friend bool operator==(const ListSettings& a, const ListSettings& b) {
    return a.estimatedRowSize == b.estimatedRowSize && a.overscan == b.overscan &&
           a.startReachedThreshold == b.startReachedThreshold && a.endReachedThreshold == b.endReachedThreshold &&
           a.numberOfColumns == b.numberOfColumns && a.inverted == b.inverted && a.followAppends == b.followAppends &&
           a.horizontal == b.horizontal && a.snapToItem == b.snapToItem && a.snapAlignment == b.snapAlignment;
  }

  friend bool operator!=(const ListSettings& a, const ListSettings& b) { return !(a == b); }
};

/*
 * What the host reports for one layout. Sizes are along and across the scroll axis, in the
 * host's units. The offset includes the header.
 */
struct PassInput {
  double offset = 0.0;
  double windowAlong = 0.0;
  double windowCross = 0.0;
  double headerSize = 0.0;
  double footerSize = 0.0;

  /*
   * The size of the view a host shows while the list has no rows, 0 without one. It sits right
   * after the header. While it shows, the core counts it with the header: the footer goes after
   * it and the content size holds it.
   */
  double emptySize = 0.0;
  ScrollPhase phase = ScrollPhase::Idle;
  bool userScrolled = false;
  bool tracking = false;

  /*
   * Whether runPasses reports prefetch to the PrefetchRows callback, and how the host pads the
   * rows it mounts, the values it gives planMount. Rows that plan mounts are not prefetched.
   */
  bool prefetch = false;
  double mountPad = 0.0;
  double leadingInset = 0.0;
  double trailingInset = 0.0;

  /*
   * Whether runPasses brings a list left before the start or past the end of its content back to
   * that end and runs again there. Content that shrank leaves a resting list past the new end,
   * and the core leaves an inverted list there. A host turns an end off while its scroll view
   * holds the list past it on its own, like a bounce. tracking turns both off. clampSlack is how
   * far outside the content the host's scroll view rests on its own, like the device pixel it
   * rounds to.
   */
  bool clampStart = false;
  bool clampEnd = false;
  double clampSlack = 0.0;
};

/*
 * What the host applies after a layout: the content size first, then the offset.
 * With settling set, a correction waits for one more report on the next frame, or the list was
 * brought back to an end the rows measured there moved again. The footer starts at footerStart
 * along the axis. atEnd is the driver's isAtEnd after the passes, and showsEmpty its showsEmpty.
 */
struct PassResult {
  double offset = 0.0;
  double contentAlong = 0.0;
  double footerStart = 0.0;
  OffsetBand band;
  bool settling = false;
  bool reachedStart = false;
  bool reachedEnd = false;
  bool atEnd = true;
  bool showsEmpty = true;
};

/*
 * A row's frame in the content.
 */
struct RowRect {
  double x = 0.0;
  double y = 0.0;
  double width = 0.0;
  double height = 0.0;
};

/*
 * The rows to mount for one offset. Low and high are the lowest and highest rows that
 * overlap the viewport plus padding, or UNDEFINED_INDEX. Sticky is the pinned section header,
 * or UNDEFINED_INDEX. Band is the offsets where a plan mounts the same rows: no row of the
 * measured range enters or leaves the view there. With sticky rows it holds only this offset.
 */
struct MountPlan {
  std::size_t low = UNDEFINED_INDEX;
  std::size_t high = UNDEFINED_INDEX;
  std::size_t sticky = UNDEFINED_INDEX;
  double viewLow = 0.0;
  double viewHigh = 0.0;
  OffsetBand band;
};

/*
 * What a mount plan is made with besides the offset, the values planMount takes.
 */
struct MountInputs {
  double windowAlong = 0.0;
  double pad = 0.0;
  double leadingInset = 0.0;
  double trailingInset = 0.0;

  friend bool operator==(const MountInputs& a, const MountInputs& b) {
    return a.windowAlong == b.windowAlong && a.pad == b.pad && a.leadingInset == b.leadingInset &&
           a.trailingInset == b.trailingInset;
  }

  friend bool operator!=(const MountInputs& a, const MountInputs& b) { return !(a == b); }
};

/*
 * What a host's mount pass covers. low, high and sticky are its plan's rows. geometry is the
 * driver's geometry version, structure the host's count of data changes and shift how far the
 * host draws the rows off their frames, like the part of a device pixel its offset is rounded
 * by. band and inputs are the plan's band and what the plan was made with. A host makes one
 * for every plan, asks shouldSkipMount with the one before and keeps it, mounted or not.
 */
struct MountRecord {
  std::size_t low = UNDEFINED_INDEX;
  std::size_t high = UNDEFINED_INDEX;
  std::size_t sticky = UNDEFINED_INDEX;
  std::uint64_t geometry = 0;
  std::uint64_t structure = 0;
  double shift = 0.0;
  OffsetBand band;
  MountInputs inputs;
};

/*
 * Whether a host skips the mount pass of next: nothing the pass before covered changed. That is
 * the plan's rows, the pinned header, the geometry, the data and the shift. With more than one
 * column a row between the same ends can come into view. The pass is then skipped only while the
 * offset stays inside the band of the plan before, made with the same inputs. A host that holds
 * a row for a drag mounts every pass.
 */
bool shouldSkipMount(
  const MountRecord& previous,
  const MountRecord& next,
  double offset,
  std::size_t numberOfColumns,
  bool holdsRow);

/*
 * Where an animated scroll command lands when its animation ends. The animation only goes to
 * an estimate. The core then lands exactly. A gesture cancels it.
 */
struct ScrollLanding {
  enum class Target { None, Row, Start, End };
  Target target = Target::None;
  std::size_t index = 0;
  double viewPosition = 0.0;
};

/*
 * The core driven the way a native list needs it. One synchronous layout runs update,
 * measure and correct until the measured range is measured and any correction landed. The host
 * view only mounts what the layout leaves in the measured range. It holds no platform types and is used
 * from one thread.
 */
class ListDriver final {
public:
  /*
   * Measures a row along the scroll axis for the given cross size.
   */
  using MeasureRow = std::function<double(std::size_t index, const std::string& key, double crossSize)>;

  /*
   * Measures every row a layout pass needs at once, for a host that measures cheaper in one go,
   * like a browser laying out once for all the rows it styled. sizes gets one size along the
   * scroll axis per index. A size set to NaN is a row the host could not measure: it keeps the
   * size it has and is asked again by a later pass.
   */
  using MeasureRows = std::function<
    void(const std::vector<std::size_t>& indices, const std::vector<double>& crossSizes, std::vector<double>& sizes)>;

  /*
   * Hears the rows to prefetch and to cancel, low to high, from runPasses with PassInput's
   * prefetch on. Each pass measures the rows its mount plan reaches, then reports, then measures
   * the rest. A host that measures a row by making its cell hears about the row first. The
   * vectors are reused and valid during the call.
   */
  using PrefetchRows =
    std::function<void(const std::vector<std::size_t>& prefetch, const std::vector<std::size_t>& cancel)>;

  using GetItemSizeSpec = std::function<std::optional<RowSizeSpec>(std::size_t index, const std::string& key)>;
  using MeasureSizeSpec = std::function<Size(const RowSizeSpec& spec, double width)>;

  ListDriver();

  /*
   * The core's callbacks capture this driver. A copy or a move would leave them on the old one.
   */
  ListDriver(const ListDriver&) = delete;
  ListDriver& operator=(const ListDriver&) = delete;
  ListDriver(ListDriver&&) = delete;
  ListDriver& operator=(ListDriver&&) = delete;

  void setMeasureRow(MeasureRow measureRow);

  /*
   * Used in place of the MeasureRow when set.
   */
  void setMeasureRows(MeasureRows measureRows);
  void setPrefetchRows(PrefetchRows prefetchRows);
  void setSettings(const ListSettings& settings);

  /*
   * Rows pinned once scrolled past, like section headers. Sorted here.
   */
  void setStickyIndices(std::vector<std::size_t> sticky);
  bool hasSticky() const { return !sticky_.empty(); }

  /* Requested spans in source order, including section edges. Empty preserves the plain grid. */
  void setRowSpans(std::vector<std::size_t> spans);

  /*
   * Keys of rows the core never holds the visible content by, like a typing indicator or a row
   * that streams in. The nearest other row holds it instead.
   */
  void setNonAnchorKeys(std::vector<std::string> keys);

  /* Changed config positions start a new observation; equal configs keep their reports. */
  std::vector<std::size_t> setViewabilityConfigs(std::vector<ViewabilityConfig> configs, double now = 0.0);
  std::vector<std::pair<std::size_t, ViewabilityReport>>
  updateViewability(double offset, double windowAlong, double now, const ListSections* sections = nullptr);
  void recordInteraction(double now);
  void resetViewability();
  bool isViewabilityWaiting() const;

  void setGetItemSizeSpec(GetItemSizeSpec getItemSizeSpec, MeasureSizeSpec measureSizeSpec);
  void setMeasureLookaheadRows(std::size_t rows);
  void invalidateSizeSpecs();

  /*
   * Rows kept mounted at their ordinary content positions, even outside the measured range.
   * Keys absent from the current data retain their intent for a later key update.
   */
  void setPersistentKeys(std::vector<std::string> keys);
  std::vector<std::size_t> getPersistentIndices() const;

  void setKeys(std::vector<std::string> keys);

  /*
   * The full key list read again, like reloadData. Only the keys between the unchanged rows
   * at both ends are replaced. An edit at one end then reaches the core as one.
   */
  void reloadKeys(std::vector<std::string> keys);

  /*
   * reloadKeys with the splice the host already worked out against getKeys().
   */
  void reloadKeys(std::vector<std::string> keys, const KeySplice& splice);

  /*
   * Replace count keys from start with keys, like a host that compared the new data with
   * the old and kept the unchanged rows at both ends. Out of range parts are clipped.
   */
  void replaceKeys(std::size_t start, std::size_t count, std::vector<std::string> keys);

  /*
   * Rows inserted at these positions of the new data, with their keys in the same order.
   * Indices are sorted and deduplicated here. Ones past the end go at the end.
   */
  void insertKeys(std::vector<std::size_t> indices, std::vector<std::string> keys);

  /*
   * Rows deleted at these positions of the old data. Unsorted, repeated or out of range
   * indices are fine.
   */
  void deleteKeys(std::vector<std::size_t> indices);

  /*
   * Rows whose content changed under the same key. They are measured again when they are next
   * in the measured range.
   */
  void markRemeasure(const std::vector<std::size_t>& indices);

  std::size_t getKeyCount() const { return keys_.size(); }
  const std::vector<std::string>& getKeys() const { return keys_; }
  const std::string& getKeyAt(std::size_t index) const { return keys_[index]; }

  /*
   * Run the core until the measured range is measured and any correction landed. A list left
   * outside its content comes back to the end the input's clampStart and clampEnd name, and the
   * core runs again there before the host draws.
   */
  PassResult runPasses(const PassInput& input);

  /*
   * Keep auto hide intent across frames. Report genuine user offsets before core correction,
   * then rebase the final layout with accumulate false. Property changes retain the state.
   */
  StickyTranslations stickyTranslations(const StickyInput& input);

  /*
   * Drop all sizes after a cross size change and hold the first visible row, the same part of
   * it at the viewport start.
   */
  void resetKeepingPosition();

  /*
   * Rows the core placed, which lags getKeyCount until the next layout.
   */
  std::size_t getRowCount() const;
  std::uint64_t getGeometryVersion() const;
  double getContentAlong() const;

  /*
   * Whether an inverted list rests at its end. It leaves the end when the user scrolls away from
   * it or a scroll command lands away from it, and is back when either brings it there. Content
   * that grows never leaves it. A list that is not inverted is always at its end.
   */
  bool isAtEnd() const;

  /*
   * Whether the host shows its empty view: the list has no rows.
   */
  bool showsEmpty() const { return keys_.empty(); }

  /*
   * The rows the core keeps measured, or nothing before the first layout.
   */
  std::optional<MountedRange> getMeasuredRange() const;

  /*
   * The rows overlapping the viewport, or nothing before the first layout.
   */
  std::optional<MountedRange> getVisibleRange() const;

  RowRect getRowRect(std::size_t index) const;
  bool hasRowSpans() const { return core_->state.hasRowSpans; }
  double getLeadingAt(std::size_t index) const;
  double getExtentAt(std::size_t index) const;
  double getFooterStart(double footerSize) const;

  /*
   * The row with this key, or UNDEFINED_INDEX.
   */
  std::size_t indexOfKey(const std::string& key) const;

  /*
   * The rows to mount for this offset, padded by pad on both ends. Insets are the parts of the
   * view before and after the window, like the area under translucent bars or padding with
   * clipping off. Rows there show and are mounted too.
   */
  MountPlan
  planMount(double offset, double windowAlong, double pad, double leadingInset = 0.0, double trailingInset = 0.0) const;

  /*
   * Whether a row in the plan's range gets mounted. In a masonry grid a row inside the index
   * range can be out of view.
   */
  bool shouldMount(const MountPlan& plan, std::size_t index) const;

  /*
   * The section header pinned for an offset, the last sticky row starting at or above it, or
   * UNDEFINED_INDEX.
   */
  std::size_t activeStickyIndex(double offset) const;

  /*
   * Where the pinned header's leading edge goes for an offset, pushed up by the next header.
   * The explicit extent is the measured custom overlay size; otherwise the row's extent is used.
   */
  double stickyLeading(std::size_t active, double offset) const;
  double stickyLeading(std::size_t active, double offset, double extent) const;

  /*
   * Leading edge and extent of every sticky row, two values each, for a host that pins
   * headers without calling in on every frame. A row the core has not placed yet has an
   * infinite leading edge, the same as activeStickyIndex sorts it.
   */
  void stickyFrames(std::vector<double>& out) const;

  void scrollToRow(std::size_t index, double viewPosition, double viewOffset = 0.0);
  void scrollToStart();
  void scrollToEnd();
  double nearestSnapOffset(double target) const;

  /*
   * The row at the viewport start for an offset, or nothing before the first layout.
   */
  std::optional<AnchorState> getAnchorState(double offset) const;

  /*
   * Scroll the anchor's row back to where it sat. Returns false when no row has its key yet.
   */
  bool restoreAnchorState(const AnchorState& anchor);

  /*
   * Rows of the measured range that are not mounted get prefetched once, the measured range
   * running an overscan ahead of the viewport. A prefetched row that leaves the range before
   * it was mounted is cancelled. Mounted is the range the host mounts, rows given as indices.
   * Results go into prefetch and cancel, low to high. runPasses runs this with the
   * PrefetchRows callback before it measures the rows past the mount plan. The host's call
   * after it mounts finds what the mount changed.
   */
  void updatePrefetch(
    std::size_t mountedLow,
    std::size_t mountedHigh,
    std::vector<std::size_t>& prefetch,
    std::vector<std::size_t>& cancel);

  /*
   * Where an animated scroll to a row aims: its estimated position, inside 0 and maxOffset.
   */
  double animatedTargetOffset(std::size_t index, double viewPosition, double windowAlong, double maxOffset) const;

  void setLanding(const ScrollLanding& landing) { landing_ = landing; }
  void cancelLanding() { landing_ = ScrollLanding{}; }

  /*
   * Send the landing's command to the core after the animation ended. Returns whether there
   * was one.
   */
  bool land();

  /*
   * Pick up the row at index. Touches are in the content, along and across the scroll axis.
   */
  void dragBegin(std::size_t index, double touchAlong, double touchCross);

  /*
   * Let go of the held row. The drag ends: no row shifts and the origin and insertion indices
   * are UNDEFINED_INDEX. Read them before.
   */
  void dragEnd();
  bool isDragging() const { return !heldKey_.empty(); }

  /*
   * The home row can hover another list, which opens a foreign session there. Both use the
   * same shared drag and insertion math as a normal reorder; dragEnd ends either session.
   */
  void dragSetHeldAway(bool away) { drag_.setHeldAway(away); }
  bool isDragHeldAway() const { return drag_.isHeldAway(); }
  void dragBeginForeign(double extent, double crossExtent);
  void dragPlaceForeignCenter(double center, double crossCenter) { drag_.placeForeignCenter(center, crossCenter); }
  bool isDragForeign() const { return drag_.isForeign(); }

  /*
   * The key change a drop's synchronous data update is expected to make. The next pass sends
   * it once. An empty hint clears it and any unused hint in the core when that update ends.
   */
  void setDropHint(DropHint hint);

  /*
   * Where the held row is in the data now, or UNDEFINED_INDEX without a drag or when its key is gone.
   */
  std::size_t getHeldIndex() const;

  /*
   * Where the held row at index held shows, as a translation from its resting frame. The drag's
   * origin follows the held row to its index in the data now.
   */
  DragOffset placeHeld(std::size_t held, double touchAlong, double touchCross);

  /*
   * Find the drop slot among the mounted rows, given by index in any order. The held row is
   * skipped.
   */
  void dragUpdateInsertion(const std::vector<std::size_t>& mounted);

  DragOffset dragShiftFor(std::size_t index) const { return drag_.offsetFor(index); }
  std::size_t getDragOriginIndex() const { return drag_.getOriginIndex(); }
  std::size_t getDragInsertionIndex() const { return drag_.getInsertionIndex(); }
  const std::string& getDragInsertionKey() const { return drag_.getInsertionKey(); }

private:
  void installCallbacks();
  void recordEdit(KeyEdit edit);
  void insertKeysInPlace(const std::vector<std::size_t>& indices, std::vector<std::string>& keys);
  void insertKeysRebuilding(const std::vector<std::size_t>& indices, std::vector<std::string>& keys);
  FrameInput makeFrameInput(const PassInput& input, double offset, bool userScrolled) const;
  bool measureRange(double offset, const PassInput& input);
  bool measureSpan(std::size_t low, std::size_t high, std::size_t pinned, std::size_t aimed);
  void measureIndex(std::size_t index, SizeBatch& batch);
  bool needsMeasure(std::size_t index);
  double crossSizeOf(std::size_t index) const;
  void collectIndex(std::size_t index);
  double runCore(const PassInput& input, double offset, bool userScrolled);
  bool updateSizeSpecs(double offset, const PassInput& input);
  PassResult finishPasses(double offset, const PassInput& input);
  double clampOffset(double target, const PassInput& input) const;
  double restingOffset(double offset, const PassInput& input) const;
  bool overlaps(std::size_t index, double viewLow, double viewHigh) const;
  DragRow dragRowAt(std::size_t index) const;
  void aimAtRow(std::size_t index, double viewPosition, double viewOffset);

  std::unique_ptr<Container> core_;
  StickyState stickyState_;
  MeasureRow measureRow_;
  MeasureRows measureRows_;

  /*
   * The rows a MeasureRows call measures, reused from pass to pass.
   */
  std::vector<std::size_t> measureIndices_;
  std::vector<double> measureCrosses_;
  std::vector<double> measureSizes_;
  ListSettings settings_;
  std::vector<std::string> keys_;
  std::vector<std::size_t> sticky_;
  std::vector<std::size_t> rowSpans_;
  bool rowSpansChanged_ = false;
  std::vector<std::string> nonAnchorKeys_;
  std::vector<std::string> persistentKeys_;
  GetItemSizeSpec getItemSizeSpec_;
  MeasureSizeSpec measureSizeSpec_;
  std::size_t measureLookaheadRows_ = 48;
  SizeSpecQueue sizeSpecs_;
  std::shared_ptr<const std::vector<RowSizeSpec>> sizeSpecsSource_;
  std::optional<MountedRange> sizeSpecsRange_;
  std::vector<ViewabilityConfig> viewabilityConfigs_;
  std::vector<ViewabilityTracker> viewabilityTrackers_;
  bool viewabilityInteracted_ = false;
  bool sizeSpecsRan_ = false;
  double sizeSpecsWidth_ = 0.0;
  struct CachedSizeSpec {
    std::size_t index = UNDEFINED_INDEX;
    std::optional<RowSizeSpec> spec;
    double width = -1.0;
    Size size{0.0, 0.0};
  };
  std::unordered_map<std::string, CachedSizeSpec> sizeSpecsCache_;

  /*
   * Whether the core has yet to take nonAnchorKeys_.
   */
  bool nonAnchorKeysChanged_ = false;
  std::unordered_set<std::string> remeasureKeys_;
  PrefetchTracker prefetch_;

  /*
   * What the previous updatePrefetch ran with. Stale once the core took new keys.
   */
  std::optional<MountedRange> prefetchMounted_;
  std::optional<MountedRange> prefetchRange_;
  std::size_t prefetchCount_ = 0;
  bool prefetchStale_ = true;
  PrefetchRows prefetchRows_;
  std::vector<std::size_t> prefetchFound_;
  std::vector<std::size_t> cancelFound_;
  ScrollLanding landing_;

  /*
   * The row a scroll command aims at, by key, until the passes land on it. See runPasses.
   * With a share the view offset is that share of the row's size, whatever size it measures.
   */
  struct RowAim {
    std::string key;
    double viewPosition = 0.0;
    double viewOffset = 0.0;
    std::optional<double> share;
  };
  std::optional<RowAim> rowAim_;

  /*
   * The row the last reset held and the share of it above the viewport. See resetKeepingPosition.
   */
  struct HeldShare {
    std::string key;
    double share = 0.0;
  };
  std::optional<HeldShare> heldShare_;
  DragReorder drag_;

  /*
   * The mounted rows of the latest drag frame, kept to reuse the buffer.
   */
  std::vector<DragRow> dragRows_;
  std::string heldKey_;
  DropHint dropHint_;
  std::uint64_t echoToken_ = 0;
  std::uint64_t echoRevision_ = 0;
  double windowCross_ = 0.0;
  bool keysChanged_ = true;

  /*
   * The one edit of the keys since the core last took them, which lets the core skip
   * comparing every key. Unknown after a second edit or one it can't describe.
   */
  KeyEdit pendingEdit_;
  int editsSinceUpdate_ = 0;
  bool reachedStart_ = false;
  bool reachedEnd_ = false;
  int settlingLayouts_ = 0;
};

}
