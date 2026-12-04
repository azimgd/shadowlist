#import "Internal/ShadowListKitListView+Private.h"
#import "Internal/ShadowListKitChangeAnimator.h"
#import "Internal/ShadowListKitListModels+Private.h"
#import "Internal/ShadowListKitListSupport.h"
#import "Internal/ShadowListKitSectionIndexView.h"

#include <cmath>
#include <optional>
#include <string>
#include <vector>

using namespace azimgd::shadowlist;

/*
 * Keeps every category file linked into apps that link the kit as a static library without -ObjC.
 */
__attribute__((used)) static const char *const ShadowListKitListViewCategoryLinks[] = {
  &ShadowListKitListViewAccessibilityLink,
  &ShadowListKitListViewActionsLink,
  &ShadowListKitListViewCommandsLink,
  &ShadowListKitListViewDataLink,
  &ShadowListKitListViewDragLink,
  &ShadowListKitListViewDragBoardLink,
  &ShadowListKitListViewDragBoardAccessibilityLink,
  &ShadowListKitListViewPassesLink,
  &ShadowListKitListViewSectionsLink,
  &ShadowListKitListViewSelectionLink,
};

void ShadowListKitPlace(UIView *view, CGRect frame)
{
  CGRect bounds = CGRectMake(0, 0, frame.size.width, frame.size.height);
  if (!CGSizeEqualToSize(view.bounds.size, bounds.size)) {
    view.bounds = bounds;
  }
  CGPoint center = CGPointMake(CGRectGetMidX(frame), CGRectGetMidY(frame));
  if (!CGPointEqualToPoint(view.center, center)) {
    view.center = center;
  }
}

#pragma mark - List

// The categories in ShadowListKitListView+*.mm implement the rest of the class interface.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wincomplete-implementation"
@implementation ShadowListKitListView {
  ShadowListKitDelegateProxy *_proxy;

  /*
   * The offset the core last asked for and the device pixel aligned content offset written
   * for it. While the scroll view rests there, the core is told the exact offset and rows are
   * drawn shifted by the difference, which keeps the content where the core holds it. The
   * leading inset of that moment counts too. A refresh control that ends changes the inset
   * without moving the content offset, and the exact offset written before is then wrong by the change.
   */
  double _exactOffset;
  CGFloat _writtenAlong;
  CGFloat _writtenInset;
  BOOL _hasWrittenOffset;

  UIRefreshControl *_refresh;

  /*
   * The header, footer and empty views the list sized with sizeThatFits:, each with the cross
   * size it was fitted to in x and the size along the axis it got in y. A view given a frame by
   * its owner is not here. A layout the list was asked for fits them again (_fitsTemplates), and
   * a pass that only follows the scroll reads the size kept here.
   */
  NSMapTable<UIView *, NSValue *> *_fittedTemplates;
  BOOL _templatesNeedFit;
  BOOL _fitsTemplates;
}
#pragma clang diagnostic pop

@dynamic delegate;
@dynamic numberOfSections;
@dynamic selectedIndices;
@dynamic anchorState;
@dynamic dragBoardId, dragListId, dragListLabel;

- (instancetype)initWithFrame:(CGRect)frame
{
  if (self = [super initWithFrame:frame]) {
    [self commonInit];
  }
  return self;
}

- (instancetype)initWithCoder:(NSCoder *)coder
{
  if (self = [super initWithCoder:coder]) {
    [self commonInit];
  }
  return self;
}

