#import "ShadowListView.h"
#import "ShadowListView+Private.h"
#import "ShadowListCellView.h"
#import "ShadowListMacScrollView.h"

#import "ShadowListViewComponentDescriptor.h"
#import <react/renderer/components/ShadowListViewSpec/EventEmitters.h>
#import <react/renderer/components/ShadowListViewSpec/Props.h>
#import <react/renderer/components/ShadowListViewSpec/RCTComponentViewHelpers.h>

#import "RCTFabricComponentsPlugins.h"
#import <React/RCTConversions.h>
#import <React/RCTMountingTransactionObserving.h>

#include "ShadowListMountDriver.h"
#include "ShadowListScrollEvent.h"
#include "ShadowListStoreJsi.h"
#include "ShadowListStoreModule.h"

#include <shadowlist-core/host/Snap.hpp>

#include <cmath>
#include <utility>
#include <vector>

/*
 * Lets a waiting scroll to top jump land in the same mount that brings its rows in.
 */
@interface ShadowListView () <RCTMountingTransactionObserving>
@end

#if TARGET_OS_OSX
@interface ShadowListView () <ShadowListMacScrollDelegate>
@end

static double SLScrollPhaseForMacPhase(ShadowListMacScrollPhase phase)
{
  switch (phase) {
    case ShadowListMacScrollPhaseDragging:
      return azimgd::shadowlist::SCROLL_PHASE_DRAGGING;
    case ShadowListMacScrollPhaseSettling:
      return azimgd::shadowlist::SCROLL_PHASE_SETTLING;
    case ShadowListMacScrollPhaseIdle:
      return azimgd::shadowlist::SCROLL_PHASE_IDLE;
  }
}
#endif

#if !TARGET_OS_OSX
#import <UIKit/UIGestureRecognizerSubclass.h>

/*
 * How long a press holds a row before the drag lifts it, and how far the finger may drift
 * during that hold, from the core. UIKit's 10 points fails most presses of a finger that
 * means to drag, which starts moving before the lift. Along the scroll axis the press fails
 * sooner, see dragPressHeldStill.
 */
static const NSTimeInterval SL_DRAG_PRESS_DURATION = azimgd::shadowlist::DRAG_PRESS_DURATION_MS / 1000.0;
static const CGFloat SL_DRAG_PRESS_MOVEMENT = azimgd::shadowlist::DRAG_PRESS_SLOP;

/*
 * How long a press holds before the haptic engine wakes for a lift that may follow.
 */
static const NSTimeInterval SL_DRAG_PREPARE_DELAY = 0.1;

@interface ShadowListView () <UIGestureRecognizerDelegate>
@end

/*
 * A tap while the list is still coasting after a flick should stop the scroll, not press a row.
 * A tap while a row is swiped open closes it, not press another row.
 * RN's ScrollView does the same. We check this list and every scroll view around it at touch time.
 * The recognizer only watches and never recognizes. It takes nothing from the list or rows.
 */
@interface ShadowListStopTapRecognizer : UIGestureRecognizer
@end

@implementation ShadowListStopTapRecognizer
- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event
{
  BOOL stopsPress = NO;
  for (UIView *ancestor = self.view; ancestor; ancestor = ancestor.superview) {
    if ([ancestor isKindOfClass:[UIScrollView class]] && ((UIScrollView *)ancestor).isDecelerating) {
      stopsPress = YES;
      break;
    }
  }
  // A touch outside an open row closes it instead of pressing another row.
  for (UIView *ancestor = self.view; ancestor; ancestor = ancestor.superview) {
    if ([ancestor isKindOfClass:[ShadowListView class]]) {
      stopsPress = [(ShadowListView *)ancestor closeSwipeActionsForTouchInView:touches.anyObject.view] || stopsPress;
      break;
    }
  }
  if (stopsPress) {
    // Wait until RN has seen the touch start. The cancel then reaches that press.
    __weak UIView *weakView = self.view;
    dispatch_async(dispatch_get_main_queue(), ^{
      UIView *strongView = weakView;
      if (strongView) {
        SLCancelReactTouches(strongView);
      }
    });
  }
  self.state = UIGestureRecognizerStateFailed;
}
@end
#endif

using namespace facebook::react;

namespace {

using ShadowListStateData = ShadowListViewShadowNode::ConcreteState::Data;

}

/*
 * The platform list view. Sticky pinning, drag to reorder, commands, pull to refresh, scroll
 * to top, VoiceOver page scrolling and the frame trace live in the ShadowListView categories.
 */
@implementation ShadowListView

#pragma mark - Lifecycle

/*
 * The ShadowListStore TurboModule has to be registered before JS first asks for it.
 */
+ (void)load
{
  facebook::react::registerShadowListStoreModule();
}

+ (ComponentDescriptorProvider)componentDescriptorProvider
{
  return concreteComponentDescriptorProvider<ShadowListViewComponentDescriptor>();
}

- (instancetype)initWithFrame:(CGRect)frame
{
  if (self = [super initWithFrame:frame]) {
    static const auto defaultProps = std::make_shared<const ShadowListViewProps>();
    _props = defaultProps;

#if TARGET_OS_OSX
    ShadowListMacScrollView *macScrollView = [ShadowListMacScrollView new];
    macScrollView.delegate = self;
    _scrollView = macScrollView;
#else
    ShadowListScrollView *scrollView = [ShadowListScrollView new];
    scrollView.listView = self;
    _scrollView = scrollView;
    _scrollView.delegate = self;
#endif
#if !TARGET_OS_OSX
    ShadowListStopTapRecognizer *stopTap = [ShadowListStopTapRecognizer new];
    stopTap.cancelsTouchesInView = NO;
    stopTap.delaysTouchesBegan = NO;
    stopTap.delaysTouchesEnded = NO;
    [_scrollView addGestureRecognizer:stopTap];
#endif
    _scrollView.showsVerticalScrollIndicator = YES;
    _scrollView.showsHorizontalScrollIndicator = YES;
    _scrollView.scrollEnabled = YES;
    _scrollEnabled = YES;
    _scrollsToTop = YES;
#if !TARGET_OS_OSX
    _scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    _scrollView.indicatorStyle = UIScrollViewIndicatorStyleWhite;
#if defined(__IPHONE_26_0) && __IPHONE_OS_VERSION_MAX_ALLOWED >= __IPHONE_26_0
    // iOS 26 sizes its edge fade from where the list sits, which leaves a faded band after the keyboard.
    if (@available(iOS 26.0, *)) {
      _scrollView.topEdgeEffect.hidden = YES;
      _scrollView.bottomEdgeEffect.hidden = YES;
      _scrollView.leftEdgeEffect.hidden = YES;
      _scrollView.rightEdgeEffect.hidden = YES;
    }
#endif
#endif

    _contentView = [RCTUIView new];
#if TARGET_OS_OSX
    // On macOS the scroll view scrolls its documentView, and offset and size come from it.
    _scrollView.documentView = _contentView;
#else
    [_scrollView addSubview:_contentView];
#endif

    self.contentView = _scrollView;

    // Mouse pan on macOS, long press on iOS.
    _dragRecognizer = [[SLDragGestureRecognizer alloc] initWithTarget:self action:@selector(handleDragGesture:)];
#if !TARGET_OS_OSX
    _dragRecognizer.minimumPressDuration = SL_DRAG_PRESS_DURATION;
    _dragRecognizer.allowableMovement = SL_DRAG_PRESS_MOVEMENT;
    _dragRecognizer.delegate = self;
#endif
    _dragRecognizer.enabled = NO;
#if TARGET_OS_OSX
    [_contentView addGestureRecognizer:_dragRecognizer];
#else
    [_scrollView addGestureRecognizer:_dragRecognizer];
#endif
#if SHADOWLIST_FRAME_TRACE_COMPILED && !TARGET_OS_OSX
    [self startFrameTrace];
#endif
  }

  return self;
}

