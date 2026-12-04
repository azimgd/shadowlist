#import "Internal/ShadowListKitListView+Private.h"
#import <ShadowListKit/ShadowListKitListView+Testing.h>

#include <cmath>
#include <vector>

using namespace azimgd::shadowlist;

/*
 * Referenced from ShadowListKitListView.mm to keep this file linked without -ObjC.
 */
extern "C" const char ShadowListKitListViewDragLink = 0;

/*
 * Scale of a held row and the durations of the drag, from the core's DragReorder.
 */
static const CGFloat SHADOWLIST_KIT_LIFT_SCALE = DRAG_LIFT_SCALE;
static const NSTimeInterval SHADOWLIST_KIT_LIFT_DURATION = DRAG_LIFT_DURATION_MS / 1000.0;
static const NSTimeInterval SHADOWLIST_KIT_SHIFT_DURATION = DRAG_SHIFT_DURATION_MS / 1000.0;
static const NSTimeInterval SHADOWLIST_KIT_DROP_DURATION = DRAG_DROP_DURATION_MS / 1000.0;
static const NSTimeInterval SHADOWLIST_KIT_PRESS_DURATION = DRAG_PRESS_DURATION_MS / 1000.0;

/*
 * How far a held row may move and still count as held in place, which shows its menu on release.
 */
static const CGFloat SHADOWLIST_KIT_MENU_SLOP = 10;

@interface ShadowListKitListView (DragSteps)
- (void)setDragTouch:(CGPoint)location;
- (void)beginDragAtPoint:(CGPoint)location;
- (void)endDrag:(BOOL)commit;
- (void)clearLiftOfCell:(ShadowListKitListCell *)cell;
- (void)dragAutoScroll:(CADisplayLink *)link;
@end

/*
 * The auto scroll display link's target. It holds the list weakly. A display link retains its
 * target, and the list would otherwise stay alive until the drag ends.
 */
@interface ShadowListKitDragLinkTarget : NSObject
@property (nonatomic, weak) ShadowListKitListView *list;
@end

@implementation ShadowListKitDragLinkTarget

- (void)tick:(CADisplayLink *)link
{
  ShadowListKitListView *list = _list;
  if (!list) {
    [link invalidate];
    return;
  }
  [list dragAutoScroll:link];
}

@end

/*
 * Touch and hold to reorder. The held row follows the finger, the other rows slide aside to
 * open the gap, and the list scrolls while the row is held near an edge. The drop slot and
 * the shifts come from the core's ListDriver, which runs the host layer's DragReorder.
 */
@implementation ShadowListKitListView (Drag)

- (void)enableDragPress:(BOOL)enabled
{
  if (enabled && !_dragPress) {
    _dragPress = [[UILongPressGestureRecognizer alloc] initWithTarget:self action:@selector(handleDragPress:)];
    _dragPress.minimumPressDuration = SHADOWLIST_KIT_PRESS_DURATION;
    _dragPress.allowableMovement = DRAG_PRESS_SLOP;
    [self addGestureRecognizer:_dragPress];
  }
  _dragPress.enabled = enabled;
}

- (BOOL)hasHeldRow
{
  return _heldCell != nil;
}

/*
 * Put a held row back without a move and fail the press that holds it.
 */
- (void)cancelHeldRow
{
  if (![self hasHeldRow]) {
    return;
  }
  [self endDrag:NO];
  _dragPress.enabled = NO;
  _dragPress.enabled = self.reorderEnabled;
}

- (CGAffineTransform)transformAlong:(double)along cross:(double)cross
{
  return _horizontal ? CGAffineTransformMakeTranslation((CGFloat)along, (CGFloat)cross)
                     : CGAffineTransformMakeTranslation((CGFloat)cross, (CGFloat)along);
}

/*
 * Keep the finger in viewport coordinates. Auto scroll moves the content under it.
 */
- (void)setDragTouch:(CGPoint)location
{
  CGPoint offset = self.contentOffset;
  _dragTouch = CGPointMake(location.x - offset.x, location.y - offset.y);
  [self noteDragBoardFinger:location];
}