- (void)commonInit
{
  _proxy = [ShadowListKitDelegateProxy alloc];
  _proxy.list = self;
  [super setDelegate:(id<UIScrollViewDelegate>)_proxy];
  _cellClasses = [NSMutableDictionary new];
  _reusePool = [NSMutableDictionary new];
  _fittedTemplates = [NSMapTable weakToStrongObjectsMapTable];
  _templatesNeedFit = YES;
  _changes = [[ShadowListKitChangeAnimator alloc] initWithList:self];
  _itemAnimator = [ShadowListKitDefaultItemAnimator new];
  _numberOfColumns = 1;
  _estimatedItemSize = 120;
  _overscan = 1;
  _mountOverscan = 0.5;
  _startReachedThreshold = 1;
  _endReachedThreshold = 1;
  _measureLookaheadRows = 48;
  _needsFrame = YES;
  _atEnd = YES;
  _allowsSelection = YES;
  _separatorColor = UIColor.separatorColor;
  _separatorInsetStart = 16;
  // Like UITableView. A list shorter than the viewport still gets the safe area inset and bounces.
  self.alwaysBounceVertical = YES;

  __weak ShadowListKitListView *weakSelf = self;
  _driver.setMeasureRow([weakSelf](std::size_t row, const std::string& key, double cross) -> double {
    ShadowListKitListView *list = weakSelf;
    return list ? [list measureRow:(NSInteger)row key:key cross:(CGFloat)cross] : 0.0;
  });
  _driver.setPrefetchRows([weakSelf](const std::vector<std::size_t>& prefetch, const std::vector<std::size_t>& cancel) {
    [weakSelf reportPrefetchRows:prefetch cancel:cancel];
  });

  _tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(handleTap:)];
  _tap.cancelsTouchesInView = NO;
  [self addGestureRecognizer:_tap];
  [self installActionGestures];
}

- (void)didMoveToWindow
{
  [super didMoveToWindow];
  if (self.window) {
    [self updateViewability];
  } else {
    [self detachViewability];
    [self clearStickyHeaderOverlay];
  }
}

- (void)traitCollectionDidChange:(UITraitCollection *)previousTraitCollection
{
  [super traitCollectionDidChange:previousTraitCollection];
  if (![previousTraitCollection.preferredContentSizeCategory
        isEqualToString:self.traitCollection.preferredContentSizeCategory]) {
    _driver.invalidateSizeSpecs();
    [self invalidateFrame];
  }
}

- (void)dealloc
{
  [self leaveDragBoard];
  [_settleLink invalidate];
  [_viewabilityLink invalidate];
  [_dragLink invalidate];
}

/*
 * A list leaving its window puts back the row it holds and closes its swipe actions, as the
 * AppKit kit does. No touch of a removed view ends.
 */
- (void)willMoveToWindow:(UIWindow *)newWindow
{
  [super willMoveToWindow:newWindow];
  if (!newWindow) {
    [self cancelHeldRow];
    [self leaveDragBoard];
    [self closeSwipeAnimated:NO];
  } else {
    [self joinDragBoard];
  }
}

#pragma mark - Delegate

- (void)setDataSource:(id<ShadowListKitListViewDataSource>)dataSource
{
  _dataSource = dataSource;
  _sizesFromDataSource = [dataSource respondsToSelector:@selector(listView:sizeForItemAtIndex:crossSize:)];
}

- (void)setDelegate:(id<ShadowListKitListViewDelegate>)delegate
{
  _userDelegate = delegate;
  _proxy.target = delegate;
  // UIScrollView caches which methods its delegate answers. Set it again so it asks anew.
  [super setDelegate:nil];
  [super setDelegate:(id<UIScrollViewDelegate>)_proxy];
  [self installActionGestures];
}

- (id<ShadowListKitListViewDelegate>)delegate
{
  return _userDelegate;
}

#pragma mark - Axis

- (CGFloat)along:(CGPoint)point
{
  return _horizontal ? point.x : point.y;
}

- (CGFloat)cross:(CGPoint)point
{
  return _horizontal ? point.y : point.x;
}

- (CGFloat)leadingInset
{
  if (_passGeometry.valid) {
    return _passGeometry.leadingInset;
  }
  UIEdgeInsets inset = self.adjustedContentInset;
  return _horizontal ? inset.left : inset.top;
}

- (CGFloat)trailingInset
{
  if (_passGeometry.valid) {
    return _passGeometry.trailingInset;
  }
  UIEdgeInsets inset = self.adjustedContentInset;
  return _horizontal ? inset.right : inset.bottom;
}

- (double)offset
{
  if (_passGeometry.valid) {
    return _passGeometry.offset;
  }
  CGFloat along = [self along:self.contentOffset];
  if ([self restsOnWrittenOffset:along]) {
    return _exactOffset;
  }
  return along + [self leadingInset];
}

- (BOOL)restsOnWrittenOffset:(CGFloat)along
{
  return _hasWrittenOffset && std::fabs(along - _writtenAlong) < 1e-3 &&
         std::fabs([self leadingInset] - _writtenInset) < 1e-3;
}

/*
 * How far the core's offset is past the content offset the scroll view shows, under one
 * device pixel. Rows are drawn this much earlier.
 */