#if SHADOWLIST_FRAME_TRACE_COMPILED && !TARGET_OS_OSX
- (void)dealloc
{
  [self stopFrameTrace];
}
#endif

#pragma mark - Mounting

- (void)mountChildComponentView:(RCTUIView<RCTComponentViewProtocol> *)childComponentView index:(NSInteger)index
{
  if ([childComponentView conformsToProtocol:@protocol(RCTShadowListCellViewViewProtocol)]) {
    [_contentView insertSubview:childComponentView atIndex:index];
    /*
     * The new row may sit above the sticky views, and during a drag above the dragged row
     * and unshifted. Fix both once when the transaction finishes, before the frame renders.
     */
    _stickyOrderDirty = YES;
    _mountNeedsSticky = YES;
    if ((_dragging && _draggedView) || _drag.isForeign()) {
      _mountNeedsDragShuffle = YES;
    }
    // Add the VoiceOver move actions. Does nothing unless reorderEnabled.
    [self applyDragAccessibilityActionsToView:childComponentView];
    return;
  }

  if ([childComponentView conformsToProtocol:@protocol(RCTShadowListTemplateViewViewProtocol)]) {
    const auto& templateProps = *std::static_pointer_cast<const ShadowListTemplateViewProps>(childComponentView.props);
    /*
     * Check each type by name. Header and empty can be mounted together, and a plain else
     * would let empty replace the real sticky header.
     */
    if (templateProps.templateType == "footer") {
      _stickyFooterView = childComponentView;
    } else if (templateProps.templateType == "sectionHeader") {
      _sectionHeaderOverlay = childComponentView;
    } else if (templateProps.templateType == "header") {
      _stickyHeaderView = childComponentView;
    }
    [_contentView addSubview:childComponentView];
    _stickyOrderDirty = YES;
    [self applyStickyTransforms:NO];
    return;
  }
}

- (void)unmountChildComponentView:(RCTUIView<RCTComponentViewProtocol> *)childComponentView index:(NSInteger)index
{
  [self stickyViewWillUnmount:childComponentView];
  if (childComponentView == _stickyHeaderView) {
    _stickyHeaderView = nil;
  }
  if (childComponentView == _stickyFooterView) {
    _stickyFooterView = nil;
  }
  if (childComponentView == _sectionHeaderOverlay) {
    _sectionHeaderOverlay = nil;
  }
  // A row the drag board hid is shown again before it is reused.
  [self dragBoardViewWillUnmount:childComponentView];
  /*
   * The dragged or dropping row unmounts when it is deleted, and also when a reorder moves
   * it, which removes the view and inserts it again in the same transaction. Only the end of
   * the transaction tells the two apart, see resolveUnmountedDragRow.
   */
  if ((RCTUIView *)childComponentView == _draggedView || (RCTUIView *)childComponentView == _droppedView) {
    _unmountedDragRowKey = [self keyOfCellView:childComponentView] ?: @"";
  }
  [childComponentView removeFromSuperview];
}

/*
 * The dragged or dropping row unmounted in the transaction that just finished. A row a reorder
 * moved is back in the content with its key, and the drag or the drop's settle goes on. A row
 * that was deleted, or whose view now shows another row, stops the drag so nothing is left
 * running. A live drag still sends its end event, with no reorder.
 */
- (void)resolveUnmountedDragRow
{
  NSString *key = _unmountedDragRowKey;
  if (!key) {
    return;
  }
  _unmountedDragRowKey = nil;
  if (!_dragging && !_dragDropPending) {
    return;
  }
  RCTUIView *view = _dragging ? _draggedView : _droppedView;
  if (!view || view.superview != _contentView || ![[self keyOfCellView:view] isEqualToString:key]) {
    [self cancelDrag];
    return;
  }
  // The unmount showed a row the drag board had hidden. It still floats above the window.
  if (_dragging && _drag.isHeldAway() && !_dragBoardHiddenView) {
    view.hidden = YES;
    _dragBoardHiddenView = view;
  }
}

- (void)prepareForRecycle
{
  _stickyHeaderView = nil;
  _stickyFooterView = nil;
  _stickyHeader = NO;
  _stickyFooter = NO;
  _autoHideHeader = NO;
  _autoHideFooter = NO;
  _stickyState = {};
  _horizontal = NO;
  _snapToItem = NO;
  _snapOffsets.clear();
  [self transitionAnchorRequest:SLAnchorEvent::Reset];
  _refreshEnabled = NO;
#if !TARGET_OS_OSX
  [self transitionRefresh:SLRefreshEvent::Reset];
  _refreshColor = nil;
  if (_refreshControl) {
    [_refreshControl endRefreshing];
    _scrollView.refreshControl = nil;
    _refreshControl = nil;
  }
#endif
  [self setPinnedRow:nil];
  _sectionHeaderOverlay = nil;
  _stickyOrderDirty = YES;
  _overlayOrderDirty = YES;
  _mountNeedsSticky = NO;
  _mountNeedsDragShuffle = NO;
  _unmountedDragRowKey = nil;
  _stickyIndices.clear();
  _stickyOffsets.clear();
  _stickySizes.clear();
  _copiedStickyIndices.reset();
  _copiedStickyOffsets.reset();
  _copiedStickySizes.reset();
  _copiedSnapOffsets.reset();
  _reorderEnabled = NO;
  _numberOfColumns = 1;
  _endDragVelocity = CGPointZero;
  _scrollEventEnabled = NO;
  _scrollTracker = ShadowListScrollTracker();
  _landCommandSequence = 0;
  _momentumEndAfterLand = NO;
  _momentumRunning = NO;
#if TARGET_OS_OSX
  _macDragEnded = NO;
  _macMomentum = NO;
#endif
  _pageAnnouncementPending = NO;
  _pageKeyIndicesProps.reset();
  _pageKeyIndices.clear();
  _rowKeysSnapshot.reset();
  [self tearDownDrag];
  [self leaveDragBoard];
  _dragBoardMovedKey = nil;
  [self stopMountTicks];
  _dragRecognizer.enabled = NO;
  /*
   * A recycled view must not pass its previous scroll position or state to the next list.
   * Reset _state before moving the offset. setContentOffset reports a scroll right away,
   * which would otherwise reach the previous list as a fake user scroll to the top.
   */
#if !TARGET_OS_OSX
  [self cancelScrollToTop];
#else
  [(ShadowListMacScrollView *)_scrollView resetScroll];
#endif
  _state.reset();
  // The live report and the echo state belong to the previous list.
  _scrollSync.reset();
  [_scrollView setContentOffset:CGPointZero animated:NO];
  /*
   * Clear the previous content size too. Sticky pinning runs on mount, before the new list's
   * first state lands, and would use the stale size.
   */
  _scrollView.contentSize = CGSizeZero;
  _contentView.frame = CGRectZero;
  [super prepareForRecycle];
}