- (void)handleDragPress:(UILongPressGestureRecognizer *)press
{
  CGPoint location = [press locationInView:self];
  [self setDragTouch:location];
  switch (press.state) {
    case UIGestureRecognizerStateBegan:
      if (![self dragPressHeldStill]) {
        // The finger scrolled the list during the hold. Fail the press, the scroll goes on.
        press.enabled = NO;
        press.enabled = self.reorderEnabled;
        break;
      }
      _dragStart = location;
      _dragMoved = NO;
      [self beginDragAtPoint:location];
      break;
    case UIGestureRecognizerStateChanged:
      if (std::hypot(location.x - _dragStart.x, location.y - _dragStart.y) > SHADOWLIST_KIT_MENU_SLOP) {
        _dragMoved = YES;
      }
      [self updateDrag];
      break;
    case UIGestureRecognizerStateEnded:
      [self endDrag:YES];
      break;
    case UIGestureRecognizerStateCancelled:
    case UIGestureRecognizerStateFailed:
      [self endDrag:NO];
      break;
    default:
      break;
  }
}

/*
 * A finger that scrolled the list farther than the core's DRAG_PRESS_SCROLL_SLOP along the scroll
 * axis during the hold is a scroll, not a press.
 */
- (BOOL)dragPressHeldStill
{
  UIPanGestureRecognizer *pan = self.panGestureRecognizer;
  if (pan.state != UIGestureRecognizerStateBegan && pan.state != UIGestureRecognizerStateChanged) {
    return YES;
  }
  CGPoint moved = [pan translationInView:self];
  return dragPressHolds(_horizontal ? moved.x : moved.y, _horizontal ? moved.y : moved.x);
}

#pragma mark - Pick up

/*
 * Pick up the row under a point, if it can move.
 */