- (double)pixelShift
{
  if (_passGeometry.valid) {
    return _passGeometry.shift;
  }
  CGFloat along = [self along:self.contentOffset];
  return [self restsOnWrittenOffset:along] ? _exactOffset - (along + [self leadingInset]) : 0.0;
}

- (CGFloat)displayScale
{
  if (_passGeometry.valid) {
    return _passGeometry.scale;
  }
  CGFloat scale = self.traitCollection.displayScale;
  return scale >= 1 ? scale : UIScreen.mainScreen.scale;
}

- (void)readPassGeometry
{
  _passGeometry.valid = false;
  CGFloat leadingInset = [self leadingInset];
  CGFloat trailingInset = [self trailingInset];
  double offset = [self offset];
  double shift = [self pixelShift];
  CGFloat scale = [self displayScale];
  _passGeometry.offset = offset;
  _passGeometry.shift = shift;
  _passGeometry.scale = scale;
  _passGeometry.leadingInset = leadingInset;
  _passGeometry.trailingInset = trailingInset;
  _passGeometry.valid = true;
}

- (CGFloat)pixelAligned:(double)value
{
  CGFloat scale = [self displayScale];
  return (CGFloat)(std::round(value * scale) / scale);
}

- (CGFloat)maxOffset
{
  return MAX(0, _contentAlong - _windowAlong);
}

/*
 * The scroll view only rests on device pixels. The content offset goes there rounded, and
 * the exact offset is kept for the core while the view stays put.
 */
- (void)writeOffset:(double)offset byUser:(BOOL)byUser
{
  [self updateStickyOffset:offset byUser:byUser];
  _previousOffset = offset;
  if (byUser) {
    _driver.recordInteraction(CACurrentMediaTime() * 1000);
    _userScrolled = YES;
  }
  CGPoint point = [self contentOffsetAt:offset];
  CGFloat along = [self pixelAligned:[self along:point]];
  if (_horizontal) {
    point.x = along;
  } else {
    point.y = along;
  }
  _exactOffset = offset;
  _writtenAlong = along;
  _writtenInset = [self leadingInset];
  _hasWrittenOffset = YES;
  self.contentOffset = point;
}

/*
 * A content offset set during a layout pass, by the pass itself or by a delegate it called, makes
 * the pass read its geometry again.
 */
- (void)setContentOffset:(CGPoint)contentOffset
{
  [super setContentOffset:contentOffset];
  if (_passGeometry.valid) {
    [self readPassGeometry];
  }
}

/*
 * The content offset that puts the list at an offset along the axis.
 */
- (CGPoint)contentOffsetAt:(double)offset
{
  CGPoint point = self.contentOffset;
  CGFloat value = (CGFloat)offset - [self leadingInset];
  if (_horizontal) {
    point.x = value;
  } else {
    point.y = value;
  }
  return point;
}

/*
 * What moves the offset now, in the core's words.
 */
- (ScrollPhase)corePhase
{
  if (self.isTracking || self.isDragging) {
    return ScrollPhase::Dragging;
  }
  return self.isDecelerating ? ScrollPhase::Settling : ScrollPhase::Idle;
}

#pragma mark - Properties

- (void)setInverted:(BOOL)inverted
{
  _inverted = inverted;
  [self invalidateFrame];
}

- (void)setFollowAppends:(BOOL)followAppends
{
  _followAppends = followAppends;
  [self invalidateFrame];
}

- (void)setHorizontal:(BOOL)horizontal
{
  if (horizontal != _horizontal) {
    self.alwaysBounceVertical = !horizontal;
    self.alwaysBounceHorizontal = horizontal;
  }
  _horizontal = horizontal;
  [self invalidateFrame];
}

- (void)setNumberOfColumns:(NSInteger)numberOfColumns
{
  _numberOfColumns = MAX(1, numberOfColumns);
  [self invalidateFrame];
}

- (void)setEstimatedItemSize:(CGFloat)estimatedItemSize
{
  _estimatedItemSize = estimatedItemSize;
  [self invalidateFrame];
}

- (void)setOverscan:(CGFloat)overscan
{
  _overscan = overscan;
  [self invalidateFrame];
}

- (void)setMountOverscan:(CGFloat)mountOverscan
{
  _mountOverscan = mountOverscan;
  [self invalidateFrame];
}