#pragma mark - Props

- (void)updateProps:(const Props::Shared&)props oldProps:(const Props::Shared&)oldProps
{
  const auto& nextProps = *std::static_pointer_cast<const ShadowListViewProps>(props);
  // _props still has the previous props until super updateProps swaps them.
  const auto& previousProps = *std::static_pointer_cast<const ShadowListViewProps>(_props);
  // Turning pinning on must raise the sticky views on the next pin.
  if (
    _stickyHeader != nextProps.stickyHeader || _stickyFooter != nextProps.stickyFooter ||
    _autoHideHeader != nextProps.autoHideHeader || _autoHideFooter != nextProps.autoHideFooter) {
    _stickyOrderDirty = YES;
  }
  _stickyHeader = nextProps.stickyHeader;
  _stickyFooter = nextProps.stickyFooter;
  _autoHideHeader = nextProps.autoHideHeader;
  _autoHideFooter = nextProps.autoHideFooter;
  _horizontal = nextProps.horizontal;
  _scrollSync.setHorizontal(_horizontal);
#if TARGET_OS_OSX
  ((ShadowListMacScrollView *)_scrollView).horizontal = _horizontal;
#endif
  _reorderEnabled = nextProps.reorderEnabled;
  _numberOfColumns = nextProps.numberOfColumns;
  // A new throttle starts over, like a list that just began listening.
  if (
    _scrollEventEnabled != nextProps.scrollEventEnabled ||
    previousProps.scrollEventThrottle != nextProps.scrollEventThrottle) {
    _scrollTracker = ShadowListScrollTracker(nextProps.scrollEventThrottle);
  }
  _scrollEventEnabled = nextProps.scrollEventEnabled;
  _snapToItem = nextProps.snapToItem;
  // Turning drag off mid drag ends it here, before the recognizer cancel arrives.
  if (!_reorderEnabled && _dragging) {
    [self cancelDrag];
  }
  // A list that turns drag off stops being a drag board's target, or the landing list.
  if (!_reorderEnabled && previousProps.reorderEnabled) {
    [self withdrawFromDragBoardFlight];
  }
  // Setting it again on every props commit must not touch a press in progress.
  if (_dragRecognizer.enabled != _reorderEnabled) {
    _dragRecognizer.enabled = _reorderEnabled;
  }
  // Only a new id or label, or a board this list has not joined yet, needs the strings.
  if (
    nextProps.dragBoardId != previousProps.dragBoardId || nextProps.dragListId != previousProps.dragListId ||
    nextProps.dragListLabel != previousProps.dragListLabel || (!_dragBoard && !nextProps.dragBoardId.empty())) {
    [self applyDragBoardId:[NSString stringWithUTF8String:nextProps.dragBoardId.c_str()] ?: @""
                    listId:[NSString stringWithUTF8String:nextProps.dragListId.c_str()] ?: @""
                     label:[NSString stringWithUTF8String:nextProps.dragListLabel.c_str()] ?: @""];
  }
  [self applyScrollViewProps:nextProps];
  /*
   * Update the VoiceOver actions only when reorderEnabled changes, since this runs on every
   * props commit. New rows get them in mountChildComponentView.
   */
  if (previousProps.reorderEnabled != nextProps.reorderEnabled) {
    // The board's other lists gain or lose their Move to action for this one too.
    [self refreshOwnDragAccessibilityActions];
    [self refreshDragBoardAccessibilityActions];
  }
#if !TARGET_OS_OSX
  // UIKit refresh and projected snap deceleration. A snapping list always stops fast.
  if (_snapToItem) {
    _scrollView.decelerationRate = UIScrollViewDecelerationRateFast;
  } else {
    _scrollView.decelerationRate = _decelerationRate > 0.0 ? _decelerationRate : UIScrollViewDecelerationRateNormal;
  }
  UIColor *refreshColor = _refreshColor && nextProps.refreshColor == previousProps.refreshColor
                            ? _refreshColor
                            : RCTUIColorFromSharedColor(nextProps.refreshColor);
  [self applyRefreshState:nextProps.refreshEnabled refreshing:nextProps.refreshing color:refreshColor];
#endif

  [super updateProps:props oldProps:oldProps];

  [self applyStickyTransforms:NO];
}

/*
 * The ScrollView props that map straight onto the scroll view. A running drag keeps scrolling
 * off until it ends.
 */
- (void)applyScrollViewProps:(const ShadowListViewProps&)props
{
  _scrollEnabled = props.scrollEnabled;
  if (!_dragging) {
    _scrollView.scrollEnabled = _scrollEnabled;
  }
  _scrollView.showsVerticalScrollIndicator = props.showsVerticalScrollIndicator;
  _scrollView.showsHorizontalScrollIndicator = props.showsHorizontalScrollIndicator;
  _scrollsToTop = props.scrollsToTop;
  _decelerationRate = props.decelerationRate;
  _progressViewOffset = props.progressViewOffset;
#if !TARGET_OS_OSX
  _scrollView.bounces = props.bounces;
  _scrollView.scrollsToTop = props.scrollsToTop;
  switch (props.keyboardDismissMode) {
    case ShadowListViewKeyboardDismissMode::OnDrag:
      _scrollView.keyboardDismissMode = UIScrollViewKeyboardDismissModeOnDrag;
      break;
    case ShadowListViewKeyboardDismissMode::Interactive:
      _scrollView.keyboardDismissMode = UIScrollViewKeyboardDismissModeInteractive;
      break;
    case ShadowListViewKeyboardDismissMode::None:
      _scrollView.keyboardDismissMode = UIScrollViewKeyboardDismissModeNone;
      break;
  }
#endif
}

#pragma mark - State