- (void)beginDragAtPoint:(CGPoint)location
{
  if ([self hasHeldRow]) {
    return;
  }
  ShadowListKitListCell *cell = [self movableCellAtPoint:location];
  if (!cell) {
    return;
  }
  [self closeSwipeAnimated:YES];
  _driver.dragBegin((std::size_t)cell.row, [self along:location], [self cross:location]);
  _heldCell = cell;
  _dragFeedback.reset(_driver.getDragOriginIndex());
  [self liftCell:cell];
  [self beginDragBoard];
  ShadowListKitDragLinkTarget *target = [ShadowListKitDragLinkTarget new];
  target.list = self;
  _dragLink = [CADisplayLink displayLinkWithTarget:target selector:@selector(tick:)];
  [_dragLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
  [UIView animateWithDuration:SHADOWLIST_KIT_LIFT_DURATION animations:^{ [self updateDrag]; }];
}

- (ShadowListKitListCell *)movableCellAtPoint:(CGPoint)location
{
  ShadowListKitListCell *cell = [self itemCellAtPoint:location];
  if (!cell || (std::size_t)cell.row >= _driver.getRowCount() || _editing) {
    return nil;
  }
  if (
    [_userDelegate respondsToSelector:@selector(listView:canMoveItemAtIndex:)] &&
    ![_userDelegate listView:self canMoveItemAtIndex:cell.index]) {
    return nil;
  }
  return cell;
}

- (void)liftCell:(ShadowListKitListCell *)cell
{
  [self showLiftOfCell:cell];
  [[UIImpactFeedbackGenerator new] impactOccurred];
}

/*
 * A reload gave the held row a new cell. It shows lifted under the finger, and the cell it had
 * loses the lift.
 */
- (void)adoptHeldCell:(ShadowListKitListCell *)cell
{
  ShadowListKitListCell *previous = _heldCell;
  if (previous && previous != cell) {
    [self clearLiftOfCell:previous];
  }
  _heldCell = cell;
  [self showLiftOfCell:cell];
  [self placeHeldCell];
}

- (void)showLiftOfCell:(ShadowListKitListCell *)cell
{
  cell.layer.zPosition = 2;
  cell.layer.shadowColor = UIColor.blackColor.CGColor;
  cell.layer.shadowOpacity = (float)DRAG_LIFT_SHADOW_OPACITY;
  cell.layer.shadowRadius = DRAG_LIFT_SHADOW_RADIUS;
  cell.layer.shadowOffset = CGSizeMake(0, DRAG_LIFT_SHADOW_OFFSET);
}

#pragma mark - Follow

/*
 * Place the held row under the finger and slide the others to open the gap. A new drop spot
 * ticks.
 */
- (void)updateDrag
{
  [self refreshDragBoardTouch];
  if (![self hasHeldRow]) {
    return;
  }
  std::size_t held = _driver.getHeldIndex();
  if (held == UNDEFINED_INDEX) {
    [self endDrag:NO];
    return;
  }
  if ([self updateDragBoard]) {
    _driver.dragUpdateInsertion([self mountedIndices]);
    [self applyDragShiftsAnimated:YES];
    return;
  }
  [self placeHeldCell];
  std::size_t insertion = _driver.getDragInsertionIndex();
  _driver.dragUpdateInsertion([self mountedIndices]);
  std::size_t next = _driver.getDragInsertionIndex();
  if (_dragFeedback.shouldTick(next, CACurrentMediaTime() * 1000.0)) {
    [[UISelectionFeedbackGenerator new] selectionChanged];
  }
  [self applyDragShiftsAnimated:next != insertion];
}

- (void)placeHeldCell
{
  std::size_t held = _driver.getHeldIndex();
  if (held == UNDEFINED_INDEX) {
    return;
  }
  CGPoint offset = self.contentOffset;
  CGPoint touch = CGPointMake(_dragTouch.x + offset.x, _dragTouch.y + offset.y);
  DragOffset placed = _driver.placeHeld(held, [self along:touch], [self cross:touch]);
  CGAffineTransform lift = CGAffineTransformMakeScale(SHADOWLIST_KIT_LIFT_SCALE, SHADOWLIST_KIT_LIFT_SCALE);
  _heldCell.transform = CGAffineTransformConcat(lift, [self transformAlong:placed.leading cross:placed.cross]);
  CGPoint center = [_heldCell convertPoint:CGPointMake(CGRectGetMidX(_heldCell.bounds), CGRectGetMidY(_heldCell.bounds))
                                    toView:self.window];
  CGPoint handoff = [self dragBoardReturnOffsetForCenter:center];
  _heldCell.transform =
    CGAffineTransformConcat(_heldCell.transform, CGAffineTransformMakeTranslation(handoff.x, handoff.y));
}

- (std::vector<std::size_t>)mountedIndices
{
  std::vector<std::size_t> indices;
  indices.reserve(_mounted.size());
  for (auto& entry : _mounted) {
    if (!entry.second.hidden && entry.second.row != NSNotFound) {
      indices.push_back((std::size_t)entry.second.row);
    }
  }
  return indices;
}

/*
 * Slide every mounted row except the held one by its shift.
 */
- (void)applyDragShiftsAnimated:(BOOL)animated
{
  void (^apply)(void) = ^{
    for (auto& entry : self->_mounted) {
      ShadowListKitListCell *cell = entry.second;
      if (cell == self->_heldCell || cell.hidden || cell.row == NSNotFound) {
        continue;
      }
      DragOffset shift = self->_driver.dragShiftFor((std::size_t)cell.row);
      CGAffineTransform transform = [self transformAlong:shift.leading cross:shift.cross];
      if (!CGAffineTransformEqualToTransform(cell.transform, transform)) {
        cell.transform = transform;
      }
    }
  };
  if (animated) {
    [UIView animateWithDuration:SHADOWLIST_KIT_SHIFT_DURATION
                          delay:0
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionAllowUserInteraction
                     animations:apply
                     completion:nil];
  } else {
    apply();
  }
}

/*
 * Scroll while the row is held near an edge. The move counts as the user's scrolling, the
 * same as a finger moving the list.
 */
- (void)dragAutoScroll:(CADisplayLink *)link
{
  [self refreshDragBoardTouch];
  if ([self scrollDragBoard:link]) {
    [self updateDrag];
    return;
  }
  CGPoint content = self.contentOffset;
  double touch = [self dragAutoScrollTouch:CGPointMake(_dragTouch.x + content.x, _dragTouch.y + content.y)];
  double offset = [self offset];
  // The speed is per second. A ProMotion frame is shorter and scrolls less.
  double frame = link.targetTimestamp - link.timestamp;
  double next = dragAutoScrollOffset(DRAG_AUTO_SCROLL_IOS, touch, _windowAlong, offset, [self maxOffset], frame);
  if (std::fabs(next - offset) >= 0.5) {
    [self writeOffset:next byUser:YES];
    [self updateDrag];
  }
}

/*
 * The list's coordinates move with the content. The auto scroll takes the distance from where
 * the viewport starts, after the leading inset.
 */
- (double)dragAutoScrollTouch:(CGPoint)point
{
  return [self along:point] - [self along:self.contentOffset] - [self leadingInset];
}

#pragma mark - Drop

/*
 * Let go of the row. With commit the data moves, and the row flies from where it was let
 * go into its new slot.
 */
- (void)endDrag:(BOOL)commit
{
  if (![self hasHeldRow]) {
    return;
  }
  [_dragLink invalidate];
  _dragLink = nil;
  ShadowListKitListCell *cell = _heldCell;
  if ([self finishDragBoard:commit]) {
    commit = NO;
    _dragMoved = YES;
  }
  if (_heldCell && _heldCell != cell) {
    return;
  }
  std::size_t from = _driver.getDragOriginIndex();
  std::size_t to = _driver.getDragInsertionIndex();
  _heldCell = nil;
  _driver.dragEnd();
  NSInteger fromItem = NSNotFound;
  NSInteger toItem = NSNotFound;
  BOOL moves = commit && from != UNDEFINED_INDEX && to != UNDEFINED_INDEX && from != to &&
               [self itemsForDragFromRow:from toRow:to from:&fromItem to:&toItem] &&
               [_userDelegate respondsToSelector:@selector(listView:moveItemAtIndex:toIndex:)];
  if (moves) {
    [self commitMoveOfCell:cell from:fromItem to:toItem];
  }
  [self dropCell:cell];
  // A row lifted and let go in place shows its menu, and without one the delegate hears a long press.
  if (commit && !moves && !_dragMoved && ![self showMenuForCell:cell atPoint:_dragStart]) {
    [self longPressCell:cell];
  }
}

/*
 * Move the row in the data and lay out again. The held cell keeps showing where it was let go.
 */
- (void)commitMoveOfCell:(ShadowListKitListCell *)cell from:(NSInteger)from to:(NSInteger)to
{
  CGPoint shown = CGPointMake(cell.center.x + cell.transform.tx, cell.center.y + cell.transform.ty);
  // The drop animates the rows itself, a change the delegate applies while it moves the item too.
  BOOL animates = _animatesChanges;
  _animatesChanges = NO;
  _driver.setDropHint(DropHint{DropHint::Kind::Moved, _driver.getKeyAt((std::size_t)cell.row)});
  @try {
    [_userDelegate listView:self moveItemAtIndex:from toIndex:to];
    for (auto& entry : _mounted) {
      entry.second.transform = CGAffineTransformIdentity;
    }
    [self reloadData];
    [self layoutIfNeeded];
  } @finally {
    _driver.setDropHint(DropHint{});
    _animatesChanges = animates;
  }
  cell.transform = CGAffineTransformConcat(
    CGAffineTransformMakeScale(SHADOWLIST_KIT_LIFT_SCALE, SHADOWLIST_KIT_LIFT_SCALE),
    CGAffineTransformMakeTranslation(shown.x - cell.center.x, shown.y - cell.center.y));
}

- (void)dropCell:(ShadowListKitListCell *)cell
{
  __weak ShadowListKitListView *weakSelf = self;
  [UIView animateWithDuration:SHADOWLIST_KIT_DROP_DURATION
    delay:0
    usingSpringWithDamping:0.9
    initialSpringVelocity:0
    options:UIViewAnimationOptionBeginFromCurrentState
    animations:^{
      for (auto& entry : self->_mounted) {
        entry.second.transform = CGAffineTransformIdentity;
      }
      cell.transform = CGAffineTransformIdentity;
    }
    completion:^(BOOL finished) {
      ShadowListKitListView *list = weakSelf;
      if (list && list->_heldCell != cell) {
        [list clearLiftOfCell:cell];
      }
    }];
}

- (void)clearLiftOfCell:(ShadowListKitListCell *)cell
{
  cell.layer.zPosition = cell == _stickyCell ? 1 : 0;
  cell.layer.shadowOpacity = 0;
}

@end

#pragma mark - Testing

@implementation ShadowListKitListView (DragTesting)

- (CGFloat)shadowListKit_nearestSnapOffset:(CGFloat)offset
{
  return (CGFloat)_driver.nearestSnapOffset(offset);
}

- (void)shadowListKit_beginDragAtPoint:(CGPoint)point
{
  [self setDragTouch:point];
  [self beginDragAtPoint:point];
}

- (void)shadowListKit_moveDragToPoint:(CGPoint)point
{
  [self setDragTouch:point];
  [self updateDrag];
}

- (void)shadowListKit_endDrag
{
  [self endDrag:YES];
}

@end