- (void)setStartReachedThreshold:(CGFloat)startReachedThreshold
{
  _startReachedThreshold = startReachedThreshold;
  [self invalidateFrame];
}

- (void)setEndReachedThreshold:(CGFloat)endReachedThreshold
{
  _endReachedThreshold = endReachedThreshold;
  [self invalidateFrame];
}

- (void)setSnapToItem:(BOOL)snapToItem
{
  _snapToItem = snapToItem;
  [self invalidateFrame];
}

- (void)setSnapAlignment:(ShadowListKitSnapAlignment)snapAlignment
{
  _snapAlignment = snapAlignment;
  [self invalidateFrame];
}

- (void)setReorderEnabled:(BOOL)reorderEnabled
{
  _reorderEnabled = reorderEnabled;
  if (!reorderEnabled) {
    [self cancelHeldRow];
  }
  [self enableDragPress:reorderEnabled];
}

- (void)setStickyIndices:(NSIndexSet *)stickyIndices
{
  _stickyIndices = [stickyIndices copy];
  [self updateStickyRows];
  [self invalidateFrame];
}

- (void)setStickySectionHeaders:(BOOL)stickySectionHeaders
{
  _stickySectionHeaders = stickySectionHeaders;
  [self updateStickyRows];
  [self invalidateFrame];
}

- (void)setHeaderView:(UIView *)headerView
{
  [_headerView removeFromSuperview];
  _headerView = headerView;
  if (headerView) {
    [self insertSubview:headerView atIndex:0];
  }
  [self invalidateFrame];
}

- (void)setFooterView:(UIView *)footerView
{
  [_footerView removeFromSuperview];
  _footerView = footerView;
  if (footerView) {
    [self insertSubview:footerView atIndex:0];
  }
  [self invalidateFrame];
}

- (void)setStickyHeader:(BOOL)stickyHeader
{
  _stickyHeader = stickyHeader;
  [self setNeedsLayout];
}

- (void)setStickyFooter:(BOOL)stickyFooter
{
  _stickyFooter = stickyFooter;
  [self setNeedsLayout];
}

- (void)setAutoHideHeader:(BOOL)autoHideHeader
{
  _autoHideHeader = autoHideHeader;
  [self setNeedsLayout];
}

- (void)setAutoHideFooter:(BOOL)autoHideFooter
{
  _autoHideFooter = autoHideFooter;
  [self setNeedsLayout];
}

/*
 * The empty view stays hidden until a layout pass says the list has no rows.
 */
- (void)setEmptyView:(UIView *)emptyView
{
  [_emptyView removeFromSuperview];
  _emptyView = emptyView;
  if (emptyView) {
    emptyView.hidden = YES;
    [self insertSubview:emptyView atIndex:0];
  }
  [self invalidateFrame];
}

- (ShadowListKitItemSizeSpec *_Nullable (^)(NSInteger))getItemSizeSpec
{
  return _getItemSizeSpec;
}

- (void)setGetItemSizeSpec:(ShadowListKitItemSizeSpec *_Nullable (^)(NSInteger))getItemSizeSpec
{
  _getItemSizeSpec = [getItemSizeSpec copy];
  [self sendSizeSpecSource];
}

- (NSInteger (^)(NSInteger))getItemSpan
{
  return _getItemSpan;
}
- (void)setGetItemSpan:(NSInteger (^)(NSInteger))getItemSpan
{
  _getItemSpan = [getItemSpan copy];
  ++_rowSpansRevision;
  [self invalidateFrame];
}

- (NSUInteger)measureLookaheadRows
{
  return _measureLookaheadRows;
}
- (void)setMeasureLookaheadRows:(NSUInteger)measureLookaheadRows
{
  _measureLookaheadRows = measureLookaheadRows;
  _driver.setMeasureLookaheadRows(measureLookaheadRows);
  [self invalidateFrame];
}

- (UIView *_Nullable (^)(NSString *_Nullable, NSInteger, NSInteger))renderStickyHeaderOverlay
{
  return _renderStickyHeaderOverlay;
}

- (void)setRenderStickyHeaderOverlay:(UIView *_Nullable (^)(NSString *_Nullable, NSInteger, NSInteger))render
{
  [self clearStickyHeaderOverlay];
  _renderStickyHeaderOverlay = [render copy];
  [self invalidateFrame];
}