- (void)updateState:(const State::Shared&)state oldState:(const State::Shared&)oldState
{
  _state = std::static_pointer_cast<const ShadowListViewShadowNode::ConcreteState>(state);
  // A state update sent from inside this mount waits for the next beat, see stateUpdateMode.
  _inStateUpdate = YES;

  const auto& nextStateData = _state->getData();
  _scrollSync.beginMount(nextStateData.mountedScroll(), nextStateData.liveScroll_);

  /*
   * Copy the section header positions for pinning on each scroll. A null pointer means
   * empty, see ShadowListViewState. The core only publishes a new pointer when the values
   * changed. Copy only then. Copying on every mount would cost a full snap list per frame.
   */
  BOOL stickyGeometryChanged = NO;
  auto copyPublished = [&stickyGeometryChanged](auto& destination, auto& copiedFrom, const auto& published) {
    if (copiedFrom == published && (published || destination.empty())) {
      return;
    }
    copiedFrom = published;
    stickyGeometryChanged = YES;
    if (published) {
      destination.assign(published->begin(), published->end());
    } else {
      destination.clear();
    }
  };
  copyPublished(_stickyIndices, _copiedStickyIndices, nextStateData.stickyIndices_);
  copyPublished(_stickyOffsets, _copiedStickyOffsets, nextStateData.stickyOffsets_);
  copyPublished(_stickySizes, _copiedStickySizes, nextStateData.stickySizes_);
  copyPublished(_snapOffsets, _copiedSnapOffsets, nextStateData.snapOffsets_);

  __unused CGFloat traceBeforeY = _horizontal ? _scrollView.contentOffset.x : _scrollView.contentOffset.y;
  __unused CGFloat traceBeforeHeight = _horizontal ? _scrollView.contentSize.width : _scrollView.contentSize.height;
  /*
   * Give a scroll range only along the scroll axis. The other axis can lag a size change,
   * and a too wide vertical list would scroll sideways under the finger.
   * Write only on a change. Most mounts keep the size, and each write costs UIKit a layout.
   */
  CGSize contentSize =
    _horizontal ? CGSizeMake(nextStateData.contentWidth_, 0) : CGSizeMake(0, nextStateData.contentHeight_);
  CGRect contentFrame = CGRectMake(0, 0, nextStateData.contentWidth_, nextStateData.contentHeight_);
#if TARGET_OS_OSX
  /*
   * NSScrollView's contentSize is the document frame, not a separate scroll range.
   * Writing zero across the axis would resize the document twice on every mount.
   */
  contentSize = contentFrame.size;
#endif
  BOOL contentSizeChanged =
    !CGSizeEqualToSize(_scrollView.contentSize, contentSize) || !CGRectEqualToRect(_contentView.frame, contentFrame);
  CGPoint offsetBeforeSizeWrite = _scrollView.contentOffset;
  if (contentSizeChanged) {
    // If these writes clamp the offset, UIKit reports it right away, and that is not the user.
    _scrollSync.setApplyingContentSize(true);
#if !TARGET_OS_OSX
    _scrollView.contentSize = contentSize;
#endif
    _contentView.frame = contentFrame;
    _scrollSync.setApplyingContentSize(false);
  }
  CGPoint offsetBeforeCorrection = _scrollView.contentOffset;

  SHADOWLIST_LOG(
    "mm.updateState: contentSize=(%.1f,%.1f) enabled=%d offset=(%.1f,%.1f) curOffset=(%.1f,%.1f)",
    nextStateData.contentWidth_, nextStateData.contentHeight_, nextStateData.offsetEnabled_ ? 1 : 0,
    nextStateData.offsetX_, nextStateData.offsetY_, _scrollView.contentOffset.x, _scrollView.contentOffset.y);

  /*
   * Decide what the mounted correction does, see azimgd::shadowlist::ScrollSync::correction.
   * A bounce past an edge sits outside the scroll range, and the content size write above
   * pulls it back to the edge. The core measured the correction from the bounced offset. A
   * shift starts from there, or a history page landing mid bounce jumps by the bounce distance.
   */
  azimgd::shadowlist::ViewMotion motion;
  CGPoint before = _scrollView.contentOffset;
  CGPoint shiftFrom = contentSizeChanged ? offsetBeforeSizeWrite : before;
  motion.offsetX = before.x;
  motion.offsetY = before.y;
  motion.shiftFromX = shiftFrom.x;
  motion.shiftFromY = shiftFrom.y;
#if !TARGET_OS_OSX
  motion.minOffset = _horizontal ? -_scrollView.contentInset.left : -_scrollView.contentInset.top;
  motion.maxOffset =
    _horizontal ? _scrollView.contentSize.width - _scrollView.bounds.size.width + _scrollView.contentInset.right
                : _scrollView.contentSize.height - _scrollView.bounds.size.height + _scrollView.contentInset.bottom;
  motion.touching = _scrollView.isTracking;
  motion.moving = _scrollingToTop || _scrollView.isDragging || _scrollView.isDecelerating;
#else
  ShadowListMacScrollPhase macPhase = ((ShadowListMacScrollView *)_scrollView).phase;
  motion.minOffset = 0;
  motion.maxOffset = MAX(
    0, _horizontal ? _scrollView.contentSize.width - _scrollView.contentView.bounds.size.width
                   : _scrollView.contentSize.height - _scrollView.contentView.bounds.size.height);
  motion.touching = macPhase == ShadowListMacScrollPhaseDragging;
  // Fingers on the trackpad move the view like a UIKit drag. A correction shifts the live offset.
  motion.moving = macPhase != ShadowListMacScrollPhaseIdle;
#endif
  motion.ownsOffset = [self dragOwnsScrollOffset];
  motion.jumpPending = _scrollToTopJumpPending;
  motion.jumpOffset = _scrollToTopJumpY;
  auto action = _scrollSync.correction(motion);
  BOOL retargetsScrollToTopJump = action.kind == azimgd::shadowlist::MountAction::Kind::RetargetJump;
  if (action.kind == azimgd::shadowlist::MountAction::Kind::Animate) {
    if (action.jumps) {
      // A far command starts close to its target. The jump is ours, like a correction's write.
      _scrollSync.arm(action.fromX, action.fromY, false);
      _scrollView.contentOffset = CGPointMake(action.fromX, action.fromY);
      CGPoint jumped = _scrollView.contentOffset;
      _scrollSync.didWrite(fabs(jumped.x - before.x) >= 0.01 || fabs(jumped.y - before.y) >= 0.01);
    }
    [self animateCommandTo:CGPointMake(action.offsetX, action.offsetY)];
  } else if (retargetsScrollToTopJump) {
    // The view follows when the jump lands.
    _scrollToTopJumpY = action.offsetY;
    _scrollToTopJumpToken = action.commitToken;
    _scrollToTopJumpRevision = action.commitRevision;
  } else if (action.kind == azimgd::shadowlist::MountAction::Kind::Write) {
    // A real move calls scrollViewDidScroll right away, which echoes the token.
    _scrollSync.willWrite(action);
    _scrollView.contentOffset = CGPointMake(action.offsetX, action.offsetY);
    CGPoint after = _scrollView.contentOffset;
    _scrollSync.didWrite(fabs(after.x - before.x) >= 0.01 || fabs(after.y - before.y) >= 0.01);
  }

  /*
   * A state that hides rows waits for a report built on it. The write above usually sends
   * one. If it did not, send it here.
   */
  if (_scrollSync.concealAckDue(_scrollToTopJumpPending)) {
    [self reportConcealedRowsMounted];
  }

  SLF_TRACE(
    "ev=state cs=%.1f->%.1f off=%.1f->%.1f enabled=%d core=%.1f base=%.1f token=%llu user=%d phase=%.0f stt=%d jumpPending=%d retarget=%d conceal=%.0f",
    traceBeforeHeight, _horizontal ? nextStateData.contentWidth_ : nextStateData.contentHeight_, traceBeforeY,
    _horizontal ? _scrollView.contentOffset.x : _scrollView.contentOffset.y, nextStateData.offsetEnabled_ ? 1 : 0,
    _horizontal ? nextStateData.offsetX_ : nextStateData.offsetY_,
    _horizontal ? nextStateData.offsetBaseX_ : nextStateData.offsetBaseY_,
    (unsigned long long)nextStateData.commitToken_, nextStateData.userScrolled_ ? 1 : 0, nextStateData.scrollPhase_,
    _scrollingToTop ? 1 : 0, _scrollToTopJumpPending ? 1 : 0, retargetsScrollToTopJump ? 1 : 0,
    nextStateData.concealGeneration_);

  /*
   * Pin again after the size, offset or section positions changed so a sticky footer stays
   * put. A mount that changed none of them leaves the pins as they are. Scroll frames and
   * finalizeUpdates pin on their own.
   */
  CGPoint offsetAfterCorrection = _scrollView.contentOffset;
  if (
    contentSizeChanged || stickyGeometryChanged ||
    !CGPointEqualToPoint(offsetBeforeCorrection, offsetAfterCorrection)) {
    [self applyStickyTransforms:NO];
  }

#if !TARGET_OS_OSX
  // Move the spinner below the header, which may have a new size.
  [self applyRefreshProgressOffset];
#endif

  // A commit during a drag. Put the row back under the finger and shift the others again.
  if (_dragging) {
    [self updateDrag];
  }
  _scrollSync.endMount();
  _inStateUpdate = NO;

  // The landing command mounted and wrote its exact offset. The animation ends here.
  if (
    _landCommandSequence > 0 && nextStateData.mountedScroll().commandSequence >= _landCommandSequence &&
    !nextStateData.commandPending_) {
    _landCommandSequence = 0;
    [self emitMomentumEndAfterLand];
#if !TARGET_OS_OSX
    [self checkRefreshSettle];
#endif
  }
  [self transitionAnchorRequest:SLAnchorEvent::Ready];
  [self pokeMountDriver];
}