- (ShadowListKitViewabilityConfig *)viewabilityConfig
{
  return _viewabilityConfig;
}
- (void)setViewabilityConfig:(ShadowListKitViewabilityConfig *)viewabilityConfig
{
  _viewabilityConfig = [viewabilityConfig copy];
  [self sendViewabilityConfigs];
}
- (NSArray<ShadowListKitViewabilityConfigCallbackPair *> *)viewabilityConfigCallbackPairs
{
  return _viewabilityConfigCallbackPairs;
}
- (void)setViewabilityConfigCallbackPairs:(NSArray<ShadowListKitViewabilityConfigCallbackPair *> *)pairs
{
  _viewabilityConfigCallbackPairs = [pairs copy];
  [self sendViewabilityConfigs];
}
- (void (^)(ShadowListKitViewableItemsChangedInfo *))onViewableItemsChanged
{
  return _onViewableItemsChanged;
}
- (void)setOnViewableItemsChanged:(void (^)(ShadowListKitViewableItemsChangedInfo *))callback
{
  _onViewableItemsChanged = [callback copy];
  [self sendViewabilityConfigs];
}

- (void)setPersistentKeys:(NSSet<NSString *> *)persistentKeys
{
  _persistentKeys = [persistentKeys copy];
  [self sendPersistentKeys];
}

- (void)setNonAnchorKeys:(NSSet<NSString *> *)nonAnchorKeys
{
  _nonAnchorKeys = [nonAnchorKeys copy];
  [self sendNonAnchorKeys];
}

- (BOOL)isAtEnd
{
  return _atEnd;
}

- (id<ShadowListKitItemAnimator>)itemAnimator
{
  return _itemAnimator;
}

- (void)setItemAnimator:(id<ShadowListKitItemAnimator>)itemAnimator
{
  _itemAnimator = itemAnimator ?: [ShadowListKitDefaultItemAnimator new];
}

- (void)setAllowsSelection:(BOOL)allowsSelection
{
  _allowsSelection = allowsSelection;
  if (!allowsSelection) {
    [self clearSelection];
  }
}

- (void)setAllowsMultipleSelection:(BOOL)allowsMultipleSelection
{
  _allowsMultipleSelection = allowsMultipleSelection;
  _selection.setMultiple(allowsMultipleSelection);
  if (!allowsMultipleSelection && _selection.getCount() > 1) {
    [self clearSelection];
  }
}

- (void)setEditing:(BOOL)editing
{
  [self setEditing:editing animated:NO];
}

- (void)setEditing:(BOOL)editing animated:(BOOL)animated
{
  _editing = editing;
  if (editing) {
    [self cancelHeldRow];
  }
  [self closeSwipeAnimated:animated];
  for (auto& entry : _mounted) {
    if (entry.second.isEditing != editing) {
      [entry.second setEditing:editing animated:animated];
    }
  }
}

- (BOOL)isEditing
{
  return _editing;
}

- (void)closeSwipeActionsAnimated:(BOOL)animated
{
  [self closeSwipeAnimated:animated];
}

- (void)setRefreshEnabled:(BOOL)refreshEnabled
{
  _refreshEnabled = refreshEnabled;
  if (refreshEnabled && !_refresh) {
    _refresh = [UIRefreshControl new];
    [_refresh addTarget:self action:@selector(refreshPulled) forControlEvents:UIControlEventValueChanged];
  }
  self.refreshControl = refreshEnabled ? _refresh : nil;
}

- (BOOL)isRefreshing
{
  return _refresh.isRefreshing;
}

- (void)setRefreshing:(BOOL)refreshing
{
  if (refreshing == _refresh.isRefreshing) {
    return;
  }
  if (refreshing) {
    [_refresh beginRefreshing];
  } else {
    [_refresh endRefreshing];
  }
}

- (void)refreshPulled
{
  if ([_userDelegate respondsToSelector:@selector(listViewDidBeginRefreshing:)]) {
    [_userDelegate listViewDidBeginRefreshing:self];
  }
}

- (void)setShowsSeparators:(BOOL)showsSeparators
{
  _showsSeparators = showsSeparators;
  [self structureChanged];
}

- (void)setSeparatorColor:(UIColor *)separatorColor
{
  _separatorColor = separatorColor ?: UIColor.separatorColor;
  [self structureChanged];
}

- (void)setSeparatorInsetStart:(CGFloat)separatorInsetStart
{
  _separatorInsetStart = separatorInsetStart;
  [self structureChanged];
}

- (void)setSeparatorInsetEnd:(CGFloat)separatorInsetEnd
{
  _separatorInsetEnd = separatorInsetEnd;
  [self structureChanged];
}

- (void)setSeparatorThickness:(CGFloat)separatorThickness
{
  _separatorThickness = separatorThickness;
  [self structureChanged];
}

#pragma mark - Cells

/*
 * The cells sit in the scroll view itself.
 */
- (UIView *)cellContainer
{
  return self;
}

/*
 * A recycled cell loses its pinned slot, its swipe, its animations and its drag look.
 */
- (void)clearCellForReuse:(ShadowListKitListCell *)cell
{
  if (cell == _stickyCell) {
    _stickyCell = nil;
  }
  [self swipeCellWillRecycle:cell];
  [cell.layer removeAllAnimations];
  cell.alpha = 1;
  cell.transform = CGAffineTransformIdentity;
  // A cell recycled while pinned or lifted would show the next row over its neighbors.
  CALayer *layer = cell.layer;
  if (layer.zPosition != 0 || layer.shadowOpacity != 0) {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer.zPosition = 0;
    layer.shadowOpacity = 0;
    [CATransaction commit];
  }
}

- (void)placeCell:(ShadowListKitListCell *)cell frame:(CGRect)frame
{
  ShadowListKitPlace(cell, frame);
}

- (void)setCell:(ShadowListKitListCell *)cell hidden:(BOOL)hidden
{
  cell.hidden = hidden;
}

#pragma mark - Layout

/*
 * A header or footer that changed size is fitted again in the layout its owner asks for.
 */
- (void)setNeedsLayout
{
  _templatesNeedFit = YES;
  [super setNeedsLayout];
}

- (void)layoutSubviews
{
  _inLayout = YES;
  _fitsTemplates = _templatesNeedFit;
  _templatesNeedFit = NO;
  [super layoutSubviews];
  [self layoutPass];
  _inLayout = NO;
}

/*
 * Safe area, bar and keyboard insets change the viewport without a layout pass of their own.
 */
- (void)adjustedContentInsetDidChange
{
  [super adjustedContentInsetDidChange];
  if (_passGeometry.valid) {
    [self readPassGeometry];
  }
  [self invalidateFrame];
}

- (CGFloat)templateSize:(UIView *)view cross:(CGFloat)cross
{
  if (!view) {
    return 0;
  }
  CGSize size = view.frame.size;
  CGFloat along = _horizontal ? size.width : size.height;
  NSValue *fitted = [_fittedTemplates objectForKey:view];
  if (fitted) {
    // The list placed the view at its fitted size, on device pixels. Any other frame is its owner's.
    CGPoint last = fitted.CGPointValue;
    if (along > 0 && std::fabs(along - last.y) >= 1) {
      [_fittedTemplates removeObjectForKey:view];
      return along;
    }
    if (!_fitsTemplates && cross == last.x) {
      return last.y;
    }
  } else if (along > 0) {
    return along;
  }
  CGSize fits = [view sizeThatFits:_horizontal ? CGSizeMake(CGFLOAT_MAX, cross) : CGSizeMake(cross, CGFLOAT_MAX)];
  CGFloat fit = _horizontal ? fits.width : fits.height;
  [_fittedTemplates setObject:[NSValue valueWithCGPoint:CGPointMake(cross, fit)] forKey:view];
  return fit;
}

- (void)applyContentSize:(CGFloat)along
{
  if (along == _contentAlong && !CGSizeEqualToSize(self.contentSize, CGSizeZero)) {
    return;
  }
  _contentAlong = along;
  self.contentSize = _horizontal ? CGSizeMake(along, _windowCross) : CGSizeMake(_windowCross, along);
}

#pragma mark - Separators

/*
 * The separator color as the list's traits show it.
 */
- (CGColorRef)separatorCGColor
{
  return [self.separatorColor resolvedColorWithTraitCollection:self.traitCollection].CGColor;
}

#pragma mark - Events

/*
 * The visible cell under a point in the list's own coordinates. A pinned header covers the
 * items under it, and so do a pinned header view and footer view.
 */