- (void)finalizeUpdates:(RNComponentViewUpdateMask)updateMask
{
  [super finalizeUpdates:updateMask];
  [self applyStickyTransforms:NO];
  // A commit that applied a range mounts with new props. Its next step goes on the next frame.
  [self pokeMountDriver];
}

#pragma mark - Mount driver

/*
 * Every commit that leaves work for a display frame mounts here with new props or a new state:
 * a mounted range applied with more overscan to step in, or a viewability report waiting for
 * minimumViewTime. Tick until the driver has nothing left, see ShadowListMountDriver.
 */
- (void)pokeMountDriver
{
  if (_mountTickLink || !_state) {
    return;
  }
  const auto& driver = _state->getData().mountDriver_;
  if (!driver || !driver->needsTick()) {
    return;
  }
  _mountTickLink = [SLDisplayLink displayLinkWithTarget:self selector:@selector(mountTick)];
  [_mountTickLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
}

- (void)mountTick
{
  std::shared_ptr<facebook::react::ShadowListMountDriver> driver = _state ? _state->getData().mountDriver_ : nullptr;
  if (!driver || !driver->tick()) {
    [self stopMountTicks];
  }
}

- (void)stopMountTicks
{
  [_mountTickLink invalidate];
  _mountTickLink = nil;
}

#pragma mark - RCTUIScrollViewDelegate

- (void)scrollViewDidScroll:(RCTUIScrollView *)scrollView
{
#if !TARGET_OS_OSX
  [self checkRefreshSettle];
#endif
  if (!_state) {
    return;
  }

  /*
   * Pull to refresh offsets are reported like any other. Rows prepended while the spinner
   * shows are placed against this offset. The core must know it, or the row the user
   * reads would move up by the spinner's height.
   *
   * The gesture phase, finger down, momentum or idle. It stays set between frames so the
   * core keeps the inverted bottom pin off while a finger rests on the list.
   * See Container::gestureActive. AppKit phases come from ShadowListMacScrollView.
   */
  azimgd::shadowlist::ScrollFrame frame;
  frame.offsetX = scrollView.contentOffset.x;
  frame.offsetY = scrollView.contentOffset.y;
#if !TARGET_OS_OSX
  frame.scrollPhase = [self currentScrollPhase];
  // Pull to refresh, scroll to top and drag to reorder all lean on every frame.
  frame.commitEveryFrame = [self refreshInProgress] || [self refreshSettleRequested] ||
                           (_refreshControl && _refreshControl.isRefreshing) || _scrollingToTop ||
                           _scrollToTopJumpPending || [self dragOwnsScrollOffset];
#else
  frame.scrollPhase = SLScrollPhaseForMacPhase(((ShadowListMacScrollView *)scrollView).phase);
  frame.commitEveryFrame = [self dragOwnsScrollOffset];
#endif
  /*
   * Every frame goes into the live report, and only frames the core needs become a state
   * update. See azimgd::shadowlist::ScrollSync::onScroll.
   */
  auto report = _scrollSync.onScroll(frame);
  BOOL userScrolled = report.userScrolled;
  [self emitScrollAtRest:frame.scrollPhase == SCROLL_PHASE_IDLE && !userScrolled];
  if (report.landed && _scrollSync.isLanding()) {
    // Commit this frame first. The landing command then builds on it.
    if (report.needsCommit) {
      [self commitStatePatch:report.patch];
    }
    [self landAnimatedCommand];
    [self applyStickyTransforms:NO];
    return;
  }

  SHADOWLIST_LOG(
    "mm.scrollViewDidScroll: offset=(%.1f,%.1f) userScrolled=%d token=%llu seq=%llu commit=%d",
    scrollView.contentOffset.x, scrollView.contentOffset.y, userScrolled ? 1 : 0,
    (unsigned long long)_scrollSync.getEchoedToken(), (unsigned long long)report.patch.report.sequence,
    report.needsCommit ? 1 : 0);
  if (report.needsCommit) {
    [self commitStatePatch:report.patch];
  }

  // Only real user scrolls move the auto hide bars.
  [self applyStickyTransforms:userScrolled];
}

#if TARGET_OS_OSX
/*
 * A list that leaves the window takes no further part in a drag board's flight. The board's
 * lists offer a Move to action only for lists in a window.
 */
- (void)viewDidMoveToWindow
{
  [super viewDidMoveToWindow];
  [self refreshDragBoardAccessibilityActions];
  if (!self.window) {
    [self withdrawFromDragBoardFlight];
  }
}

/*
 * After every mount. Rows mounted during a drag, or while a row from another list hovers
 * this one, shift like the rest, and a drop between lists of a drag board lands here.
 */
- (void)mountingTransactionDidMount:(const MountingTransaction&)transaction
               withSurfaceTelemetry:(const SurfaceTelemetry&)surfaceTelemetry
{
  [self resolveUnmountedDragRow];
  if (_mountNeedsDragShuffle) {
    _mountNeedsDragShuffle = NO;
    if (_dragging && _draggedView) {
      SLRaiseSubview(_contentView, _draggedView, 4.0);
      _stickyOrderDirty = YES;
      [self applyDragShuffle];
    } else if (_drag.isForeign()) {
      [self applyDragShuffle];
    }
  }
  [self dragBoardMountDidFinish];
}

- (void)shadowListScrollWillBegin
{
  _scrollSync.disarm();
  _macDragEnded = NO;
  _macMomentum = NO;
  [self emitScrollEvent:"scrollBeginDrag" velocity:CGPointZero];
}

- (void)shadowListDragDidEnd
{
  if (_macDragEnded) {
    return;
  }
  _macDragEnded = YES;
  [self emitScrollEvent:"scrollEndDrag" velocity:CGPointZero];
}

- (void)shadowListMomentumWillBegin
{
  [self shadowListDragDidEnd];
  _macMomentum = YES;
  [self emitScrollEvent:"momentumScrollBegin" velocity:CGPointZero];
}

/*
 * The live scroll ended. A mouse wheel never lifted fingers and ends its drag here. A glide
 * ends its momentum.
 */
- (void)shadowListScrollDidEnd
{
  [self clearUserScrolled];
  [self shadowListDragDidEnd];
  if (_macMomentum) {
    _macMomentum = NO;
    [self emitScrollEvent:"momentumScrollEnd" velocity:CGPointZero];
  }
  if (!_snapToItem || _snapOffsets.empty() || _dragging) {
    return;
  }
  CGPoint offset = _scrollView.contentOffset;
  CGFloat target = azimgd::shadowlist::nearestSnapOffset(_snapOffsets, _horizontal ? offset.x : offset.y);
  if (_horizontal) {
    offset.x = target;
  } else {
    offset.y = target;
  }
  if (!CGPointEqualToPoint(offset, _scrollView.contentOffset)) {
    // A synchronous correction has no animation frames that could be mistaken for input.
    _scrollView.contentOffset = offset;
    [self clearUserScrolled];
  }
}
#endif

#pragma mark - State updates

/*
 * Immediate commits run the whole commit and mount on this thread right away. A frame
 * that needs new rows gets them before it renders. Never from inside a mount, where it
 * could loop through our own state update. See SHADOWLIST_IMMEDIATE_STATE.
 */
- (EventQueue::UpdateMode)stateUpdateMode
{
  if (!shadowListImmediateStateEnabled() || _inStateUpdate || _inMountObserver || ![NSThread isMainThread]) {
    return EventQueue::UpdateMode::Asynchronous;
  }
  return EventQueue::UpdateMode::unstable_Immediate;
}

/*
 * Send a state update that patches the newest committed state, see azimgd::shadowlist::ScrollPatch.
 */
- (void)commitStatePatch:(const azimgd::shadowlist::ScrollPatch&)patch
{
  if (!_state) {
    return;
  }
  auto updateMode = [self stateUpdateMode];
  _state->updateState(
    [patch](const ShadowListStateData& oldData) -> StateData::Shared {
      if (oldData.holdsPatch(patch)) {
        return nullptr;
      }
#if TARGET_OS_OSX
      /*
       * macOS would lose the correction to such a report. On iOS the case happens during flings.
       * The next mount shifts the correction from the live offset and nothing jumps.
       */
      if (oldData.awaitsMountBefore(patch)) {
        return nullptr;
      }
#endif
      auto nextData = std::make_shared<ShadowListStateData>(oldData);
      nextData->applyPatch(patch);
      return nextData;
    },
    updateMode);
}

- (azimgd::shadowlist::ScrollPatch)livePatch
{
  return _scrollSync.livePatch(_scrollView.contentOffset.x, _scrollView.contentOffset.y);
}

/*
 * Clear the user scroll flag once the gesture and momentum end. A later commit is then not
 * taken for a user scroll and does not cancel a real correction.
 */
- (void)clearUserScrolled
{
  if (!_state) {
    return;
  }
  if (auto patch = _scrollSync.clearUserScrolled(_scrollView.contentOffset.x, _scrollView.contentOffset.y)) {
    [self commitStatePatch:*patch];
  }
  [self emitHeldScroll];
}

/*
 * A drag holds the offset: a row held, a drop waiting to land, a row from another list of the
 * drag board, or a gap a row left for another list. Core corrections stay off, and every frame
 * goes to the core.
 */
- (BOOL)dragOwnsScrollOffset
{
  return _dragging || _dragDropPending || _drag.isForeign() || _dragBoardDropPending;
}

- (void)commitDragEventType:(int)type sourceKey:(NSString *)sourceKey destinationKey:(NSString *)destinationKey
{
  [self commitDragEventType:type
                  sourceKey:sourceKey
             destinationKey:destinationKey
          destinationListId:@""
           destinationIndex:-1];
}

- (void)commitDragEventType:(int)type
                  sourceKey:(NSString *)sourceKey
             destinationKey:(NSString *)destinationKey
          destinationListId:(NSString *)destinationListId
           destinationIndex:(NSInteger)destinationIndex
{
  [self commitDragEventType:type
                  sourceKey:sourceKey
             destinationKey:destinationKey
          destinationListId:destinationListId
           destinationIndex:destinationIndex
                      async:NO];
}

/*
 * A drag event for JS. destinationListId and destinationIndex name the other list of the drag
 * board a row dropped in, and stay empty and -1 for every other event. async sends it with the
 * next commit, for a caller that can run inside a mount, where an immediate commit is not
 * allowed.
 */
- (void)commitDragEventType:(int)type
                  sourceKey:(NSString *)sourceKey
             destinationKey:(NSString *)destinationKey
          destinationListId:(NSString *)destinationListId
           destinationIndex:(NSInteger)destinationIndex
                      async:(BOOL)async
{
  if (!_state) {
    return;
  }
  /*
   * The event rides along on every later update until a state holding it mounts. State updates
   * merge, and a scroll frame sent before this one is applied would otherwise replace it.
   */
  azimgd::shadowlist::DragEvent event;
  event.type = (double)type;
  event.sourceKey = sourceKey ? std::string(sourceKey.UTF8String) : std::string();
  event.destinationKey = destinationKey ? std::string(destinationKey.UTF8String) : std::string();
  event.destinationListId = destinationListId ? std::string(destinationListId.UTF8String) : std::string();
  event.destinationIndex = (double)destinationIndex;
  _scrollSync.issueDragEvent(std::move(event));
  // A drag counts as a user scroll, which keeps core corrections off until the drop.
  BOOL userScrolled = type != azimgd::shadowlist::DRAG_EVENT_END;
  auto patch = _scrollSync.livePatch(
    _scrollView.contentOffset.x, _scrollView.contentOffset.y, userScrolled, _scrollSync.getCurrentScrollPhase());
  _state->updateState(
    [patch](const ShadowListStateData& oldData) -> StateData::Shared {
      auto nextData = std::make_shared<ShadowListStateData>(oldData);
      nextData->applyPatch(patch);
      return nextData;
    },
    async ? EventQueue::UpdateMode::Asynchronous : [self stateUpdateMode]);
}

#if !TARGET_OS_OSX
/*
 * The gesture phase sent with each scroll frame. Only isTracking means a finger is down.
 * isDragging stays set during a fling, and calling that a drag would cancel scroll commands.
 * Scroll to top counts as momentum, or the inverted bottom pin would snap the view back down.
 */
- (double)currentScrollPhase
{
  if (_scrollView.isTracking) {
    return SCROLL_PHASE_DRAGGING;
  }
  if (_scrollView.isDecelerating || _scrollView.isDragging || _scrollingToTop) {
    return SCROLL_PHASE_SETTLING;
  }
  return SCROLL_PHASE_IDLE;
}
#endif

// UIKit lifecycle callbacks. AppKit uses the adapter callbacks above.
#if !TARGET_OS_OSX
/*
 * A swipe that starts on a row may be taken by a scroll view around the list, like a sideways
 * grid. That drag must also end the press. Listen to every outer scroll view's pan while
 * on screen and stop when we leave.
 */
- (void)didMoveToWindow
{
  [super didMoveToWindow];
  for (UIPanGestureRecognizer *pan in _ancestorPans) {
    [pan removeTarget:self action:@selector(ancestorDidPan:)];
  }
  [_ancestorPans removeAllObjects];
  // The board's lists offer a Move to action only for lists in a window.
  [self refreshDragBoardAccessibilityActions];
  if (!self.window) {
    // A list that leaves the window takes no further part in a drag board's flight.
    [self withdrawFromDragBoardFlight];
    return;
  }
  if (!_ancestorPans) {
    _ancestorPans = [NSHashTable weakObjectsHashTable];
  }
  for (UIView *ancestor = self.superview; ancestor; ancestor = ancestor.superview) {
    if ([ancestor isKindOfClass:[UIScrollView class]]) {
      UIPanGestureRecognizer *pan = ((UIScrollView *)ancestor).panGestureRecognizer;
      [pan addTarget:self action:@selector(ancestorDidPan:)];
      [_ancestorPans addObject:pan];
    }
  }
}

- (void)ancestorDidPan:(UIPanGestureRecognizer *)pan
{
  if (pan.state == UIGestureRecognizerStateBegan) {
    SLCancelReactTouches(self);
  }
}

/*
 * A touch reaches the drag press. A touch still holding after SL_DRAG_PREPARE_DELAY may lift a
 * row, and the haptic engine wakes then so it is ready for the lift. Taps and scrolls never
 * wake it.
 */
- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gesture shouldReceiveTouch:(UITouch *)touch
{
  if (gesture == _dragRecognizer) {
    __weak UIGestureRecognizer *weakGesture = gesture;
    dispatch_after(
      dispatch_time(DISPATCH_TIME_NOW, (int64_t)(SL_DRAG_PREPARE_DELAY * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        UIGestureRecognizer *press = weakGesture;
        if (press && press.state == UIGestureRecognizerStatePossible && press.numberOfTouches > 0) {
          SLPrepareDragFeedback();
        }
      });
  }
  return YES;
}

/*
 * The drag press keeps counting while this list's pan, or on a drag board a pan of a scroll
 * view around it, starts on a finger that drifts. Without this the first pan to begin fails the
 * press. The lift then stops those pans: the list turns scrolling off and the board turns the
 * outer pans off. A plain list still gives way to an outer pan that began first.
 */
- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gesture
  shouldRecognizeSimultaneouslyWithGestureRecognizer:(UIGestureRecognizer *)other
{
  if (gesture != _dragRecognizer) {
    return NO;
  }
  if (other == _scrollView.panGestureRecognizer) {
    return YES;
  }
  return _dragBoard != nil && [other isKindOfClass:[UIPanGestureRecognizer class]] &&
         [_ancestorPans containsObject:(UIPanGestureRecognizer *)other];
}

- (void)scrollViewWillBeginDragging:(UIScrollView *)scrollView
{
  // A swipe that began on a row is a scroll, not a press on that row.
  SLCancelReactTouches(self);
  /*
   * An animation still waiting for its landing ends before the drag begins. The finger owns
   * the offset now, and a later animation does not wait for this landing either.
   */
  _landCommandSequence = 0;
  [self emitMomentumEndAfterLand];
  // An open row closes when the list scrolls.
  [self closeSwipeActionsExcept:nil];
  [self emitScrollEvent:"scrollBeginDrag" velocity:CGPointZero];
  // The user grabbed the list. Clear our pending move so the drag counts as a user scroll.
  SLF_TRACE("ev=drag-begin off=%.1f,%.1f", scrollView.contentOffset.x, scrollView.contentOffset.y);
  _scrollSync.disarm();
  // A finger takes over from scroll to top. The drag reports its own phase.
  [self cancelScrollToTop];
}

- (void)scrollViewDidEndDragging:(UIScrollView *)scrollView willDecelerate:(BOOL)decelerate
{
  SLF_TRACE(
    "ev=drag-end off=%.1f,%.1f decel=%d", scrollView.contentOffset.x, scrollView.contentOffset.y, decelerate ? 1 : 0);
  [self emitScrollEvent:"scrollEndDrag" velocity:_endDragVelocity];
  _endDragVelocity = CGPointZero;
  if (!decelerate) {
    [self clearUserScrolled];
#if !TARGET_OS_OSX
    [self checkRefreshSettle];
#endif
  }
}

- (void)scrollViewWillBeginDecelerating:(UIScrollView *)scrollView
{
  _momentumRunning = YES;
  [self emitScrollEvent:"momentumScrollBegin" velocity:CGPointZero];
}

- (void)scrollViewDidEndDecelerating:(UIScrollView *)scrollView
{
  SLF_TRACE("ev=decel-end off=%.1f,%.1f", scrollView.contentOffset.x, scrollView.contentOffset.y);
  [self clearUserScrolled];
#if !TARGET_OS_OSX
  [self checkRefreshSettle];
#endif
  if (!_momentumRunning) {
    return;
  }
  _momentumRunning = NO;
  [self emitScrollEvent:"momentumScrollEnd" velocity:CGPointZero];
}

/*
 * A fling stopped by writing the offset ends without scrollViewDidEndDecelerating. JS still
 * hears the end of the momentum it heard begin.
 */
- (void)endStoppedMomentum
{
  if (!_momentumRunning) {
    return;
  }
  _momentumRunning = NO;
  [self emitScrollEvent:"momentumScrollEnd" velocity:CGPointZero];
}

/*
 * An animated scroll of ours ended. An animated command lands now, and JS hears the end of
 * the motion like after a fling.
 */
- (void)scrollViewDidEndScrollingAnimation:(UIScrollView *)scrollView
{
  [self landAnimatedCommand];
#if !TARGET_OS_OSX
  [self checkRefreshSettle];
#endif
  // JS hears the offset the command lands on, not the estimate the animation ended at.
  if (_landCommandSequence > 0) {
    _momentumEndAfterLand = YES;
    return;
  }
  [self emitScrollEvent:"momentumScrollEnd" velocity:CGPointZero];
}

/*
 * Make a fling come to rest on a row edge. Pick the core's snap offset nearest to where
 * the fling would have landed.
 */
- (void)scrollViewWillEndDragging:(UIScrollView *)scrollView
                     withVelocity:(CGPoint)velocity
              targetContentOffset:(inout CGPoint *)targetContentOffset
{
  // UIKit's velocity is already in points per millisecond.
  _endDragVelocity = velocity;
  if (!_snapToItem || _snapOffsets.empty()) {
    return;
  }

  CGFloat projected = _horizontal ? targetContentOffset->x : targetContentOffset->y;
  CGFloat best = (CGFloat)azimgd::shadowlist::nearestSnapOffset(_snapOffsets, projected);

  if (_horizontal) {
    targetContentOffset->x = best;
  } else {
    targetContentOffset->y = best;
  }
}

/*
 * Runs after every mount, before the frame renders. Pins sticky rows and shifts drag rows
 * the transaction mounted, lands a drag board drop, lands a waiting scroll to top jump
 * without a blank frame, and announces a page scroll once rows cover the viewport.
 */
- (void)mountingTransactionDidMount:(const MountingTransaction&)transaction
               withSurfaceTelemetry:(const SurfaceTelemetry&)surfaceTelemetry
{
  // A dragged row this transaction unmounted was either moved or deleted.
  [self resolveUnmountedDragRow];
  // Rows mounted in this transaction. Pin and shuffle once for all of them.
  if (_mountNeedsSticky) {
    _mountNeedsSticky = NO;
    [self applyStickyTransforms:NO];
  }
  if (_mountNeedsDragShuffle) {
    _mountNeedsDragShuffle = NO;
    // New rows go below the dragged row and get shifted like the rest.
    if (_dragging && _draggedView) {
      SLRaiseSubview(_contentView, _draggedView, 4.0);
      _stickyOrderDirty = YES;
      [self applyDragShuffle];
    } else if (_drag.isForeign()) {
      // New rows in a list a dragged row hovers open the gap too.
      [self applyDragShuffle];
    }
  }
  // A drop between lists of a drag board lands in the transaction that moves its row.
  [self dragBoardMountDidFinish];
  if (_scrollToTopJumpPending) {
    _inMountObserver = YES;
    [self landScrollToTopJumpIfReady];
    _inMountObserver = NO;
  }
  if (_pageAnnouncementPending && !_horizontal && [self mountedRowsCoverViewportAt:_scrollView.contentOffset.y]) {
    [self announcePageScroll];
  }
}
#endif // !TARGET_OS_OSX

#pragma mark - Cell helpers

/*
 * A row's index in the keys the props name, found by its key.
 */
- (NSInteger)indexOfCellView:(RCTUIView *)view
{
  if (![view conformsToProtocol:@protocol(RCTShadowListCellViewViewProtocol)]) {
    return NSNotFound;
  }
  auto props =
    std::static_pointer_cast<const ShadowListCellViewProps>(((RCTUIView<RCTComponentViewProtocol> *)view).props);
  if (!props || props->rowKey.empty()) {
    return NSNotFound;
  }
  std::size_t index = [self rowIndexOfKey:props->rowKey];
  return index == azimgd::shadowlist::UNDEFINED_INDEX ? NSNotFound : (NSInteger)index;
}

/*
 * The key store snapshot the props name, the last one found while the store misses, or null
 * for a list without a store.
 */
- (const azimgd::shadowlist::RowKeysSnapshot *)currentRowKeysSnapshot
{
  if (!_props) {
    return nullptr;
  }
  const auto& props = *std::static_pointer_cast<const ShadowListViewProps>(_props);
  if (props.keysStore <= 0 || props.keysVersion <= 0) {
    return nullptr;
  }
  if (auto store = facebook::react::shadowlist::findRowKeyStore(static_cast<std::int64_t>(props.keysStore))) {
    if (auto snapshot = store->snapshot(static_cast<std::uint64_t>(props.keysVersion))) {
      _rowKeysSnapshot = snapshot;
    }
  }
  return _rowKeysSnapshot.get();
}

/*
 * The row keys the props name: the key store's snapshot, or rowKeys without a store.
 */
- (azimgd::shadowlist::KeyList)currentRowKeys
{
  if (const auto *snapshot = [self currentRowKeysSnapshot]) {
    return snapshot->keys();
  }
  if (!_props) {
    return {};
  }
  return std::static_pointer_cast<const ShadowListViewProps>(_props)->rowKeys;
}

/*
 * A key's row in the keys the props name, or UNDEFINED_INDEX. The key store indexes its own
 * keys. The rowKeys of a list without a store get an index here, once per props.
 */
- (std::size_t)rowIndexOfKey:(const std::string&)key
{
  if (const auto *snapshot = [self currentRowKeysSnapshot]) {
    return snapshot->indexOfKey(key);
  }
  azimgd::shadowlist::KeyList keys = [self currentRowKeys];
  if (_pageKeyIndicesProps != _props) {
    // The first row with a key wins, like a search from the start.
    _pageKeyIndices.clear();
    _pageKeyIndices.reserve(keys.size());
    for (std::size_t index = 0; index < keys.size(); ++index) {
      _pageKeyIndices.emplace(keys[index], (NSInteger)index);
    }
    _pageKeyIndicesProps = _props;
  }
  auto found = _pageKeyIndices.find(key);
  return found == _pageKeyIndices.end() ? azimgd::shadowlist::UNDEFINED_INDEX : (std::size_t)found->second;
}

/*
 * Whether this list's data holds a row keyed key, mounted or not.
 */
- (BOOL)rowKeysContainKey:(NSString *)key
{
  if (!key) {
    return NO;
  }
  return [self rowIndexOfKey:std::string(key.UTF8String)] != azimgd::shadowlist::UNDEFINED_INDEX;
}

- (std::size_t)rowKeyCount
{
  return [self currentRowKeys].size();
}

- (NSString *)keyOfCellView:(RCTUIView *)view
{
  if (![view conformsToProtocol:@protocol(RCTShadowListCellViewViewProtocol)]) {
    return nil;
  }
  auto props =
    std::static_pointer_cast<const ShadowListCellViewProps>(((RCTUIView<RCTComponentViewProtocol> *)view).props);
  if (!props) {
    return nil;
  }
  return [NSString stringWithUTF8String:props->rowKey.c_str()];
}

#pragma mark - Scroll events

/*
 * The momentum end an animated command held back until its landing mounted.
 */
- (void)emitMomentumEndAfterLand
{
  if (!_momentumEndAfterLand) {
    return;
  }
  _momentumEndAfterLand = NO;
  [self emitScrollEvent:"momentumScrollEnd" velocity:CGPointZero];
}

- (ShadowListScrollMetrics)currentScrollMetrics
{
  ShadowListScrollMetrics metrics;
  metrics.offsetX = _scrollView.contentOffset.x;
  metrics.offsetY = _scrollView.contentOffset.y;
  metrics.contentWidth = _contentView.frame.size.width;
  metrics.contentHeight = _contentView.frame.size.height;
  metrics.viewportWidth = _scrollView.bounds.size.width;
  metrics.viewportHeight = _scrollView.bounds.size.height;
  return metrics;
}

/*
 * onScroll for one scroll callback, inside scrollEventThrottle. A frame of a list at rest, like
 * a correction or a scroll command, also sends the event the throttle held back.
 */
- (void)emitScrollAtRest:(BOOL)atRest
{
  if (!_scrollEventEnabled || !_eventEmitter) {
    return;
  }
  ShadowListScrollMetrics metrics = [self currentScrollMetrics];
  if (!_scrollTracker.track(metrics) && !(atRest && _scrollTracker.takeTrailing(metrics))) {
    return;
  }
  _eventEmitter->dispatchUniqueEvent("scroll", [metrics](facebook::jsi::Runtime& runtime) {
    return facebook::jsi::Value(shadowListScrollPayload(runtime, metrics));
  });
}

/*
 * The list came to rest with a scroll event still held back by scrollEventThrottle. JS would
 * otherwise keep an offset from before the scroll stopped.
 */
- (void)emitHeldScroll
{
  ShadowListScrollMetrics metrics;
  if (!_scrollEventEnabled || !_eventEmitter || !_scrollTracker.takeTrailing(metrics)) {
    return;
  }
  _eventEmitter->dispatchUniqueEvent("scroll", [metrics](facebook::jsi::Runtime& runtime) {
    return facebook::jsi::Value(shadowListScrollPayload(runtime, metrics));
  });
}

/*
 * Send a drag or momentum event with the same payload as onScroll.
 */
- (void)emitScrollEvent:(const char *)name velocity:(CGPoint)velocity
{
  if (!_eventEmitter) {
    return;
  }
  ShadowListScrollMetrics metrics = [self currentScrollMetrics];
  metrics.velocityX = velocity.x;
  metrics.velocityY = velocity.y;
  _eventEmitter->dispatchEvent(name, [metrics](facebook::jsi::Runtime& runtime) {
    return facebook::jsi::Value(shadowListScrollPayload(runtime, metrics));
  });
}

Class<RCTComponentViewProtocol> ShadowListViewCls(void)
{
  return ShadowListView.class;
}

@end