- (ShadowListKitListCell *)cellAtPoint:(CGPoint)point
{
  if ([self isUnderPinnedTemplate:point]) {
    return nil;
  }
  if (
    _stickyCell && !_stickyCell.hidden && _stickyCell.row != NSNotFound &&
    CGRectContainsPoint(_stickyCell.frame, point)) {
    return _stickyCell;
  }
  for (auto& entry : _mounted) {
    ShadowListKitListCell *cell = entry.second;
    if (!cell.hidden && cell.row != NSNotFound && CGRectContainsPoint(cell.frame, point)) {
      return cell;
    }
  }
  return nil;
}

- (ShadowListKitListCell *)itemCellAtPoint:(CGPoint)point
{
  ShadowListKitListCell *cell = [self cellAtPoint:point];
  return cell.index != NSNotFound ? cell : nil;
}

- (void)handleTap:(UITapGestureRecognizer *)tap
{
  CGPoint point = [tap locationInView:self];
  if ([self swipeOwnsTapAtPoint:point] || [self hasHeldRow]) {
    return;
  }
  ShadowListKitListCell *cell = [self itemCellAtPoint:point];
  if (cell && _allowsSelection) {
    [self userSelectedCell:cell];
  }
}

#pragma mark - Scroll events

- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer *)gesture
{
  if (gesture == _swipePan || gesture == _longPress) {
    return [self shouldBeginActionGesture:gesture];
  }
  if (gesture == self.panGestureRecognizer) {
    CGPoint start = [gesture locationInView:self];
    if (_sectionIndex && CGRectContainsPoint(_sectionIndex.frame, start)) {
      return NO;
    }
    if ([self swipeTakesPan:self.panGestureRecognizer]) {
      return NO;
    }
  }
  return [super gestureRecognizerShouldBegin:gesture];
}

/*
 * The scroll view's events reach the delegate as the kit's own scroll callbacks, the same ones
 * the AppKit list sends.
 */
- (void)scrollViewDidScroll:(UIScrollView *)scrollView
{
  [self trackUserScroll];
  if ([_userDelegate respondsToSelector:@selector(listViewDidScroll:)]) {
    [_userDelegate listViewDidScroll:self];
  }
}

- (void)scrollViewWillBeginDragging:(UIScrollView *)scrollView
{
  [self recordInteraction];
  _driver.cancelLanding();
  [self dropPendingAnchor];
  [self unhighlight];
  [self closeSwipeAnimated:YES];
  if ([_userDelegate respondsToSelector:@selector(listViewWillBeginDragging:)]) {
    [_userDelegate listViewWillBeginDragging:self];
  }
}

- (void)scrollViewWillEndDragging:(UIScrollView *)scrollView
                     withVelocity:(CGPoint)velocity
              targetContentOffset:(inout CGPoint *)targetContentOffset
{
  if (!_snapToItem) {
    return;
  }
  double target = [self along:*targetContentOffset] + [self leadingInset];
  double snapped = _driver.nearestSnapOffset(target) - [self leadingInset];
  if (_horizontal) {
    targetContentOffset->x = (CGFloat)snapped;
  } else {
    targetContentOffset->y = (CGFloat)snapped;
  }
}

- (void)scrollViewDidEndDragging:(UIScrollView *)scrollView willDecelerate:(BOOL)decelerate
{
  if (!decelerate) {
    // The gesture ended. The core needs an idle frame to let a held correction go.
    [self invalidateFrame];
  }
  if ([_userDelegate respondsToSelector:@selector(listViewDidEndDragging:willDecelerate:)]) {
    [_userDelegate listViewDidEndDragging:self willDecelerate:decelerate];
  }
}

- (void)scrollViewDidEndDecelerating:(UIScrollView *)scrollView
{
  [self invalidateFrame];
  if ([_userDelegate respondsToSelector:@selector(listViewDidEndDecelerating:)]) {
    [_userDelegate listViewDidEndDecelerating:self];
  }
}

/*
 * An animated command ended. The core lands exactly on its target.
 */
- (void)scrollViewDidEndScrollingAnimation:(UIScrollView *)scrollView
{
  if (_driver.land()) {
    [self invalidateFrame];
  }
  if ([_userDelegate respondsToSelector:@selector(listViewDidEndScrollingAnimation:)]) {
    [_userDelegate listViewDidEndScrollingAnimation:self];
  }
}

@end
